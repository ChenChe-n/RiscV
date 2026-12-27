#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "cvm2/cpu/exec/exec.hpp"
#include "cvm2/isa/isa.hpp"
#include "cvm2/cpu/reg/groups.hpp"
#include "cvm2/devices/bus.hpp"
#include "cvm2/devices/devices.hpp"
#include "cvm2/memory/memory.hpp"

namespace cvm2 {

    /// 按扩展列表组装的 CPU，基础 ISA 决定 XLEN
    template <class... Ext>
    class vcpu : public detail::reg::bank<Ext...> {
        // 各扩展 xlen 的最大值，未特化扩展贡献 0
        static constexpr std::uint32_t compute_xlen() noexcept {
            std::uint32_t m = 0;
            ((m = cvm2::detail::isa_traits<Ext>::xlen > m ? cvm2::detail::isa_traits<Ext>::xlen : m), ...);
            return m;
        }

        /// 是否启用了某个扩展
        template <class E>
        static constexpr bool has = (std::is_same_v<E, Ext> || ...);

        static_assert(has<cvm2::isa::rv32i> != has<cvm2::isa::rv64i>,
                      "vcpu: 必须且只能有一个基础 ISA（rv32i / rv64i）");
        static_assert(!has<cvm2::isa::d> || has<cvm2::isa::f>,
                      "vcpu: d 复用 f 的浮点寄存器组，须同时启用 f");
        static_assert(!has<cvm2::isa::zfhmin> || has<cvm2::isa::f>,
                      "Zfhmin requires F");
        static_assert(!has<cvm2::isa::zfa> || has<cvm2::isa::f>,
                      "vcpu: zfa 依赖 f");
        static_assert(!has<cvm2::isa::zcb> || has<cvm2::isa::c>,
                      "vcpu: zcb 依赖 c（Zca）");
        static_assert(!has<cvm2::isa::zcmop> || has<cvm2::isa::c>,
                      "vcpu: zcmop 依赖 c（Zca）");
        static_assert(!has<cvm2::isa::zvbb> || has<cvm2::isa::v>,
                      "vcpu: zvbb 依赖 v");
        static_assert(!has<cvm2::isa::zvbc> || has<cvm2::isa::v>,
                      "vcpu: zvbc 依赖 v");
        static_assert(!has<cvm2::isa::supm> || has<cvm2::isa::mode_u>,
                      "vcpu: supm 依赖 mode_u");
        // 特权级的一切都要经控制状态寄存器：没有它，模式切换与陷入无从落地。
        // M 未「启用」的语义是宿主模拟 M：异常与中断经 step() 返回值交还宿主处理
        static_assert((!has<cvm2::isa::mode_s> && !has<cvm2::isa::mode_u>) || has<cvm2::isa::zicsr>,
                      "vcpu: s / u 依赖 zicsr");
        // 实现某个特权级必须实现它下面所有的级：S 依赖 M 与 U，M+S 与单 S 都是非法组合。
        // M 恒在无需断言；U 可单独存在（M+U 合法）
        static_assert(!has<cvm2::isa::mode_s> || has<cvm2::isa::mode_u>,
                      "vcpu: s 依赖 u（特权规范卷 II，M+S 或单 S 非法）");
        // 设备没有控制状态寄存器就收不到中断，协议握手也无处落地。
        // 按共同基类识别标签，加新设备时不必回头补这条断言
        static_assert(!cvm2::isa::has_device<Ext...> || has<cvm2::isa::zicsr>,
                      "vcpu: vio 设备依赖 zicsr");

        static constexpr std::size_t   count = sizeof...(Ext);
        static constexpr std::uint32_t xlen  = compute_xlen();

    public:
        /// 处理器状态就是寄存器组；指令层只依赖它，不认识 vcpu
        using regs_t = detail::reg::bank<Ext...>;

        /// 这套扩展对应的内存与设备总线类型。指令层的 Mem / Io 就是它们，
        /// 由同样的扩展列表唯一确定，所以两边不会错配
        using memory_t = ::cvm2::memory<Ext...>;
        using vio_t  = ::cvm2::detail::vio_of<Ext...>;

        /// 是否启用压缩指令；决定取指宽度、对齐要求与是否建 by_quadrant
        static constexpr bool compressed = has<cvm2::isa::c>;

        /// 本 CPU 的指令表。类内建表要求键类型完整，基类正好满足
        static constexpr auto inst_map =
            detail::exec::make_inst_map<regs_t, memory_t, vio_t, xlen, Ext...>();
    };
} // namespace cvm2
