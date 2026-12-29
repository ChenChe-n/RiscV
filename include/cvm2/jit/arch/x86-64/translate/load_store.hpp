#pragma once

/// RV64I load/store translation through the JIT TLB fast path (x86-64).
///
/// Register plan inside this file (all caller-clobbered
/// scratch; the fixed registers 12..15 are never written):
///   0=RAX effective address, then the loaded value
///   1=RCX mask/operand temporary, finally the host data address
///   2=RDX TLB index, then the byte offset, then the page offset / store PA
///   8=R8 stored guest value
///   9=R9 pointer to the va_table::entry
///   10=R10 page-offset scratch for store exits
///
/// Before touching host memory the sequence checks natural alignment (size > 1)
/// and a matching TLB entry. A naturally aligned access no wider than eight
/// bytes cannot cross a 4K page because 4096 is divisible by every width.
/// Alignment failures exit without retiring. A TLB miss calls a cold refill
/// helper and retries this instruction when it resolves direct RAM; unresolved,
/// permission-denied, and MMIO accesses exit for precise interpreter handling.
/// A successful load continues in the block. A successful store retires once
/// and either continues in the block (when page_code_flags proves the store's
/// physical page holds no translated code) or records store_pa/store_len and
/// exits with exit_store_retired.

#include <cstddef>
#include <cstdint>

#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/control/context.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"
#include "cvm2/jit/memory/va_table.hpp"

namespace cvm2::jit::x86_64::translate {

