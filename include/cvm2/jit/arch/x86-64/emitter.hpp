#pragma once

/// x86-64 宿主发射器：提供 prologue/exit 桩和客户机状态访问原语。
/// 每条客户机指令的具体发射序列在 translate/*.hpp 中按指令族分文件实现。

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

#include "cvm2/jit/arch/x86-64/abi.hpp"
#include "cvm2/jit/arch/x86-64/encoder.hpp"
#include "cvm2/jit/control/context.hpp"
#include "cvm2/jit/control/link_layout.hpp"

namespace cvm2::jit::x86_64 {

    class emitter : protected encoder {
    public:
        static constexpr int cached_host(unsigned guest) noexcept {
            return guest == 15 ? 6 : guest == 14 ? 7 : -1;
        }
        using encoder::bytes;
        using encoder::clear;
        using encoder::size;
        using encoder::take;
        using encoder::reserve;
        using encoder::begin_instruction_emission;
        using encoder::end_instruction_emission;
        // Block-building primitives from the encoder: append an already emitted
        // prefix verbatim, and jump to an absolute offset within this buffer.
        using encoder::append_bytes;
        using encoder::jmp_rel32_to;
        using encoder::movabs_imm64;

        void prologue(std::size_t x_offset, std::size_t tlb_offset) {
            // Entry RSP is 8 mod 16. Saving eight registers (64 bytes) preserves
            // the skew. Helpers must reserve
            // abi_traits::call_stack_reservation immediately around each CALL.
            for (unsigned r : {3u, 5u, 6u, 7u, 12u, 13u, 14u, 15u})
                push_gpr(r);
            mov_reg_reg(abi_traits::context, abi_traits::context_arg);
            mov_load(abi_traits::guest_x, abi_traits::context, x_offset);
            mov_load(3, abi_traits::context, offsetof(jit_run_context, tlb_entries));
            mov_load(5, abi_traits::context, offsetof(jit_run_context, tlb_version));
            mov_load(14, abi_traits::context, offsetof(jit_run_context, tlb_mask));
            mov_load(6, abi_traits::guest_x, 15u * 8u);
            mov_load(7, abi_traits::guest_x, 14u * 8u);
            (void)tlb_offset;
            xor_rr(abi_traits::retired, abi_traits::retired);
        }

        /// Shared entry stub for interior block entries: establish the same
        /// state as prologue(), load the absolute host address of the target
        /// instruction body from ctx->entry_host and jump there indirectly
        /// (`mov rax, [ctx+off]; jmp rax`). RAX is a scratch register, so
        /// every instruction body must load its operands fresh.
        void prologue_dispatch(std::size_t x_offset, std::size_t tlb_offset,
                               std::size_t entry_host_ctx_offset) {
            prologue(x_offset, tlb_offset);
            jmp_mem(abi_traits::context, entry_host_ctx_offset);
        }

        void set_va_context(std::size_t va_page_base_offset) noexcept {
            va_page_base_offset_ = va_page_base_offset;
        }
        void set_guest_offset(std::uint64_t guest_offset) noexcept {
            current_guest_offset_ = guest_offset;
        }
        void set_native_link_ctx(const cvm2::jit::native_link_ctx_offsets& c) {
            native_link_ctx_ = c;
            native_links_.clear();
            native_links_.reserve(4);
        }
        void set_native_link_src(std::uint64_t pa_page, std::uint64_t block_id) noexcept {
            native_link_src_pa_ = pa_page;
            native_link_block_id_ = block_id;
        }
        std::vector<cvm2::jit::native_link_site> take_native_links() {
            auto result = std::move(native_links_);
            native_links_.clear();
            return result;
        }
        const cvm2::jit::native_link_ctx_offsets& native_link_ctx() const noexcept {
            return native_link_ctx_;
        }
        std::uint64_t native_link_src_pa() const noexcept { return native_link_src_pa_; }
        std::uint64_t native_link_block_id() const noexcept { return native_link_block_id_; }
        void record_native_link_site(const cvm2::jit::native_link_site& site) {
            native_links_.push_back(site);
        }

