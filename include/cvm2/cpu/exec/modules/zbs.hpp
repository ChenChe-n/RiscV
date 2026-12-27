#pragma once

/// Zbs：通用寄存器单比特操作。该扩展不增加架构状态，RV32/RV64 立即数
/// 指令按各自的移位量宽度注册；未启用时整组编码不进入分派表。

#include <cstdint>

#include "cvm2/cpu/exec/dispatch.hpp"
#include "cvm2/cpu/exec/modules/skeleton.hpp"
#include "cvm2/isa/isa.hpp"

namespace cvm2::detail::exec {

    namespace zbs {

        enum class operation : std::uint8_t { set, clear, invert, extract };

        template <operation Op, bool Immediate>
        struct bit_op {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                std::uint8_t rd = 0;
                std::uint8_t rs1 = 0;
                std::uint32_t index = 0;
                if constexpr (Immediate) {
                    const enc::I::decoded d = enc::I::decode(raw);
                    rd = d.rd;
                    rs1 = d.rs1;
                    index = (raw >> 20) & static_cast<std::uint32_t>(xlen_of<Regs> - 1);
                } else {
                    const enc::R::decoded d = enc::R::decode(raw);
                    rd = d.rd;
                    rs1 = d.rs1;
                    index = static_cast<std::uint32_t>(c.x.ld(d.rs2) & (xlen_of<Regs> - 1));
                }
                const xreg_t<Regs> source = c.x.ld(rs1);
                const xreg_t<Regs> bit = static_cast<xreg_t<Regs>>(1) << index;
                if constexpr (Op == operation::set)
                    c.x.st(rd, source | bit);
                else if constexpr (Op == operation::clear)
                    c.x.st(rd, source & ~bit);
                else if constexpr (Op == operation::invert)
                    c.x.st(rd, source ^ bit);
                else
                    c.x.st(rd, (source >> index) & 1u);
                c.pc += 4;
                return nullptr;
            }
        };

    } // namespace zbs

    inline constexpr auto zbs_set = merge(
        register_function<zbs::bit_op<zbs::operation::set, false>, inst_info{0x33, 0x1, 0x14}>(),
        register_function<zbs::bit_op<zbs::operation::clear, false>, inst_info{0x33, 0x1, 0x24}>(),
        register_function<zbs::bit_op<zbs::operation::invert, false>, inst_info{0x33, 0x1, 0x34}>(),
        register_function<zbs::bit_op<zbs::operation::extract, false>, inst_info{0x33, 0x5, 0x24}>());

    inline constexpr auto zbs_rv32_imm_set = merge(
        register_function<zbs::bit_op<zbs::operation::set, true>, inst_info{0x13, 0x1, 0x14}>(),
        register_function<zbs::bit_op<zbs::operation::clear, true>, inst_info{0x13, 0x1, 0x24}>(),
        register_function<zbs::bit_op<zbs::operation::invert, true>, inst_info{0x13, 0x1, 0x34}>(),
        register_function<zbs::bit_op<zbs::operation::extract, true>, inst_info{0x13, 0x5, 0x24}>());

    inline constexpr auto zbs_rv64_imm_set = merge(
        register_function<zbs::bit_op<zbs::operation::set, true>, inst_info{0x13, 0x1, 0x14, 0x7E}>(),
        register_function<zbs::bit_op<zbs::operation::clear, true>, inst_info{0x13, 0x1, 0x24, 0x7E}>(),
        register_function<zbs::bit_op<zbs::operation::invert, true>, inst_info{0x13, 0x1, 0x34, 0x7E}>(),
        register_function<zbs::bit_op<zbs::operation::extract, true>, inst_info{0x13, 0x5, 0x24, 0x7E}>());

    template <>
    struct inst_set_of<::cvm2::isa::zbs> {
        static constexpr auto value = zbs_set;
    };

    template <>
    struct inst_set_for<::cvm2::isa::zbs, 32> {
        static constexpr auto value = concat(zbs_set, zbs_rv32_imm_set);
    };

    template <>
    struct inst_set_for<::cvm2::isa::zbs, 64> {
        static constexpr auto value = concat(zbs_set, zbs_rv64_imm_set);
    };

} // namespace cvm2::detail::exec
