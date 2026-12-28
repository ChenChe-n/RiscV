#pragma once

#include "cvm2/jit/arch/riscv/emitter.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::riscv::translate {
    inline bool upper(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        if (in.op != guest_op::lui && in.op != guest_op::auipc) return false;
        if (in.op == guest_op::lui) e.load_imm(5, static_cast<std::uint64_t>(in.imm));
        else {
            e.load_current_va(5);
            e.load_imm(6, static_cast<std::uint64_t>(in.imm));
            e.add_rr(5, 6);
        }
        e.store_guest(in.rd, 5);
        e.retire();
        return true;
    }
} // namespace cvm2::jit::riscv::translate
