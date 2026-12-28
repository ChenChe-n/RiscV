#pragma once

#include <cstdint>

#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::x86_64::translate {

    /// Emit RV64I LUI and AUIPC instructions.
    inline bool upper(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        if (!frontend::riscv::is_upper(in.op))
            return false;

        if (in.op == guest_op::lui) {
            e.load_imm(0, static_cast<std::uint64_t>(in.imm));
        } else {
            e.load_current_va(0);
            e.load_imm(1, static_cast<std::uint64_t>(in.imm));
            e.add_rr(0, 1);
        }
        e.store_guest(in.rd, 0);
        e.retire();
        return true;
    }

} // namespace cvm2::jit::x86_64::translate
