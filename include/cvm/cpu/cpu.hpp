#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "cvm/cpu/inst/inst.hpp"
#include "cvm/cpu/isa.hpp"
#include "cvm/cpu/reg/reg.hpp"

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

        static constexpr std::size_t   count = sizeof...(Ext);
        static constexpr std::uint32_t xlen  = compute_xlen();

    public:
        /// 处理器状态就是寄存器组；指令层只依赖它，不认识 vcpu
        using regs_t = detail::reg::bank<Ext...>;

        /// 是否启用压缩指令；决定取指宽度、对齐要求与是否建 by_quadrant
        static constexpr bool compressed = has<detail::isa::c>;

        /// 本 CPU 的指令表。类内建表要求键类型完整，基类正好满足
        static constexpr auto inst_map = cpu::inst::make_inst_map<regs_t, xlen, Ext...>();
    };
} // namespace cvm
