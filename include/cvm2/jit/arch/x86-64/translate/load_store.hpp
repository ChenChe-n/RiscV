#pragma once

/// RV64I load/store translation through the JIT TLB fast path (x86-64).
///
/// Register plan inside this file (all caller-saved or prologue-preserved
/// scratch; the fixed registers 12..15 are never written):
///   0=RAX effective address, then the loaded value
///   1=RCX mask/operand temporary, finally the host data address
///   2=RDX TLB index, then the byte offset, then the page offset / store PA
///   3=RBX stored guest value
///   6=RSI pointer to the va_table::entry
///
/// Before touching host memory the sequence checks, in order:
///   a) natural alignment of EA (size > 1),
///   b) (EA & 0xfff) + size > 4096 (crosses a 4K page),
///   c) TLB entry found by (EA >> 12) & (ctx->tlb_count - 1), then valid,
///      vpn, version, permissions, host_page != nullptr.
/// Any failure jumps to a local inline exit that leaves the instruction
/// unretired with ctx->guest_pc pointing at the instruction itself. A
/// successful load continues in the block. A successful store retires once
/// and then either continues in the block (when page_code_flags proves the
/// store's physical page holds no translated code, clearing store_len) or
/// records store_pa/store_len and immediately exits with exit_store_retired.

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
        constexpr unsigned r_val = 3;   // RBX
        constexpr unsigned r_scratch = 7; // RDI (prologue-preserved scratch)
        constexpr unsigned r_entry = 6; // RSI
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
        constexpr std::int32_t entry_stride =
            static_cast<std::int32_t>(sizeof(va_table::entry));

        // Forward branches are emitted with rel32 placeholders; their targets
        // are the inline exit tails emitted after the fast path below.
        std::size_t boundary_patch[2]{};
        unsigned boundary_patches = 0;
        std::size_t tlb_patch[6]{};
        unsigned tlb_patches = 0;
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
            e.test_imm(r_ea, static_cast<std::int32_t>(width - 1));
            boundary_patch[boundary_patches++] = e.jcc_placeholder(0x85); // jne
        }

        // (b) Page cross: (EA & 0xfff) > 4096 - width.
        e.mov_rr(r_idx, r_ea);
        e.and_imm(r_idx, 0xfff);
        e.cmp_imm(r_idx, static_cast<std::int32_t>(4096 - width));
        boundary_patch[boundary_patches++] = e.jcc_placeholder(0x87); // ja

        // (c) TLB lookup: entry = ctx->tlb_entries[(EA >> 12) & (count - 1)].
        e.mov_rr(r_idx, r_ea);
        e.shr_imm(r_idx, 12); // vpn
        e.load_mem64(r_tmp, ctx, off_count);
        e.test_rr(r_tmp, r_tmp);
        tlb_patch[tlb_patches++] = e.jcc_placeholder(0x84); // jz: empty table
        e.add_imm(r_tmp, -1); // mask = tlb_count - 1
        e.and_rr(r_idx, r_tmp);
        e.imul_imm(r_idx, r_idx, entry_stride); // byte offset of the entry
        e.load_mem64(r_entry, ctx, off_entries);
        e.add_rr(r_entry, r_idx);

        // e.valid != 0
        e.load_mem8_zx(r_tmp, r_entry, off_valid);
        e.test_rr(r_tmp, r_tmp);
        tlb_patch[tlb_patches++] = e.jcc_placeholder(0x84); // jz

        // e.vpn == EA >> 12
        e.mov_rr(r_idx, r_ea);
        e.shr_imm(r_idx, 12);
        e.load_mem64(r_tmp, r_entry, off_vpn);
        e.cmp_rr(r_tmp, r_idx);
        tlb_patch[tlb_patches++] = e.jcc_placeholder(0x85); // jne

        // e.version == ctx->tlb_version
        e.load_mem64(r_tmp, r_entry, off_e_version);
        e.load_mem64(r_idx, ctx, off_version);
        e.cmp_rr(r_tmp, r_idx);
        tlb_patch[tlb_patches++] = e.jcc_placeholder(0x85); // jne

        // (e.permissions & required) == required
        e.load_mem8_zx(r_tmp, r_entry, off_permissions);
        e.and_imm(r_tmp, static_cast<std::int32_t>(required_perm));
        e.cmp_imm(r_tmp, static_cast<std::int32_t>(required_perm));
        tlb_patch[tlb_patches++] = e.jcc_placeholder(0x85); // jne

        // e.host_page != nullptr
        e.load_mem64(r_tmp, r_entry, off_host_page);
        e.test_rr(r_tmp, r_tmp);
        tlb_patch[tlb_patches++] = e.jcc_placeholder(0x84); // jz

        // Host address = e.host_page + (EA & 0xfff); left in RCX.
        e.mov_rr(r_idx, r_ea);
        e.and_imm(r_idx, 0xfff);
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

            // ppn of the store's physical page (entry.ppn is a page number).
            e.load_mem64(r_idx, r_entry, off_ppn);
            // Page offset kept in RDI for store_pa on the exit path.
            e.mov_rr(r_scratch, r_ea);
            e.and_imm(r_scratch, 0xfff);

            // Continue only when flags != nullptr, ppn < flag_count and
            // flags[ppn] == 0; otherwise fall through to the exit path.
            e.load_mem64(r_val, ctx, off_page_flags);
            e.test_rr(r_val, r_val);
            store_patch[store_patches++] = e.jcc_placeholder(0x84); // jz: no flags
            e.load_mem64(r_tmp, ctx, off_page_flag_count);
            e.cmp_rr(r_idx, r_tmp);
            store_patch[store_patches++] = e.jcc_placeholder(0x83); // jae: out of range
            e.load8_zx_indexed(r_ea, r_val, r_idx); // flags[ppn], bounds checked above
            e.test_rr(r_ea, r_ea);
            store_patch[store_patches++] = e.jcc_placeholder(0x85); // jnz: page has code
            // Data-only page: leave store_len = 0 and skip all inline exit tails.
            e.xor_rr(r_tmp, r_tmp);
            e.store_mem(ctx, off_store_len, r_tmp, 8);
            store_continue_jump = e.jmp_placeholder();

            // Conservative exit path: the stored page may carry translated code.
            const std::size_t store_exit = e.size();
            for (unsigned i = 0; i < store_patches; ++i)
                e.patch_rel32(store_patch[i], store_exit);
            // ctx->store_pa = (e.ppn << 12) | (EA & 0xfff)
            e.shl_imm(r_idx, 12);
            e.or_rr(r_idx, r_scratch);
            e.store_mem(ctx, off_store_pa, r_idx, 8);
            e.load_imm(r_tmp, static_cast<std::uint64_t>(width));
            e.store_mem(ctx, off_store_len, r_tmp, 8);
        }

        const std::uint64_t current = e.current_guest_offset();
        const std::uint64_t next = current + (in.length != 0 ? in.length : 4);

        // Conservative store exit path falls through into its own exit tail.
        if (is_store) {
            e.exit_now(off_va_base, off_guest_pc, off_retired, off_exit_reason,
                       current, next - current, cvm2::jit::exit_store_retired);
        }
        {
            const std::size_t at = e.size();
            e.exit_now(off_va_base, off_guest_pc, off_retired, off_exit_reason,
                       current, 0, cvm2::jit::exit_access_boundary);
            for (unsigned i = 0; i < boundary_patches; ++i)
                e.patch_rel32(boundary_patch[i], at);
        }
        {
            const std::size_t at = e.size();
            e.exit_now(off_va_base, off_guest_pc, off_retired, off_exit_reason,
                       current, 0, cvm2::jit::exit_tlb_miss);
            for (unsigned i = 0; i < tlb_patches; ++i)
                e.patch_rel32(tlb_patch[i], at);
        }
        if (!is_store)
            e.patch_rel32(jump_done, e.size());
        else
            e.patch_rel32(store_continue_jump, e.size());
        return true;
    }

} // namespace cvm2::jit::x86_64::translate