        void load_guest(unsigned dst, unsigned guest) {
            const int cached = cached_host(guest);
            if (cached >= 0) {
                if (dst != static_cast<unsigned>(cached)) mov_reg_reg(dst, static_cast<unsigned>(cached));
            } else {
                mov_load(dst, abi_traits::guest_x, std::size_t(guest) * 8);
            }
        }
        // Load the low word of a guest register. A 32-bit host-register write
        // zero-extends, which gives the word translator the exact input bits.
        void load_guest32(unsigned dst, unsigned guest) {
            const int cached = cached_host(guest);
            if (cached >= 0) {
                if (dst != static_cast<unsigned>(cached)) mov32_reg_reg(dst, static_cast<unsigned>(cached));
            } else {
                load32(dst, abi_traits::guest_x, std::size_t(guest) * 8);
            }
        }
        void store_guest(unsigned guest, unsigned src) {
            if (guest == 0) return;
            const int cached = cached_host(guest);
            if (cached >= 0) {
                if (src != static_cast<unsigned>(cached)) mov_reg_reg(static_cast<unsigned>(cached), src);
            } else {
                mov_store(abi_traits::guest_x, std::size_t(guest) * 8, src);
            }
        }
        void load_imm(unsigned dst, std::uint64_t imm) { mov_imm(dst, imm); }

        bool add_guest_mem(unsigned dst, unsigned guest) {
            return guest_binary_mem(0x03, dst, guest);
        }
        bool sub_guest_mem(unsigned dst, unsigned guest) {
            return guest_binary_mem(0x2b, dst, guest);
        }
        bool and_guest_mem(unsigned dst, unsigned guest) {
            return guest_binary_mem(0x23, dst, guest);
        }
        bool or_guest_mem(unsigned dst, unsigned guest) {
            return guest_binary_mem(0x0b, dst, guest);
        }
        bool xor_guest_mem(unsigned dst, unsigned guest) {
            return guest_binary_mem(0x33, dst, guest);
        }
        bool cmp_guest_mem(unsigned dst, unsigned guest) {
            const int cached = cached_host(guest);
            if (cached >= 0) { cmp_rr(dst, static_cast<unsigned>(cached)); return true; }
            if (guest == 0) return false;
            rex(true, dst, abi_traits::guest_x);
            b(0x3b); // cmp r64, r/m64
            mem_modrm(dst, abi_traits::guest_x, std::size_t(guest) * 8);
            return true;
        }
        bool slt_guest_mem(unsigned dst, unsigned guest) {
            const int cached = cached_host(guest);
            if (cached >= 0) { compare_set(dst, static_cast<unsigned>(cached), 0x9c); return true; }
            if (guest == 0) return false;
            compare_set_guest_mem(dst, abi_traits::guest_x,
                                  std::size_t(guest) * 8, 0x9c);
            return true;
        }
        bool sltu_guest_mem(unsigned dst, unsigned guest) {
            const int cached = cached_host(guest);
            if (cached >= 0) { compare_set(dst, static_cast<unsigned>(cached), 0x92); return true; }
            if (guest == 0) return false;
            compare_set_guest_mem(dst, abi_traits::guest_x,
                                  std::size_t(guest) * 8, 0x92);
            return true;
        }

    private:
        bool guest_binary_mem(std::uint8_t opcode, unsigned dst, unsigned guest) {
            if (guest == 0) return false;
            const int cached = cached_host(guest);
            if (cached >= 0) {
                std::uint8_t rr_opcode = 0;
                switch (opcode) {
                case 0x03: rr_opcode = 0x01; break;
                case 0x2b: rr_opcode = 0x29; break;
                case 0x23: rr_opcode = 0x21; break;
                case 0x0b: rr_opcode = 0x09; break;
                case 0x33: rr_opcode = 0x31; break;
                default: return false;
                }
                binary_rr(rr_opcode, dst, static_cast<unsigned>(cached));
                return true;
            }
            rex(true, dst, abi_traits::guest_x);
            b(opcode);
            mem_modrm(dst, abi_traits::guest_x, std::size_t(guest) * 8);
            return true;
        }

