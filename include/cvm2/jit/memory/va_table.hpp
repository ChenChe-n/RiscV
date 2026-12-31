#pragma once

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

        explicit va_table(std::size_t entries = 256) : entries_(round_pow2(entries)) {}
        std::size_t mask() const noexcept { return entries_.size() - 1; }
        // entries_ is always rounded to a power of two; VPN/context indexing uses
        // the same mask in C++ and generated code.
        entry* data() noexcept { return entries_.data(); }
        const entry* data() const noexcept { return entries_.data(); }
        std::size_t size() const noexcept { return entries_.size(); }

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

        void insert(std::uint64_t va, std::uint64_t pa_page, std::uint64_t version) noexcept {
            insert(va, pa_page, 0, version, read | write | execute, nullptr, false);
        }

        void insert(std::uint64_t va, std::uint64_t pa_page, std::uint64_t version,
                    std::uint8_t permissions, std::byte* host_page) noexcept {
            insert(va, pa_page, 0, version, permissions, host_page, false);
        }

        void insert(std::uint64_t va, std::uint64_t pa_page, std::uint64_t context_id,
                    std::uint64_t version, std::uint8_t permissions, std::byte* host_page,
                    bool pte_global = false, std::uint16_t asid = 0) noexcept {
            const auto vpn = va >> 12;
            entries_[index(vpn, context_id)] = {
                vpn, pa_page >> 12, version, host_page, context_id, permissions, true,
                static_cast<std::uint8_t>((permissions & read) != 0),
                static_cast<std::uint8_t>((permissions & write) != 0), pte_global};
            entries_[index(vpn, context_id)].asid = asid;
        }

        void clear() noexcept {
            for (auto& e : entries_) {
                e.valid = false;
                e.load_ok = false;
                e.store_ok = false;
            }
            ++version_;
        }

        void invalidate_scoped(std::optional<std::uint64_t> va,
                               std::optional<std::uint16_t> asid,
                               bool include_global, unsigned leaf_shift) noexcept {
            std::uint64_t first = 0;
            std::uint64_t last = (std::numeric_limits<std::uint64_t>::max)();
            if (va) {
                const auto mask = (std::uint64_t{1} << leaf_shift) - 1;
                first = *va & ~mask;
                last = first | mask;
            }
            for (auto& e : entries_) {
                if (!e.valid)
                    continue;
                const auto entry_va = e.vpn << 12;
                if (va && (entry_va < first || entry_va > last))
                    continue;
                if (e.pte_global) {
                    if (!include_global)
                        continue;
                } else if (asid && e.asid != *asid) {
                    continue;
                }
                e.valid = false;
            }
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
        std::uint64_t version_ = 1;
    };

} // namespace cvm2::jit
