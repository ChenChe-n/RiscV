#pragma once

#include <cstdint>

#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::x86_64::translate {

    /// Emit one RV64I word-size integer instruction (*W): compute the low 32
    /// bits with 64-bit host operations, then sign-extend bit 31 into the full
    /// guest register. The sign extension is `shl 32; sar 32`, which needs no
    /// new encoder primitive and discards any high bits produced above bit 31.
    inline bool word(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;

        switch (in.op) {
        case guest_op::addw:
        case guest_op::subw:
        case guest_op::addiw:
            e.load_guest(0, in.rs1);
            if (in.op == guest_op::addiw)
                e.load_imm(1, static_cast<std::uint64_t>(in.imm));
            else
                e.load_guest(1, in.rs2);
            if (in.op == guest_op::subw)
                e.sub_rr(0, 1);
            else
                e.add_rr(0, 1);
            e.shl_imm(0, 32);
            e.sar_imm(0, 32);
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

            e.load_guest(0, in.rs1);
            // RV64 *W shifts use exactly five count bits (count & 31).
            if (immediate) {
                e.load_imm(1, static_cast<std::uint64_t>(in.imm) & 31);
            } else {
                e.load_guest(1, in.rs2);
                e.and_imm(1, 31);
            }
            if (left) {
                // A 64-bit left shift never pulls high bits down into bit 31,
                // so the low 32 bits are already exact before sign extension.
                e.shift_left(0);
            } else if (arithmetic) {
                e.shl_imm(0, 32);
                e.sar_imm(0, 32); // sign-extend the 32-bit input first
                e.shift_arithmetic(0);
            } else {
                e.shl_imm(0, 32);
                e.shr_imm(0, 32); // zero-extend the 32-bit input first
                e.shift_right(0);
            }
            e.shl_imm(0, 32);
            e.sar_imm(0, 32);
            break;
        }

        default:
            return false;
        }

        e.store_guest(in.rd, 0);
        e.retire();
        return true;
    }

} // namespace cvm2::jit::x86_64::translate
