#pragma once

#include <cstddef>
#include <cstdint>
#include "cvm2/jit/arch/riscv/abi.hpp"
#include "cvm2/jit/arch/riscv/encoder.hpp"

namespace cvm2::jit::riscv {
    class emitter : protected encoder {
    public:
        using encoder::append_bytes;
        using encoder::bytes;
        using encoder::clear;
        using encoder::size;
        using encoder::take;

        void prologue(std::size_t x_offset, std::size_t tlb_offset) {
            // Save s0-s11: twelve registers, preserving 16-byte stack alignment.
            for (unsigned r = 8; r <= 9; ++r) save(r);
            for (unsigned r = 18; r <= 27; ++r) save(r);
            // Copy the run-context argument before any temporary use of a0.
            addi(abi_traits::context, abi_traits::context_arg, 0);
            ld(abi_traits::guest_x, abi_traits::context, x_offset);
            ld(abi_traits::tlb, abi_traits::context, tlb_offset);
            addi(abi_traits::retired, 0, 0);
        }
        // Entry used by the linear code-cache layout: the same prologue, then
        // an indirect jump to the runtime entry host address stored in
        // ctx->entry_host. No absolute code address is embedded in the block.
        void prologue_dispatch(std::size_t x_offset, std::size_t tlb_offset,
                               std::size_t entry_host_ctx_offset) {
            prologue(x_offset, tlb_offset);
            ld(abi_traits::tmp0, abi_traits::context, entry_host_ctx_offset);
            jalr(0, abi_traits::tmp0, 0);
        }
        void set_va_context(std::size_t off) noexcept { va_base_offset_ = off; }
        void set_guest_offset(std::uint64_t off) noexcept { guest_offset_ = off; }
        std::uint64_t guest_offset() const noexcept { return guest_offset_; }
        void load_guest(unsigned dst, unsigned guest) { if (guest) ld(dst, abi_traits::guest_x, std::size_t(guest) * 8); else addi(dst, 0, 0); }
        void store_guest(unsigned guest, unsigned src) { if (guest) sd(src, abi_traits::guest_x, std::size_t(guest) * 8); }
        void load_imm(unsigned dst, std::uint64_t imm) { load_signed(dst, static_cast<std::int64_t>(imm)); }
        void add_rr(unsigned d, unsigned s) { add(d, d, s); }
        void sub_rr(unsigned d, unsigned s) { sub(d, d, s); }
        void and_rr(unsigned d, unsigned s) { bit_and(d, d, s); }
        void or_rr(unsigned d, unsigned s) { bit_or(d, d, s); }
        void xor_rr(unsigned d, unsigned s) { bit_xor(d, d, s); }
        void slt_rr(unsigned d, unsigned s) { slt(d, d, s); }
        void sltu_rr(unsigned d, unsigned s) { sltu(d, d, s); }
        void addw_rr3(unsigned d, unsigned a, unsigned b) { addw(d, a, b); }
        void subw_rr3(unsigned d, unsigned a, unsigned b) { subw(d, a, b); }
        void sllw_rr3(unsigned d, unsigned a, unsigned b) { sllw(d, a, b); }
        void srlw_rr3(unsigned d, unsigned a, unsigned b) { srlw(d, a, b); }
        void sraw_rr3(unsigned d, unsigned a, unsigned b) { sraw(d, a, b); }
        void addiw_imm(unsigned d, unsigned a, std::int32_t imm) { addiw(d, a, imm); }
        void slliw_imm(unsigned d, unsigned a, unsigned shamt) { slliw(d, a, shamt); }
        void srliw_imm(unsigned d, unsigned a, unsigned shamt) { srliw(d, a, shamt); }
        void sraiw_imm(unsigned d, unsigned a, unsigned shamt) { sraiw(d, a, shamt); }
        void shift_left(unsigned d) { sll(d, d, abi_traits::tmp1); }
        void shift_right(unsigned d) { srl(d, d, abi_traits::tmp1); }
        void shift_arithmetic(unsigned d) { sra(d, d, abi_traits::tmp1); }

