#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "cvm/cpu/inst/inst.hpp"
#include "cvm/cpu/isa.hpp"
#include "cvm/cpu/reg/reg.hpp"
#include "cvm/vio/vio.hpp"
#include "cvm/vram/vram.hpp"

namespace cvm {

    /// 按扩展列表组装的 CPU，基础 ISA 决定 XLEN
    template <class... Ext>
    class vcpu : public detail::reg::bank<Ext...> {
        // 各扩展 xlen 的最大值，未特化扩展贡献 0
        static constexpr std::uint32_t compute_xlen() noexcept {
            std::uint32_t m = 0;
            ((m = detail::isa_traits<Ext>::xlen > m ? detail::isa_traits<Ext>::xlen : m), ...);
            return m;
        }

        /// 是否启用了某个扩展
        template <class E>
        static constexpr bool has = (std::is_same_v<E, Ext> || ...);

        static_assert(has<detail::isa::rv32i> != has<detail::isa::rv64i>,
                      "vcpu: 必须且只能有一个基础 ISA（rv32i / rv64i）");
        static_assert(!has<detail::isa::d> || has<detail::isa::f>,
                      "vcpu: d 复用 f 的浮点寄存器组，须同时启用 f");
        // 特权级的一切都要经控制状态寄存器：没有它，模式切换与陷入无从落地。
        // M 未「启用」的语义是宿主模拟 M：异常与中断经 step() 返回值交还宿主处理
        static_assert((!has<detail::isa::mode_s> && !has<detail::isa::mode_u>) || has<detail::isa::zicsr>,
                      "vcpu: s / u 依赖 zicsr");
        // 实现某个特权级必须实现它下面所有的级：S 依赖 M 与 U，M+S 与单 S 都是非法组合。
        // M 恒在无需断言；U 可单独存在（M+U 合法）
        static_assert(!has<detail::isa::mode_s> || has<detail::isa::mode_u>,
                      "vcpu: s 依赖 u（特权规范卷 II，M+S 或单 S 非法）");
        // 设备没有控制状态寄存器就收不到中断，协议握手也无处落地。
        // 按共同基类识别标签，加新设备时不必回头补这条断言
        static_assert(!detail::isa::has_device<Ext...> || has<detail::isa::zicsr>,
                      "vcpu: vio 设备依赖 zicsr");

        static constexpr std::size_t   count = sizeof...(Ext);
        static constexpr std::uint32_t xlen  = compute_xlen();

    public:
        /// 处理器状态就是寄存器组；指令层只依赖它，不认识 vcpu
        using regs_t = detail::reg::bank<Ext...>;

        /// 这套扩展对应的内存与设备总线类型。指令层的 Mem / Io 就是它们，
        /// 由同样的扩展列表唯一确定，所以两边不会错配
        using vram_t = ::cvm::vram<Ext...>;
        using vio_t  = ::cvm::detail::vio_of<Ext...>;

        /// 是否启用压缩指令；决定取指宽度、对齐要求与是否建 by_quadrant
        static constexpr bool compressed = has<detail::isa::c>;

        /// 本 CPU 的指令表。类内建表要求键类型完整，基类正好满足
        static constexpr auto inst_map =
            cpu::inst::make_inst_map<regs_t, vram_t, vio_t, xlen, Ext...>();
    };
} // namespace cvm
