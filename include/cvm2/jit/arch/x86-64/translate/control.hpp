#pragma once

#include <cstdint>
#include <vector>

#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/control/context.hpp"
#include "cvm2/jit/control/link_layout.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::x86_64::translate {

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
        if ((in.op == guest_op::jal || in.op == guest_op::jalr) && in.funct3 != 0)
            return false;

        constexpr bool kAllControlTableJump = false;
        const bool use_jump_table = in.op == guest_op::jalr ||
            (kAllControlTableJump && (in.op == guest_op::branch || in.op == guest_op::jal));

        const auto& c = e.native_link_ctx();
        constexpr unsigned rax = 0, rcx = 1, rdx = 2, r10 = 10, r11 = 11;
        e.load_mem64(r10, 13, c.va_page_base);
        e.add_imm(r10, static_cast<std::int32_t>(e.current_guest_offset()));
        std::vector<std::size_t> slot_jumps;
        std::vector<std::size_t> misaligned_jumps;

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
            misaligned_jumps.push_back(e.jcc_placeholder(0x85));
        };

        if (in.op == guest_op::branch) {
            e.load_guest(rax, in.rs1);
            if (in.length == 2) e.xor_rr(rcx, rcx);
            else e.load_guest(rcx, in.rs2);
            e.cmp_rr(rax, rcx);
            const std::uint8_t cc[] = {0x84, 0x85, 0, 0, 0x8c, 0x8d, 0x82, 0x83};
            const auto taken = e.jcc_placeholder(cc[in.funct3]);

            // Fall-through slot is index 1; branch target slot is index 0.
            e.mov_rr(r11, r10);
            e.add_imm(r11, in.length);
            e.retire();
            slot_jumps.push_back(e.jmp_placeholder());

            const auto taken_label = e.offset();
            e.patch_rel32(taken, taken_label);
            emit_target(in.imm, r11);
            emit_alignment_check(r11);
            e.retire();
            slot_jumps.push_back(e.jmp_placeholder());
            // Paths were emitted fall-through then taken; reorder their fixup mapping.
            // slot_jumps[0] -> slot 1, slot_jumps[1] -> slot 0.
        } else if (in.op == guest_op::jal) {
            emit_target(in.imm, r11);
            emit_alignment_check(r11);
            e.mov_rr(rax, r10);
            e.add_imm(rax, in.length);
            e.store_guest(in.rd, rax);
            e.retire();
            slot_jumps.push_back(e.jmp_placeholder());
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
            slot_jumps.push_back(e.jmp_placeholder());
        }

        if (use_jump_table) {
            const auto table_stub_start = e.offset();
            std::vector<std::size_t> miss_jumps;
            std::vector<std::size_t> budget_jumps;
            e.mov_rr(rdx, r11);
            e.shr_imm(rdx, 1);
            e.and_imm(rdx, static_cast<std::int32_t>(cvm2::jit::jump_table_size - 1));
            e.shl_imm(rdx, 5);
            e.load_mem64(rcx, 13, offsetof(jit_run_context, jump_table));
            e.lea_base_index(rcx, rcx, rdx);
            e.cmp_mem64_reg(rcx, offsetof(jump_table_entry, key_va), r11);
            miss_jumps.push_back(e.jcc_placeholder(0x85));
            e.load_mem64(rax, rcx, offsetof(jump_table_entry, code_rx_base));
            e.test_rr(rax, rax);
            miss_jumps.push_back(e.jcc_placeholder(0x84));
            e.load_mem64(rdx, rcx, offsetof(jump_table_entry, link_version));
            e.cmp_mem64_reg(rax, cvm2::jit::block_version_header_off, rdx);
            miss_jumps.push_back(e.jcc_placeholder(0x85));
            e.mov_rr(rdx, r11);
            e.and_imm(rdx, -4096);
            e.store_mem(13, c.va_page_base, rdx, 8);
            e.cmp_mem64_reg(13, c.stop_pc, r11);
            budget_jumps.push_back(e.jcc_placeholder(0x84));
            e.cmp_imm(15, static_cast<std::int32_t>(cvm2::jit::chain_budget_instructions));
            budget_jumps.push_back(e.jcc_placeholder(0x83));
            e.load_mem64(rax, rcx, offsetof(jump_table_entry, target_host));
            e.jmp_reg(rax);

            const auto budget = e.offset();
            for (auto p : budget_jumps) e.patch_rel32(p, budget);
            e.store_mem(13, c.guest_pc, r11, 8);
            e.set_exit_reason(c.exit_reason, cvm2::jit::exit_chain_budget);
            e.store_mem(13, c.retired, 15, 8);
            const auto to_ep1 = e.jmp_placeholder();
            const auto miss = e.offset();
            for (auto p : miss_jumps) e.patch_rel32(p, miss);
            e.store_mem(13, c.guest_pc, r11, 8);
            e.store_mem(13, c.indirect_target_va, r11, 8);
            e.set_exit_reason(c.exit_reason, cvm2::jit::exit_jump_table_miss);
            e.store_mem(13, c.retired, 15, 8);
            const auto to_ep2 = e.jmp_placeholder();
            const auto epilogue = e.offset();
            e.patch_rel32(to_ep1, epilogue);
            e.patch_rel32(to_ep2, epilogue);
            e.exit_epilogue();
            for (auto p : slot_jumps) e.patch_rel32(p, table_stub_start);
        } else {
        const unsigned slot_count = in.op == guest_op::branch ? 2u : 1u;
        std::size_t slot_offsets[2]{};
        for (unsigned slot = 0; slot < slot_count; ++slot) {
            slot_offsets[slot] = e.offset();
            cvm2::jit::native_link_site site{};
            site.seq_off = e.offset();
            site.patch_target_va_off = e.movabs_imm64(rax, 0);
            e.cmp_rr(rax, r11);
            std::vector<std::size_t> fail_jumps{e.jcc_placeholder(0x85)};
            site.patch_target_base_off = e.movabs_imm64(rax, 0);
            e.test_rr(rax, rax);
            fail_jumps.push_back(e.jcc_placeholder(0x84));
            site.patch_version_off = e.movabs_imm64(rcx, 0);
            e.cmp_mem64_reg(rax, cvm2::jit::block_version_header_off, rcx);
            fail_jumps.push_back(e.jcc_placeholder(0x85));

            e.mov_rr(rdx, r11);
            e.and_imm(rdx, -4096);
            e.store_mem(13, c.va_page_base, rdx, 8);
            e.cmp_mem64_reg(13, c.stop_pc, r11);
            std::vector<std::size_t> budget_jumps{e.jcc_placeholder(0x84)};
            e.cmp_imm(15, static_cast<std::int32_t>(cvm2::jit::chain_budget_instructions));
            budget_jumps.push_back(e.jcc_placeholder(0x83));
            site.patch_target_host_off = e.movabs_imm64(rax, 0);
            e.jmp_reg(rax);

            const auto budget = e.offset();
            e.store_mem(13, c.guest_pc, r11, 8);
            e.set_exit_reason(c.exit_reason, cvm2::jit::exit_chain_budget);
            e.store_mem(13, c.retired, 15, 8);
            const auto budget_to_epilogue = e.jmp_placeholder();
            const auto fail = e.offset();
            for (auto p : fail_jumps) e.patch_rel32(p, fail);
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
            for (auto p : budget_jumps) e.patch_rel32(p, budget);
            e.patch_rel32(budget_to_epilogue, epilogue);
            e.patch_rel32(fail_to_epilogue, epilogue);
            e.exit_epilogue();
            e.record_native_link_site(site);
        }
        if (in.op == guest_op::branch) {
            e.patch_rel32(slot_jumps[0], slot_offsets[1]);
            e.patch_rel32(slot_jumps[1], slot_offsets[0]);
        } else {
            e.patch_rel32(slot_jumps[0], slot_offsets[0]);
        }
        }
        if (!misaligned_jumps.empty()) {
            const auto bail = e.offset();
            e.set_exit_reason(c.exit_reason, cvm2::jit::exit_access_boundary);
            e.store_mem(13, c.retired, 15, 8);
            e.store_mem(13, c.guest_pc, r10, 8);
            e.exit_epilogue();
            for (auto p : misaligned_jumps) e.patch_rel32(p, bail);
        }
        return true;
    }

} // namespace cvm2::jit::x86_64::translate
