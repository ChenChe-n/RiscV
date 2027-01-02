#pragma once

#include <cstdint>

#include "cvm2/jit/arch/riscv/emitter.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::riscv::translate {

    /// Emit one RV64I word-size integer instruction (*W) on the RV64 host.
    /// Native RV64W encodings perform the low-32-bit operation and sign-extend
    /// the result in one instruction, matching the guest operation directly.
    inline bool word(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        constexpr unsigned value = abi_traits::tmp0;
        constexpr unsigned count = abi_traits::tmp1;

        switch (in.op) {
        case guest_op::addw:
        case guest_op::subw:
            e.load_guest(value, in.rs1);
            e.load_guest(count, in.rs2);
            if (in.op == guest_op::subw)
                e.subw_rr3(value, value, count);
            else
                e.addw_rr3(value, value, count);
            break;

        case guest_op::addiw:
            e.load_guest(value, in.rs1);
            e.addiw_imm(value, value, static_cast<std::int32_t>(in.imm));
            break;

        case guest_op::sllw:
        case guest_op::srlw:
        case guest_op::sraw:
        case guest_op::slliw:
        case guest_op::srliw:
        case guest_op::sraiw: {
            const bool immediate = in.op == guest_op::slliw ||
                                   in.op == guest_op::srliw || in.op == guest_op::sraiw;

            e.load_guest(value, in.rs1);
            if (immediate) {
                const auto shamt = static_cast<unsigned>(in.imm) & 31;
                if (in.op == guest_op::slliw) e.slliw_imm(value, value, shamt);
                else if (in.op == guest_op::sraiw) e.sraiw_imm(value, value, shamt);
                else e.srliw_imm(value, value, shamt);
            } else {
                e.load_guest(count, in.rs2);
                if (in.op == guest_op::sllw) e.sllw_rr3(value, value, count);
                else if (in.op == guest_op::sraw) e.sraw_rr3(value, value, count);
                else e.srlw_rr3(value, value, count);
            }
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
