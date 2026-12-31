#pragma once

/// 客户机内存的对外类型：按扩展列表挑地址翻译策略，再挂上原子扩展的保留集。
///
/// 合法组合只有四种：32 位裸机 / 64 位裸机 / 32 位两级页表 / 64 位三级页表，
/// 其余由静态断言挡下。选不到分页策略时是裸模式，它不持有翻译上下文；
/// 未启用原子扩展时保留集是空成员。两者都由编译期分支与空基类优化抹掉。

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

#include "cvm2/core/port.hpp"
#include "cvm2/isa/isa.hpp"
#include "cvm2/debug/stats.hpp"
#include "cvm2/devices/bus.hpp"
#include "cvm2/devices/devices.hpp"
#include "cvm2/memory/bare.hpp"
#include "cvm2/memory/context.hpp"
#include "cvm2/memory/reservation.hpp"
#include "cvm2/memory/storage.hpp"
#include "cvm2/memory/sv32.hpp"
#include "cvm2/memory/sv39.hpp"
#include "cvm2/memory/window.hpp"
#include "cvm2/jit/memory/write_hook.hpp"

namespace cvm2 {

    namespace detail::memory {

        struct sfence_scope {
            std::optional<std::uint64_t> va{};
            std::optional<std::uint16_t> asid{};
            bool include_global = true;
        };

        class sfence_observer_state {
        public:
            using callback_t = bool (*)(void*, const sfence_scope&) noexcept;
            static constexpr std::size_t capacity = 8;

            std::size_t add(void* owner, callback_t callback) noexcept {
                for (std::size_t i = 0; i < slots_.size(); ++i) {
                    if (slots_[i].callback == nullptr) {
                        slots_[i] = {owner, callback};
                        return i;
                    }
                }
                overflow_ = true;
                return capacity;
            }
            void remove(std::size_t id) noexcept {
                if (id < slots_.size())
                    slots_[id] = {};
            }
            bool notify(const sfence_scope& scope) noexcept {
                if (overflow_)
                    return false;
                for (const auto& slot : slots_) {
                    if (slot.callback != nullptr && !slot.callback(slot.owner, scope))
                        return false;
                }
                return true;
            }
        private:
            struct slot { void* owner = nullptr; callback_t callback = nullptr; };
            std::array<slot, capacity> slots_{};
            bool overflow_ = false;
        };

        struct no_sfence_observer_state {};

        class sfence_observer_handle {
        public:
            sfence_observer_handle() = default;
            sfence_observer_handle(std::shared_ptr<sfence_observer_state> state,
                                   std::size_t id) noexcept
                : state_(std::move(state)), id_(id) {}
            sfence_observer_handle(const sfence_observer_handle&) = delete;
            sfence_observer_handle& operator=(const sfence_observer_handle&) = delete;
            sfence_observer_handle(sfence_observer_handle&& other) noexcept
                : state_(std::move(other.state_)), id_(std::exchange(other.id_, capacity)) {}
            sfence_observer_handle& operator=(sfence_observer_handle&& other) noexcept {
                if (this != &other) {
                    reset();
                    state_ = std::move(other.state_);
                    id_ = std::exchange(other.id_, capacity);
                }
                return *this;
            }
            ~sfence_observer_handle() { reset(); }
            void reset() noexcept {
                if (state_ && id_ < capacity)
                    state_->remove(id_);
                state_.reset();
                id_ = capacity;
            }
            explicit operator bool() const noexcept { return state_ && id_ < capacity; }
        private:
            static constexpr std::size_t capacity = sfence_observer_state::capacity;
            std::shared_ptr<sfence_observer_state> state_{};
            std::size_t id_ = capacity;
        };

        /// 不启用 A 时占零空间的占位
        struct no_reservation {};

        /// Bounded exact-key token registry for JIT-visible translation contexts.
        /// One address-space identity (canonical SATP) can retain several exact
        /// permission variants. Tokens are monotonic and never reused after an
        /// LRU eviction or global mapping/PMP invalidation.
        struct no_context_diag_pointer {};

        template <bool TrackStats>
        class jit_context_registry_impl {
        public:
            static constexpr std::size_t capacity = 256;

