#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <type_traits>
#include <vector>

namespace cvm2::jit {

    // Small independent direct-mapped VA-page -> PA-page cache. Context identity
    // selects a namespace; mapping epoch validates freshness. Both are retained
    // and checked in full, so index collisions can only cause a miss.
    class va_table {
    public:
        enum permission : std::uint8_t { read = 1, write = 2, execute = 4 };
        struct entry {
            std::uint64_t vpn = 0, ppn = 0, version = 0;
            std::byte* host_page = nullptr;
            std::uint64_t context_id = 0;
            std::uint8_t permissions = read | write | execute;
            bool valid = false;
            std::uint8_t load_ok = false;
            std::uint8_t store_ok = false;
            bool pte_global = false;
            std::uint16_t asid = 0;
        };
        static_assert(std::is_standard_layout_v<entry>);
        static_assert(offsetof(entry, vpn) == 0);
        static_assert(offsetof(entry, ppn) == 8);
        static_assert(offsetof(entry, version) == 16);
        static_assert(offsetof(entry, host_page) == 24);
        static_assert(offsetof(entry, context_id) == 32);
        static_assert(offsetof(entry, permissions) == 40);
        static_assert(offsetof(entry, pte_global) == 44);
        static_assert(offsetof(entry, asid) == 46);
        static_assert(sizeof(entry) == 48);

        explicit va_table(std::size_t entries = 256)
            : entries_(round_pow2(entries)), leaf_shifts_(entries_.size(), 0),
              identity_(entries_.size(), 0) {}
        std::size_t mask() const noexcept { return entries_.size() - 1; }
        // entries_ is always rounded to a power of two; VPN/context indexing uses
        // the same mask in C++ and generated code.
        entry* data() noexcept { return entries_.data(); }
        const entry* data() const noexcept { return entries_.data(); }
        std::size_t size() const noexcept { return entries_.size(); }
        std::size_t leaf_shift_count() const noexcept { return leaf_shifts_.size(); }
        std::size_t identity_count() const noexcept { return identity_.size(); }
        std::uint8_t leaf_shift_at(std::size_t slot) const noexcept {
            return slot < leaf_shifts_.size() ? leaf_shifts_[slot] : 0;
        }
        bool identity_at(std::size_t slot) const noexcept {
            return slot < identity_.size() && identity_[slot] != 0;
        }

        bool lookup(std::uint64_t va, std::uint64_t version,
                    std::uint64_t& pa_page) const noexcept {
            return lookup_impl(va, 0, version, 0, pa_page, nullptr, false);
        }

        bool lookup(std::uint64_t va, std::uint64_t version, std::uint8_t required,
                    std::uint64_t& pa_page, std::byte** host_page = nullptr) const noexcept {
            return lookup_impl(va, 0, version, required, pa_page, host_page, true);
        }

        bool lookup(std::uint64_t va, std::uint64_t context_id, std::uint64_t version,
                    std::uint8_t required, std::uint64_t& pa_page,
                    std::byte** host_page = nullptr, bool pte_global = false) const noexcept {
            return lookup_impl(va, context_id, version, required, pa_page, host_page,
                               true, pte_global);
        }

        bool lookup_impl(std::uint64_t va, std::uint64_t context_id, std::uint64_t version,
                         std::uint8_t required,
                         std::uint64_t& pa_page, std::byte** host_page,
                         bool require_host, bool pte_global = false) const noexcept {
            const auto vpn = va >> 12;
            const auto& e = entries_[index(vpn, context_id)];
            if (!e.valid || e.vpn != vpn || e.context_id != context_id ||
                e.version != version || e.pte_global != pte_global ||
                (e.permissions & required) != required || (require_host && e.host_page == nullptr))
                return false;
            pa_page = e.ppn << 12;
            if (host_page != nullptr)
                *host_page = e.host_page;
            return true;
        }

        void insert(std::uint64_t va, std::uint64_t pa_page, std::uint64_t version,
                    std::uint8_t leaf_shift = 0) noexcept {
            insert(va, pa_page, 0, version, read | write | execute, nullptr, false, 0,
                   leaf_shift);
        }

        void insert(std::uint64_t va, std::uint64_t pa_page, std::uint64_t version,
                    std::uint8_t permissions, std::byte* host_page,
                    std::uint8_t leaf_shift = 0) noexcept {
            insert(va, pa_page, 0, version, permissions, host_page, false, 0, leaf_shift);
        }

        void insert(std::uint64_t va, std::uint64_t pa_page, std::uint64_t context_id,
                    std::uint64_t version, std::uint8_t permissions, std::byte* host_page,
                    bool pte_global = false, std::uint16_t asid = 0,
                    std::uint8_t leaf_shift = 0, bool identity_mapping = false) noexcept {
            const auto vpn = va >> 12;
            const auto slot = index(vpn, context_id);
            entries_[slot] = {
                vpn, pa_page >> 12, version, host_page, context_id, permissions, true,
                static_cast<std::uint8_t>((permissions & read) != 0),
                static_cast<std::uint8_t>((permissions & write) != 0), pte_global};
            entries_[slot].asid = asid;
            leaf_shifts_[slot] = leaf_shift;
            identity_[slot] = static_cast<std::uint8_t>(identity_mapping);
        }

        void clear() noexcept {
            for (auto& e : entries_) {
                e.valid = false;
                e.load_ok = false;
                e.store_ok = false;
            }
            std::fill(leaf_shifts_.begin(), leaf_shifts_.end(), std::uint8_t{0});
            std::fill(identity_.begin(), identity_.end(), std::uint8_t{0});
            ++version_;
        }

        bool invalidate_scoped(std::optional<std::uint64_t> va,
                               std::optional<std::uint16_t> asid,
                               bool include_global) noexcept {
            bool exact = true;
            for (std::size_t i = 0; i < entries_.size(); ++i) {
                auto& e = entries_[i];
                if (!e.valid)
                    continue;
                if (identity_[i] != 0)
                    continue; // bare identity mappings are unaffected by SFENCE.VMA
                if (e.pte_global) {
                    if (!include_global)
                        continue;
                } else if (asid && e.asid != *asid) {
                    continue;
                }
                if (va) {
                    const auto leaf_shift = leaf_shifts_[i];
                    if (leaf_shift < 12 || leaf_shift >= 63) {
                        exact = false;
                        continue;
                    }
                    const auto mask = (std::uint64_t{1} << leaf_shift) - 1;
                    const auto entry_va = e.vpn << 12;
                    if ((entry_va & ~mask) != (*va & ~mask))
                        continue;
                }
                e.valid = false;
                e.load_ok = false;
                e.store_ok = false;
                leaf_shifts_[i] = 0;
                identity_[i] = 0;
            }
            return exact;
        }
        std::uint64_t version() const noexcept { return version_; }

    private:
        std::size_t index(std::uint64_t vpn, std::uint64_t context_id) const noexcept {
            // Addition is only a direct-map hash. Correctness always checks the
            // full VPN, context ID, mapping epoch, and permissions in the entry.
            return static_cast<std::size_t>(vpn + context_id) & (entries_.size() - 1);
        }

        static std::size_t round_pow2(std::size_t n) noexcept {
            std::size_t p = 1;
            if (n < 1) n = 1;
            while (p < n)
                p <<= 1;
            return p;
        }
        std::vector<entry> entries_;
        // Host-only metadata: generated code depends on the exact 48-byte entry ABI.
        std::vector<std::uint8_t> leaf_shifts_;
        std::vector<std::uint8_t> identity_;
        std::uint64_t version_ = 1;
    };

} // namespace cvm2::jit
