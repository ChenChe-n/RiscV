#pragma once

#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::x86_64::translate {

    /// RV64I 移位指令的发射序列。
    inline bool shift(emitter& out, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        if (!frontend::riscv::is_shift(in.op))
            return false;

        if (in.op == guest_op::slli || in.op == guest_op::srli || in.op == guest_op::srai) {
            out.load_imm(1, static_cast<std::uint64_t>(in.imm) & 0x3f);
        } else {
            out.load_guest(1, in.rs2);
        }

        out.load_guest(0, in.rs1);
        switch (in.op) {
        case guest_op::sll: case guest_op::slli:
            out.shift_left(0);
            break;
        case guest_op::srl: case guest_op::srli:
            out.shift_right(0);
            break;
        case guest_op::sra: case guest_op::srai:
            out.shift_arithmetic(0);
            break;
        default:
            return false;
        }
        out.store_guest(in.rd, 0);
        out.retire();
        return true;
    }

} // namespace cvm2::jit::x86_64::translate
