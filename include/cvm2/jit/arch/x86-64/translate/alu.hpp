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
            switch (in.op) {
            case guest_op::add:
                if (!e.add_guest_mem(0, in.rs2)) {
                    e.load_guest(1, in.rs2);
                    e.add_rr(0, 1);
                }
                break;
            case guest_op::sub:
                if (!e.sub_guest_mem(0, in.rs2)) {
                    e.load_guest(1, in.rs2);
                    e.sub_rr(0, 1);
                }
                break;
            case guest_op::bit_and:
                if (!e.and_guest_mem(0, in.rs2)) {
                    e.load_guest(1, in.rs2);
                    e.and_rr(0, 1);
                }
                break;
            case guest_op::bit_or:
                if (!e.or_guest_mem(0, in.rs2)) {
                    e.load_guest(1, in.rs2);
                    e.or_rr(0, 1);
                }
                break;
            case guest_op::bit_xor:
                if (!e.xor_guest_mem(0, in.rs2)) {
                    e.load_guest(1, in.rs2);
                    e.xor_rr(0, 1);
                }
                break;
            case guest_op::slt:
                if (!e.slt_guest_mem(0, in.rs2)) {
                    e.load_guest(1, in.rs2);
                    e.slt_rr(0, 1);
                }
                break;
            case guest_op::sltu:
                if (!e.sltu_guest_mem(0, in.rs2)) {
                    e.load_guest(1, in.rs2);
                    e.sltu_rr(0, 1);
                }
                break;
            default: return false;
            }
            break;

        case guest_op::addi:
        case guest_op::andi:
        case guest_op::ori:
        case guest_op::xori:
        case guest_op::slti:
        case guest_op::sltiu:
            if (in.rs1 == 0 && (in.op == guest_op::addi ||
                                in.op == guest_op::ori || in.op == guest_op::xori)) {
                e.load_imm(0, static_cast<std::uint64_t>(in.imm));
                break;
            }
            if (in.rs1 == 0 && in.op == guest_op::andi) {
                e.load_imm(0, 0);
                break;
            }
            e.load_guest(0, in.rs1);
            switch (in.op) {
            case guest_op::addi:
                if (in.imm != 0) e.add_imm(0, static_cast<std::int32_t>(in.imm));
                break;
            case guest_op::andi:
                if (in.imm != -1) e.and_imm(0, static_cast<std::int32_t>(in.imm));
                break;
            case guest_op::ori:
                if (in.imm != 0) e.or_imm(0, static_cast<std::int32_t>(in.imm));
                break;
            case guest_op::xori:
                if (in.imm != 0) e.xor_imm(0, static_cast<std::int32_t>(in.imm));
                break;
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
