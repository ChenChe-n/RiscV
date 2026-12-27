#pragma once

/// Zba：地址生成基本操作。通用 SHxADD 在 RV32/RV64 都有效；.UW 与
/// SLLI.UW 仅加入 RV64 指令表，故未启用时不增加状态或分派成本。

#include <cstdint>

#include "cvm2/cpu/exec/dispatch.hpp"
#include "cvm2/cpu/exec/modules/skeleton.hpp"
#include "cvm2/isa/isa.hpp"

namespace cvm2::detail::exec {

    namespace zba {

        template <unsigned Shift>
        struct sh_add {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>((a << Shift) + b);
                });
                return nullptr;
            }
        };

        struct add_uw {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(static_cast<std::uint32_t>(a) + b);
                });
                return nullptr;
            }
        };

        template <unsigned Shift>
        struct sh_add_uw {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    const auto lhs = static_cast<xreg_t<Regs>>(static_cast<std::uint32_t>(a));
                    return static_cast<xreg_t<Regs>>((lhs << Shift) + b);
                });
                return nullptr;
            }
        };

        struct slli_uw {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                const auto shamt = (raw >> 20) & 0x3Fu;
                const auto lhs = static_cast<xreg_t<Regs>>(static_cast<std::uint32_t>(c.x.ld(d.rs1)));
                c.x.st(d.rd, static_cast<xreg_t<Regs>>(lhs << shamt));
                c.pc += 4;
                return nullptr;
            }
        };

    } // namespace zba

    inline constexpr auto zba_set = merge(
        register_function<zba::sh_add<1>, inst_info{0x33, 0x2, 0x10}>(),
        register_function<zba::sh_add<2>, inst_info{0x33, 0x4, 0x10}>(),
        register_function<zba::sh_add<3>, inst_info{0x33, 0x6, 0x10}>());

    inline constexpr auto zba_rv64_set = merge(
        register_function<zba::add_uw, inst_info{0x3B, 0x0, 0x04}>(),
        register_function<zba::sh_add_uw<1>, inst_info{0x3B, 0x2, 0x10}>(),
        register_function<zba::sh_add_uw<2>, inst_info{0x3B, 0x4, 0x10}>(),
        register_function<zba::sh_add_uw<3>, inst_info{0x3B, 0x6, 0x10}>(),
        register_function<zba::slli_uw, inst_info{0x1B, 0x1, 0x04, 0x7E}>());

    template <>
    struct inst_set_of<::cvm2::isa::zba> {
        static constexpr auto value = zba_set;
    };

    template <>
    struct inst_set_for<::cvm2::isa::zba, 64> {
        static constexpr auto value = concat(zba_set, zba_rv64_set);
    };

} // namespace cvm2::detail::exec
