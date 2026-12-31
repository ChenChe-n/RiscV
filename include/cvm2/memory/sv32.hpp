#pragma once

/// 两级页表（32 位）：页大小 4 KiB，虚拟地址 32 位，物理地址 34 位。
/// 与三级页表同样只读翻译：访问位与脏位由软件置，硬件只检查。
///
/// 级数、页表项宽度与物理页号拆分都与三级页表不同，所以是独立一份实现。

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "cvm2/core/port.hpp"
#include "cvm2/core/trap.hpp"
#include "cvm2/memory/debug.hpp"
#include "cvm2/memory/context.hpp"
#include "cvm2/memory/storage.hpp"

namespace cvm2::detail::memory {

    template <class Protect = no_protect, class Window = no_window,
              class Debug = no_debug_state>
    class sv32 : public storage<Protect, Window>, private translation_cache {
        using base_t  = storage<Protect, Window>;
        using cache_t = translation_cache;
        using debug_ptr = std::conditional_t<Debug::has_translate || Debug::has_context_diag,
                                             Debug*, no_debug_pointer>;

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

        using storage<Protect, Window>::storage;
        using base_t::load_code;
        using base_t::load_phys;
        using base_t::set_priv;
        using base_t::store_phys;

        /// 栅栏指令要能作废旧翻译；缓存的失效出口只有加版本号这一个
        using cache_t::bump_version;

        void set_pt_page_observer(void* owner, typename cache_t::pt_page_observer callback) noexcept {
            cache_t::set_pt_page_observer(owner, callback);
        }

        void set_debug(Debug* debug) noexcept {
            debug_ = debug;
        }

