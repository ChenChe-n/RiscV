#pragma once

#include <cstdint>
#include <cstddef>

#include "cvm2/jit/arch/x86-64/abi.hpp"
#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::x86_64::translate {

    inline bool system(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        if (in.op != guest_op::satp_write && in.op != guest_op::sfence_vma)
            return false;

        constexpr auto ctx = abi_traits::context;
        constexpr auto off_self = offsetof(jit_run_context, system_self);
        constexpr auto off_fn = offsetof(jit_run_context, system_fn);
        constexpr auto off_raw = offsetof(jit_run_context, system_raw);
        constexpr auto off_va = offsetof(jit_run_context, va_page_base);
        constexpr auto off_pc = offsetof(jit_run_context, guest_pc);
        constexpr auto off_retired = offsetof(jit_run_context, retired);
        constexpr auto off_reason = offsetof(jit_run_context, exit_reason);

        // Capture both operands before the call and before any shared semantic
        // helper could write architectural state. x0 is explicitly zero.
        constexpr unsigned arg0 = abi_traits::context_arg;
        constexpr unsigned arg1 = native_abi == abi::windows ? 2u : 6u;
        constexpr unsigned arg2 = native_abi == abi::windows ? 8u : 2u;
        constexpr unsigned arg3 = native_abi == abi::windows ? 9u : 1u;
        e.preserve_cached_for_call();
        e.load_guest(arg2, in.rs1);
        e.load_guest(arg3, in.rs2);
        e.store_context_imm32(off_raw, in.raw);
        e.load_mem64(arg0, ctx, off_self);
        e.load_imm(arg1, in.raw);
        e.load_mem64(0, ctx, off_fn);

        constexpr int reservation = static_cast<int>(abi_traits::call_stack_reservation);
        e.adjust_stack(-reservation);
        e.call_reg(0);
        e.adjust_stack(reservation);
        e.restore_cached_after_call();

        e.test_rr(0, 0);
        const auto trap_branch = e.jcc_placeholder(0x84);
        e.retire();
        e.exit_fields(off_va, off_pc, off_retired, off_reason,
                      e.current_guest_offset() + in.length, exit_system);
        e.exit_epilogue();

        const auto trap_at = e.size();
        e.patch_rel32(trap_branch, trap_at);
        e.exit_fields(off_va, off_pc, off_retired, off_reason,
                      e.current_guest_offset(), exit_system_trap);
        e.exit_epilogue();
        return true;
    }

} // namespace cvm2::jit::x86_64::translate
