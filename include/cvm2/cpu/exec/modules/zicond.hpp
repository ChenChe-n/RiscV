#pragma once

/// Zicond：两条条件清零指令。无架构状态；处理使用全位宽掩码选择，
/// 避免依赖客户机操作数的宿主分支；生成码的恒时性质仍取决于编译器和宿主平台。

#include <cstdint>

#include "cvm2/cpu/exec/dispatch.hpp"
#include "cvm2/cpu/exec/modules/skeleton.hpp"
#include "cvm2/isa/isa.hpp"

namespace cvm2::detail::exec {

    namespace zicond {

        template <bool ZeroIfZero>
        struct czero {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::R::decoded d = enc::R::decode(raw);
                const xreg_t<Regs> value = c.x.ld(d.rs1);
                const xreg_t<Regs> condition = c.x.ld(d.rs2);
                const bool keep = ZeroIfZero ? condition != 0 : condition == 0;
                const xreg_t<Regs> mask = xreg_t<Regs>{0} - static_cast<xreg_t<Regs>>(keep);
                c.x.st(d.rd, value & mask);
                c.pc += 4;
                return nullptr;
            }
        };

    } // namespace zicond

    inline constexpr auto zicond_set = merge(
        register_function<zicond::czero<true>, inst_info{0x33, 0x5, 0x07}>(),
        register_function<zicond::czero<false>, inst_info{0x33, 0x7, 0x07}>());

    template <>
    struct inst_set_of<::cvm2::isa::zicond> {
        static constexpr auto value = zicond_set;
    };

} // namespace cvm2::detail::exec
