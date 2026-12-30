#pragma once

#include "cvm2/jit/arch/riscv/emitter.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::riscv::translate {
    inline bool alu(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        const bool immediate = in.op == guest_op::addi || in.op == guest_op::andi ||
            in.op == guest_op::ori || in.op == guest_op::xori || in.op == guest_op::slti ||
            in.op == guest_op::sltiu;
        switch (in.op) {
        case guest_op::add: case guest_op::sub: case guest_op::bit_and: case guest_op::bit_or:
        case guest_op::bit_xor: case guest_op::slt: case guest_op::sltu:
        case guest_op::addi: case guest_op::andi: case guest_op::ori: case guest_op::xori:
        case guest_op::slti: case guest_op::sltiu: break;
        default: return false;
        }
        e.load_guest(abi_traits::tmp0, in.rs1);
        if (immediate) e.load_imm(abi_traits::tmp1, static_cast<std::uint64_t>(in.imm));
        else e.load_guest(abi_traits::tmp1, in.rs2);
        switch (in.op) {
        case guest_op::add: case guest_op::addi: e.add_rr(5, 6); break;
        case guest_op::sub: e.sub_rr(5, 6); break;
        case guest_op::bit_and: case guest_op::andi: e.and_rr(5, 6); break;
        case guest_op::bit_or: case guest_op::ori: e.or_rr(5, 6); break;
        case guest_op::bit_xor: case guest_op::xori: e.xor_rr(5, 6); break;
        case guest_op::slt: case guest_op::slti: e.slt_rr(5, 6); break;
        case guest_op::sltu: case guest_op::sltiu: e.sltu_rr(5, 6); break;
        default: return false;
        }
        e.store_guest(in.rd, 5);
        e.retire();
        return true;
    }
} // namespace cvm2::jit::riscv::translate
