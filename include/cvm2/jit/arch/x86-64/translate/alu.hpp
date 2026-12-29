#pragma once

#include <cstdint>

#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::x86_64::translate {

    /// Emit one RV64I register or immediate ALU instruction.
    inline bool alu(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;

        if (in.op == guest_op::addi && in.rd == 0) {
            e.retire();
            return true;
        }

        switch (in.op) {
        case guest_op::add:
        case guest_op::sub:
        case guest_op::bit_and:
        case guest_op::bit_or:
        case guest_op::bit_xor:
        case guest_op::slt:
        case guest_op::sltu:
            e.load_guest(0, in.rs1);
            e.load_guest(1, in.rs2);
            switch (in.op) {
            case guest_op::add:     e.add_rr(0, 1); break;
            case guest_op::sub:     e.sub_rr(0, 1); break;
            case guest_op::bit_and: e.and_rr(0, 1); break;
            case guest_op::bit_or:  e.or_rr(0, 1); break;
            case guest_op::bit_xor: e.xor_rr(0, 1); break;
            case guest_op::slt:     e.slt_rr(0, 1); break;
            case guest_op::sltu:    e.sltu_rr(0, 1); break;
            default: return false;
            }
            break;

        case guest_op::addi:
        case guest_op::andi:
        case guest_op::ori:
        case guest_op::xori:
        case guest_op::slti:
        case guest_op::sltiu:
            e.load_guest(0, in.rs1);
            switch (in.op) {
            case guest_op::addi:  e.add_imm(0, static_cast<std::int32_t>(in.imm)); break;
            case guest_op::andi:  e.and_imm(0, static_cast<std::int32_t>(in.imm)); break;
            case guest_op::ori:   e.or_imm(0, static_cast<std::int32_t>(in.imm)); break;
            case guest_op::xori:  e.xor_imm(0, static_cast<std::int32_t>(in.imm)); break;
            case guest_op::slti:
            case guest_op::sltiu:
                e.load_imm(1, static_cast<std::uint64_t>(in.imm));
                if (in.op == guest_op::slti)
                    e.slt_rr(0, 1);
                else
                    e.sltu_rr(0, 1);
                break;
            default: return false;
            }
            break;

        default:
            return false;
        }

        e.store_guest(in.rd, 0);
        e.retire();
        return true;
    }

} // namespace cvm2::jit::x86_64::translate
