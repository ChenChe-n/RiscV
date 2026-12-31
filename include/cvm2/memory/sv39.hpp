#pragma once

/// 三级页表（64 位）：页大小 4 KiB，虚拟地址 39 位（高位须符号扩展），物理地址 56 位。
/// 翻译过程只读内存：访问位与脏位由软件置，硬件只检查，
/// 因此不存在「翻译途中改页表」的自引用。
///
/// 物理地址的上界由存储层决定，与虚拟地址位宽无关。

#include <array>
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
    class sv39 : public storage<Protect, Window>, private translation_cache {
        using base_t  = storage<Protect, Window>;
        using cache_t = translation_cache;
        using debug_ptr = std::conditional_t<Debug::has_translate || Debug::has_context_diag,
                                             Debug*, no_debug_pointer>;

    public:
        static constexpr bool          has_ctx     = true;
        static constexpr unsigned      levels      = 3;
        static constexpr std::uint32_t paging_mode = 8;
        static constexpr std::uint64_t pte_size    = 8;

        /// 位段与页大小从存储层搬上来，模板基类的成员在这里要显式引入
        static constexpr std::uint64_t page_bits = base_t::page_bits;
        static constexpr std::uint64_t page_size = base_t::page_size;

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
            mode_ok_ = ((c.satp >> 60) & 0xF) == paging_mode;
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
            // 数据侧页快路径：与取指同一套戳，另加 SUM 与 MXR 两个方向位——
            // 它们能让同一页的结论在特权级不变的前提下翻转
            if (!page_cross(va, sizeof(T))) {
                if (std::byte* p = slot_page(load_slots_, va >> page_bits); p != nullptr) [[likely]] {
                    if constexpr (Debug::has_translate)
                        ++debug_->translate.value.fast_hits;
                    T v;
                    std::memcpy(&v, p + (va & (page_size - 1)), sizeof(T));
                    return {v, {}};
                }
            }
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
                    slot_note(load_slots_, va, e);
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
            if (!page_cross(va, sizeof(T))) {
                if (std::byte* p = slot_page(store_slots_, va >> page_bits); p != nullptr) [[likely]] {
                    if constexpr (Debug::has_translate)
                        ++debug_->translate.value.fast_hits;
                    std::memcpy(p + (va & (page_size - 1)), &value, sizeof(T));
                    return nullptr;
                }
            }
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
                    slot_note(store_slots_, va, e);
                    return nullptr;
                }
                return this->template store_phys<T>(pa, value); // 未映射页写时分配
            }
            phys_result p = translate(va, page_fault::access::store);
            if (p.err) [[unlikely]]
                return std::move(p.err);
            return this->template store_phys<T>(p.pa, value);
        }

        /// 取指：IALIGN=16 时 32 位指令可以落在页尾的两个字节上并跨到下一页。
        /// 翻译缓存的单页捷径只能读一页，跨页必须逐字节翻译，否则高半字会
        /// 从宿主页池的相邻页里取，拼出一条不存在的指令
        template <class T>
            requires std::is_trivially_copyable_v<T>
        load_result<T> fetch(std::uint64_t va) const {
            if constexpr (Debug::has_memory) {
                ++debug_->memory.value.fetches;
                debug_->memory.value.fetch_bytes += sizeof(T);
            }
            if (!translates(ctx_.current()))
                return this->template load_code<T>(va);
            // 页内快路径：连续取指落在同一页上是常态，上一次已经把翻译、
            // 权限与保护判定都做过；只要四项戳都没变，这一次就只剩一次比较
            // 加一次拷贝。戳分别管：页表换了（翻译版本）、特权级换了、
            // 保护条目被改过（PMP 代数）
            //
            // 放在不翻译的分支之后：不分页的配置压根不填这个槽，守卫要是不
            // 在分页判定之后，那条路径上每步都要白付一次比较
            if (fast_page_ != nullptr && !page_cross(va, sizeof(T)) &&
                fast_vpn_ == (va >> page_bits) && fast_version_ == version_ &&
                fast_mode_ == ctx_.current() &&
                fast_pmp_ == this->pmp_generation()) [[likely]] {
                if constexpr (Debug::has_translate)
                    ++debug_->translate.value.fast_hits;
                T v;
                std::memcpy(&v, fast_page_ + (va & (page_size - 1)), sizeof(T));
                return {v, {}};
            }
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
                    // 记下这一页：判定都过了，戳也一起记，失效由比较负责
                    fast_vpn_     = va >> page_bits;
                    fast_page_    = e->page;
                    fast_version_ = version_;
                    fast_mode_    = ctx_.current();
                    fast_pmp_     = this->pmp_generation();
                    fast_asid_    = e->asid;
                    fast_global_  = e->global;
                    fast_leaf_shift_ = e->leaf_shift;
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

        phys_result translate(std::uint64_t va, page_fault::access acc) const {
            if constexpr (Debug::has_translate) {
                ++debug_->translate.value.page_walks;
                debug_->translate.value.pte_reads += levels;
            }
            if constexpr (Debug::has_context_diag)
                ++debug_->context_diag.value.va_page_walks;
            // VA[63:39] 必须与 VA[38] 同号，否则高位是垃圾
            if (static_cast<std::int64_t>(va << 25) >> 25 != static_cast<std::int64_t>(va))
                return {0, make_trap(page_fault{va, acc})};

            std::uint64_t a = (ctx_.satp & satp_ppn_mask) << page_bits;

            bool global = false;
            for (unsigned i = levels; i-- > 0;) {
                const std::uint64_t              vpn = (va >> (page_bits + 9 * i)) & 0x1FF;
                const std::uint64_t pte_pa = a + vpn * pte_size;
                this->observe_pt_page(pte_pa);
                load_result<std::uint64_t> raw = this->template load_phys<std::uint64_t>(pte_pa);
                if (raw.err) [[unlikely]]
                    return {0, std::move(raw.err)};
                const std::uint64_t pte = raw.value;
                global = global || (pte & (1ull << 5)) != 0;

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
                    const std::uint64_t pa  = ((pte >> 10) << page_bits) | (va & low);
                    // 叶子一律按 4K 粒度缓存，超级页也不例外：PTE 的 PPN 是大页
                    // 基址，va 的低位给出大页内偏移，拼出的物理页号是确定的；条目
                    // 存的是单个 4K 页的指针，不要求整个大页在宿主页池里连续。
                    // 反过来，把超级页留在缓存外会让大页上的每次取指都重走页表，
                    // 而内核的线性映射正落在这里
                    const std::uint64_t page_pa = pa & ~(page_size - 1);
                    const page_ref*     r       = this->find(page_pa);
                    fill(va, page_pa, r != nullptr ? r->ptr : nullptr,
                          r != nullptr && r->readonly, static_cast<std::uint32_t>(pte & 0x3FFu),
                          static_cast<std::uint16_t>((ctx_.satp >> 44) & 0xFFFFu), global,
                          static_cast<std::uint8_t>(page_bits + 9 * i));
                    return ok_phys(pa);
                }

                a = (pte >> 10) << page_bits;
            }
            return {0, make_trap(page_fault{va, acc})};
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

        static constexpr std::uint64_t satp_ppn_mask = (1ull << 44) - 1;

    public:
        bool cached_global(std::uint64_t va) const noexcept {
            const auto* e = lookup(va, static_cast<std::uint16_t>((ctx_.satp >> 44) & 0xFFFFu));
            return e != nullptr && e->global;
        }

        std::uint8_t cached_leaf_shift(std::uint64_t va) const noexcept {
            const auto* e = lookup(va, static_cast<std::uint16_t>((ctx_.satp >> 44) & 0xFFFFu));
            return e == nullptr ? 0 : e->leaf_shift;
        }

        bool invalidate_scoped(std::optional<std::uint64_t> va,
                               std::optional<std::uint16_t> asid,
                               bool include_global) noexcept {
            bool exact = cache_t::invalidate_scoped(va, asid, include_global,
                static_cast<std::uint16_t>((ctx_.satp >> 44) & 0xFFFFu));
            const auto selected = [&](std::uint64_t entry_va, std::uint16_t entry_asid,
                                      bool global, std::uint8_t leaf_shift) {
                if (global) {
                    if (!include_global) return false;
                } else if (asid && entry_asid != *asid) {
                    return false;
                }
                if (!va) return true;
                if (leaf_shift < page_bits || leaf_shift >= 63) {
                    exact = false;
                    return true;
                }
                const auto mask = (std::uint64_t{1} << leaf_shift) - 1;
                return (entry_va & ~mask) == (*va & ~mask);
            };
            if (fast_page_ != nullptr &&
                selected(fast_vpn_ << page_bits, fast_asid_, fast_global_, fast_leaf_shift_)) {
                fast_page_ = nullptr;
                fast_vpn_ = ~std::uint64_t{0};
                fast_leaf_shift_ = 0;
            }
            const auto clear_slots = [&](auto& slots) {
                for (auto& slot : slots) {
                    if (slot.page != nullptr && selected(slot.vpn << page_bits, slot.asid,
                                                         slot.global, slot.leaf_shift)) {
                        slot.page = nullptr;
                        slot.vpn = ~std::uint64_t{0};
                        slot.leaf_shift = 0;
                    }
                }
            };
            clear_slots(load_slots_);
            clear_slots(store_slots_);
            return exact;
        }

    private:

        /// 这一级访存要不要翻译：模式开着，而且不在机器模式。
        /// 机器模式置起 MPRV 时数据一侧会降到 MPP，判定因此要按「哪一侧」分开问
        bool translates(mode who) const noexcept {
            return mode_ok_ && who != mode_m;
        }

        /// 跨页取指：与数据的 split 同构，但每个字节都按取指侧判权限、
        /// 走 load_code 而不是 load_phys——MPRV 只降数据一侧的有效特权级，
        /// 用数据路径等于让「可读」冒充「可执行」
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
            // 取指按当前级判，数据按有效级判：MPRV 生效时两者会分叉
            const mode who = acc == page_fault::access::instruction ? ctx_.current() : ctx_.accessor();
            if (who == mode_u) {
                if (!u_page)
                    return make_trap(page_fault{va, acc});
            } else if (who == mode_s) {
                // 监督模式访问用户页：取指一律禁止，数据访问要看允许位
                if (u_page && (acc == page_fault::access::instruction || !ctx_.sum))
                    return make_trap(page_fault{va, acc});
            }
            return nullptr;
        }

        mmu_ctx ctx_{};
        /// satp 的模式字段是否指向本档翻译；与特权级分开存，因为两侧可以不同级
        bool mode_ok_ = false;

        /// 数据侧快路径槽位：读与写各一组。
        ///
        /// 只留一个槽时，拷贝类代码在源页与目标页之间来回换，每换一次就互相
        /// 踢掉，快路径全废；而内核引导的主力正是拷贝。读写各一组之后，
        /// 组内再分八路直接映射——真实负载的工作集不止一两页，单槽仍然会
        /// 在几页之间反复自我踢掉
        struct fast_page_slot {
            std::uint64_t vpn     = ~std::uint64_t{0};
            std::uint64_t version = 0;
            std::uint64_t pmp     = 0;
            std::uint32_t flags   = 0;
            std::byte*    page    = nullptr;
            std::uint16_t asid = 0;
            std::uint8_t leaf_shift = 0;
            bool global = false;
        };

        static constexpr unsigned data_slots = 8;

        /// 数据侧那几项会翻结论、又不在翻译版本里的上下文：有效级、SUM、MXR
        std::uint32_t data_flags() const noexcept {
            return static_cast<std::uint32_t>(ctx_.accessor()) | (ctx_.sum ? 4u : 0u) |
                   (ctx_.mxr ? 8u : 0u);
        }

        /// 命中就给出那一页的宿主指针，否则返回空。页号、翻译版本、上下文、
        /// 保护代数四项全对才算数
        CVM_FORCE_INLINE std::byte*
        slot_page(const std::array<fast_page_slot, data_slots>& set,
                  std::uint64_t                                  vpn) const noexcept {
            const fast_page_slot& s = set[vpn & (data_slots - 1)];
            if (s.page != nullptr && s.vpn == vpn && s.version == version_ &&
                s.flags == data_flags() && s.pmp == this->pmp_generation())
                return s.page;
            return nullptr;
        }

        /// 记下这一页。槽里只放「这一次慢路径已经放行过的事实」，
        /// 所以不再另存许可位：写组只由写填，读组只由读填
        void slot_note(std::array<fast_page_slot, data_slots>& set, std::uint64_t va,
                       const entry* e) const noexcept {
            fast_page_slot& s = set[(va >> page_bits) & (data_slots - 1)];
            s.vpn             = va >> page_bits;
            s.page            = e->page;
            s.version         = version_;
            s.flags           = data_flags();
            s.pmp             = this->pmp_generation();
            s.asid            = e->asid;
            s.leaf_shift      = e->leaf_shift;
            s.global          = e->global;
        }

        /// 取指页快路径的槽位：只记最后一页，命中即省掉查表、权限复查与
        /// 保护扫描。四项戳任一不符就整条失效，慢路径照原样重来一遍，
        /// 因此这里没有「另一份真值」，只是上一轮的结论
        mutable std::uint64_t fast_vpn_     = ~std::uint64_t{0};
        mutable std::uint64_t fast_version_ = 0;
        mutable std::uint64_t fast_pmp_     = 0;
        mutable std::byte*    fast_page_    = nullptr;
        mutable mode          fast_mode_    = mode_m;
        mutable std::uint16_t fast_asid_ = 0;
        mutable std::uint8_t fast_leaf_shift_ = 0;
        mutable bool fast_global_ = false;

        /// 数据侧读写各一组；取指与它们分开记，因为同一页的取指权
        /// 与读写权本来就可以不同
        mutable std::array<fast_page_slot, data_slots> load_slots_{};
        mutable std::array<fast_page_slot, data_slots> store_slots_{};
        CVM_NO_UNIQUE_ADDRESS debug_ptr debug_{};

        const entry* lookup_traced(std::uint64_t va) const noexcept {
            const entry* e = lookup(va, static_cast<std::uint16_t>((ctx_.satp >> 44) & 0xFFFFu));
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
