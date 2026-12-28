#pragma once

/// x86-64 宿主发射器：提供 prologue/exit 桩和客户机状态访问原语。
/// 每条客户机指令的具体发射序列在 translate/*.hpp 中按指令族分文件实现。

#include <cstddef>
#include <cstdint>
#include <initializer_list>

#include "cvm2/jit/arch/x86-64/abi.hpp"
#include "cvm2/jit/arch/x86-64/encoder.hpp"

namespace cvm2::jit::x86_64 {

    class emitter : protected encoder {
    public:
        using encoder::bytes;
        using encoder::clear;
        using encoder::size;
        using encoder::take;
        // Block-building primitives from the encoder: append an already emitted
        // prefix verbatim, and jump to an absolute offset within this buffer.
        using encoder::append_bytes;
        using encoder::jmp_rel32_to;

        void prologue(std::size_t x_offset, std::size_t tlb_offset) {
            // Entry RSP is 8 mod 16. Saving eight registers preserves the skew;
            // no call is made in this M1 emitter. Helpers must reserve
            // abi_traits::call_stack_reservation immediately around each CALL.
            for (unsigned r : {3u, 5u, 6u, 7u, 12u, 13u, 14u, 15u})
                push_gpr(r);
            mov_reg_reg(abi_traits::context, abi_traits::context_arg);
            mov_load(abi_traits::guest_x, abi_traits::context, x_offset);
            mov_load(abi_traits::tlb, abi_traits::context, tlb_offset);
            mov_imm(abi_traits::retired, 0);
        }

        /// Shared entry stub for interior block entries: establish the same
        /// state as prologue(), load the absolute host address of the target
        /// instruction body from ctx->entry_host and jump there indirectly
        /// (`mov rax, [ctx+off]; jmp rax`). RAX is a scratch register, so
        /// every instruction body must load its operands fresh.
        void prologue_dispatch(std::size_t x_offset, std::size_t tlb_offset,
                               std::size_t entry_host_ctx_offset) {
            prologue(x_offset, tlb_offset);
            mov_load(0, abi_traits::context, entry_host_ctx_offset);
            b(0xff);
            b(0xe0);
        }

        void set_va_context(std::size_t va_page_base_offset) noexcept {
            va_page_base_offset_ = va_page_base_offset;
        }
        void set_guest_offset(std::uint64_t guest_offset) noexcept {
            current_guest_offset_ = guest_offset;
        }

        void load_guest(unsigned dst, unsigned guest) {
            mov_load(dst, abi_traits::guest_x, std::size_t(guest) * 8);
        }
        void store_guest(unsigned guest, unsigned src) {
            if (guest != 0)
                mov_store(abi_traits::guest_x, std::size_t(guest) * 8, src);
        }
        void load_imm(unsigned dst, std::uint64_t imm) { mov_imm(dst, imm); }

        void add_rr(unsigned dst, unsigned src) { binary_rr(0x01, dst, src); }
        void sub_rr(unsigned dst, unsigned src) { binary_rr(0x29, dst, src); }
        void and_rr(unsigned dst, unsigned src) { binary_rr(0x21, dst, src); }
        void or_rr(unsigned dst, unsigned src) { binary_rr(0x09, dst, src); }
        void xor_rr(unsigned dst, unsigned src) { binary_rr(0x31, dst, src); }
        void slt_rr(unsigned dst, unsigned src) { compare_set(dst, src, 0x9c); }
        void sltu_rr(unsigned dst, unsigned src) { compare_set(dst, src, 0x92); }

        void shift_left(unsigned dst) { shift_rr(dst, 4); }
        void shift_right(unsigned dst) { shift_rr(dst, 5); }
        void shift_arithmetic(unsigned dst) { shift_rr(dst, 7); }

        // dst = ctx->va_page_base + current_guest_offset. Uses RCX as scratch;
        // callers must use a dst other than RCX and may not keep live data there.
        void load_current_va(unsigned dst) {
            mov_load(dst, abi_traits::context, va_page_base_offset_);
            mov_imm(1, current_guest_offset_);
            binary_rr(0x01, dst, 1);
        }

        void retire() {
            rex(true, 0, abi_traits::retired);
            b(0xff);
            b(0xc7);
        }

        /// Byte offset of the next instruction emitted (relative to block start).
        std::size_t offset() const noexcept { return size(); }
        /// Guest byte offset of the instruction currently being translated; the
        /// cache calls set_guest_offset before each emit_instruction.
        std::uint64_t current_guest_offset() const noexcept { return current_guest_offset_; }

        // ---- Local (intra-block) control flow ----
        /// Emit JMP rel32 with a zero displacement; returns the position of the
        /// 4-byte displacement for patch_rel32.
        std::size_t jmp_placeholder() { return jmp_rel32_placeholder(); }
        /// Emit Jcc rel32 (cc = second opcode byte, e.g. 0x84 JZ, 0x85 JNZ,
        /// 0x87 JA) with a zero displacement; returns the displacement position.
        std::size_t jcc_placeholder(std::uint8_t cc) { return jcc_rel32_placeholder(cc); }
        /// Patch the rel32 emitted at disp_pos to jump to target_off. Both are
        /// offsets from the block start, so the branch is position independent.
        void patch_rel32(std::size_t disp_pos, std::size_t target_off) {
            encoder::patch_rel32(disp_pos, target_off);
        }