    public:

        void add_rr(unsigned dst, unsigned src) { binary_rr(0x01, dst, src); }
        void sub_rr(unsigned dst, unsigned src) { binary_rr(0x29, dst, src); }
        void add_guest_mem32(unsigned dst, unsigned guest) {
            const int cached = cached_host(guest);
            if (cached >= 0) {
                if (dst >= 8 || static_cast<unsigned>(cached) >= 8)
                    rex(false, dst, static_cast<unsigned>(cached));
                b(0x01);
                b(std::uint8_t(0xc0 | ((static_cast<unsigned>(cached) & 7) << 3) | (dst & 7)));
            } else {
                if (dst >= 8 || abi_traits::guest_x >= 8) rex(false, dst, abi_traits::guest_x);
                b(0x03);
                mem_modrm(dst, abi_traits::guest_x, std::size_t(guest) * 8);
            }
        }
        void sub_guest_mem32(unsigned dst, unsigned guest) {
            const int cached = cached_host(guest);
            if (cached >= 0) {
                if (dst >= 8 || static_cast<unsigned>(cached) >= 8)
                    rex(false, dst, static_cast<unsigned>(cached));
                b(0x29);
                b(std::uint8_t(0xc0 | ((static_cast<unsigned>(cached) & 7) << 3) | (dst & 7)));
            } else {
                if (dst >= 8 || abi_traits::guest_x >= 8) rex(false, dst, abi_traits::guest_x);
                b(0x2b);
                mem_modrm(dst, abi_traits::guest_x, std::size_t(guest) * 8);
            }
        }
        void add_imm32(unsigned dst, std::int32_t imm) {
            if (dst >= 8) rex(false, 0, dst);
            if (imm >= -128 && imm <= 127) {
                b(0x83);
                b(std::uint8_t(0xc0 | (dst & 7)));
                b(static_cast<std::uint8_t>(imm));
            } else {
                b(0x81);
                b(std::uint8_t(0xc0 | (dst & 7)));
                d32(static_cast<std::uint32_t>(imm));
            }
        }
        void shift32_cl(unsigned ext, unsigned reg) {
            if (reg >= 8) rex(false, ext, reg);
            b(0xd3);
            b(std::uint8_t(0xc0 | ((ext & 7) << 3) | (reg & 7)));
        }
        void shift32_imm(unsigned ext, unsigned reg, std::uint8_t count) {
            if (reg >= 8) rex(false, ext, reg);
            b(0xc1);
            b(std::uint8_t(0xc0 | ((ext & 7) << 3) | (reg & 7)));
            b(count);
        }
        void movsxd64(unsigned dst, unsigned src) {
            rex(true, dst, src);
            b(0x63);
            b(std::uint8_t(0xc0 | ((dst & 7) << 3) | (src & 7)));
        }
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
            if (current_guest_offset_ <= static_cast<std::uint64_t>(INT32_MAX))
                add_imm(dst, static_cast<std::int32_t>(current_guest_offset_));
            else {
                mov_imm(1, current_guest_offset_);
                binary_rr(0x01, dst, 1);
            }
        }

        void retire() {
            rex(true, 0, abi_traits::retired);
            b(0xff);
            b(0xc7);
        }

