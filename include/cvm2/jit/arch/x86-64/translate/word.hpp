#pragma once

#include <cstdint>

#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::x86_64::translate {

    /// Emit one RV64I word-size integer instruction (*W) with 32-bit host
    /// operations. Every 32-bit result is sign-extended to the guest width.
    inline bool word(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;

        switch (in.op) {
        case guest_op::addw:
        case guest_op::subw:
        case guest_op::addiw:
            e.load_guest32(0, in.rs1);
            if (in.op == guest_op::addiw)
                e.add_imm32(0, static_cast<std::int32_t>(in.imm));
            if (in.op == guest_op::subw)
                e.sub_guest_mem32(0, in.rs2);
            else if (in.op == guest_op::addw)
                e.add_guest_mem32(0, in.rs2);
            e.movsxd64(0, 0);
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

            e.load_guest32(0, in.rs1);
            if (immediate) {
                const auto count = static_cast<std::uint8_t>(in.imm & 31);
                if (count != 0)
                    e.shift32_imm(arithmetic ? 7u : (left ? 4u : 5u), 0, count);
            } else {
                e.load_guest32(1, in.rs2);
                e.shift32_cl(arithmetic ? 7u : (left ? 4u : 5u), 0);
            }
            e.movsxd64(0, 0);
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