        // ---- General-purpose primitives for multi-instruction sequences ----
        // Scratch registers: callers may use 0=RAX, 1=RCX, 2=RDX as well as the
        // prologue-preserved 3=RBX, 5=RBP, 6=RSI, 7=RDI. Registers 12..15 are
        // JIT fixed state and must never be written.
        void mov_rr(unsigned dst, unsigned src) { mov_reg_reg(dst, src); }
        void test_rr(unsigned a, unsigned b) { test_rr64(a, b); }
        /// TEST reg, imm32 (sign-extended 64-bit operand).
        void test_imm(unsigned reg, std::int32_t imm) { test_imm64(reg, imm); }
        /// CMP a, b (sets flags as a - b, 64-bit).
        void cmp_rr(unsigned a, unsigned b) { cmp_rr64(a, b); }
        void add_imm(unsigned reg, std::int32_t imm) { alu_imm64(0, reg, imm); }
        void or_imm(unsigned reg, std::int32_t imm) { alu_imm64(1, reg, imm); }
        void and_imm(unsigned reg, std::int32_t imm) { alu_imm64(4, reg, imm); }
        void sub_imm(unsigned reg, std::int32_t imm) { alu_imm64(5, reg, imm); }
        void xor_imm(unsigned reg, std::int32_t imm) { alu_imm64(6, reg, imm); }
        void cmp_imm(unsigned reg, std::int32_t imm) { alu_imm64(7, reg, imm); }
        void shl_imm(unsigned dst, unsigned count) { shift_imm64(dst, 4, count); }
        void shr_imm(unsigned dst, unsigned count) { shift_imm64(dst, 5, count); }
        void sar_imm(unsigned dst, unsigned count) { shift_imm64(dst, 7, count); }
        /// dst = src * imm (64-bit low product).
        void imul_imm(unsigned dst, unsigned src, std::int32_t imm) {
            imul_imm64(dst, src, imm);
        }

        // ---- Sized host-memory accesses: [base + off] ----
        void load_mem8_sx(unsigned dst, unsigned base, std::size_t off) { load8sx(dst, base, off); }
        void load_mem16_sx(unsigned dst, unsigned base, std::size_t off) { load16sx(dst, base, off); }
        void load_mem32_sx(unsigned dst, unsigned base, std::size_t off) { load32sx(dst, base, off); }
        void load_mem8_zx(unsigned dst, unsigned base, std::size_t off) { load8zx(dst, base, off); }
        void load_mem16_zx(unsigned dst, unsigned base, std::size_t off) { load16zx(dst, base, off); }
        /// 32-bit load; zero-extends into the 64-bit destination register.
        void load_mem32(unsigned dst, unsigned base, std::size_t off) { load32(dst, base, off); }
        void load_mem64(unsigned dst, unsigned base, std::size_t off) { load64(dst, base, off); }
        /// Zero-extending byte load with [base_reg + index_reg*scale] addressing
        /// (scale 1/2/4/8; index_reg must not be RSP/R12).
        void load8_zx_indexed(unsigned dst, unsigned base_reg, unsigned index_reg,
                              unsigned scale = 1) {
            load8zx_indexed(dst, base_reg, index_reg, scale);
        }
        /// Store the low width (1/2/4/8) bytes of src to [base+off].
        void store_mem(unsigned base, std::size_t off, unsigned src, unsigned width) {
            store_width(base, off, src, width);
        }

        void exit_stub(std::size_t va_page_base_offset, std::size_t guest_pc_offset,
                       std::size_t retired_offset, std::uint64_t next_guest_offset) {
            mov_store(abi_traits::context, retired_offset, abi_traits::retired);
            mov_load(0, abi_traits::context, va_page_base_offset);
            mov_imm(1, next_guest_offset);
            binary_rr(0x01, 0, 1);
            mov_store(abi_traits::context, guest_pc_offset, 0);
            for (unsigned r : {15u, 14u, 13u, 12u, 7u, 6u, 5u, 3u})
                pop_gpr(r);
            ret();
        }

        /// Emit a complete inline JIT exit without touching the block-level
        /// exit_stub: ctx->exit_reason = reason, ctx->guest_pc = ctx->va_page_base
        /// + current_guest_offset + delta_to_next_pc, ctx->retired = R15, restore
        /// the prologue-saved registers and return. The caller jumps here (or
        /// falls through) from the current instruction's slow/exit path.
        /// exit_reason_offset is part of the signature because emitter.hpp stays
        /// free of control/context.hpp; pass offsetof(jit_run_context, exit_reason).
        void exit_now(std::size_t va_page_base_offset, std::size_t guest_pc_offset,
                      std::size_t retired_offset, std::size_t exit_reason_offset,
                      std::uint64_t current_guest_offset, std::uint64_t delta_to_next_pc,
                      std::uint64_t reason) {
            mov_imm(0, reason);
            mov_store(abi_traits::context, exit_reason_offset, 0);
            mov_store(abi_traits::context, retired_offset, abi_traits::retired);
            mov_load(0, abi_traits::context, va_page_base_offset);
            mov_imm(1, current_guest_offset + delta_to_next_pc);
            binary_rr(0x01, 0, 1);
            mov_store(abi_traits::context, guest_pc_offset, 0);
            for (unsigned r : {15u, 14u, 13u, 12u, 7u, 6u, 5u, 3u})
                pop_gpr(r);
            ret();
        }

    private:
        std::size_t   va_page_base_offset_ = 0;
        std::uint64_t current_guest_offset_ = 0;
    };

} // namespace cvm2::jit::x86_64