        // Three-operand ALU and immediate forms used by composite translations
        // (load/store address checks, TLB lookup and cache maintenance).
        void add_rr3(unsigned dst, unsigned lhs, unsigned rhs) { add(dst, lhs, rhs); }
        void and_rr3(unsigned dst, unsigned lhs, unsigned rhs) { bit_and(dst, lhs, rhs); }
        void or_rr3(unsigned dst, unsigned lhs, unsigned rhs) { bit_or(dst, lhs, rhs); }
        void mul_rr3(unsigned dst, unsigned lhs, unsigned rhs) { mul(dst, lhs, rhs); }
        void and_imm(unsigned dst, unsigned src, std::int32_t imm) { andi(dst, src, imm); }
        void add_imm(unsigned dst, unsigned src, std::int32_t imm) { addi(dst, src, imm); }
        void shift_left_imm(unsigned dst, unsigned src, unsigned shamt) { shift_imm(dst, src, shamt, 1, 0); }
        void shift_right_imm(unsigned dst, unsigned src, unsigned shamt) { shift_imm(dst, src, shamt, 5, 0); }

        void load_current_va(unsigned dst) {
            ld(dst, abi_traits::context, va_base_offset_);
            load_imm(abi_traits::tmp1, guest_offset_);
            add(dst, dst, abi_traits::tmp1);
        }
        // Run-context and host-memory access primitives for inline fast paths.
        // load_host funct3: 0=lb 1=lh 2=lw 3=ld 4=lbu 5=lhu 6=lwu.
        // store_host funct3: 0=sb 1=sh 2=sw 3=sd.
        void load_context(unsigned dst, std::size_t off) { ld(dst, abi_traits::context, off); }
        void store_context(std::size_t off, unsigned src) { sd(src, abi_traits::context, off); }
        void load_host(unsigned dst, unsigned base, std::size_t off, unsigned funct3) {
            switch (funct3) {
            case 0: lb(dst, base, off); break;
            case 1: lh(dst, base, off); break;
            case 2: lw(dst, base, off); break;
            case 3: ld(dst, base, off); break;
            case 4: lbu(dst, base, off); break;
            case 5: lhu(dst, base, off); break;
            case 6: lwu(dst, base, off); break;
            default: break;
            }
        }
        void store_host(unsigned src, unsigned base, std::size_t off, unsigned funct3) {
            switch (funct3) {
            case 0: sb(src, base, off); break;
            case 1: sh(src, base, off); break;
            case 2: sw(src, base, off); break;
            case 3: sd(src, base, off); break;
            default: break;
            }
        }

        // Forward branches are emitted with a zero displacement; patch_branch
        // fills in the displacement measured from the branch instruction itself.
        std::size_t branch_eq(unsigned a, unsigned b) { const auto off = size(); branch(0, a, b, 0); return off; }
        std::size_t branch_ne(unsigned a, unsigned b) { const auto off = size(); branch(1, a, b, 0); return off; }
        std::size_t branch_ltu(unsigned a, unsigned b) { const auto off = size(); branch(6, a, b, 0); return off; }
        std::size_t branch_geu(unsigned a, unsigned b) { const auto off = size(); branch(7, a, b, 0); return off; }
        void patch_branch(std::size_t branch_off, std::size_t target_off) {
            const auto rel = static_cast<std::int64_t>(target_off) - static_cast<std::int64_t>(branch_off);
            const auto u = static_cast<std::uint32_t>(static_cast<std::int32_t>(rel));
            std::uint32_t word = read_word(branch_off);
            word &= ~((std::uint32_t(1) << 31) | (std::uint32_t(0x3f) << 25) |
                      (std::uint32_t(0xf) << 8) | (std::uint32_t(1) << 7));
            word |= ((u >> 12) & 1u) << 31;
            word |= ((u >> 5) & 0x3fu) << 25;
            word |= ((u >> 1) & 0xfu) << 8;
            word |= ((u >> 11) & 1u) << 7;
            write_word(branch_off, word);
        }
        // Emit a jump with a zero displacement; the returned offset can be fixed
        // up later with patch_jal. The link register is normally x0.
        std::size_t emit_jal(unsigned rd = 0) { const auto off = size(); jal(rd, 0); return off; }
        void patch_jal(std::size_t jal_off, std::size_t target_off) {
            const auto rel = static_cast<std::int64_t>(target_off) - static_cast<std::int64_t>(jal_off);
            const auto u = static_cast<std::uint32_t>(static_cast<std::int32_t>(rel));
            std::uint32_t word = read_word(jal_off) & 0x00000fffu;
            word |= ((u >> 20) & 1u) << 31;
            word |= ((u >> 1) & 0x3ffu) << 21;
            word |= ((u >> 11) & 1u) << 20;
            word |= ((u >> 12) & 0xffu) << 12;
            write_word(jal_off, word);
        }
        // Position-independent jump to an absolute offset within this block.
        // Uses jal whenever the displacement fits; otherwise an auipc+jalr pair
        // (clobbers tmp2) keeps the same PC-relative, relocation-free property.
        void jump_rel_to(std::size_t target_off) {
            const auto rel = static_cast<std::int64_t>(target_off) - static_cast<std::int64_t>(size());
            if (rel >= -(std::int64_t(1) << 20) && rel <= (std::int64_t(1) << 20) - 2) {
                jal(0, static_cast<std::int32_t>(rel));
                return;
            }
            const auto hi = (rel + 0x800) >> 12;
            const auto lo = rel - (hi << 12);
            auipc(abi_traits::tmp2, static_cast<std::uint32_t>(hi));
            jalr(0, abi_traits::tmp2, static_cast<std::int32_t>(lo));
        }

