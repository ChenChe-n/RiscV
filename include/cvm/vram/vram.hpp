#pragma once

/// 客户机内存的对外类型：按扩展列表挑地址翻译策略，再挂上原子扩展的保留集。
///
/// 合法组合只有四种：32 位裸机 / 64 位裸机 / 32 位两级页表 / 64 位三级页表，
/// 其余由静态断言挡下。选不到分页策略时是裸模式，它不持有翻译上下文；
/// 未启用原子扩展时保留集是空成员。两者都由编译期分支与空基类优化抹掉。

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "cvm/port.hpp"
#include "cvm/cpu/isa.hpp"
#include "cvm/debug/stats.hpp"
#include "cvm/vio/vio.hpp"
#include "cvm/vram/bare.hpp"
#include "cvm/vram/ctx.hpp"
#include "cvm/vram/reservation.hpp"
#include "cvm/vram/storage.hpp"
#include "cvm/vram/sv32.hpp"
#include "cvm/vram/sv39.hpp"
#include "cvm/vram/window.hpp"

namespace cvm {

    namespace detail::vram {
        /// 不启用 A 时占零空间的占位
        struct no_reservation {};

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
    } // namespace detail::vram

    template <class... Ext>
    class vram : public detail::vram::memory_model<Ext...> {
        using base_t    = detail::vram::memory_model<Ext...>;
        using window_t  = detail::vram::window_of<Ext...>;
        using machine_t = detail::vio_of<Ext...>;

        static constexpr bool has_sv32 = cvm::isa::has<cvm::isa::sv32, Ext...>;
        static constexpr bool has_sv39 = cvm::isa::has<cvm::isa::sv39, Ext...>;
        static constexpr bool has_a    = cvm::isa::has<cvm::isa::a, Ext...>;
        static constexpr bool has_debug_translate =
            cvm::isa::has<cvm::isa::dbg_translate, Ext...>;
        static constexpr bool has_debug_memory =
            cvm::isa::has<cvm::isa::dbg_memory, Ext...>;

        static_assert(!(has_sv32 && has_sv39), "vram: sv32 与 sv39 不能共存");
        static_assert(!(has_sv32 && cvm::isa::has<cvm::isa::rv64i, Ext...>),
                      "vram: sv32 只用于 RV32");
        static_assert(!(has_sv39 && cvm::isa::has<cvm::isa::rv32i, Ext...>),
                      "vram: sv39 只用于 RV64");

    public:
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
            requires (has_debug_translate || has_debug_memory)
        {
            if constexpr (has_debug_translate || has_debug_memory)
                base_t::set_debug(debug);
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
            if constexpr (requires { std::declval<base_t&>().bump_version(); })
                base_t::bump_version();
            return base_t::map_borrowed(pa, host, len, readonly);
        }
        trap_ptr unmap(std::uint64_t pa, std::uint64_t len) {
            if constexpr (requires { std::declval<base_t&>().bump_version(); })
                base_t::bump_version();
            return base_t::unmap(pa, len);
        }

        explicit vram(std::uint64_t limit)
            : base_t(limit) {}

        /// 物理地址上界
        std::uint64_t size() const noexcept {
            return this->limit();
        }

        /// 客户机写：先按物理地址通知保留集，再交给翻译层
        template <class T>
            requires std::is_trivially_copyable_v<T>
        CVM_FORCE_INLINE trap_ptr store(std::uint64_t va, T value) {
            if constexpr (has_a) {
                if (!resv_.idle()) [[unlikely]]
                    note_store(va, sizeof(T));
            }
            return base_t::store(va, value);
        }

        /// 宿主 / 设备写：外部改了内存，保留必须失效。物理视图，不翻译也不跨页。
        /// 可能落在页表上，因此同时作废旧翻译。直接改块映射的宿主缓冲
        /// 不经过这里——映射期间宿主不得绕过本层改写
        trap_ptr write(std::uint64_t pa, const void* buf, std::uint64_t len) {
            if constexpr (has_a) {
                if (len != 0)
                    resv_.note_store(pa, len);
            }
            if constexpr (requires { std::declval<base_t&>().bump_version(); })
                base_t::bump_version();
            return base_t::write(pa, buf, len);
        }

        /// 栅栏指令的失效出口；没有翻译缓存的机器不存在这个成员
        void bump_version() noexcept
            requires requires { std::declval<base_t&>().bump_version(); }
        {
            base_t::bump_version();
        }

        /// 保留集；未启用 A 时不存在
        detail::vram::reservation& resv() noexcept
            requires has_a
        {
            return resv_;
        }

    private:
        /// 写路径的保留集监视：先把虚拟地址翻成物理地址再比块，别名映射因此也能失效。
        /// 翻译失败时写本身也不会发生，保留原样不动。
        /// 单独 noinline——启用分页时会把整段翻译带进来，内联进 store 会毁掉
        /// 每条普通写指令的叶子资格
        CVM_NOINLINE void note_store(std::uint64_t va, std::uint64_t len) {
            phys_result first = this->phys_of(va, page_fault::access::store);
            if (first.err) [[unlikely]]
                return;
            if constexpr (base_t::has_ctx) {
                // 跨页时两页的物理地址不相邻，末段要再翻一次。访存最大 8 字节，最多跨两页
                if (detail::vram::page_cross(va, len)) {
                    const std::uint64_t room = base_t::page_size - (va & (base_t::page_size - 1));
                    resv_.note_store(first.pa, room);
                    phys_result tail = this->phys_of(va + room, page_fault::access::store);
                    if (!tail.err)
                        resv_.note_store(tail.pa, len - room);
                    return;
                }
            }
            resv_.note_store(first.pa, len);
        }

        CVM_NO_UNIQUE_ADDRESS std::conditional_t<has_a, detail::vram::reservation,
                                                 detail::vram::no_reservation>
            resv_{};
    };

} // namespace cvm
