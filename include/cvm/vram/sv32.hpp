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

    template <class Protect = no_protect>
    class sv32 : public storage<Protect> {
        using base_t = storage<Protect>;

    public:
        static constexpr bool          has_ctx     = true;
        static constexpr unsigned      levels      = 2;
        static constexpr std::uint32_t paging_mode = 1;
        static constexpr std::uint64_t pte_size    = 4;

        /// 位段与页大小从存储层搬上来，模板基类的成员在这里要显式引入
        static constexpr std::uint64_t page_bits = base_t::page_bits;
        static constexpr std::uint64_t page_size = base_t::page_size;

        static constexpr std::uint32_t pte_v = 1u << 0;
        static constexpr std::uint32_t pte_r = 1u << 1;
        static constexpr std::uint32_t pte_w = 1u << 2;
        static constexpr std::uint32_t pte_x = 1u << 3;
        static constexpr std::uint32_t pte_u = 1u << 4;
        static constexpr std::uint32_t pte_g = 1u << 5;
        static constexpr std::uint32_t pte_a = 1u << 6;
        static constexpr std::uint32_t pte_d = 1u << 7;

        using storage<Protect>::storage;
        using base_t::load_code;
        using base_t::load_phys;
        using base_t::set_priv;
        using base_t::store_phys;

        void set_ctx(const mmu_ctx& c) noexcept {
            ctx_     = c;
            mode_ok_ = ((c.satp >> 31) & 1u) == paging_mode;
            if constexpr (Protect::present)
                this->set_priv(c.current(), c.accessor());
        }

        const mmu_ctx& ctx() const noexcept {
            return ctx_;
        }

        /// 当前是否真的在分页。机器模式不翻译，因此以当前级为准；
        /// 数据一侧可能因 MPRV 另有取值，判定在各访存入口按那一侧单独做
        bool paging() const noexcept {
            return translates(ctx_.current());
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        load_result<T> load(std::uint64_t va) const {
            if (!translates(ctx_.accessor()))
                return this->template load_phys<T>(va);
            if (page_cross(va, sizeof(T))) [[unlikely]]
                return split<T>(va, page_fault::access::load);
            phys_result p = translate(va, page_fault::access::load);
            if (p.err) [[unlikely]]
                return {T{}, std::move(p.err)};
            return this->template load_phys<T>(p.pa);
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        [[gnu::always_inline]] trap_ptr store(std::uint64_t va, T value) {
            if (!translates(ctx_.accessor()))
                return this->template store_phys<T>(va, value);
            if (page_cross(va, sizeof(T))) [[unlikely]]
                return split_store(va, value);
            phys_result p = translate(va, page_fault::access::store);
            if (p.err) [[unlikely]]
                return std::move(p.err);
            return this->template store_phys<T>(p.pa, value);
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        load_result<T> fetch(std::uint64_t va) const {
            if (!translates(ctx_.current()))
                return this->template load_code<T>(va);
            phys_result p = translate(va, page_fault::access::instruction);
            if (p.err) [[unlikely]]
                return {T{}, std::move(p.err)};
            return this->template load_code<T>(p.pa);
        }

        /// 虚拟地址转物理地址，不动内存。保留集按物理地址记账，靠它取翻译结果
        phys_result phys_of(std::uint64_t va, page_fault::access acc) const {
            const priv who = acc == page_fault::access::instruction ? ctx_.current() : ctx_.accessor();
            if (!translates(who))
                return ok_phys(va);
            return translate(va, acc);
        }

        /// 高于 32 位的部分按规范忽略
        phys_result translate(std::uint64_t va, page_fault::access acc) const {
            std::uint64_t a = (ctx_.satp & satp_ppn_mask) << page_bits;

            for (unsigned i = levels; i-- > 0;) {
                const std::uint64_t vpn   = (va >> (page_bits + 10 * i)) & 0x3FF;
                load_result<std::uint32_t> raw = this->template load_phys<std::uint32_t>(a + vpn * pte_size);
                if (raw.err) [[unlikely]]
                    return {0, std::move(raw.err)};
                const std::uint32_t pte = raw.value;

                if ((pte & pte_v) == 0 || (pte & (pte_r | pte_w)) == pte_w)
                    return {0, make_trap(page_fault{va, acc})};

                if ((pte & (pte_r | pte_x)) != 0) {
                    if (auto e = check_permission(pte, acc, va))
                        return {0, std::move(e)};
                    // 4 MiB 超级页要求最低一级物理页号为零
                    if (i != 0 && (pte & (0x3FFu << 10)) != 0)
                        return {0, make_trap(page_fault{va, acc})};
                    const std::uint64_t low = (1ull << (page_bits + 10 * i)) - 1;
                    return ok_phys(static_cast<std::uint64_t>(pte >> 10) << page_bits | (va & low));
                }

                a = static_cast<std::uint64_t>(pte >> 10) << page_bits;
            }
            return {0, make_trap(page_fault{va, acc})};
        }

    private:
        static constexpr std::uint64_t satp_ppn_mask = (1ull << 22) - 1;

        /// 这一级访存要不要翻译：模式开着，而且不在机器模式。
        /// 机器模式置起 MPRV 时数据一侧会降到 MPP，判定因此要按「哪一侧」分开问
        bool translates(priv who) const noexcept {
            return mode_ok_ && who != priv::machine;
        }

        template <class T>
        load_result<T> split(std::uint64_t va, page_fault::access acc) const {
            T     v{};
            auto* b = reinterpret_cast<std::byte*>(&v);
            for (std::size_t i = 0; i < sizeof(T); ++i) {
                phys_result p = translate(va + i, acc);
                if (p.err) [[unlikely]]
                    return {T{}, std::move(p.err)};
                load_result<std::byte> r = this->template load_phys<std::byte>(p.pa);
                if (r.err) [[unlikely]]
                    return {T{}, std::move(r.err)};
                b[i] = r.value;
            }
            return {v, {}};
        }

        template <class T>
        trap_ptr split_store(std::uint64_t va, T value) {
            const auto* b = reinterpret_cast<const std::byte*>(&value);
            for (std::size_t i = 0; i < sizeof(T); ++i) {
                phys_result p = translate(va + i, page_fault::access::store);
                if (p.err) [[unlikely]]
                    return std::move(p.err);
                if (auto e = this->template store_phys<std::byte>(p.pa, b[i])) [[unlikely]]
                    return e;
            }
            return nullptr;
        }

        trap_ptr check_permission(std::uint32_t pte, page_fault::access acc, std::uint64_t va) const {
            if ((pte & pte_a) == 0 || (acc == page_fault::access::store && (pte & pte_d) == 0))
                return make_trap(page_fault{va, acc});

            switch (acc) {
            case page_fault::access::instruction:
                if ((pte & pte_x) == 0)
                    return make_trap(page_fault{va, acc});
                break;
            case page_fault::access::load:
                if ((pte & pte_r) == 0 && !(ctx_.mxr && (pte & pte_x) != 0))
                    return make_trap(page_fault{va, acc});
                break;
            case page_fault::access::store:
                if ((pte & pte_w) == 0)
                    return make_trap(page_fault{va, acc});
                break;
            }

            const bool u_page = (pte & pte_u) != 0;
            // 取指按当前级判，数据按有效级判：MPRV 生效时两者会分叉
            const priv who = acc == page_fault::access::instruction ? ctx_.current() : ctx_.accessor();
            if (who == priv::user) {
                if (!u_page)
                    return make_trap(page_fault{va, acc});
            } else if (who == priv::supervisor) {
                if (u_page && (acc == page_fault::access::instruction || !ctx_.sum))
                    return make_trap(page_fault{va, acc});
            }
            return nullptr;
        }

        mmu_ctx ctx_{};
        /// satp 的模式字段是否指向本档翻译；与特权级分开存，因为两侧可以不同级
        bool mode_ok_ = false;
    };

} // namespace cvm::detail::vram
