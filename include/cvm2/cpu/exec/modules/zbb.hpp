#pragma once

/// Zbb：基础位操作。只在启用时合并指令规则，不增加架构寄存器状态；
/// RV64 的字操作与 REV8 编码在按位宽选择的指令集合中注册。

#include <bit>
#include <cstdint>

#include "cvm2/cpu/exec/dispatch.hpp"
#include "cvm2/cpu/exec/modules/skeleton.hpp"
#include "cvm2/isa/isa.hpp"

namespace cvm2::detail::exec {

    namespace zbb {

        struct andn {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](auto a, auto b) { return a & ~b; });
                return nullptr;
            }
        };
        struct orn {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](auto a, auto b) { return a | ~b; });
                return nullptr;
            }
        };
        struct xnor {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](auto a, auto b) { return ~(a ^ b); });
                return nullptr;
            }
        };

        template <bool Signed, bool Minimum>
        struct min_max {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](auto a, auto b) {
                    if constexpr (Signed) {
                        using S = sreg_t<Regs>;
                        const bool less = static_cast<S>(a) < static_cast<S>(b);
                        return (less == Minimum) ? a : b;
                    } else {
                        const bool less = a < b;
                        return (less == Minimum) ? a : b;
                    }
                });
                return nullptr;
            }
        };

        template <bool Left, bool Word>
        struct rotate_reg {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::R::decoded d = enc::R::decode(raw);
                if constexpr (Word) {
                    const auto a = static_cast<std::uint32_t>(c.x.ld(d.rs1));
                    const auto n = static_cast<int>(c.x.ld(d.rs2) & 31u);
                    const auto result = Left ? std::rotl(a, n) : std::rotr(a, n);
                    c.x.st(d.rd, sext_to<Regs>(result));
                } else {
                    const auto a = c.x.ld(d.rs1);
                    const auto n = static_cast<int>(c.x.ld(d.rs2) & (xlen_of<Regs> - 1));
                    c.x.st(d.rd, Left ? std::rotl(a, n) : std::rotr(a, n));
                }
                c.pc += 4;
                return nullptr;
            }
        };

        template <bool Word>
        struct rotate_imm {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                const std::uint32_t shamt = (raw >> 20) & (Word ? 31u :
                    static_cast<std::uint32_t>(xlen_of<Regs> - 1));
                if constexpr (!Word && xlen_of<Regs> == 32) {
                    if (((raw >> 25) & 1u) != 0)
                        return make_trap(illegal_instruction{raw});
                }
                if constexpr (Word) {
                    const auto a = static_cast<std::uint32_t>(c.x.ld(d.rs1));
                    c.x.st(d.rd, sext_to<Regs>(std::rotr(a, static_cast<int>(shamt))));
                } else {
                    c.x.st(d.rd, std::rotr(c.x.ld(d.rs1), static_cast<int>(shamt)));
                }
                c.pc += 4;
                return nullptr;
            }
        };

        template <bool Word>
        struct unary_group {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                const std::uint32_t imm = raw >> 20;
                if constexpr (Word) {
                    const std::uint32_t a = static_cast<std::uint32_t>(c.x.ld(d.rs1));
                    std::uint32_t result = 0;
                    if (imm == 0x600u)
                        result = static_cast<std::uint32_t>(std::countl_zero(a));
                    else if (imm == 0x601u)
                        result = static_cast<std::uint32_t>(std::countr_zero(a));
                    else if (imm == 0x602u)
                        result = static_cast<std::uint32_t>(std::popcount(a));
                    else
                        return make_trap(illegal_instruction{raw});
                    c.x.st(d.rd, sext_to<Regs>(result));
                } else {
                    const auto a = c.x.ld(d.rs1);
                    xreg_t<Regs> result = 0;
                    if (imm == 0x600u)
                        result = static_cast<xreg_t<Regs>>(std::countl_zero(a));
                    else if (imm == 0x601u)
                        result = static_cast<xreg_t<Regs>>(std::countr_zero(a));
                    else if (imm == 0x602u)
                        result = static_cast<xreg_t<Regs>>(std::popcount(a));
                    else if (imm == 0x604u)
                        result = sext_to<Regs>(static_cast<std::uint8_t>(a));
                    else if (imm == 0x605u)
                        result = sext_to<Regs>(static_cast<std::uint16_t>(a));
                    else
                        return make_trap(illegal_instruction{raw});
                    c.x.st(d.rd, result);
                }
                c.pc += 4;
                return nullptr;
            }
        };
        struct or_combine_byte {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                if ((raw >> 20) != 0x287u)
                    return make_trap(illegal_instruction{raw});
                const auto input = c.x.ld(d.rs1);
                xreg_t<Regs> result = 0;
                for (unsigned shift = 0; shift < xlen_of<Regs>; shift += 8) {
                    if (((input >> shift) & 0xFFu) != 0)
                        result |= static_cast<xreg_t<Regs>>(0xFFu) << shift;
                }
                c.x.st(d.rd, result);
                c.pc += 4;
                return nullptr;
            }
        };

        struct rev8 {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                constexpr std::uint32_t imm = xlen_of<Regs> == 32 ? 0x698u : 0x6B8u;
                if ((raw >> 20) != imm)
                    return make_trap(illegal_instruction{raw});
                c.x.st(d.rd, std::byteswap(c.x.ld(d.rs1)));
                c.pc += 4;
                return nullptr;
            }
        };

        template <bool Word>
        struct zero_extend_half {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::R::decoded d = enc::R::decode(raw);
                if (d.rs2 != 0)
                    return make_trap(illegal_instruction{raw});
                c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) & 0xFFFFu));
                c.pc += 4;
                return nullptr;
            }
        };

    } // namespace zbb

    inline constexpr auto zbb_set = merge(
        register_function<zbb::andn, inst_info{0x33, 0x7, 0x20}>(),
        register_function<zbb::orn, inst_info{0x33, 0x6, 0x20}>(),
        register_function<zbb::xnor, inst_info{0x33, 0x4, 0x20}>(),
        register_function<zbb::min_max<true, true>, inst_info{0x33, 0x4, 0x05}>(),
        register_function<zbb::min_max<false, true>, inst_info{0x33, 0x5, 0x05}>(),
        register_function<zbb::min_max<true, false>, inst_info{0x33, 0x6, 0x05}>(),
        register_function<zbb::min_max<false, false>, inst_info{0x33, 0x7, 0x05}>(),
        register_function<zbb::rotate_reg<true, false>, inst_info{0x33, 0x1, 0x30}>(),
        register_function<zbb::rotate_reg<false, false>, inst_info{0x33, 0x5, 0x30}>(),
        register_function<zbb::rotate_imm<false>, inst_info{0x13, 0x5, 0x30, 0x7E}>(),
        register_function<zbb::unary_group<false>, inst_info{0x13, 0x1, 0x30}>(),
        register_function<zbb::or_combine_byte, inst_info{0x13, 0x5, 0x14}>());

    inline constexpr auto zbb_rv32_set = merge(
        register_function<zbb::rev8, inst_info{0x13, 0x5, 0x34}>(),
        register_function<zbb::zero_extend_half<false>, inst_info{0x33, 0x4, 0x04}>());

    inline constexpr auto zbb_rv64_set = merge(
        register_function<zbb::rotate_reg<true, true>, inst_info{0x3B, 0x1, 0x30}>(),
        register_function<zbb::rotate_reg<false, true>, inst_info{0x3B, 0x5, 0x30}>(),
        register_function<zbb::rotate_imm<true>, inst_info{0x1B, 0x5, 0x30}>(),
        register_function<zbb::unary_group<true>, inst_info{0x1B, 0x1, 0x30}>(),
        register_function<zbb::rev8, inst_info{0x13, 0x5, 0x35}>(),
        register_function<zbb::zero_extend_half<true>, inst_info{0x3B, 0x4, 0x04}>());

    template <>
    struct inst_set_of<::cvm2::isa::zbb> {
        static constexpr auto value = zbb_set;
    };

    template <>
    struct inst_set_for<::cvm2::isa::zbb, 32> {
        static constexpr auto value = concat(zbb_set, zbb_rv32_set);
    };

    template <>
    struct inst_set_for<::cvm2::isa::zbb, 64> {
        static constexpr auto value = concat(zbb_set, zbb_rv64_set);
    };

} // namespace cvm2::detail::exec
