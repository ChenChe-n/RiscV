#pragma once

#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::x86_64::translate {

    /// RV64I 移位指令的发射序列。
    inline bool shift(emitter& out, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        switch (in.op) {
        case guest_op::sll: case guest_op::slli:
        case guest_op::srl: case guest_op::srli:
        case guest_op::sra: case guest_op::srai:
            break;
        default:
            return false;
        }

        if (in.op == guest_op::slli || in.op == guest_op::srli || in.op == guest_op::srai) {
            const unsigned h = in.rd == 0 ? 0u : static_cast<unsigned>(emitter::cached_host(in.rd) < 0 ? 0 : emitter::cached_host(in.rd));
            const bool direct = in.rd != 0 && emitter::cached_host(in.rd) >= 0;
            out.load_guest(direct ? h : 0u, in.rs1);
            const auto count = static_cast<unsigned>(in.imm) & 63u;
            switch (in.op) {
            case guest_op::slli: out.shl_imm(direct ? h : 0u, count); break;
            case guest_op::srli: out.shr_imm(direct ? h : 0u, count); break;
            case guest_op::srai: out.sar_imm(direct ? h : 0u, count); break;
            default: return false;
            }
            if (direct) {
                out.retire();
                return true;
            }
        } else {
            out.load_guest(1, in.rs2);
            out.load_guest(0, in.rs1);
            switch (in.op) {
            case guest_op::sll:
                out.shift_left(0);
                break;
            case guest_op::srl:
                out.shift_right(0);
                break;
            case guest_op::sra:
                out.shift_arithmetic(0);
                break;
            default: return false;
            }
        }
        if (in.rd != 0 && emitter::cached_host(in.rd) >= 0) {
            const unsigned h = static_cast<unsigned>(emitter::cached_host(in.rd));
            // Preserve the old ordering when rs2 aliases rd: read the count
            // before replacing the destination cache register.
            if (in.rs2 != in.rd) {
                out.load_guest(1, in.rs2);
                out.load_guest(h, in.rs1);
                switch (in.op) {
                case guest_op::sll: out.shift_left(h); break;
                case guest_op::srl: out.shift_right(h); break;
                case guest_op::sra: out.shift_arithmetic(h); break;
                default: return false;
                }
                out.retire();
                return true;
            }
        }
        out.store_guest(in.rd, 0);
        out.retire();
        return true;
    }

} // namespace cvm2::jit::x86_64::translate
