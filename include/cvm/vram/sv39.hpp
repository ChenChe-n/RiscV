#pragma once

/// 三级页表（64 位）：页大小 4 KiB，虚拟地址 39 位（高位须符号扩展），物理地址 56 位。
/// 翻译过程只读内存：访问位与脏位由软件置，硬件只检查，
/// 因此不存在「翻译途中改页表」的自引用。
///
/// 物理地址的上界由存储层决定，与虚拟地址位宽无关。

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "cvm/trap.hpp"
#include "cvm/vram/mmu.hpp"
#include "cvm/vram/storage.hpp"

namespace cvm::detail::vram {

    class sv39 : public storage {
    public:
        static constexpr bool          has_ctx     = true;
        static constexpr unsigned      levels      = 3;
        static constexpr std::uint32_t paging_mode = 8;
        static constexpr std::uint64_t pte_size    = 8;

        static constexpr std::uint64_t pte_v = 1ull << 0;
        static constexpr std::uint64_t pte_r = 1ull << 1;
        static constexpr std::uint64_t pte_w = 1ull << 2;
        static constexpr std::uint64_t pte_x = 1ull << 3;
        static constexpr std::uint64_t pte_u = 1ull << 4;
        static constexpr std::uint64_t pte_g = 1ull << 5;
        static constexpr std::uint64_t pte_a = 1ull << 6;
        static constexpr std::uint64_t pte_d = 1ull << 7;

        /// 页表项高位的三个字段：非对齐页支持、内存类型、保留位。前两者都还没有
        /// 实现，一律要求为 0——不检查的话内存类型位会被当成物理页号的高位，
        /// 翻出一个巨大的物理地址。支持内存类型时这个掩码要相应缩小
        static constexpr std::uint64_t pte_high = 0xFFC0'0000'0000'0000ull;

        using storage::storage;
        using storage::load_phys;
        using storage::store_phys;

        /// 同步翻译上下文，顺便算成「这次要不要翻译」一个布尔量
        void set_ctx(const mmu_ctx& c) noexcept {
            ctx_    = c;
            active_ = c.current() != priv::machine && ((c.satp >> 60) & 0xF) == paging_mode;
        }

        const mmu_ctx& ctx() const noexcept {
            return ctx_;
        }

        /// 当前是否真的在分页
        bool paging() const noexcept {
            return active_;
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        load_result<T> load(std::uint64_t va) const {
            if (!active_)
                return load_phys<T>(va);
            if (page_cross(va, sizeof(T))) [[unlikely]]
                return split<T>(va, page_fault::access::load);
            phys_result p = translate(va, page_fault::access::load);
            if (p.err) [[unlikely]]
                return {T{}, std::move(p.err)};
            return load_phys<T>(p.pa);
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        [[gnu::always_inline]] trap_ptr store(std::uint64_t va, T value) {
            if (!active_)
                return store_phys<T>(va, value);
            if (page_cross(va, sizeof(T))) [[unlikely]]
                return split_store(va, value);
            phys_result p = translate(va, page_fault::access::store);
            if (p.err) [[unlikely]]
                return std::move(p.err);
            return store_phys<T>(p.pa, value);
        }

        /// 取指：32 位指令 4 对齐、压缩指令 2 对齐，都不跨页，无需拆分
        template <class T>
            requires std::is_trivially_copyable_v<T>
        load_result<T> fetch(std::uint64_t va) const {
            if (!active_)
                return load_phys<T>(va);
            phys_result p = translate(va, page_fault::access::instruction);
            if (p.err) [[unlikely]]
                return {T{}, std::move(p.err)};
            return load_phys<T>(p.pa);
        }

        /// 虚拟地址转物理地址，不动内存。保留集按物理地址记账，靠它取翻译结果
        phys_result phys_of(std::uint64_t va, page_fault::access acc) const {
            if (!active_)
                return ok_phys(va);
            return translate(va, acc);
        }

        phys_result translate(std::uint64_t va, page_fault::access acc) const {
            // VA[63:39] 必须与 VA[38] 同号，否则高位是垃圾
            if (static_cast<std::int64_t>(va << 25) >> 25 != static_cast<std::int64_t>(va))
                return {0, make_trap(page_fault{va, acc})};

            std::uint64_t a = (ctx_.satp & satp_ppn_mask) << page_bits;

            for (unsigned i = levels; i-- > 0;) {
                const std::uint64_t              vpn = (va >> (page_bits + 9 * i)) & 0x1FF;
                load_result<std::uint64_t> raw = load_phys<std::uint64_t>(a + vpn * pte_size);
                if (raw.err) [[unlikely]]
                    return {0, std::move(raw.err)};
                const std::uint64_t pte = raw.value;

                // V=0、R=0 且 W=1（保留编码）、或高 10 位（N / PBMT / 60:54）非零
                if ((pte & pte_v) == 0 || (pte & (pte_r | pte_w)) == pte_w || (pte & pte_high) != 0)
                    return {0, make_trap(page_fault{va, acc})};

                if ((pte & (pte_r | pte_x)) != 0) {
                    if (auto e = check_permission(pte, acc, va))
                        return {0, std::move(e)};
                    // 超级页的低 i 级物理页号必须为零
                    if (i != 0 && (pte & (((1ull << (9 * i)) - 1) << 10)) != 0)
                        return {0, make_trap(page_fault{va, acc})};
                    const std::uint64_t low = (1ull << (page_bits + 9 * i)) - 1;
                    return ok_phys(((pte >> 10) << page_bits) | (va & low));
                }

                a = (pte >> 10) << page_bits;
            }
            return {0, make_trap(page_fault{va, acc})};
        }

    private:
        static constexpr std::uint64_t satp_ppn_mask = (1ull << 44) - 1;

        /// 跨页访问：两页各自翻译，逐字节搬。非原子是规范允许的
        template <class T>
        load_result<T> split(std::uint64_t va, page_fault::access acc) const {
            T     v{};
            auto* b = reinterpret_cast<std::byte*>(&v);
            for (std::size_t i = 0; i < sizeof(T); ++i) {
                phys_result p = translate(va + i, acc);
                if (p.err) [[unlikely]]
                    return {T{}, std::move(p.err)};
                load_result<std::byte> r = load_phys<std::byte>(p.pa);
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
                if (auto e = store_phys<std::byte>(p.pa, b[i])) [[unlikely]]
                    return e;
            }
            return nullptr;
        }

        trap_ptr check_permission(std::uint64_t pte, page_fault::access acc, std::uint64_t va) const {
            // 访问位必须已置，写还要求脏位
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
            if (ctx_.current() == priv::user) {
                if (!u_page)
                    return make_trap(page_fault{va, acc});
            } else if (ctx_.current() == priv::supervisor) {
                // 监督模式访问用户页：取指一律禁止，数据访问要看允许位
                if (u_page && (acc == page_fault::access::instruction || !ctx_.sum))
                    return make_trap(page_fault{va, acc});
            }
            return nullptr;
        }

        mmu_ctx ctx_{};
        bool    active_ = false;
    };

} // namespace cvm::detail::vram