        void retire() { addi(abi_traits::retired, abi_traits::retired, 1); }

        // Host callee-save and call primitives for plan 3C pure-computation
        // helper calls. The JIT block's own return address stays in ra and is
        // not part of the prologue frame, so each helper call brackets ra with
        // a 16-byte stack slot: save_callee(1) before the call and
        // restore_callee(1) after it. Each pair keeps sp 16-byte aligned and
        // balances the stack, because helpers are pure and always return.
        void save_callee(unsigned r) { save(r); }
        void restore_callee(unsigned r) { restore(r); }
        // Indirect call through reg: jalr x1, reg, 0. ra holds the block
        // continuation address after the helper returns.
        void call_reg(unsigned reg) { jalr_ra(reg); }
        void exit_stub(std::size_t va_base_off, std::size_t pc_off,
                       std::size_t retired_off, std::uint64_t next_guest_offset) {
            sd(abi_traits::retired, abi_traits::context, retired_off);
            write_guest_pc(va_base_off, pc_off, next_guest_offset);
            restore_saved_registers();
            return_from_jit();
        }
        // Full inline exit used by fault paths and post-store exits. Writes the
        // retirement count, exit reason and guest PC, then restores the same
        // frame as exit_stub and returns to the caller of the JIT entry.
        void exit_with_reason(std::size_t va_base_off, std::size_t pc_off,
                              std::size_t retired_off, std::size_t reason_off,
                              std::uint64_t reason, std::uint64_t next_guest_offset) {
            sd(abi_traits::retired, abi_traits::context, retired_off);
            load_imm(abi_traits::tmp1, reason);
            sd(abi_traits::tmp1, abi_traits::context, reason_off);
            write_guest_pc(va_base_off, pc_off, next_guest_offset);
            restore_saved_registers();
            return_from_jit();
        }
    private:
        void save(unsigned r) { addi(2, 2, -16); sd(r, 2, 0); }
        void restore(unsigned r) { ld(r, 2, 0); addi(2, 2, 16); }
        void restore_saved_registers() {
            for (unsigned r = 27; r >= 18; --r) restore(r);
            restore(9);
            restore(8);
        }
        void return_from_jit() { jalr(0, 1); }
        void write_guest_pc(std::size_t va_base_off, std::size_t pc_off,
                            std::uint64_t next_guest_offset) {
            ld(abi_traits::tmp0, abi_traits::context, va_base_off);
            load_imm(abi_traits::tmp1, next_guest_offset);
            add(abi_traits::tmp0, abi_traits::tmp0, abi_traits::tmp1);
            sd(abi_traits::tmp0, abi_traits::context, pc_off);
        }
        void load_signed(unsigned dst, std::int64_t value) {
            if (value >= -2048 && value <= 2047) { addi(dst, 0, static_cast<std::int32_t>(value)); return; }
            const auto low = static_cast<std::int32_t>(static_cast<std::uint64_t>(value) & 0xfff);
            const auto signed_low = low >= 2048 ? low - 4096 : low;
            load_signed(dst, (value - signed_low) / 4096);
            shift_imm(dst, dst, 12, 1, 0);
            if (signed_low) addi(dst, dst, signed_low);
        }
        std::size_t va_base_offset_ = 0;
        std::uint64_t guest_offset_ = 0;
    };
} // namespace cvm2::jit::riscv