    inline bool load_store(emitter& e,
                           const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        using cvm2::jit::va_table;

        // RV64I loads/stores are 4 bytes; their RV64C integer counterparts are
        // 2 bytes and carry the same normalized funct3/rd/rs1/rs2/imm fields.
        if (in.length != 2 && in.length != 4)
            return false;

        unsigned width = 0;
        unsigned required_perm = 0;
        bool is_store = false;
        if (in.op == guest_op::load) {
            switch (in.funct3) {
            case 0: width = 1; break; // LB
            case 1: width = 2; break; // LH
            case 2: width = 4; break; // LW
            case 3: width = 8; break; // LD
            case 4: width = 1; break; // LBU
            case 5: width = 2; break; // LHU
            case 6: width = 4; break; // LWU
            default: return false;
            }
            required_perm = va_table::read;
        } else if (in.op == guest_op::store) {
            if (in.funct3 > 3)
                return false;
            width = 1u << in.funct3; // SB/SH/SW/SD = 1/2/4/8
            required_perm = va_table::write;
            is_store = true;
        } else {
            return false;
        }

        constexpr unsigned r_ea = 0;    // RAX
        constexpr unsigned r_tmp = 1;   // RCX
        constexpr unsigned r_idx = 2;   // RDX
        constexpr unsigned r_val = 8;   // R8
        constexpr unsigned r_scratch = 10; // R10
        constexpr unsigned r_entry = 9; // R9
        constexpr unsigned ctx = abi_traits::context;

        constexpr std::size_t off_va_base = offsetof(jit_run_context, va_page_base);
        constexpr std::size_t off_guest_pc = offsetof(jit_run_context, guest_pc);
        constexpr std::size_t off_retired = offsetof(jit_run_context, retired);
        constexpr std::size_t off_exit_reason = offsetof(jit_run_context, exit_reason);
        constexpr std::size_t off_entries = offsetof(jit_run_context, tlb_entries);
        constexpr std::size_t off_count = offsetof(jit_run_context, tlb_count);
        constexpr std::size_t off_version = offsetof(jit_run_context, tlb_version);
        constexpr std::size_t off_store_pa = offsetof(jit_run_context, store_pa);
        constexpr std::size_t off_store_len = offsetof(jit_run_context, store_len);
        constexpr std::size_t off_page_flags = offsetof(jit_run_context, page_code_flags);
        constexpr std::size_t off_page_flag_count =
            offsetof(jit_run_context, page_code_flag_count);
        constexpr std::size_t off_vpn = offsetof(va_table::entry, vpn);
        constexpr std::size_t off_ppn = offsetof(va_table::entry, ppn);
        constexpr std::size_t off_e_version = offsetof(va_table::entry, version);
        constexpr std::size_t off_host_page = offsetof(va_table::entry, host_page);
        constexpr std::size_t off_permissions = offsetof(va_table::entry, permissions);
        constexpr std::size_t off_valid = offsetof(va_table::entry, valid);
        static_assert(off_valid == off_permissions + 1,
                      "TLB valid byte must immediately follow permissions");
        constexpr std::int32_t entry_stride =
            static_cast<std::int32_t>(sizeof(va_table::entry));

        // Forward branches are emitted with rel32 placeholders; their targets
        // are the inline exit tails emitted after the fast path below.
        std::size_t boundary_patch[2]{};
        unsigned boundary_patches = 0;
        std::size_t tlb_patch[5]{};
        unsigned tlb_patches = 0;
        const std::size_t instruction_start = e.size();
        std::size_t jump_done = 0;
        std::size_t store_patch[3]{};
        unsigned store_patches = 0;
        std::size_t store_continue_jump = 0;

        // EA = x[rs1] + imm (64-bit wrap; imm is already sign-extended).
        e.load_guest(r_ea, in.rs1);
        if (in.imm != 0) {
            e.load_imm(r_tmp, static_cast<std::uint64_t>(in.imm));
            e.add_rr(r_ea, r_tmp);
        }

        // (a) Natural alignment: (EA & (width - 1)) != 0.
        if (width > 1) {
            e.test_al_imm8(static_cast<std::uint8_t>(width - 1));
            boundary_patch[boundary_patches++] = e.jcc_placeholder(0x85); // jne
        }

        // Keep the page offset and VPN live separately for the lookup and host EA.
        e.mov32_rr(r_idx, r_ea);
        e.and32_imm(r_idx, 0xfff); // page offset, retained through loads/stores
        e.shr_imm(r_ea, 12);       // VPN, retained for the exact-entry check

        // TLB lookup: entry = ctx->tlb_entries[(vpn) & (count - 1)].
        e.load_mem64(r_tmp, ctx, off_count);
        e.test_rr(r_tmp, r_tmp);
        tlb_patch[tlb_patches] = e.jcc_placeholder(0x84); // jz: empty table
        ++tlb_patches;
        e.dec64(r_tmp); // mask = tlb_count - 1
        e.and_rr(r_tmp, r_ea);
        e.imul_imm(r_tmp, r_tmp, entry_stride); // byte offset of the entry
        e.load_mem64(r_entry, ctx, off_entries);
        e.lea_base_index(r_entry, r_entry, r_tmp);

        // permissions | (valid << 8): one 16-bit load and one exact check.
        const std::int32_t perm_valid_mask = 0x100 | static_cast<std::int32_t>(required_perm);
        e.load_mem16_zx(r_tmp, r_entry, off_permissions);
        e.and_imm(r_tmp, perm_valid_mask);
        e.cmp_imm(r_tmp, perm_valid_mask);
        tlb_patch[tlb_patches] = e.jcc_placeholder(0x85); // jne
        ++tlb_patches;

        // e.vpn == the already computed VPN.
        e.cmp_mem64_reg(r_entry, off_vpn, r_ea);
        tlb_patch[tlb_patches] = e.jcc_placeholder(0x85); // jne
        ++tlb_patches;

        // e.version == ctx->tlb_version
        e.load_mem64(r_scratch, ctx, off_version);
        e.cmp_mem64_reg(r_entry, off_e_version, r_scratch);
        tlb_patch[tlb_patches] = e.jcc_placeholder(0x85); // jne
        ++tlb_patches;

        // e.host_page != nullptr
        e.load_mem64(r_tmp, r_entry, off_host_page);
        e.test_rr(r_tmp, r_tmp);
        tlb_patch[tlb_patches] = e.jcc_placeholder(0x84); // jz
        ++tlb_patches;

        // Host address = e.host_page + the retained page offset; left in RCX.
        e.add_rr(r_tmp, r_idx);

        if (!is_store) {
            switch (in.funct3) {
            case 0: e.load_mem8_sx(r_ea, r_tmp, 0); break;  // LB
            case 1: e.load_mem16_sx(r_ea, r_tmp, 0); break; // LH
            case 2: e.load_mem32_sx(r_ea, r_tmp, 0); break; // LW
            case 3: e.load_mem64(r_ea, r_tmp, 0); break;    // LD
            case 4: e.load_mem8_zx(r_ea, r_tmp, 0); break;  // LBU
            case 5: e.load_mem16_zx(r_ea, r_tmp, 0); break; // LHU
            case 6: e.load_mem32(r_ea, r_tmp, 0); break;    // LWU
            default: return false;
            }
            e.store_guest(in.rd, r_ea); // ignores x0
            e.retire();
            jump_done = e.jmp_placeholder(); // skip the exit tails
        } else {
            e.load_guest(r_val, in.rs2);
            e.store_mem(r_tmp, 0, r_val, width);
            // Retire exactly once on both the continue and the conservative
            // exit path; everything below only selects the continuation.
            e.retire();

            // Keep ppn for store_pa and reuse the retained page offset in RDX.
            e.load_mem64(r_ea, r_entry, off_ppn);
            e.mov_rr(r_scratch, r_ea);

            // Continue only when flags != nullptr, ppn < flag_count and
            // flags[ppn] == 0; otherwise fall through to the exit path.
            e.load_mem64(r_val, ctx, off_page_flags);
            e.test_rr(r_val, r_val);
            store_patch[store_patches++] = e.jcc8_placeholder(0x84); // jz: no flags
            e.load_mem64(r_tmp, ctx, off_page_flag_count);
            e.cmp_rr(r_scratch, r_tmp);
            store_patch[store_patches++] = e.jcc8_placeholder(0x83); // jae: out of range
            e.load8_zx_indexed(r_ea, r_val, r_scratch); // flags[ppn], bounds checked above
            e.test_rr(r_ea, r_ea);
            store_patch[store_patches++] = e.jcc8_placeholder(0x85); // jnz: page has code
            // Data-only page: leave store_len = 0 and skip all inline exit tails.
            e.xor_rr(r_tmp, r_tmp);
            e.store_mem(ctx, off_store_len, r_tmp, 8);
            store_continue_jump = e.jmp_placeholder();

            // Conservative exit path: the stored page may carry translated code.
            const std::size_t store_exit = e.size();
            for (unsigned i = 0; i < store_patches; ++i)
                e.patch_rel8(store_patch[i], store_exit);
            // ctx->store_pa = (e.ppn << 12) | (EA & 0xfff)
            e.shl_imm(r_scratch, 12);
            e.or_rr(r_scratch, r_idx);
            e.store_mem(ctx, off_store_pa, r_scratch, 8);
            e.load_imm(r_tmp, static_cast<std::uint64_t>(width));
            e.store_mem(ctx, off_store_len, r_tmp, 8);
        }

        const std::uint64_t current = e.current_guest_offset();
        const std::uint64_t next = current + (in.length != 0 ? in.length : 4);
        std::size_t store_exit_jump = 0;
        std::size_t boundary_to_common = 0;

        // The conservative store has a distinct next-PC/reason, then shares the
        // final register restore with the non-retiring exits below.
        if (is_store) {
            e.exit_fields(off_va_base, off_guest_pc, off_retired, off_exit_reason,
                          next, cvm2::jit::exit_store_retired);
            store_exit_jump = e.jmp8_placeholder();
        }

        // Boundary and TLB misses differ only in exit_reason. Write that small
        // field at each stub and share the retired/PC stores and epilogue.
        if (boundary_patches != 0) {
            const std::size_t at = e.size();
            for (unsigned i = 0; i < boundary_patches; ++i)
                e.patch_rel32(boundary_patch[i], at);
            e.set_exit_reason(off_exit_reason, cvm2::jit::exit_access_boundary);
            boundary_to_common = e.jmp8_placeholder();
        }
        const std::size_t retry_at = e.size();
        for (unsigned i = 0; i < tlb_patches; ++i)
            e.patch_rel32(tlb_patch[i], retry_at);

        // Cold TLB refill helper. A successful direct RAM refill retries this
        // instruction from its beginning; all fast-path operands are reloaded.
        constexpr unsigned arg0 = abi_traits::context_arg;
        constexpr unsigned arg1 = native_abi == abi::windows ? 2u : 6u;
        constexpr unsigned arg2 = native_abi == abi::windows ? 8u : 2u;
        constexpr unsigned arg3 = native_abi == abi::windows ? 9u : 1u;
        constexpr unsigned fn_reg = 0;
        static_assert(arg0 != arg1 && arg0 != arg2 && arg0 != arg3 &&
                      arg1 != arg2 && arg1 != arg3 && arg2 != arg3);
        static_assert(arg0 != fn_reg && arg1 != fn_reg && arg2 != fn_reg && arg3 != fn_reg);
        e.load_guest(arg2, in.rs1);
        if (in.imm != 0) {
            e.load_imm(arg3, static_cast<std::uint64_t>(in.imm));
            e.add_rr(arg2, arg3);
        }
        e.load_imm(arg3, is_store ? 1 : 0);
        e.mov_rr(arg1, ctx);
        constexpr std::size_t off_retry_mem = offsetof(jit_run_context, tlb_retry_mem);
        constexpr std::size_t off_retry_fn = offsetof(jit_run_context, tlb_retry_fn);
        e.load_mem64(arg0, ctx, off_retry_mem);
        // Arguments are (self, context, EA, is_store).
        e.load_mem64(fn_reg, ctx, off_retry_fn);
        e.test_rr(fn_reg, fn_reg);
        const auto missing_helper = e.jcc_placeholder(0x84);
        constexpr int reservation = static_cast<int>(abi_traits::call_stack_reservation);
        e.adjust_stack(-reservation);
        e.call_reg(fn_reg);
        e.adjust_stack(reservation);
        e.test_rr(fn_reg, fn_reg);
        const auto retry_failed = e.jcc_placeholder(0x84);
        e.jmp_rel32_to(instruction_start);
        const std::size_t tlb_at = e.size();
        e.patch_rel32(missing_helper, tlb_at);
        e.patch_rel32(retry_failed, tlb_at);
        e.set_exit_reason(off_exit_reason, cvm2::jit::exit_tlb_miss);
        const std::size_t nonretiring_at = e.size();
        e.exit_position(off_va_base, off_guest_pc, off_retired, current);
        // Fall straight through into the shared register-restore epilogue.
        const std::size_t epilogue_at = e.size();
        e.exit_epilogue();

        if (is_store)
            e.patch_rel8(store_exit_jump, epilogue_at);
        if (boundary_patches != 0)
            e.patch_rel8(boundary_to_common, nonretiring_at);
        if (!is_store)
            e.patch_rel32(jump_done, e.size());
        else
            e.patch_rel32(store_continue_jump, e.size());
        return true;
    }

} // namespace cvm2::jit::x86_64::translate
