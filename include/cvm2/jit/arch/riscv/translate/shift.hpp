#pragma once

#include "cvm2/jit/arch/riscv/emitter.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::riscv::translate {
    inline bool shift(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        switch (in.op) {
        case guest_op::sll: case guest_op::srl: case guest_op::sra:
        case guest_op::slli: case guest_op::srli: case guest_op::srai: break;
        default: return false;
        }
        e.load_guest(5, in.rs1);
        if (in.op == guest_op::slli || in.op == guest_op::srli || in.op == guest_op::srai)
            e.load_imm(6, static_cast<std::uint64_t>(in.imm));
        else
            e.load_guest(6, in.rs2);
        switch (in.op) {
        case guest_op::sll: case guest_op::slli: e.shift_left(5); break;
        case guest_op::srl: case guest_op::srli: e.shift_right(5); break;
        case guest_op::sra: case guest_op::srai: e.shift_arithmetic(5); break;
        default: return false;
        }
        e.store_guest(in.rd, 5);
        e.retire();
        return true;
    }
} // namespace cvm2::jit::riscv::translate
