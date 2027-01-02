#pragma once

#include <cstddef>
#include <cstdint>

#include "cvm2/jit/arch/riscv/emitter.hpp"
#include "cvm2/jit/control/context.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"
#include "cvm2/jit/memory/va_table.hpp"

namespace cvm2::jit::riscv::translate {
    // M2 load/store fast path (doc/jit-modules.md §3). The guest instruction
    // either completes fully inline and retires, or exits the JIT at its own VA
    // without retiring, leaving the interpreter to re-execute it. A completed
    // store additionally records store_pa/store_len and exits immediately at
    // the following instruction so the host can invalidate written code.
    inline bool load_store(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        // RV64I loads/stores are 4 bytes; their RV64C integer counterparts are
        // 2 bytes and carry the same normalized funct3/rd/rs1/rs2/imm fields.
        if (in.length != 2 && in.length != 4) return false;
        const bool is_load = in.op == guest_op::load;
        if (!is_load && in.op != guest_op::store) return false;

        unsigned width = 0;
        if (is_load) {
            switch (in.funct3) {
            case 0: case 4: width = 1; break;
            case 1: case 5: width = 2; break;
            case 2: case 6: width = 4; break;
            case 3: width = 8; break;
            default: return false;
            }
        } else {
            switch (in.funct3) {
            case 0: width = 1; break;
            case 1: width = 2; break;
            case 2: width = 4; break;
            case 3: width = 8; break;
            default: return false;
            }
        }

        const std::uint64_t required = is_load ? va_table::read : va_table::write;
        const std::size_t va_base_off = offsetof(jit_run_context, va_page_base);
        const std::size_t pc_off = offsetof(jit_run_context, guest_pc);
        const std::size_t retired_off = offsetof(jit_run_context, retired);
        const std::size_t reason_off = offsetof(jit_run_context, exit_reason);
        const std::size_t tlb_entries_off = offsetof(jit_run_context, tlb_entries);
        const std::size_t tlb_count_off = offsetof(jit_run_context, tlb_count);
        const std::size_t tlb_version_off = offsetof(jit_run_context, tlb_version);
        const std::size_t context_id_off = offsetof(jit_run_context, context_id);
        const std::size_t store_pa_off = offsetof(jit_run_context, store_pa);
        const std::size_t store_len_off = offsetof(jit_run_context, store_len);

        // Caller-saved temporaries available after the prologue: t0-t2 and
        // a0-a5. Keep the effective address live in a5 across the lookup.
        constexpr unsigned t0 = abi_traits::tmp0;
        constexpr unsigned t1 = abi_traits::tmp1;
        constexpr unsigned t2 = abi_traits::tmp2;
        constexpr unsigned a0 = 10, a1 = 11, a2 = 12, a3 = 13, a4 = 14, a5 = 15;

        // EA = x[rs1] + sign-extended immediate.
        e.load_guest(a5, in.rs1);
        e.load_imm(t0, static_cast<std::uint64_t>(in.imm));
        e.add_rr(a5, t0);

        // Natural alignment, then 4K page crossing. Both are precise boundary
        // exits at this instruction's VA.
        std::size_t boundary_branches[2];
        unsigned boundary_count = 0;
        e.load_imm(t0, width - 1);
        e.and_rr3(t0, a5, t0);
        boundary_branches[boundary_count++] = e.branch_ne(t0, 0);
        // 4095 does not fit a positive 12-bit signed immediate (andi would
        // sign-extend 0xfff to -1 and clear nothing), so materialize the mask.
        e.load_imm(t1, 4095);
        e.and_rr3(t0, a5, t1);
        e.add_imm(t0, t0, static_cast<std::int32_t>(width));
        e.load_imm(t1, 4096);
        boundary_branches[boundary_count++] = e.branch_ltu(t1, t0);

        // Hash VPN and context identity for slot selection; full tags below
        // reject collisions and validate mapping_epoch independently.
        std::size_t tlb_branches[6];
        unsigned tlb_count = 0;
        e.shift_right_imm(a0, a5, 12);                      // vpn
        e.load_context(t0, tlb_count_off);
        e.add_imm(t0, t0, -1);
        e.load_context(t1, tlb_version_off);                // global mapping epoch
        e.load_context(t2, context_id_off);                 // stable context identity
        e.add_rr3(a1, a0, t2);
        e.and_rr3(a1, a1, t0);                              // slot
        e.load_imm(t0, sizeof(va_table::entry));
        e.mul_rr3(a1, a1, t0);                              // slot * sizeof(entry)
        e.load_context(a2, tlb_entries_off);
        e.add_rr3(a2, a2, a1);                              // entry pointer

        e.load_host(t0, a2, offsetof(va_table::entry, valid), 4);      // lbu
        tlb_branches[tlb_count++] = e.branch_eq(t0, 0);
        e.load_host(t0, a2, offsetof(va_table::entry, vpn), 3);        // ld
        tlb_branches[tlb_count++] = e.branch_ne(t0, a0);
        e.load_host(t0, a2, offsetof(va_table::entry, context_id), 3); // ld
        tlb_branches[tlb_count++] = e.branch_ne(t0, t2);
        e.load_host(t0, a2, offsetof(va_table::entry, version), 3);    // ld
        tlb_branches[tlb_count++] = e.branch_ne(t0, t1);
        e.load_host(t0, a2, offsetof(va_table::entry, permissions), 4); // lbu
        e.and_imm(t0, t0, static_cast<std::int32_t>(required));
        e.load_imm(t1, required);
        tlb_branches[tlb_count++] = e.branch_ne(t0, t1);
        e.load_host(t0, a2, offsetof(va_table::entry, host_page), 3);  // ld
        tlb_branches[tlb_count++] = e.branch_eq(t0, 0);

        e.load_imm(t1, 4095);
        e.and_rr3(t1, a5, t1);                              // page offset
        e.add_rr3(a3, t0, t1);                              // host address
        e.load_host(a4, a2, offsetof(va_table::entry, ppn), 3);
        e.shift_left_imm(a4, a4, 12);
        e.or_rr3(a4, a4, t1);                               // store_pa candidate

        std::size_t skip_bail = 0;
        if (is_load) {
            e.load_host(a4, a3, 0, in.funct3);
            e.store_guest(in.rd, a4);
            e.retire();
            // The bail blocks below must not be reachable by fallthrough.
            skip_bail = e.emit_jal(0);
        } else {
            e.load_guest(a0, in.rs2);
            e.store_host(a0, a3, 0, in.funct3);
            e.store_context(store_pa_off, a4);
            e.load_imm(t0, width);
            e.store_context(store_len_off, t0);
            e.retire();
            const std::uint64_t length = in.length != 0 ? in.length : 4;
            e.exit_with_reason(va_base_off, pc_off, retired_off, reason_off,
                               cvm2::jit::exit_store_retired,
                               e.guest_offset() + length);
        }

        const std::size_t tlb_exit = e.size();
        e.exit_with_reason(va_base_off, pc_off, retired_off, reason_off,
                           cvm2::jit::exit_tlb_miss, e.guest_offset());
        const std::size_t boundary_exit = e.size();
        e.exit_with_reason(va_base_off, pc_off, retired_off, reason_off,
                           cvm2::jit::exit_access_boundary, e.guest_offset());

        for (unsigned i = 0; i < tlb_count; ++i) e.patch_branch(tlb_branches[i], tlb_exit);
        for (unsigned i = 0; i < boundary_count; ++i)
            e.patch_branch(boundary_branches[i], boundary_exit);
        if (is_load) e.patch_jal(skip_bail, e.size());
        return true;
    }
} // namespace cvm2::jit::riscv::translate