            std::uint64_t select(std::uint64_t satp, std::uint16_t asid,
                                 std::uint16_t variant) noexcept {
                if (active_valid_) {
                    const auto& active_entry = entries_[active_index_];
                    if (active_entry.valid && active_entry.satp == satp &&
                        active_entry.asid == asid && active_entry.variant == variant) {
                        if constexpr (TrackStats)
                            if (stats_) ++stats_->registry_active_hits;
                        return active_entry.token;
                    }
                }
                for (auto& e : entries_) {
                    if (e.valid && e.satp == satp && e.asid == asid &&
                        e.variant == variant) {
                        touch(e);
                        active_index_ = static_cast<std::size_t>(&e - entries_.data());
                        active_valid_ = true;
                        if constexpr (TrackStats)
                            if (stats_) ++stats_->registry_key_hits;
                        return e.token;
                    }
                }
                entry* victim = nullptr;
                for (auto& e : entries_) {
                    if (!e.valid) {
                        victim = &e;
                        break;
                    }
                    if (victim == nullptr || e.rank > victim->rank)
                        victim = &e;
                }
                const std::uint64_t token = issue_token();
                if constexpr (TrackStats) {
                    if (stats_) {
                        ++stats_->registry_misses;
                        if (victim->valid) ++stats_->registry_evictions;
                    }
                }
                for (auto& e : entries_)
                    if (e.valid && &e != victim)
                        ++e.rank;
                *victim = entry{satp, token, asid, variant, 0, true};
                active_index_ = static_cast<std::size_t>(victim - entries_.data());
                active_valid_ = true;
                return token;
            }

            std::uint64_t active() const noexcept {
                return active_valid_ ? entries_[active_index_].token : 0;
            }

            std::uint64_t mapping_epoch(std::uint64_t generation,
                                        std::uint64_t pmp) noexcept {
                if (!epoch_source_valid_) {
                    epoch_generation_ = generation;
                    epoch_pmp_ = pmp;
                    epoch_source_valid_ = true;
                } else if (epoch_generation_ != generation || epoch_pmp_ != pmp) {
                    if constexpr (TrackStats) {
                        if (stats_) {
                            ++stats_->mapping_epoch_changes;
                            if (epoch_pmp_ != pmp)
                                ++stats_->pmp_generation_changes;
                        }
                    }
                    epoch_generation_ = generation;
                    epoch_pmp_ = pmp;
                    if (next_epoch_ == (std::numeric_limits<std::uint64_t>::max)())
                        std::terminate();
                    ++next_epoch_;
                }
                return next_epoch_;
            }

            void set_stats(::cvm2::detail::debug::context_diag_stats* stats) noexcept
                requires TrackStats
            {
                stats_ = stats;
            }

            ::cvm2::detail::debug::context_diag_stats* stats() noexcept
                requires TrackStats
            {
                return stats_;
            }

            static constexpr std::size_t storage_bytes() noexcept {
                return sizeof(jit_context_registry_impl);
            }

        private:
            struct entry {
                std::uint64_t satp = 0;
                std::uint64_t token = 0;
                std::uint16_t asid = 0;
                std::uint16_t variant = 0;
                std::uint8_t rank = 0;
                bool valid = false;
            };
            static_assert(sizeof(entry) == 24);

            void touch(entry& selected) noexcept {
                const std::uint8_t old_rank = selected.rank;
                for (auto& e : entries_)
                    if (e.valid && &e != &selected && e.rank < old_rank)
                        ++e.rank;
                selected.rank = 0;
            }

            std::uint64_t issue_token() noexcept {
                constexpr std::uint64_t index_mask = (std::uint64_t{1} << 14) - 1;
                for (;;) {
                    if (next_token_ == (std::numeric_limits<std::uint64_t>::max)())
                        std::terminate();
                    const std::uint64_t candidate = next_token_++;
                    bool collides = false;
                    for (const auto& e : entries_)
                        collides |= e.valid && ((e.token ^ candidate) & index_mask) == 0;
                    if (!collides) {
                        if constexpr (TrackStats)
                            if (stats_) ++stats_->context_ids_issued;
                        return candidate;
                    }
                }
            }

            std::array<entry, capacity> entries_{};
            std::uint64_t next_token_ = 1;
            std::uint64_t epoch_generation_ = 0;
            std::uint64_t epoch_pmp_ = 0;
            std::uint64_t next_epoch_ = 1;
            std::size_t active_index_ = 0;
            bool epoch_source_valid_ = false;
            bool active_valid_ = false;
            CVM_NO_UNIQUE_ADDRESS std::conditional_t<TrackStats,
                ::cvm2::detail::debug::context_diag_stats*, no_context_diag_pointer> stats_{};
        };

        using jit_context_registry = jit_context_registry_impl<false>;

        struct no_jit_context_registry {};

        /// 策略选择是门面内部的事，不进公开命名空间：
        /// 宿主只按扩展清单写 vm<...>，从不直接点名策略类型

        /// 保护策略由扩展列表唯一确定：没有监督 / 用户模式就没有被保护的对象，
        /// 条目与判定一起消失
        template <class... Ext>
        using protect_of = std::conditional_t<isa::has<isa::mode_s, Ext...> ||
                                                  isa::has<isa::mode_u, Ext...>,
                                              protect, no_protect>;

