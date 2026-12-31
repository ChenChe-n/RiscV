#pragma once

#include <cstddef>
#include <cstdint>

#include "cvm2/jit/arch/riscv/emitter.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::riscv::translate {

    inline bool system(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        if (in.op != guest_op::satp_write && in.op != guest_op::sfence_vma)
            return false;

        constexpr auto off_self = offsetof(jit_run_context, system_self);
        constexpr auto off_fn = offsetof(jit_run_context, system_fn);
        constexpr auto off_raw = offsetof(jit_run_context, system_raw);
        constexpr auto off_va = offsetof(jit_run_context, va_page_base);
        constexpr auto off_pc = offsetof(jit_run_context, guest_pc);
        constexpr auto off_retired = offsetof(jit_run_context, retired);
        constexpr auto off_reason = offsetof(jit_run_context, exit_reason);

        // Preserve the block return address. Capture both guest operands before
        // assigning callback ABI arguments; x0 is materialized as zero.
        e.save_callee(1);
        if (in.rs1 == 0) e.load_imm(12, 0);
        else e.load_guest(12, in.rs1);
        if (in.rs2 == 0) e.load_imm(13, 0);
        else e.load_guest(13, in.rs2);
        e.load_imm(abi_traits::tmp2, in.raw);
        e.store_context(off_raw, abi_traits::tmp2);
        e.load_context(10, off_self);
        e.load_imm(11, in.raw);
        e.load_context(abi_traits::tmp0, off_fn);
        e.call_reg(abi_traits::tmp0);
        e.restore_callee(1);

        // a0 is the callback status. Traps have not changed architectural state;
        // success retires once and exits at the helper-updated next PC.
        const auto trap_branch = e.branch_eq(10, 0);
        e.retire();
        e.exit_with_reason(off_va, off_pc, off_retired, off_reason,
                           exit_system, e.guest_offset() + in.length);
        const auto trap_at = e.size();
        e.patch_branch(trap_branch, trap_at);
        e.exit_with_reason(off_va, off_pc, off_retired, off_reason,
                           exit_system_trap, e.guest_offset());
        return true;
    }

} // namespace cvm2::jit::riscv::translate
