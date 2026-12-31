#pragma once

#include <cstdint>
#include <array>
#include <vector>

#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/control/context.hpp"
#include "cvm2/jit/control/link_layout.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::x86_64::translate {

    inline constexpr unsigned jalr_cache_entries = 3;

    inline bool control(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        if ((in.length != 2 && in.length != 4) ||
            (in.op != guest_op::branch && in.op != guest_op::jal && in.op != guest_op::jalr))
            return false;
        if (in.op == guest_op::branch &&
            !((in.funct3 <= 1) || (in.funct3 >= 4 && in.funct3 <= 7)))
            return false;
        if (in.op == guest_op::branch && in.length == 2 &&
            (in.funct3 > 1 || in.rs2 != 0))
            return false;
        // Bits 14:12 of JAL are immediate[14:12], not a function selector.
        // Only JALR has a mandatory funct3 field (must be zero).
        if (in.op == guest_op::jalr && in.funct3 != 0)
            return false;

        const auto& c = e.native_link_ctx();
        constexpr unsigned rax = 0, rcx = 1, rdx = 2, r10 = 10, r11 = 11;
        e.load_mem64(r10, 13, c.va_page_base);
        e.add_imm(r10, static_cast<std::int32_t>(e.current_guest_offset()));
        std::array<std::size_t, 2> slot_jumps{};
        std::size_t slot_jump_count = 0;
        std::array<std::size_t, 2> misaligned_jumps{};
        std::size_t misaligned_jump_count = 0;

        auto emit_target = [&](std::int64_t imm, unsigned dst) {
            e.mov_rr(dst, r10);
            if (imm >= INT32_MIN && imm <= INT32_MAX) {
                e.add_imm(dst, static_cast<std::int32_t>(imm));
            } else {
                e.load_imm(rcx, static_cast<std::uint64_t>(imm));
                e.add_rr(dst, rcx);
            }
        };
        auto emit_alignment_check = [&](unsigned target) {
            e.load_mem64(rdx, 13, c.jalr_align_mask);
            e.test_rr(target, rdx);
            misaligned_jumps[misaligned_jump_count++] = e.jcc_placeholder(0x85);
        };

        if (in.op == guest_op::branch) {
            e.load_guest(rax, in.rs1);
            if (in.length == 2) e.test_rr(rax, rax);
            else if (!e.cmp_guest_mem(rax, in.rs2)) {
                e.load_guest(rcx, in.rs2);
                e.cmp_rr(rax, rcx);
            }
            const std::uint8_t cc[] = {0x84, 0x85, 0, 0, 0x8c, 0x8d, 0x82, 0x83};
            const auto taken = e.jcc_placeholder(cc[in.funct3]);

            // Fall-through slot is index 1; branch target slot is index 0.
            e.mov_rr(r11, r10);
            e.add_imm(r11, in.length);
            e.retire();
            slot_jumps[slot_jump_count++] = e.jmp_placeholder();

            const auto taken_label = e.offset();
            e.patch_rel32(taken, taken_label);
            emit_target(in.imm, r11);
            emit_alignment_check(r11);
            e.retire();
            slot_jumps[slot_jump_count++] = e.jmp_placeholder();
            // Paths were emitted fall-through then taken; reorder their fixup mapping.
            // slot_jumps[0] -> slot 1, slot_jumps[1] -> slot 0.
        } else if (in.op == guest_op::jal) {
            emit_target(in.imm, r11);
            emit_alignment_check(r11);
            e.mov_rr(rax, r10);
            e.add_imm(rax, in.length);
            e.store_guest(in.rd, rax);
            e.retire();
            slot_jumps[slot_jump_count++] = e.jmp_placeholder();
        } else {
            // Read rs1 before writing rd; rd may alias rs1.
            e.load_guest(r11, in.rs1);
            if (in.imm >= INT32_MIN && in.imm <= INT32_MAX) {
                e.add_imm(r11, static_cast<std::int32_t>(in.imm));
            } else {
                e.load_imm(rcx, static_cast<std::uint64_t>(in.imm));
                e.add_rr(r11, rcx);
            }
            e.and_imm(r11, -2);
            e.load_mem64(r10, 13, c.va_page_base);
            e.add_imm(r10, static_cast<std::int32_t>(e.current_guest_offset()));
            emit_alignment_check(r11);
            e.mov_rr(rax, r10);
            e.add_imm(rax, in.length);
            e.store_guest(in.rd, rax);
            e.retire();
            slot_jumps[slot_jump_count++] = e.jmp_placeholder();
        }

        const unsigned slot_count = in.op == guest_op::branch ? 2u : 1u;
        std::size_t slot_offsets[2]{};
        for (unsigned slot = 0; slot < slot_count; ++slot) {
            const unsigned cache_entries = in.op == guest_op::jalr
                ? jalr_cache_entries : 1u;
            const bool cache_enabled = cache_entries != 0;
            slot_offsets[slot] = e.offset();
            cvm2::jit::native_link_site site{};
            site.seq_off = e.offset();
            site.patch_target_va_off = e.movabs_imm64(rax, 0);
            e.cmp_rr(rax, r11);
            std::array<std::size_t, 5> fail_jumps{};
            std::size_t fail_jump_count = 0;
            std::size_t va_mismatch = 0;
            std::size_t probe_at = 0;
            if (cache_enabled)
                va_mismatch = e.jcc_placeholder(0x85); // rel32: probe lies past the tail
            else
                fail_jumps[fail_jump_count++] = e.jcc8_placeholder(0x85);
            site.patch_target_base_off = e.movabs_imm64(rax, 0);
            e.test_rr(rax, rax);
            fail_jumps[fail_jump_count++] = cache_enabled ? e.jcc_placeholder(0x84)
                                                           : e.jcc8_placeholder(0x84);
            site.patch_context_id_off = e.movabs_imm64(rcx, 0);
            e.cmp_mem64_reg(13, c.context_id, rcx);
            fail_jumps[fail_jump_count++] = cache_enabled ? e.jcc_placeholder(0x85)
                                                           : e.jcc8_placeholder(0x85);
            site.patch_mapping_epoch_off = e.movabs_imm64(rcx, 0);
            e.cmp_mem64_reg(13, c.tlb_version, rcx);
            fail_jumps[fail_jump_count++] = cache_enabled ? e.jcc_placeholder(0x85)
                                                           : e.jcc8_placeholder(0x85);
            site.patch_version_off = e.movabs_imm64(rcx, 0);
            e.cmp_mem64_reg(rax, cvm2::jit::block_version_header_off, rcx);
            fail_jumps[fail_jump_count++] = cache_enabled ? e.jcc_placeholder(0x85)
                                                           : e.jcc8_placeholder(0x85);

            site.patch_target_host_off = e.movabs_imm64(r10, 0);
            const auto tail_at = e.offset();
            e.mov_rr(rdx, r11);
            e.and_imm(rdx, -4096);
            e.store_mem(13, c.va_page_base, rdx, 8);
            e.cmp_mem64_reg(13, c.stop_pc, r11);
            std::array<std::size_t, 2> budget_jumps{};
            std::size_t budget_jump_count = 0;
            budget_jumps[budget_jump_count++] = cache_enabled ? e.jcc_placeholder(0x84)
                                                               : e.jcc8_placeholder(0x84);
            e.cmp_imm(15, static_cast<std::int32_t>(cvm2::jit::chain_budget_instructions));
            budget_jumps[budget_jump_count++] = cache_enabled ? e.jcc_placeholder(0x83)
                                                               : e.jcc8_placeholder(0x83);
            e.jmp_reg(r10);

            std::size_t probe_fail = 0;
            if (cache_enabled) {
                probe_at = e.offset();
                e.patch_rel32(va_mismatch, probe_at);
                const auto lea_disp = e.lea_rip_placeholder(8);
                e.load_imm(9, cache_entries);
                const auto loop_at = e.offset();
                e.load_mem64(rax, 8, 0);
                e.cmp_rr(rax, r11);
                const auto s1 = e.jcc_placeholder(0x85);
                e.load_mem64(rax, 8, 8);
                e.test_rr(rax, rax);
                const auto s2 = e.jcc_placeholder(0x84);
                e.load_mem64(rcx, 8, 16);
                e.cmp_mem64_reg(rax, cvm2::jit::block_version_header_off, rcx);
                const auto s3 = e.jcc_placeholder(0x85);
                e.load_mem64(rcx, 8, 32);
                e.cmp_mem64_reg(13, c.context_id, rcx);
                const auto s_ctx = e.jcc_placeholder(0x85);
                e.load_mem64(rcx, 8, 40);
                e.cmp_mem64_reg(13, c.tlb_version, rcx);
                const auto s4 = e.jcc_placeholder(0x85);
                e.load_mem64(r10, 8, 24);
                e.jmp_rel32_to(tail_at);
                const auto next_at = e.offset();
                e.patch_rel32(s1, next_at);
                e.patch_rel32(s2, next_at);
                e.patch_rel32(s3, next_at);
                e.patch_rel32(s_ctx, next_at);
                e.patch_rel32(s4, next_at);
                e.add_imm(8, static_cast<std::int32_t>(cvm2::jit::native_link_cache_entry_bytes));
                e.dec64(9);
                const auto loop_back = e.jcc_placeholder(0x85);
                e.patch_rel32(loop_back, loop_at);
                probe_fail = e.jmp_placeholder();
                const std::uint8_t padding[8]{};
                const auto aligned = (e.offset() + 7u) & ~std::size_t{7u};
                e.append_bytes(padding, aligned - e.offset());
                const std::vector<std::uint8_t> table(
                    std::size_t(cache_entries) * cvm2::jit::native_link_cache_entry_bytes);
                site.cache_table_off = e.offset();
                site.cache_entries = cache_entries;
                e.append_bytes(table.data(), table.size());
                e.patch_rip32(lea_disp, site.cache_table_off);
            }

            const auto budget = e.offset();
            e.store_mem(13, c.guest_pc, r11, 8);
            e.set_exit_reason(c.exit_reason, cvm2::jit::exit_chain_budget);
            e.store_mem(13, c.retired, 15, 8);
            const auto budget_to_epilogue = e.jmp_placeholder();
            const auto fail = e.offset();
            for (std::size_t i = 0; i < fail_jump_count; ++i) {
                const auto p = fail_jumps[i];
                if (cache_enabled) e.patch_rel32(p, probe_at);
                else e.patch_rel8(p, fail);
            }
            e.load_imm(rax, e.native_link_src_pa());
            e.store_mem(13, c.link_src_pa, rax, 8);
            e.load_imm(rax, e.native_link_block_id());
            e.store_mem(13, c.link_block_id, rax, 8);
            e.load_imm(rax, slot);
            e.store_mem(13, c.link_slot_id, rax, 8);
            e.set_exit_reason(c.exit_reason, cvm2::jit::exit_link_miss);
            e.store_mem(13, c.retired, 15, 8);
            e.store_mem(13, c.guest_pc, r11, 8);
            e.store_mem(13, c.indirect_target_va, r11, 8);
            const auto fail_to_epilogue = e.jmp_placeholder();
            const auto epilogue = e.offset();
            for (std::size_t i = 0; i < budget_jump_count; ++i) {
                const auto p = budget_jumps[i];
                if (cache_enabled) e.patch_rel32(p, budget);
                else e.patch_rel8(p, budget);
            }
            e.patch_rel32(budget_to_epilogue, epilogue);
            e.patch_rel32(fail_to_epilogue, epilogue);
            if (cache_enabled) e.patch_rel32(probe_fail, fail);
            e.exit_epilogue();
            e.record_native_link_site(site);
        }
        if (in.op == guest_op::branch) {
            e.patch_rel32(slot_jumps[0], slot_offsets[1]);
            e.patch_rel32(slot_jumps[1], slot_offsets[0]);
        } else {
            e.patch_rel32(slot_jumps[0], slot_offsets[0]);
        }
        if (misaligned_jump_count != 0) {
            const auto bail = e.offset();
            e.set_exit_reason(c.exit_reason, cvm2::jit::exit_access_boundary);
            e.store_mem(13, c.retired, 15, 8);
            e.store_mem(13, c.guest_pc, r10, 8);
            e.exit_epilogue();
            for (std::size_t i = 0; i < misaligned_jump_count; ++i)
                e.patch_rel32(misaligned_jumps[i], bail);
        }
        return true;
    }

} // namespace cvm2::jit::x86_64::translate
