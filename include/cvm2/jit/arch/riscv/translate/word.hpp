#pragma once

#include <cstdint>

#include "cvm2/jit/arch/riscv/emitter.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::riscv::translate {

    /// Emit one RV64I word-size integer instruction (*W) on the RV64 host.
    /// tmp0 holds the value being computed; tmp1 holds the five-bit shift count
    /// (and doubles as scratch for the sign-extension shift amount). As on
    /// x86-64, the low 32 bits are computed with host 64-bit operations and
    /// bit 31 is then sign-extended via `slli 32; srai 32`. This keeps the
    /// translation identical in structure across backends and avoids adding
    /// new encoder primitives.
    inline bool word(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        constexpr unsigned value = abi_traits::tmp0;
        constexpr unsigned count = abi_traits::tmp1;

        switch (in.op) {
        case guest_op::addw:
        case guest_op::subw:
        case guest_op::addiw:
            e.load_guest(value, in.rs1);
            if (in.op == guest_op::addiw)
                e.load_imm(count, static_cast<std::uint64_t>(in.imm));
            else
                e.load_guest(count, in.rs2);
            if (in.op == guest_op::subw)
                e.sub_rr(value, count);
            else
                e.add_rr(value, count);
            e.shift_left_imm(value, value, 32);
            e.load_imm(count, 32);
            e.shift_arithmetic(value);
            break;

        case guest_op::sllw:
        case guest_op::srlw:
        case guest_op::sraw:
        case guest_op::slliw:
        case guest_op::srliw:
        case guest_op::sraiw: {
            const bool immediate = in.op == guest_op::slliw ||
                                   in.op == guest_op::srliw || in.op == guest_op::sraiw;
            const bool left = in.op == guest_op::sllw || in.op == guest_op::slliw;
            const bool arithmetic = in.op == guest_op::sraw || in.op == guest_op::sraiw;

            e.load_guest(value, in.rs1);
            if (arithmetic) {
                // Sign-extend the 32-bit input before the arithmetic shift.
                // This clobbers tmp1 with the shift amount 32, so the real
                // count is loaded afterwards.
                e.shift_left_imm(value, value, 32);
                e.load_imm(count, 32);
                e.shift_arithmetic(value);
            } else if (!left) {
                // SRLW: zero-extend the low 32 bits before the logical shift.
                e.shift_left_imm(value, value, 32);
                e.shift_right_imm(value, value, 32);
            }
            if (immediate)
                e.load_imm(count, static_cast<std::uint64_t>(in.imm) & 31);
            else {
                e.load_guest(count, in.rs2);
                e.and_imm(count, count, 31);
            }
            if (left)
                e.shift_left(value);
            else if (arithmetic)
                e.shift_arithmetic(value);
            else
                e.shift_right(value);
            e.shift_left_imm(value, value, 32);
            e.load_imm(count, 32);
            e.shift_arithmetic(value);
            break;
        }

        default:
            return false;
        }

        e.store_guest(in.rd, value);
        e.retire();
        return true;
    }

} // namespace cvm2::jit::riscv::translate
