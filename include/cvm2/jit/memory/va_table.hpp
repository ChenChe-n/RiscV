#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>

namespace cvm2::jit {

    // Small independent direct-mapped VA-page -> PA-page cache. Entries carry
    // the translation generation, resolved permissions, and resident host page.
    class va_table {
    public:
        enum permission : std::uint8_t { read = 1, write = 2, execute = 4 };
        struct entry {
            std::uint64_t vpn = 0, ppn = 0, version = 0;
            std::byte* host_page = nullptr;
            std::uint8_t permissions = read | write | execute;
            bool valid = false;
            std::uint8_t load_ok = false;
            std::uint8_t store_ok = false;
        };
        static_assert(std::is_standard_layout_v<entry>);
        static_assert(sizeof(entry) == 40);

        explicit va_table(std::size_t entries = 256) : entries_(round_pow2(entries)) {}
        std::size_t mask() const noexcept { return entries_.size() - 1; }
        // entries_ is sized to a power of two by default so host code can mask;
        // callers must use (vpn & (size()-1)) only when power-of-two, otherwise modulo.
        entry* data() noexcept { return entries_.data(); }
        const entry* data() const noexcept { return entries_.data(); }
        std::size_t size() const noexcept { return entries_.size(); }

        bool lookup(std::uint64_t va, std::uint64_t version,
                    std::uint64_t& pa_page) const noexcept {
            return lookup_impl(va, version, 0, pa_page, nullptr, false);
        }

        bool lookup(std::uint64_t va, std::uint64_t version, std::uint8_t required,
                    std::uint64_t& pa_page, std::byte** host_page = nullptr) const noexcept {
            return lookup_impl(va, version, required, pa_page, host_page, true);
        }

        bool lookup_impl(std::uint64_t va, std::uint64_t version, std::uint8_t required,
                         std::uint64_t& pa_page, std::byte** host_page,
                         bool require_host) const noexcept {
            const auto vpn = va >> 12;
            const auto& e = entries_[vpn % entries_.size()];
            if (!e.valid || e.vpn != vpn || e.version != version ||
                (e.permissions & required) != required || (require_host && e.host_page == nullptr))
                return false;
            pa_page = e.ppn << 12;
            if (host_page != nullptr)
                *host_page = e.host_page;
            return true;
        }

        void insert(std::uint64_t va, std::uint64_t pa_page, std::uint64_t version) noexcept {
            insert(va, pa_page, version, read | write | execute, nullptr);
        }

        void insert(std::uint64_t va, std::uint64_t pa_page, std::uint64_t version,
                    std::uint8_t permissions, std::byte* host_page) noexcept {
            const auto vpn = va >> 12;
            entries_[vpn % entries_.size()] = {vpn, pa_page >> 12, version,
                                               host_page, permissions, true,
                                               static_cast<std::uint8_t>((permissions & read) != 0),
                                               static_cast<std::uint8_t>((permissions & write) != 0)};
        }

        void clear() noexcept {
            for (auto& e : entries_) {
                e.valid = false;
                e.load_ok = false;
                e.store_ok = false;
            }
            ++version_;
        }
        std::uint64_t version() const noexcept { return version_; }

    private:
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
