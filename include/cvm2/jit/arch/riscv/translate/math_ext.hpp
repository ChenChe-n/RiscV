#pragma once

/// Plan 3C: translate the pure-computation M-extension and Zbb instructions
/// into absolute indirect calls to C++ helper functions. Helpers only take two
/// 64-bit inputs and return one 64-bit value: they never touch guest memory,
/// PC, CSRs or privilege state, and never trap, so the JIT block continues to
/// the next translated instruction after the call.
///
/// Host register use (RV64 LP64D):
///   a0 (x10) = helper argument a, and the helper's return value
///   a1 (x11) = helper argument b (register x[rs2], the rori shamt, or 0)
///   t0 (x5)  = materialized helper function address
///   ra (x1)  = JIT block continuation address, saved per call by save_callee
/// Only caller-saved host registers are touched; the fixed callee-saved JIT
/// registers (s2..s5) are untouched by the calling sequence itself.

#include <cstdint>

#include "cvm2/jit/arch/riscv/emitter.hpp"
#include "cvm2/jit/control/math_helpers.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::riscv::translate {

    inline bool math_ext(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        using frontend::riscv::is_math_helper;
        if (!is_math_helper(in.op))
            return false;

        // ra must survive the helper call. The 16-byte slot also keeps sp
        // 16-byte aligned at the call, as the LP64D ABI requires.
        e.save_callee(1);

        // Load both helper arguments before materializing the function address
        // or calling, so guest source registers are read before x[rd] changes.
        e.load_guest(abi_traits::context_arg, in.rs1);
        switch (in.op) {
        case guest_op::rori:
            // The decoder stores the six-bit rotate amount in imm.
            e.load_imm(11, static_cast<std::uint64_t>(in.imm));
            break;
        case guest_op::clz: case guest_op::ctz: case guest_op::cpop:
        case guest_op::sext_b: case guest_op::sext_h: case guest_op::zext_h:
        case guest_op::rev8: case guest_op::orc_b:
            // Unary helpers ignore their second argument.
            e.load_imm(11, 0);
            break;
        default:
            e.load_guest(11, in.rs2);
            break;
        }

        // load_imm only writes its destination register (t0); it leaves a0/a1
        // and ra untouched.
        e.load_imm(abi_traits::tmp0,
                   static_cast<std::uint64_t>(math_helpers::address_of(in.op)));
        e.call_reg(abi_traits::tmp0);

        // The helper's result is in a0; restore ra (and sp) before using it.
        e.restore_callee(1);
        e.store_guest(in.rd, abi_traits::context_arg);
        e.retire();
        return true;
    }

} // namespace cvm2::jit::riscv::translate