        /// Adjust the host stack pointer by imm_bytes: a negative value grows
        /// the frame (sub rsp, -imm), a positive value releases it (add rsp, imm).
        /// Uses the sign-extended imm8 form when it fits, otherwise imm32.
        /// Helpers bracket each call with -/+ abi_traits::call_stack_reservation.
        void adjust_stack(int imm_bytes) {
            if (imm_bytes == 0)
                return;
            const bool subtract = imm_bytes < 0;
            const unsigned ext = subtract ? 5u : 0u; // /5 SUB, /0 ADD
            const std::int64_t magnitude =
                subtract ? -std::int64_t(imm_bytes) : std::int64_t(imm_bytes);
            rex(true, 0, 4);
            if (magnitude <= 127) {
                b(0x83);
                b(std::uint8_t(0xc0 | (ext << 3) | 4));
                b(std::uint8_t(magnitude));
            } else {
                b(0x81);
                b(std::uint8_t(0xc0 | (ext << 3) | 4));
                d32(static_cast<std::uint32_t>(magnitude));
            }
        }

        /// `call reg`: absolute register-indirect call (FF /2, 64-bit operand).
        /// The callee pushes its return address, so callers must have reserved
        /// abi_traits::call_stack_reservation beforehand.
        void call_reg(unsigned reg) {
            rex(true, 2, reg);
            b(0xff);
            b(std::uint8_t(0xc0 | (2u << 3) | (reg & 7u)));
        }
        void jmp_reg(unsigned reg) { encoder::jmp_reg(reg); }
        std::size_t lea_rip_placeholder(unsigned dst) { return encoder::lea_rip_placeholder(dst); }
        void patch_rip32(std::size_t disp_pos, std::size_t target_off) {
            encoder::patch_rip32(disp_pos, target_off);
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
        std::size_t jmp8_placeholder() { return jmp_rel8_placeholder(); }
        std::size_t jcc8_placeholder(std::uint8_t cc) { return jcc_rel8_placeholder(cc); }
        void patch_rel8(std::size_t disp_pos, std::size_t target_off) {
            encoder::patch_rel8(disp_pos, target_off);
        }

        // ---- General-purpose primitives for multi-instruction sequences ----
        // Scratch registers: callers may use 0=RAX, 1=RCX, 2=RDX, and 8..11;
        // these are caller-clobbered under both supported ABIs. RBX/RBP/R14
        // hold reserved TLB state; R12..R15 are fixed JIT state.
        void mov_rr(unsigned dst, unsigned src) { mov_reg_reg(dst, src); }
        void mov32_rr(unsigned dst, unsigned src) { mov32_reg_reg(dst, src); }
        void dec64(unsigned reg) { dec_reg64(reg); }
        void and32_imm(unsigned reg, std::int32_t imm) { and_imm32(reg, imm); }
        void lea_base_index(unsigned dst, unsigned base, unsigned index) {
            encoder::lea_base_index(dst, base, index);
        }
        void test_rr(unsigned a, unsigned b) { test_rr64(a, b); }
        /// TEST reg, imm32 (sign-extended 64-bit operand).
        void test_imm(unsigned reg, std::int32_t imm) { test_imm64(reg, imm); }
        void test_al_imm8(std::uint8_t imm) { encoder::test_al_imm8(imm); }
        /// CMP a, b (sets flags as a - b, 64-bit).
        void cmp_rr(unsigned a, unsigned b) { cmp_rr64(a, b); }
        void cmp_mem64_reg(unsigned base, std::size_t off, unsigned src) {
            encoder::cmp_mem64_reg(base, off, src);
        }
        void cmp_mem8_imm8(unsigned base, std::size_t off, std::uint8_t imm) {
            rex(false, 7, base);
            b(0x80);
            mem_modrm(7, base, off);
            b(imm);
        }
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
        void store_context_imm32(std::size_t off, std::uint32_t value) {
            store_imm32(abi_traits::context, off, static_cast<std::int32_t>(value));
        }

        void preserve_cached_for_call() {
            if (native_abi == abi::sysv) { push_gpr(6); push_gpr(7); }
        }
        void restore_cached_after_call() {
            if (native_abi == abi::sysv) { pop_gpr(7); pop_gpr(6); }
        }

        /// Write one zero-extended exit reason without touching a scratch register.
        void set_exit_reason(std::size_t exit_reason_offset, std::uint64_t reason) {
            store_imm32(abi_traits::context, exit_reason_offset,
                        static_cast<std::int32_t>(reason));
        }
        /// Store retired count and guest PC for an exit at next_guest_offset.
        void exit_position(std::size_t va_page_base_offset, std::size_t guest_pc_offset,
                           std::size_t retired_offset, std::uint64_t next_guest_offset) {
            mov_store(abi_traits::context, retired_offset, abi_traits::retired);
            mov_load(0, abi_traits::context, va_page_base_offset);
            if (next_guest_offset <= static_cast<std::uint64_t>(INT32_MAX))
                add_imm(0, static_cast<std::int32_t>(next_guest_offset));
            else {
                mov_imm(1, next_guest_offset);
                binary_rr(0x01, 0, 1);
            }
            mov_store(abi_traits::context, guest_pc_offset, 0);
        }
        /// Emit all context fields for an inline exit without restoring registers.
        /// The caller can branch to exit_epilogue() after writing its path data.
        void exit_fields(std::size_t va_page_base_offset, std::size_t guest_pc_offset,
                         std::size_t retired_offset, std::size_t exit_reason_offset,
                         std::uint64_t next_guest_offset, std::uint64_t reason) {
            set_exit_reason(exit_reason_offset, reason);
            exit_position(va_page_base_offset, guest_pc_offset, retired_offset,
                          next_guest_offset);
        }
        /// Restore prologue-saved registers and return from a shared exit tail.
        void exit_epilogue() {
            flush_cached();
            restore_saved_registers();
            ret();
        }

        void exit_stub(std::size_t va_page_base_offset, std::size_t guest_pc_offset,
                       std::size_t retired_offset, std::uint64_t next_guest_offset) {
            mov_store(abi_traits::context, retired_offset, abi_traits::retired);
            mov_load(0, abi_traits::context, va_page_base_offset);
            if (next_guest_offset <= static_cast<std::uint64_t>(INT32_MAX))
                add_imm(0, static_cast<std::int32_t>(next_guest_offset));
            else {
                mov_imm(1, next_guest_offset);
                binary_rr(0x01, 0, 1);
            }
            mov_store(abi_traits::context, guest_pc_offset, 0);
            flush_cached();
            restore_saved_registers();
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
            store_imm32(abi_traits::context, exit_reason_offset,
                        static_cast<std::int32_t>(reason));
            mov_store(abi_traits::context, retired_offset, abi_traits::retired);
            mov_load(0, abi_traits::context, va_page_base_offset);
            const std::uint64_t next_guest_offset = current_guest_offset + delta_to_next_pc;
            if (next_guest_offset <= static_cast<std::uint64_t>(INT32_MAX))
                add_imm(0, static_cast<std::int32_t>(next_guest_offset));
            else {
                mov_imm(1, next_guest_offset);
                binary_rr(0x01, 0, 1);
            }
            mov_store(abi_traits::context, guest_pc_offset, 0);
            flush_cached();
            restore_saved_registers();
            ret();
        }

    private:
        void flush_cached() {
            mov_store(abi_traits::guest_x, 15u * 8u, 6);
            mov_store(abi_traits::guest_x, 14u * 8u, 7);
        }
        void restore_saved_registers() {
            for (unsigned r : {15u, 14u, 13u, 12u, 7u, 6u, 5u, 3u})
                pop_gpr(r);
        }

        std::size_t   va_page_base_offset_ = 0;
        std::uint64_t current_guest_offset_ = 0;
        cvm2::jit::native_link_ctx_offsets native_link_ctx_{};
        std::uint64_t native_link_src_pa_ = 0;
        std::uint64_t native_link_block_id_ = 0;
        std::vector<cvm2::jit::native_link_site> native_links_;
    };

} // namespace cvm2::jit::x86_64