        /// 设备窗口由设备清单展开：清单里没有设备就没有窗口，
        /// 有一台就一个槽位，有多台就一组槽位。总线形态用的是同一份清单
        template <class List>
        struct windows_of;
        template <>
        struct windows_of<detail::device_list<>> {
            using type = no_window;
        };
        template <class... D>
        struct windows_of<detail::device_list<D...>> {
            using type = window_set<D...>;
        };

        template <class... Ext>
        using window_of = typename windows_of<detail::device_list_of<Ext...>>::type;

        template <class... Ext>
        using debug_of = detail::debug::state<Ext...>;

        /// 地址翻译策略由扩展列表唯一确定
        template <class... Ext>
        using memory_model = std::conditional_t<
            isa::has<isa::sv39, Ext...>,
            sv39<protect_of<Ext...>, window_of<Ext...>, debug_of<Ext...>>,
            std::conditional_t<isa::has<isa::sv32, Ext...>,
                               sv32<protect_of<Ext...>, window_of<Ext...>, debug_of<Ext...>>,
                               base<protect_of<Ext...>, window_of<Ext...>, debug_of<Ext...>>>>;
    } // namespace detail::memory

    template <class... Ext>
    class memory : public detail::memory::memory_model<Ext...>,
                   private std::conditional_t<
                       isa::has<isa::sv32, Ext...> || isa::has<isa::sv39, Ext...> ||
                           detail::memory::protect_of<Ext...>::present,
                        detail::memory::jit_context_registry_impl<
                            isa::has<isa::dbg_context_diag, Ext...>>,
                       detail::memory::no_jit_context_registry> {
        using base_t    = detail::memory::memory_model<Ext...>;
        using window_t  = detail::memory::window_of<Ext...>;
        using machine_t = detail::vio_of<Ext...>;
        static constexpr bool has_context_tokens =
            isa::has<isa::sv32, Ext...> || isa::has<isa::sv39, Ext...> ||
            detail::memory::protect_of<Ext...>::present;
        using context_state_t = std::conditional_t<has_context_tokens,
            detail::memory::jit_context_registry_impl<
                isa::has<isa::dbg_context_diag, Ext...>>,
            detail::memory::no_jit_context_registry>;

        static constexpr bool has_sv32 = cvm2::isa::has<cvm2::isa::sv32, Ext...>;
        static constexpr bool has_sv39 = cvm2::isa::has<cvm2::isa::sv39, Ext...>;
        using sfence_observer_state_t = std::conditional_t<has_sv32 || has_sv39,
            std::shared_ptr<detail::memory::sfence_observer_state>,
            detail::memory::no_sfence_observer_state>;
        static constexpr bool has_a    = cvm2::isa::has<cvm2::isa::a, Ext...>;
        static constexpr bool has_debug_translate =
            cvm2::isa::has<cvm2::isa::dbg_translate, Ext...>;
        static constexpr bool has_debug_memory =
            cvm2::isa::has<cvm2::isa::dbg_memory, Ext...>;
        static constexpr bool has_debug_context_diag =
            cvm2::isa::has<cvm2::isa::dbg_context_diag, Ext...>;

        static_assert(!(has_sv32 && has_sv39), "memory: sv32 与 sv39 不能共存");
        static_assert(!(has_sv32 && cvm2::isa::has<cvm2::isa::rv64i, Ext...>),
                      "memory: sv32 只用于 RV32");
        static_assert(!(has_sv39 && cvm2::isa::has<cvm2::isa::rv32i, Ext...>),
                      "memory: sv39 只用于 RV64");

    public:
        struct jit_page_info {
            std::uint64_t pa_page = 0;
            std::byte* host_page = nullptr;
            std::uint64_t version = 0; // global mapping epoch
            std::uint64_t context_id = 0;
            std::uint8_t permissions = 0;
            bool pte_global = false;
            std::uint16_t asid = 0;
        };
        using base_t::fetch;
        using base_t::load;
        using base_t::load_code;
        using base_t::load_phys;
        using base_t::store_phys;

        /// 设备装配：把总线形态里的每台设备挂进自己的窗口槽位。
        /// 没有设备的配置不存在这个成员——窗口与设备一起消失
        void attach(machine_t& machine)
            requires window_t::present
        {
            machine.for_each([this](auto& d) { this->set_window(d); });
        }

        void set_debug(detail::debug::state<Ext...>* debug) noexcept
            requires (has_debug_translate || has_debug_memory || has_debug_context_diag)
        {
            if constexpr (has_debug_translate || has_debug_memory ||
                          ((has_sv32 || has_sv39) && has_debug_context_diag))
                base_t::set_debug(debug);
            if constexpr (has_context_tokens && has_debug_context_diag)
                static_cast<context_state_t&>(*this).set_stats(&debug->context_diag.value);
        }

        /// 编译期布局表：宿主据此拼设备树的 MMIO 节点。
        /// 地址只在这里写一次，设备树是它的序列化视图
        static constexpr auto window_layout() noexcept
            requires window_t::present
        {
            return window_t::layout;
        }

        /// 块映射的挂载与解除会换掉页指针，已缓存条目因此一并作废
        trap_ptr map_borrowed(std::uint64_t pa, std::byte* host, std::uint64_t len, bool readonly) {
            note_mapping_version_bump();
            if constexpr (requires { std::declval<base_t&>().bump_version(); })
                base_t::bump_version();
            base_t::jit_bump_generation();
            trap_ptr err = base_t::map_borrowed(pa, host, len, readonly);
            // 新挂上的宿主缓冲可能已有内容：按被覆盖的物理范围作废 JIT 块
            if (!err && len != 0 && cvm2::jit::active_write_hooks() != 0) [[unlikely]]
                cvm2::jit::notify_write_from(this->jit_source_id(), pa, len);
            return err;
        }
        trap_ptr unmap(std::uint64_t pa, std::uint64_t len) {
            note_mapping_version_bump();
            if constexpr (requires { std::declval<base_t&>().bump_version(); })
                base_t::bump_version();
            base_t::jit_bump_generation();
            return base_t::unmap(pa, len);
        }

        explicit memory(std::uint64_t limit)
            : base_t(limit), sfence_observers_(make_sfence_observer_state()) {
            if constexpr (has_context_tokens)
                select_jit_context(0, mode_m, mode_m, false, false);
        }

        /// 物理地址上界
        std::uint64_t size() const noexcept {
            return this->limit();
        }

        /// Resolve an access through the interpreter translation cache when
        /// the selected memory model provides the JIT-aware permission recheck.
        /// Bare and non-paged memory models retain their ordinary translation.
        phys_result cached_phys_of(std::uint64_t va, page_fault::access acc) const {
            if constexpr (requires { this->jit_phys_of(va, acc); })
                return this->jit_phys_of(va, acc);
            else
                return this->phys_of(va, acc);
        }

        /// Resolve one VA page for JIT use through each authoritative access path.
        /// This preserves current U/S, SUM, MXR and PMP semantics and rejects
        /// pages that cannot safely be addressed as resident ordinary RAM.
        bool jit_query_page(std::uint64_t va, jit_page_info& out) const {
            const auto px = [&] {
                if constexpr (requires { this->jit_phys_of(va, page_fault::access::instruction); })
                    return this->jit_phys_of(va, page_fault::access::instruction);
                else
                    return this->phys_of(va, page_fault::access::instruction);
            }();
            std::uint8_t permissions = 0;
            const auto pr = [&] {
                if constexpr (requires { this->jit_phys_of(va, page_fault::access::load); })
                    return this->jit_phys_of(va, page_fault::access::load);
                else
                    return this->phys_of(va, page_fault::access::load);
            }();
            const auto pw = [&] {
                if constexpr (requires { this->jit_phys_of(va, page_fault::access::store); })
                    return this->jit_phys_of(va, page_fault::access::store);
                else
                    return this->phys_of(va, page_fault::access::store);
            }();
            const auto page_of = [](const phys_result& p) {
                return p.pa & ~(base_t::page_size - 1);
            };
            const std::uint64_t page = !px.err ? page_of(px) :
                                      !pr.err ? page_of(pr) :
                                      !pw.err ? page_of(pw) : 0;
            if (px.err && pr.err && pw.err)
                return false;
            if (!base_t::jit_ram_page(page))
                return false;

            if (!pr.err && page_of(pr) == page &&
                base_t::allows(pr.pa, detail::memory::pmp_access::read, false))
                permissions |= 1;
            if (!pw.err && page_of(pw) == page &&
                base_t::allows(pw.pa, detail::memory::pmp_access::write, false) &&
                base_t::jit_writable_page(page))
                permissions |= 2;
            if (!px.err && page_of(px) == page &&
                base_t::allows(px.pa, detail::memory::pmp_access::execute, true))
                permissions |= 4;
            if (permissions == 0)
                return false;
            auto* host = base_t::jit_host_ptr(page);
            if (host == nullptr)
                return false;
            const bool pte_global = [&] {
                if constexpr (requires { base_t::cached_global(va); })
                    return base_t::cached_global(va);
                else
                    return false;
            }();
            const auto context_id = jit_context_id();
            out = {page, host, jit_version(), context_id, permissions,
                   pte_global, jit_active_asid()};
            return true;
        }

        std::uint64_t jit_version() const noexcept {
            if constexpr (has_context_tokens) {
                auto& state = const_cast<context_state_t&>(
                    static_cast<const context_state_t&>(*this));
                return state.mapping_epoch(base_t::jit_generation(), base_t::pmp_generation());
            } else {
                return base_t::jit_generation() ^
                       (base_t::pmp_generation() * 0x9E37'79B9'7F4A'7C15ull);
            }
        }

        std::uint64_t jit_context_id() const noexcept {
            if constexpr (has_context_tokens) {
                const auto token = static_cast<const context_state_t&>(*this).active();
                return token != 0 ? token : 1;
            } else {
                return 1;
            }
        }

        std::uint16_t jit_active_asid() const noexcept {
            if constexpr (has_sv39)
                return static_cast<std::uint16_t>((base_t::ctx().satp >> 44) & 0xFFFFu);
            else if constexpr (has_sv32)
                return static_cast<std::uint16_t>((base_t::ctx().satp >> 22) & 0x1FFu);
            else
                return 0;
        }

        std::uint64_t jit_translation_stamp(std::uint64_t context_id, std::uint64_t va,
                                            bool pte_global = false) const noexcept {
            (void)context_id;
            (void)va;
            (void)pte_global;
            return jit_version();
        }

        /// 特权级变化会翻转 PMP 判定，JIT 条目因此作废；分页配置的
        /// 特权级/SUM/MXR 变化走 set_ctx，不经过这里
        void set_priv(mode code, mode data) noexcept
            requires requires(base_t& b) { b.set_priv(code, data); }
        {
            base_t::set_priv(code, data);
            if constexpr (has_context_tokens)
                select_jit_context(0, code, data, false, false);
        }

        /// CMO management 地址翻译。Sv39 使用 store-side A/D 与特权级检查，
        /// 但叶子页只要求 R 或 W；目标 PMP 同样允许 read 或 write。
        phys_result cmo_phys_of(std::uint64_t va) const {
            phys_result p;
            if constexpr (has_sv39)
                p = cmo_translate_sv39(va, false);
            else
                p = this->phys_of(va, page_fault::access::store);
            if (p.err)
                return p;
            constexpr std::uint64_t block_size = 64;
            const std::uint64_t block_pa = p.pa & ~(block_size - 1);
            if (auto err = base_t::validate_cmo_range(block_pa, block_size, false, va, false))
                return {0, std::move(err)};
            return p;
        }

        /// AMO 预检：先按 store 语义完成地址翻译，再拒绝设备窗口，保证不会
        /// 把一次非原子的设备读写伪装成 AMO。普通 RAM 随后走既有读写保护路径。
        phys_result atomic_phys_of(std::uint64_t va, std::uint64_t len) const {
            phys_result p = this->cached_phys_of(va, page_fault::access::store);
            if (p.err)
                return p;
            if (auto err = base_t::validate_atomic_range(p.pa, len, va))
                return {0, std::move(err)};
            return p;
        }

        /// CBO.ZERO：先翻译原始 VA，再按翻译后的 PA 向下对齐到 64B。
        /// 写权限与普通 store 相同，因此复用解释器翻译缓存；清零只通知
        /// 保留集与代码写钩子，不改变 VA→PA 映射代数。
        trap_ptr cmo_zero(std::uint64_t va) {
            phys_result p;
            if constexpr (has_sv39 || has_sv32) {
                p = this->jit_phys_of(va, page_fault::access::store);
                // Keep CMO's established access-fault details on failed checks;
                // successful cached translations are identical to store checks.
                if constexpr (has_sv39) {
                    if (p.err)
                        p = cmo_translate_sv39(va, true);
                }
            } else {
                p = this->phys_of(va, page_fault::access::store);
            }
            if (!p.err) {
                if (auto err = base_t::validate_cmo_range(p.pa, 1, true, va, false))
                    return err;
            }
            if (p.err)
                return std::move(p.err);
            constexpr std::uint64_t block_size = 64;
            const std::uint64_t block_pa = p.pa & ~(block_size - 1);
            if (auto err = base_t::validate_cmo_range(block_pa, block_size, true, va))
                return err;
            constexpr std::array<std::byte, block_size> zeros{};
            return write_cmo_zero(block_pa, zeros.data(), zeros.size());
        }

        /// 客户机写：先按物理地址通知保留集，再交给翻译层
        template <class T>
            requires std::is_trivially_copyable_v<T>
        CVM_FORCE_INLINE trap_ptr store(std::uint64_t va, T value) {
            if constexpr (has_a) {
                if (!resv_.idle()) [[unlikely]]
                    note_store(va, sizeof(T));
            }
            trap_ptr err = base_t::store(va, value);
            // 失败的写不通知；成功之后才按实际物理范围通知 JIT
            if (!err) [[likely]]
                jit_after_store(va, sizeof(T));
            return err;
        }

        /// 宿主对物理视图的单值写：成功后使相交的 LR/SC 保留失效。
        /// 不作翻译缓存失效；修改页表后仍须显式发 fence。
        template <class T>
            requires std::is_trivially_copyable_v<T>
        trap_ptr store_phys(std::uint64_t pa, T value) {
            trap_ptr err = base_t::template store_phys<T>(pa, value);
            if (!err) {
                if constexpr (has_a)
                    resv_.note_store(pa, sizeof(T));
                if (cvm2::jit::active_write_hooks() != 0) [[unlikely]]
                    cvm2::jit::notify_write_from(this->jit_source_id(), pa, sizeof(T));
            }
            return err;
        }

        /// 宿主物理数据写：保留必须失效；成功后按物理范围通知代码写监听者。
        /// 不作翻译缓存失效。宿主直接改页表时必须改用 write_mapping()；
        /// 客户机软件改页表后仍须执行 sfence.vma。直接改块映射的宿主缓冲
        /// 不经过这里——映射期间宿主不得绕过本层改写。
        trap_ptr write(std::uint64_t pa, const void* buf, std::uint64_t len) {
            if constexpr (has_a) {
                if (len != 0)
                    resv_.note_store(pa, len);
            }
            trap_ptr err = base_t::write(pa, buf, len);
            // 成功才通知：只读页中途失败的部分写不触发失效
            if (!err && len != 0 && cvm2::jit::active_write_hooks() != 0) [[unlikely]]
                cvm2::jit::notify_write_from(this->jit_source_id(), pa, len);
            return err;
        }

        /// 宿主显式修改页表或映射控制数据时使用。先使旧翻译失效，保留
        /// 原 write() 的安全行为（包括底层写失败时的保守失效），再写入物理 RAM。
        /// 客户机对页表的写入不走这里；客户机仍须按 RISC-V 规则发 sfence.vma。
        trap_ptr write_mapping(std::uint64_t pa, const void* buf, std::uint64_t len) {
            if constexpr (has_a) {
                if (len != 0)
                    resv_.note_store(pa, len);
            }
            note_mapping_version_bump();
            if constexpr (requires { std::declval<base_t&>().bump_version(); })
                base_t::bump_version();
            base_t::jit_bump_generation();
            trap_ptr err = base_t::write(pa, buf, len);
            if (!err && len != 0 && cvm2::jit::active_write_hooks() != 0) [[unlikely]]
                cvm2::jit::notify_write_from(this->jit_source_id(), pa, len);
            return err;
        }

        /// CBO.ZERO has guest-store semantics: keep LR/SC and code-write
        /// notifications, but page-table updates still require an explicit fence.
        trap_ptr write_cmo_zero(std::uint64_t pa, const void* buf, std::uint64_t len) {
            if constexpr (has_a) {
                if (len != 0)
                    resv_.note_store(pa, len);
            }
            trap_ptr err = base_t::write(pa, buf, len);
            if (!err && len != 0 && cvm2::jit::active_write_hooks() != 0) [[unlikely]]
                cvm2::jit::notify_write_from(this->jit_source_id(), pa, len);
            return err;
        }

        /// Device DMA write to physical RAM. As with CBO.ZERO, it invalidates
        /// overlapping LR/SC reservations and notifies JIT code-page watchers
        /// after a successful write. DMA page-table updates follow the guest's
        /// software-TLB rules and require an explicit sfence.vma; DMA must not
        /// advance the translation version or global JIT generation here.
        trap_ptr write_dma(std::uint64_t pa, const void* buf, std::uint64_t len) {
            return write(pa, buf, len);
        }

        /// 栅栏指令的失效出口；没有翻译缓存的机器不存在这个成员
        void bump_version() noexcept
            requires requires { std::declval<base_t&>().bump_version(); }
        {
            if constexpr (has_debug_context_diag && has_context_tokens) {
                if (auto* stats = debug_diag())
                    ++stats->translation_version_bump_sfence;
            }
            base_t::bump_version();
            base_t::jit_bump_generation();
        }

        using jit_sfence_scope = detail::memory::sfence_scope;
        using sfence_observer_callback = detail::memory::sfence_observer_state::callback_t;

        detail::memory::sfence_observer_handle register_sfence_observer(
            void* owner, sfence_observer_callback callback) noexcept {
            if constexpr (has_sv32 || has_sv39) {
                const auto id = sfence_observers_->add(owner, callback);
                return {sfence_observers_, id};
            } else {
                (void)owner;
                (void)callback;
                return {};
            }
        }

        void invalidate_translation(const jit_sfence_scope& scope) noexcept
            requires requires { std::declval<base_t&>().bump_version(); }
        {
            if (!scope.va && !scope.asid) {
                bump_version();
                return;
            }
            if constexpr (requires(base_t& b) {
                              b.invalidate_scoped(scope.va, scope.asid, scope.include_global);
            }) {
                base_t::invalidate_scoped(scope.va, scope.asid, scope.include_global);
                if constexpr (has_debug_context_diag && has_context_tokens)
                    if (auto* stats = debug_diag()) ++stats->sfence_scoped_invalidations;
                if constexpr (has_sv32 || has_sv39) {
                    if (!sfence_observers_->notify(scope)) {
                        if constexpr (has_debug_context_diag && has_context_tokens)
                            if (auto* stats = debug_diag()) ++stats->sfence_observer_fallbacks;
                        bump_version();
                    }
                }
            } else {
                bump_version();
            }
        }

        void note_sfence_vma(bool all_va, bool all_asid) noexcept
            requires has_debug_context_diag && has_context_tokens
        {
            if (auto* stats = debug_diag()) {
                ++stats->sfence_vma;
                if (all_va) ++stats->sfence_all_va;
                if (all_asid) ++stats->sfence_all_asid;
            }
        }

        void set_ctx(const detail::memory::mmu_ctx& ctx) noexcept
            requires requires(base_t& b) { b.set_ctx(ctx); }
        {
            if constexpr (has_debug_context_diag && has_context_tokens &&
                          requires { base_t::ctx(); }) {
                if (base_t::ctx().satp != ctx.satp) {
                    if (auto* stats = debug_diag()) {
                        ++stats->satp_changes;
                        ++stats->translation_version_bump_satp;
                    }
                }
            }
            base_t::set_ctx(ctx);
            if constexpr (has_context_tokens)
                select_jit_context(ctx.satp, ctx.current(), ctx.accessor(), ctx.sum, ctx.mxr);
        }

        /// 保留集；未启用 A 时不存在
        detail::memory::reservation& resv() noexcept
            requires has_a
        {
            return resv_;
        }

    private:
        static sfence_observer_state_t make_sfence_observer_state() {
            if constexpr (has_sv32 || has_sv39)
                return std::make_shared<detail::memory::sfence_observer_state>();
            else
                return {};
        }

        ::cvm2::detail::debug::context_diag_stats* debug_diag() noexcept
            requires has_debug_context_diag && has_context_tokens
        {
            return static_cast<context_state_t&>(*this).stats();
        }

        void note_mapping_version_bump() noexcept {
            if constexpr (has_debug_context_diag && has_context_tokens) {
                if (auto* stats = debug_diag()) ++stats->version_bump_mapping;
            }
        }

        static constexpr std::uint16_t mode_variant(mode value) noexcept {
            switch (value) {
            case mode_u: return 0;
            case mode_s: return 1;
            case mode_m: return 2;
            }
            return 2;
        }

        void select_jit_context(std::uint64_t satp, mode code, mode data,
                                bool sum, bool mxr) noexcept
            requires has_context_tokens
        {
            const auto variant = static_cast<std::uint16_t>(
                (((mode_variant(code) * 3u + mode_variant(data)) * 2u +
                  static_cast<unsigned>(sum)) * 2u) + static_cast<unsigned>(mxr));
            auto& state = static_cast<context_state_t&>(*this);
            constexpr unsigned asid_shift = has_sv39 ? 44u : 22u;
            constexpr std::uint64_t asid_mask = has_sv39 ? 0xFFFFull : 0x1FFull;
            const auto asid = static_cast<std::uint16_t>((satp >> asid_shift) & asid_mask);
            (void)state.select(satp, asid, variant);
        }

        static constexpr std::uint64_t cbo_page_mask = (1ull << 44) - 1;

        trap_ptr cmo_page_fault(std::uint64_t va) const {
            return make_trap(page_fault{va, page_fault::access::store});
        }

        trap_ptr cmo_access_fault(std::uint64_t va) const {
            return make_trap(memory_fault{va, 1, memory_fault::access::store});
        }

        phys_result cmo_translate_sv39(std::uint64_t va, bool require_write) const {
            const auto& ctx = base_t::ctx();
            const auto who = ctx.accessor();
            if (((ctx.satp >> 60) & 0xF) != base_t::paging_mode || who == mode_m)
                return ok_phys(va);
            if (static_cast<std::int64_t>(va << 25) >> 25 != static_cast<std::int64_t>(va))
                return {0, cmo_page_fault(va)};

            std::uint64_t a = (ctx.satp & cbo_page_mask) << base_t::page_bits;
            for (unsigned i = base_t::levels; i-- > 0;) {
                const std::uint64_t vpn = (va >> (base_t::page_bits + 9 * i)) & 0x1FF;
                auto raw = this->template load_phys<std::uint64_t>(a + vpn * base_t::pte_size);
                if (raw.err) [[unlikely]]
                    return {0, cmo_access_fault(va)};
                const std::uint64_t pte = raw.value;
                if ((pte & base_t::pte_v) == 0 ||
                    (pte & (base_t::pte_r | base_t::pte_w)) == base_t::pte_w ||
                    (pte & base_t::pte_high) != 0)
                    return {0, cmo_page_fault(va)};

                if ((pte & (base_t::pte_r | base_t::pte_w | base_t::pte_x)) != 0) {
                    if ((pte & (base_t::pte_r | base_t::pte_w)) == 0 ||
                        (require_write && (pte & base_t::pte_w) == 0))
                        return {0, cmo_page_fault(va)};
                    const std::uint64_t required_ad = base_t::pte_a |
                        (require_write ? base_t::pte_d : 0);
                    if ((pte & required_ad) != required_ad)
                        return {0, cmo_page_fault(va)};
                    if (i != 0 && (pte & (((1ull << (9 * i)) - 1) << 10)) != 0)
                        return {0, cmo_page_fault(va)};
                    const bool user_page = (pte & base_t::pte_u) != 0;
                    if ((who == mode_u && !user_page) ||
                        (who == mode_s && user_page && !ctx.sum))
                        return {0, cmo_page_fault(va)};
                    const std::uint64_t low = (1ull << (base_t::page_bits + 9 * i)) - 1;
                    const std::uint64_t pa = ((pte >> 10) << base_t::page_bits) | (va & low);
                    return ok_phys(pa);
                }
                a = (pte >> 10) << base_t::page_bits;
            }
            return {0, cmo_page_fault(va)};
        }

        /// 写路径的保留集监视：先把虚拟地址翻成物理地址再比块，别名映射因此也能失效。
        /// 翻译失败时写本身也不会发生，保留原样不动。
        /// 单独 noinline——启用分页时会把整段翻译带进来，内联进 store 会毁掉
        /// 每条普通写指令的叶子资格
        CVM_NOINLINE void note_store(std::uint64_t va, std::uint64_t len) {
            phys_result first = this->cached_phys_of(va, page_fault::access::store);
            if (first.err) [[unlikely]]
                return;
            if constexpr (base_t::has_ctx) {
                // 跨页时两页的物理地址不相邻，末段要再翻一次。访存最大 8 字节，最多跨两页
                if (detail::memory::page_cross(va, len)) {
                    const std::uint64_t room = base_t::page_size - (va & (base_t::page_size - 1));
                    resv_.note_store(first.pa, room);
                    phys_result tail = this->cached_phys_of(va + room, page_fault::access::store);
                    if (!tail.err)
                        resv_.note_store(tail.pa, len - room);
                    return;
                }
            }
            resv_.note_store(first.pa, len);
        }

        /// 成功写之后的 JIT 通知入口。没有监听者时只有一次原子 load 加分支，
        /// 翻译与通知留给 noinline 慢路径，避免拖累无 JIT 的常态写。
        CVM_FORCE_INLINE void jit_after_store(std::uint64_t va, std::uint64_t len) noexcept {
            if (cvm2::jit::active_write_hooks() == 0) [[likely]]
                return;
            jit_after_store_slow(va, len);
        }

        /// 分页下跨页的两段物理地址可能不相邻，分别通知；裸模式下物理连续。
        /// 只有 base_t::store 已成功返回才会走到这里。
        CVM_NOINLINE void jit_after_store_slow(std::uint64_t va, std::uint64_t len) noexcept {
            phys_result first = this->cached_phys_of(va, page_fault::access::store);
            if (first.err) [[unlikely]]
                return;
            const void* const source = this->jit_source_id();
            if constexpr (base_t::has_ctx) {
                if (detail::memory::page_cross(va, len)) {
                    const std::uint64_t room =
                        base_t::page_size - (va & (base_t::page_size - 1));
                    cvm2::jit::notify_write_from(source, first.pa, room);
                    phys_result tail = this->cached_phys_of(va + room, page_fault::access::store);
                    if (!tail.err)
                        cvm2::jit::notify_write_from(source, tail.pa, len - room);
                    return;
                }
            }
            cvm2::jit::notify_write_from(source, first.pa, len);
        }

        [[no_unique_address]] sfence_observer_state_t sfence_observers_{};
        CVM_NO_UNIQUE_ADDRESS std::conditional_t<has_a, detail::memory::reservation,
                                                 detail::memory::no_reservation>
            resv_{};
    };

} // namespace cvm2