        /// 同步翻译上下文。换根页表即换翻译，旧条目按版本作废；
        /// 特权级与允许位的变化不动版本——命中路径会按当下取值复查。
        /// 要不要翻还取决于特权级，而且取指与数据两侧可以不同级（MPRV），
        /// 所以只记模式这一半
        void set_ctx(const mmu_ctx& c) noexcept {
            if (c.satp != ctx_.satp)
                bump_version();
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
            if constexpr (Debug::has_memory) {
                ++debug_->memory.value.loads;
                debug_->memory.value.load_bytes += sizeof(T);
            }
            if (!translates(ctx_.accessor()))
                return this->template load_phys<T>(va);
            if (page_cross(va, sizeof(T))) [[unlikely]]
                return split<T>(va, page_fault::access::load);
            if (const entry* e = lookup_traced(va)) [[likely]] {
                if (auto err = check_permission(e->pte, page_fault::access::load, va))
                    return {T{}, std::move(err)};
                const std::uint64_t off = va & (page_size - 1);
                if (!allows_traced(e->pa | off, pmp_access::read, false)) [[unlikely]]
                    return {T{}, make_trap(memory_fault{e->pa | off, sizeof(T),
                                                        memory_fault::access::load})};
                if (e->page != nullptr) [[likely]] {
                    T v;
                    std::memcpy(&v, e->page + off, sizeof(T));
                    return {v, {}};
                }
                return this->template load_phys<T>(e->pa | off); // 未映射页读零
            }
            phys_result p = translate(va, page_fault::access::load);
            if (p.err) [[unlikely]]
                return {T{}, std::move(p.err)};
            return this->template load_phys<T>(p.pa);
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        CVM_FORCE_INLINE trap_ptr store(std::uint64_t va, T value) {
            if constexpr (Debug::has_memory) {
                ++debug_->memory.value.stores;
                debug_->memory.value.store_bytes += sizeof(T);
            }
            if (!translates(ctx_.accessor()))
                return this->template store_phys<T>(va, value);
            if (page_cross(va, sizeof(T))) [[unlikely]]
                return split_store(va, value);
            if (const entry* e = lookup_traced(va)) [[likely]] {
                if (auto err = check_permission(e->pte, page_fault::access::store, va))
                    return err;
                const std::uint64_t off = va & (page_size - 1);
                const std::uint64_t pa  = e->pa | off;
                if (!allows_traced(pa, pmp_access::write, false)) [[unlikely]]
                    return make_trap(memory_fault{pa, sizeof(T), memory_fault::access::store});
                // 只读页的拦截记在缓存里，与慢路径同一处语义
                if ((e->pte & kRoFlag) != 0) [[unlikely]]
                    return make_trap(memory_fault{pa, sizeof(T), memory_fault::access::store});
                if (e->page != nullptr) [[likely]] {
                    std::memcpy(e->page + off, &value, sizeof(T));
                    return nullptr;
                }
                return this->template store_phys<T>(pa, value); // 未映射页写时分配
            }
            phys_result p = translate(va, page_fault::access::store);
            if (p.err) [[unlikely]]
                return std::move(p.err);
            return this->template store_phys<T>(p.pa, value);
        }

        /// 取指：IALIGN=16 时 32 位指令可以落在页尾的两个字节上并跨到下一页，
        /// 单页捷径读不满四个字节，必须逐字节翻译
        template <class T>
            requires std::is_trivially_copyable_v<T>
        load_result<T> fetch(std::uint64_t va) const {
            if constexpr (Debug::has_memory) {
                ++debug_->memory.value.fetches;
                debug_->memory.value.fetch_bytes += sizeof(T);
            }
            if (!translates(ctx_.current()))
                return this->template load_code<T>(va);
            if (page_cross(va, sizeof(T))) [[unlikely]]
                return split_fetch<T>(va);
            if (const entry* e = lookup_traced(va)) [[likely]] {
                if (auto err = check_permission(e->pte, page_fault::access::instruction, va))
                    return {T{}, std::move(err)};
                const std::uint64_t off = va & (page_size - 1);
                if (!allows_traced(e->pa | off, pmp_access::execute, true)) [[unlikely]]
                    return {T{}, make_trap(memory_fault{e->pa | off, sizeof(T),
                                                        memory_fault::access::instruction})};
                if (e->page != nullptr) [[likely]] {
                    T v;
                    std::memcpy(&v, e->page + off, sizeof(T));
                    return {v, {}};
                }
                return this->template load_code<T>(e->pa | off);
            }
            phys_result p = translate(va, page_fault::access::instruction);
            if (p.err) [[unlikely]]
                return {T{}, std::move(p.err)};
            return this->template load_code<T>(p.pa);
        }

        /// 虚拟地址转物理地址，不动内存。保留集按物理地址记账，靠它取翻译结果
        phys_result phys_of(std::uint64_t va, page_fault::access acc) const {
            const mode who = acc == page_fault::access::instruction ? ctx_.current() : ctx_.accessor();
            if (!translates(who))
                return ok_phys(va);
            return translate(va, acc);
        }

        /// JIT query uses the interpreter translation cache while rechecking
        /// permissions against the current context, just like load/store hits.
        phys_result jit_phys_of(std::uint64_t va, page_fault::access acc) const {
            const mode who = acc == page_fault::access::instruction ? ctx_.current() : ctx_.accessor();
            if (!translates(who))
                return ok_phys(va);
            if (const entry* e = lookup_traced(va)) {
                if (auto err = check_permission(e->pte, acc, va))
                    return {0, std::move(err)};
                return ok_phys(e->pa | (va & (page_size - 1)));
            }
            return translate(va, acc);
        }

        /// 高于 32 位的部分按规范忽略
        phys_result translate(std::uint64_t va, page_fault::access acc) const {
            if constexpr (Debug::has_translate) {
                ++debug_->translate.value.page_walks;
                debug_->translate.value.pte_reads += levels;
            }
            if constexpr (Debug::has_context_diag)
                ++debug_->context_diag.value.va_page_walks;
            std::uint64_t a = (ctx_.satp & satp_ppn_mask) << page_bits;

            bool global = false;
            for (unsigned i = levels; i-- > 0;) {
                const std::uint64_t vpn   = (va >> (page_bits + 10 * i)) & 0x3FF;
                const std::uint64_t pte_pa = a + vpn * pte_size;
                this->observe_pt_page(pte_pa);
                load_result<std::uint32_t> raw = this->template load_phys<std::uint32_t>(pte_pa);
                if (raw.err) [[unlikely]]
                    return {0, std::move(raw.err)};
                const std::uint32_t pte = raw.value;
                global = global || (pte & (1u << 5)) != 0;

                if ((pte & pte_v) == 0 || (pte & (pte_r | pte_w)) == pte_w)
                    return {0, make_trap(page_fault{va, acc})};

                if ((pte & (pte_r | pte_x)) != 0) {
                    if (auto e = check_permission(pte, acc, va))
                        return {0, std::move(e)};
                    // 4 MiB 超级页要求最低一级物理页号为零
                    if (i != 0 && (pte & (0x3FFu << 10)) != 0)
                        return {0, make_trap(page_fault{va, acc})};
                    const std::uint64_t low = (1ull << (page_bits + 10 * i)) - 1;
                    const std::uint64_t pa  = static_cast<std::uint64_t>(pte >> 10) << page_bits | (va & low);
                    // 叶子一律按 4K 粒度缓存，超级页也不例外：PTE 的 PPN 是大页
                    // 基址，va 的低位给出大页内偏移，条目存的是单个 4K 页的指针，
                    // 不要求整个大页在宿主页池里连续。超级页留在缓存外会让大页上
                    // 的每次取指都重走页表
                    const std::uint64_t page_pa = pa & ~(page_size - 1);
                    const page_ref*     r       = this->find(page_pa);
                    fill(va, page_pa, r != nullptr ? r->ptr : nullptr,
                          r != nullptr && r->readonly, pte & 0x3FFu,
                          static_cast<std::uint16_t>((ctx_.satp >> 22) & 0x1FFu), global,
                          static_cast<std::uint8_t>(page_bits + 10 * i));
                    return ok_phys(pa);
                }

                a = static_cast<std::uint64_t>(pte >> 10) << page_bits;
            }
            return {0, make_trap(page_fault{va, acc})};
        }

    public:
        bool cached_global(std::uint64_t va) const noexcept {
            const auto* e = lookup(va, static_cast<std::uint16_t>((ctx_.satp >> 22) & 0x1FFu));
            return e != nullptr && e->global;
        }

        std::uint8_t cached_leaf_shift(std::uint64_t va) const noexcept {
            const auto* e = lookup(va, static_cast<std::uint16_t>((ctx_.satp >> 22) & 0x1FFu));
            return e == nullptr ? 0 : e->leaf_shift;
        }

        bool invalidate_scoped(std::optional<std::uint64_t> va,
                               std::optional<std::uint16_t> asid,
                               bool include_global) noexcept {
            return cache_t::invalidate_scoped(va, asid, include_global,
                static_cast<std::uint16_t>((ctx_.satp >> 22) & 0x1FFu));
        }

    private:
        bool allows_traced(std::uint64_t pa, pmp_access acc, bool as_code) const noexcept {
            const bool ok = this->allows(pa, acc, as_code);
            if constexpr (Debug::has_protection) {
                ++debug_->protection.value.checks;
                if (as_code)
                    ++debug_->protection.value.code_checks;
                else
                    ++debug_->protection.value.data_checks;
                if (!ok)
                    ++debug_->protection.value.failures;
            }
            return ok;
        }

        static constexpr std::uint64_t satp_ppn_mask = (1ull << 22) - 1;

        /// 这一级访存要不要翻译：模式开着，而且不在机器模式。
        /// 机器模式置起 MPRV 时数据一侧会降到 MPP，判定因此要按「哪一侧」分开问
        bool translates(mode who) const noexcept {
            return mode_ok_ && who != mode_m;
        }

        /// 跨页取指：逐字节按取指侧判权限，物理读走 load_code，
        /// 与数据侧的 split 只差这一条有效特权级
        template <class T>
        load_result<T> split_fetch(std::uint64_t va) const {
            storage_detail::guest_byte_array<T> bytes{};
            for (std::size_t i = 0; i < sizeof(T); ++i) {
                phys_result p = translate(va + i, page_fault::access::instruction);
                if (p.err) [[unlikely]]
                    return {T{}, std::move(p.err)};
                load_result<std::byte> r = this->template load_code<std::byte>(p.pa);
                if (r.err) [[unlikely]]
                    return {T{}, std::move(r.err)};
                bytes.set(i, r.value);
            }
            return {bytes.value(), {}};
        }

        /// 跨页访问：两页各自翻译，逐字节搬。非原子是规范允许的
        template <class T>
        load_result<T> split(std::uint64_t va, page_fault::access acc) const {
            storage_detail::guest_byte_array<T> bytes{};
            for (std::size_t i = 0; i < sizeof(T); ++i) {
                phys_result p = translate(va + i, acc);
                if (p.err) [[unlikely]]
                    return {T{}, std::move(p.err)};
                load_result<std::byte> r = this->template load_phys<std::byte>(p.pa);
                if (r.err) [[unlikely]]
                    return {T{}, std::move(r.err)};
                bytes.set(i, r.value);
            }
            return {bytes.value(), {}};
        }

        template <class T>
        trap_ptr split_store(std::uint64_t va, T value) {
            const auto bytes = storage_detail::guest_byte_array<T>::from_value(value);
            for (std::size_t i = 0; i < sizeof(T); ++i) {
                phys_result p = translate(va + i, page_fault::access::store);
                if (p.err) [[unlikely]]
                    return std::move(p.err);
                if (auto e = this->template store_phys<std::byte>(p.pa, bytes.get(i))) [[unlikely]]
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
            const mode who = acc == page_fault::access::instruction ? ctx_.current() : ctx_.accessor();
            if (who == mode_u) {
                if (!u_page)
                    return make_trap(page_fault{va, acc});
            } else if (who == mode_s) {
                if (u_page && (acc == page_fault::access::instruction || !ctx_.sum))
                    return make_trap(page_fault{va, acc});
            }
            return nullptr;
        }

        mmu_ctx ctx_{};
        /// satp 的模式字段是否指向本档翻译；与特权级分开存，因为两侧可以不同级
        bool mode_ok_ = false;
        CVM_NO_UNIQUE_ADDRESS debug_ptr debug_{};

        const entry* lookup_traced(std::uint64_t va) const noexcept {
            const entry* e = lookup(va, static_cast<std::uint16_t>((ctx_.satp >> 22) & 0x1FFu));
            if constexpr (Debug::has_translate) {
                if (e != nullptr)
                    ++debug_->translate.value.tlb_hits;
                else
                    ++debug_->translate.value.tlb_misses;
            }
            if constexpr (Debug::has_context_diag)
                if (e == nullptr) ++debug_->context_diag.value.va_tlb_misses;
            return e;
        }
    };

} // namespace cvm2::detail::memory
