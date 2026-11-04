#pragma once

/// 两级页表（32 位）：页大小 4 KiB，虚拟地址 32 位，物理地址 34 位。
/// 与三级页表同样只读翻译：访问位与脏位由软件置，硬件只检查。
///
/// 级数、页表项宽度与物理页号拆分都与三级页表不同，所以是独立一份实现。

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "cvm/trap.hpp"
#include "cvm/vram/mmu.hpp"
#include "cvm/vram/storage.hpp"

namespace cvm::detail::vram {

    class sv32 : public storage {
    public:
        static constexpr bool          has_ctx     = true;
        static constexpr unsigned      levels      = 2;
        static constexpr std::uint32_t paging_mode = 1;
        static constexpr std::uint64_t pte_size    = 4;

        static constexpr std::uint32_t pte_v = 1u << 0;
        static constexpr std::uint32_t pte_r = 1u << 1;
        static constexpr std::uint32_t pte_w = 1u << 2;
        static constexpr std::uint32_t pte_x = 1u << 3;
        static constexpr std::uint32_t pte_u = 1u << 4;
        static constexpr std::uint32_t pte_g = 1u << 5;
        static constexpr std::uint32_t pte_a = 1u << 6;
        static constexpr std::uint32_t pte_d = 1u << 7;

        using storage::storage;
        using storage::load_phys;
        using storage::store_phys;

        void set_ctx(const mmu_ctx& c) noexcept {
            ctx_    = c;
            active_ = c.current() != priv::machine && ((c.satp >> 31) & 1u) == paging_mode;
        }

        const mmu_ctx& ctx() const noexcept {
            return ctx_;
        }

        bool paging() const noexcept {
            return active_;
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        T load(std::uint64_t va) const {
            if (!active_)
                return load_phys<T>(va);
            if (page_cross(va, sizeof(T))) [[unlikely]]
                return split<T>(va, page_fault::access::load);
            return load_phys<T>(translate(va, page_fault::access::load));
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        [[gnu::always_inline]] void store(std::uint64_t va, T value) {
            if (!active_) {
                store_phys<T>(va, value);
                return;
            }
            if (page_cross(va, sizeof(T))) [[unlikely]] {
                split_store(va, value);
                return;
            }
            store_phys<T>(translate(va, page_fault::access::store), value);
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        T fetch(std::uint64_t va) const {
            return load_phys<T>(active_ ? translate(va, page_fault::access::instruction) : va);
        }

        /// 虚拟地址转物理地址，不动内存。保留集按物理地址记账，靠它取翻译结果
        std::uint64_t phys_of(std::uint64_t va, page_fault::access acc) const {
            return active_ ? translate(va, acc) : va;
        }

        /// 失败抛页错误。高于 32 位的部分按规范忽略
        std::uint64_t translate(std::uint64_t va, page_fault::access acc) const {
            std::uint64_t a = (ctx_.satp & satp_ppn_mask) << page_bits;

            for (unsigned i = levels; i-- > 0;) {
                const std::uint64_t vpn = (va >> (page_bits + 10 * i)) & 0x3FF;
                const auto          pte = load_phys<std::uint32_t>(a + vpn * pte_size);

                if ((pte & pte_v) == 0 || (pte & (pte_r | pte_w)) == pte_w)
                    throw page_fault(va, acc);

                if ((pte & (pte_r | pte_x)) != 0) {
                    check_permission(pte, acc, va);
                    // 4 MiB 超级页要求最低一级物理页号为零
                    if (i != 0 && (pte & (0x3FFu << 10)) != 0)
                        throw page_fault(va, acc);
                    const std::uint64_t low = (1ull << (page_bits + 10 * i)) - 1;
                    return static_cast<std::uint64_t>(pte >> 10) << page_bits | (va & low);
                }

                a = static_cast<std::uint64_t>(pte >> 10) << page_bits;
            }
            throw page_fault(va, acc);
        }

    private:
        static constexpr std::uint64_t satp_ppn_mask = (1ull << 22) - 1;

        template <class T>
        T split(std::uint64_t va, page_fault::access acc) const {
            T v{};
            auto* b = reinterpret_cast<std::byte*>(&v);
            for (std::size_t i = 0; i < sizeof(T); ++i)
                b[i] = load_phys<std::byte>(translate(va + i, acc));
            return v;
        }

        template <class T>
        void split_store(std::uint64_t va, T value) {
            const auto* b = reinterpret_cast<const std::byte*>(&value);
            for (std::size_t i = 0; i < sizeof(T); ++i)
                store_phys<std::byte>(translate(va + i, page_fault::access::store), b[i]);
        }

        void check_permission(std::uint32_t pte, page_fault::access acc, std::uint64_t va) const {
            if ((pte & pte_a) == 0 || (acc == page_fault::access::store && (pte & pte_d) == 0))
                throw page_fault(va, acc);

            switch (acc) {
            case page_fault::access::instruction:
                if ((pte & pte_x) == 0)
                    throw page_fault(va, acc);
                break;
            case page_fault::access::load:
                if ((pte & pte_r) == 0 && !(ctx_.mxr && (pte & pte_x) != 0))
                    throw page_fault(va, acc);
                break;
            case page_fault::access::store:
                if ((pte & pte_w) == 0)
                    throw page_fault(va, acc);
                break;
            }

            const bool u_page = (pte & pte_u) != 0;
            if (ctx_.current() == priv::user) {
                if (!u_page)
                    throw page_fault(va, acc);
            } else if (ctx_.current() == priv::supervisor) {
                if (u_page && (acc == page_fault::access::instruction || !ctx_.sum))
                    throw page_fault(va, acc);
            }
        }

        mmu_ctx ctx_{};
        bool    active_ = false;
    };

} // namespace cvm::detail::vram
