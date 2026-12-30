#pragma once

/// x86-64 机器码编码器：只负责字节编码和缓冲区，不含客户机指令语义。
/// 约定宿主临时寄存器 0=RAX、1=RCX、2=RDX；R12–R15 为 JIT 固定寄存器。

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace cvm2::jit::x86_64 {

    class encoder {
    public:
        using byte_buffer = std::vector<std::uint8_t>;

        using byte_view = std::span<const std::uint8_t>;

        encoder() = default;
        encoder(const encoder& other) { reserve(other.size_); append_bytes(other.buf_.get(), other.size_); }
        encoder& operator=(const encoder& other) {
            if (this != &other) { clear(); reserve(other.size_); append_bytes(other.buf_.get(), other.size_); }
            return *this;
        }
        encoder(encoder&&) noexcept = default;
        encoder& operator=(encoder&&) noexcept = default;

        byte_view bytes() const noexcept { return {buf_.get(), size_}; }
        byte_buffer take() noexcept {
            byte_buffer out;
            if (size_ != 0) out.assign(buf_.get(), buf_.get() + size_);
            size_ = 0;
            return out;
        }
        std::size_t size() const noexcept { return size_; }
        void reserve(std::size_t n) { ensure_capacity(n); }
        void clear() noexcept { size_ = 0; }
        /// Reserve a generous fixed budget before a decoded instruction is
        /// emitted. Bytes written within the reservation skip per-byte growth
        /// checks; the assertion keeps this internal bound visible in debug.
        void begin_instruction_emission(std::size_t max_bytes) {
            assert(!instruction_emission_);
            instruction_limit_ = size_ + max_bytes;
            ensure_capacity(instruction_limit_);
            instruction_emission_ = true;
        }
        void end_instruction_emission() noexcept {
            assert(instruction_emission_);
            assert(size_ <= instruction_limit_);
            instruction_emission_ = false;
            instruction_limit_ = 0;
        }
        void append_bytes(const void* src, std::size_t n) {
            if (n == 0) return;
            prepare_write(n);
            std::memcpy(buf_.get() + size_, src, n);
            size_ += n;
        }
        /// Emit REX.W + B8+r + imm64 regardless of the value's encoding size.
        /// Returns the first immediate byte so native links can patch in place.
        std::size_t movabs_imm64(unsigned r, std::uint64_t v) {
            [[maybe_unused]] const auto before = size_;
            rex(true, 0, r);
            b(std::uint8_t(0xb8 + (r & 7u)));
            const auto imm_off = size_;
            d64(v);
            assert(size_ == before + 10);
            return imm_off;
        }
        /// JMP r/m64 register, never a call.
        void jmp_reg(unsigned r) {
            rex(true, 4, r);
            b(0xff);
            b(std::uint8_t(0xe0 | (r & 7u)));
        }
        /// Position-independent local jump within the block: E9 rel32 to target_off
        /// measured from the start of the block buffer.
        void jmp_rel32_to(std::size_t target_off) {
            b(0xe9);
            const auto next = static_cast<std::int64_t>(size_) + 4;
            const auto rel  = static_cast<std::int64_t>(target_off) - next;
            d32(static_cast<std::uint32_t>(rel));
        }
        /// LEA r64, [RIP+disp32] with a placeholder displacement; returns its offset.
        std::size_t lea_rip_placeholder(unsigned dst) {
            rex(true, dst, 0);
            b(0x8d);
            b(std::uint8_t(((dst & 7u) << 3) | 5u));
            const std::size_t pos = size_;
            d32(0);
            return pos;
        }
        void patch_rip32(std::size_t disp_pos, std::size_t target_off) {
            const auto rel = static_cast<std::int64_t>(target_off) -
                             static_cast<std::int64_t>(disp_pos + 4);
            const auto u = static_cast<std::uint32_t>(rel);
            for (unsigned i = 0; i < 4; ++i)
                buf_[disp_pos + i] = std::uint8_t(u >> (i * 8));
        }

    protected:
        void b(std::uint8_t v) {
            prepare_write(1);
            buf_[size_++] = v;
        }
        void d32(std::uint32_t v) {
            prepare_write(4);
            auto* out = buf_.get() + size_;
            out[0] = std::uint8_t(v);
            out[1] = std::uint8_t(v >> 8);
            out[2] = std::uint8_t(v >> 16);
            out[3] = std::uint8_t(v >> 24);
            size_ += 4;
        }
        void d64(std::uint64_t v) {
            prepare_write(8);
            auto* out = buf_.get() + size_;
            for (unsigned i = 0; i < 8; ++i)
                out[i] = std::uint8_t(v >> (i * 8));
            size_ += 8;
        }
        void rex(bool w, unsigned reg, unsigned rm) {
            b(std::uint8_t(0x40 | (w ? 8 : 0) | (((reg >> 3) & 1) << 2) |
                            ((rm >> 3) & 1)));
        }
        void push_gpr(unsigned r) {
            if (r >= 8)
                b(0x41);
            b(std::uint8_t(0x50 + (r & 7)));
        }
        void pop_gpr(unsigned r) {
            if (r >= 8)
                b(0x41);
            b(std::uint8_t(0x58 + (r & 7)));
        }
        void ret() { b(0xc3); }
        void mov_reg_reg(unsigned dst, unsigned src) {
            rex(true, src, dst);
            b(0x89);
            b(std::uint8_t(0xc0 | ((src & 7) << 3) | (dst & 7)));
        }
        void mov32_reg_reg(unsigned dst, unsigned src) {
            if (dst >= 8 || src >= 8)
                rex(false, src, dst);
            b(0x89);
            b(std::uint8_t(0xc0 | ((src & 7) << 3) | (dst & 7)));
        }
        void dec_reg64(unsigned reg) {
            rex(true, 1, reg);
            b(0xff);
            b(std::uint8_t(0xc8 | (reg & 7)));
        }
        void and_imm32(unsigned reg, std::int32_t imm) {
            if (reg >= 8)
                rex(false, 0, reg);
            b(0x81);
            b(std::uint8_t(0xe0 | (reg & 7)));
            d32(static_cast<std::uint32_t>(imm));
        }
        void lea_base_index(unsigned dst, unsigned base, unsigned index) {
            b(std::uint8_t(0x48 | (((dst >> 3) & 1) << 2) |
                           (((index >> 3) & 1) << 1) | ((base >> 3) & 1)));
            b(0x8d);
            const unsigned base_low = base & 7;
            const unsigned mod = base_low == 5 ? 1u : 0u;
            b(std::uint8_t((mod << 6) | ((dst & 7) << 3) | 4));
            b(std::uint8_t(((index & 7) << 3) | base_low));
            if (mod == 1)
                b(0);
        }
        void mov_imm(unsigned r, std::uint64_t v) {
            if (v <= UINT32_MAX) {
                // A 32-bit register write zero-extends to 64 bits.
                if (r >= 8)
                    b(std::uint8_t(0x41));
                b(std::uint8_t(0xb8 + (r & 7)));
                d32(static_cast<std::uint32_t>(v));
            } else if (static_cast<std::int64_t>(v) >= INT32_MIN &&
                       static_cast<std::int64_t>(v) <= INT32_MAX) {
                rex(true, 0, r);
                b(0xc7);
                b(std::uint8_t(0xc0 | (r & 7)));
                d32(static_cast<std::uint32_t>(v));
            } else {
                rex(true, 0, r);
                b(std::uint8_t(0xb8 + (r & 7)));
                d64(v);
            }
        }
        void mem_disp(unsigned reg, unsigned base, std::size_t off, std::uint8_t opcode) {
            emit_mem_op(reg, base, off, opcode, true, true);
        }
        /// Store a sign-extended imm32 as a full 64-bit value at [base+off].
        void store_imm32(unsigned base, std::size_t off, std::int32_t imm) {
            std::uint8_t encoded[12];
            std::size_t n = 0;
            encoded[n++] = rex_byte(true, 0, base);
            encoded[n++] = 0xc7;
            n += encode_mem_modrm(encoded + n, 0, base, off);
            const auto value = static_cast<std::uint32_t>(imm);
            encoded[n++] = std::uint8_t(value);
            encoded[n++] = std::uint8_t(value >> 8);
            encoded[n++] = std::uint8_t(value >> 16);
            encoded[n++] = std::uint8_t(value >> 24);
            append_bytes(encoded, n);
        }
        void mov_load(unsigned dst, unsigned base, std::size_t off) {
            mem_disp(dst, base, off, 0x8b);
        }
        void mov_store(unsigned base, std::size_t off, unsigned src) {
            mem_disp(src, base, off, 0x89);
        }
        /// JMP qword ptr [base+off] (absolute indirect target, no scratch reg).
        void jmp_mem(unsigned base, std::size_t off) {
            mem_disp(4, base, off, 0xff);
        }
        void binary_rr(std::uint8_t opcode, unsigned dst, unsigned src) {
            rex(true, src, dst);
            b(opcode);
            b(std::uint8_t(0xc0 | ((src & 7) << 3) | (dst & 7)));
        }
        /// cmp dst, src then dst = 0/1 according to setcc. 64-bit operands.
        void compare_set(unsigned dst, unsigned src, std::uint8_t setcc) {
            rex(true, src, dst);
            b(0x39); // cmp r/m64, r64
            b(std::uint8_t(0xc0 | ((src & 7) << 3) | (dst & 7)));
            setcc_low(dst, setcc);
        }
        void compare_set_guest_mem(unsigned dst, unsigned base, std::size_t off,
                                   std::uint8_t setcc) {
            rex(true, dst, base);
            b(0x3b); // cmp r64, r/m64
            mem_modrm(dst, base, off);
            setcc_low(dst, setcc);
        }
        void setcc_low(unsigned dst, std::uint8_t setcc) {
            if (dst >= 4)
                b(std::uint8_t(0x40 | ((dst >> 3) & 1))); // SPL/BPL/... and r8b-r15b
            b(0x0f);
            b(setcc);
            b(std::uint8_t(0xc0 | (dst & 7))); // setcc dst_low
            rex(true, dst, dst);
            b(0x0f);
            b(0xb6); // movzx dst, dst_low
            b(std::uint8_t(0xc0 | ((dst & 7) << 3) | (dst & 7)));
        }
        /// Variable shift of dst by CL. ext: 4=SHL, 5=SHR, 7=SAR.
        void shift_rr(unsigned dst, unsigned ext) {
            rex(true, ext, dst);
            b(0xd3);
            b(std::uint8_t(0xc0 | ((ext & 7) << 3) | (dst & 7)));
        }

        // ---- Primitives used by the TLB fast-path load/store translator ----

        /// Group-1 ALU with a sign-extended immediate (imm8 when it fits).
        /// ext: 0=ADD, 1=OR, 4=AND, 5=SUB, 6=XOR, 7=CMP.
        void alu_imm64(unsigned ext, unsigned reg, std::int32_t imm) {
            rex(true, 0, reg);
            if (imm >= -128 && imm <= 127) {
                b(0x83);
                b(std::uint8_t(0xc0 | ((ext & 7) << 3) | (reg & 7)));
                b(std::uint8_t(imm));
            } else {
                b(0x81);
                b(std::uint8_t(0xc0 | ((ext & 7) << 3) | (reg & 7)));
                d32(static_cast<std::uint32_t>(imm));
            }
        }
        /// TEST AL, imm8. Used for low-bit alignment checks on RAX.
        void test_al_imm8(std::uint8_t imm) {
            b(0xa8);
            b(imm);
        }
        /// TEST r/m64, imm32 (the immediate is sign-extended).
        void test_imm64(unsigned reg, std::int32_t imm) {
            rex(true, 0, reg);
            b(0xf7);
            b(std::uint8_t(0xc0 | (reg & 7)));
            d32(static_cast<std::uint32_t>(imm));
        }
        /// TEST a, b (64-bit).
        void test_rr64(unsigned lhs, unsigned rhs) {
            rex(true, rhs, lhs);
            b(0x85);
            b(std::uint8_t(0xc0 | ((rhs & 7) << 3) | (lhs & 7)));
        }
        /// CMP qword [base+off], src (sets flags as memory - src).
        void cmp_mem64_reg(unsigned base, std::size_t off, unsigned src) {
            rex(true, src, base);
            b(0x39);
            mem_modrm(src, base, off);
        }
        /// CMP a, b (64-bit).
        void cmp_rr64(unsigned lhs, unsigned rhs) {
            rex(true, rhs, lhs);
            b(0x39);
            b(std::uint8_t(0xc0 | ((rhs & 7) << 3) | (lhs & 7)));
        }
        /// Shift dst by an immediate count. ext: 4=SHL, 5=SHR, 7=SAR.
        void shift_imm64(unsigned dst, unsigned ext, unsigned count) {
            rex(true, ext, dst);
            b(0xc1);
            b(std::uint8_t(0xc0 | ((ext & 7) << 3) | (dst & 7)));
            b(std::uint8_t(count));
        }
        /// IMUL dst, src, imm32 (64-bit operands).
        void imul_imm64(unsigned dst, unsigned src, std::int32_t imm) {
            rex(true, dst, src);
            b(0x69);
            b(std::uint8_t(0xc0 | ((dst & 7) << 3) | (src & 7)));
            d32(static_cast<std::uint32_t>(imm));
        }

        static std::uint8_t rex_byte(bool w, unsigned reg, unsigned rm) noexcept {
            return std::uint8_t(0x40 | (w ? 8 : 0) | (((reg >> 3) & 1) << 2) |
                                ((rm >> 3) & 1));
        }
        static std::size_t encode_mem_modrm(std::uint8_t* out, unsigned reg,
                                            unsigned base, std::size_t off) noexcept {
            const unsigned rm = base & 7;
            const bool short_disp = off <= 127;
            std::size_t n = 0;
            out[n++] = std::uint8_t((short_disp ? 0x40 : 0x80) | ((reg & 7) << 3) |
                                    (rm == 4 ? 4 : rm));
            if (rm == 4)
                out[n++] = 0x24;
            if (short_disp) {
                out[n++] = static_cast<std::uint8_t>(off);
            } else {
                const auto disp = static_cast<std::uint32_t>(off);
                out[n++] = std::uint8_t(disp);
                out[n++] = std::uint8_t(disp >> 8);
                out[n++] = std::uint8_t(disp >> 16);
                out[n++] = std::uint8_t(disp >> 24);
            }
            return n;
        }
        void emit_mem_op(unsigned reg, unsigned base, std::size_t off,
                         std::uint8_t opcode, bool w, bool force_rex,
                         bool two_byte = false, bool operand16 = false) {
            std::uint8_t encoded[10];
            std::size_t n = 0;
            if (operand16)
                encoded[n++] = 0x66;
            if (force_rex || reg >= 8 || base >= 8)
                encoded[n++] = rex_byte(w, reg, base);
            if (two_byte)
                encoded[n++] = 0x0f;
            encoded[n++] = opcode;
            n += encode_mem_modrm(encoded + n, reg, base, off);
            append_bytes(encoded, n);
        }

        /// ModRM/SIB for [base + disp32] (mod=10; handles RSP/R12 bases).
        void mem_modrm(unsigned reg, unsigned base, std::size_t off) {
            std::uint8_t encoded[6];
            const std::size_t n = encode_mem_modrm(encoded, reg, base, off);
            append_bytes(encoded, n);
        }
        /// movzx dst, byte [base+off] / word [base+off]; zero-extends to 64 bits.
        void load8zx(unsigned dst, unsigned base, std::size_t off) {
            emit_mem_op(dst, base, off, 0xb6, false, false, true);
        }
        /// movzx dst, byte [base + index*scale]; scale must be 1/2/4/8.
        /// index must not be RSP/R12 (x86-64 cannot encode them as an index).
        void load8zx_indexed(unsigned dst, unsigned base, unsigned index,
                             unsigned scale = 1) {
            const unsigned ss = scale == 8 ? 3u : scale == 4 ? 2u
                              : scale == 2 ? 1u : 0u;
            // RBP/R13 and RSP/R12 bases cannot use mod=00 without a displacement.
            const unsigned bl = base & 7;
            const unsigned mod = (bl == 4 || bl == 5) ? 1u : 0u;
            std::uint8_t encoded[6];
            std::size_t n = 0;
            encoded[n++] = std::uint8_t(rex_byte(false, dst, base) |
                                        (((index >> 3) & 1) << 1));
            encoded[n++] = 0x0f;
            encoded[n++] = 0xb6;
            encoded[n++] = std::uint8_t((mod << 6) | ((dst & 7) << 3) | 4); // SIB follows
            encoded[n++] = std::uint8_t((ss << 6) | ((index & 7) << 3) | bl);
            if (mod == 1)
                encoded[n++] = 0;
            append_bytes(encoded, n);
        }
        void load16zx(unsigned dst, unsigned base, std::size_t off) {
            emit_mem_op(dst, base, off, 0xb7, false, false, true);
        }
        /// mov dst32, dword [base+off]; the 32-bit write zero-extends into 64 bits.
        void load32(unsigned dst, unsigned base, std::size_t off) {
            emit_mem_op(dst, base, off, 0x8b, false, false);
        }
        /// movsx/movsxd dst, [base+off] with the source width selected by the name.
        void load8sx(unsigned dst, unsigned base, std::size_t off) {
            emit_mem_op(dst, base, off, 0xbe, true, true, true);
        }
        void load16sx(unsigned dst, unsigned base, std::size_t off) {
            emit_mem_op(dst, base, off, 0xbf, true, true, true);
        }
        void load32sx(unsigned dst, unsigned base, std::size_t off) {
            emit_mem_op(dst, base, off, 0x63, true, true);
        }
        void load64(unsigned dst, unsigned base, std::size_t off) {
            emit_mem_op(dst, base, off, 0x8b, true, true);
        }
        /// mov [base+off], src with width 1/2/4/8. For width 1, src 4..7 are
        /// encoded as SPL/BPL/SIL/DIL via a REX prefix.
        void store_width(unsigned base, std::size_t off, unsigned src, unsigned width) {
            switch (width) {
            case 1:
                emit_mem_op(src, base, off, 0x88, false, src >= 4 || base >= 8);
                break;
            case 2:
                emit_mem_op(src, base, off, 0x89, false, src >= 8 || base >= 8,
                            false, true);
                break;
            case 4:
                emit_mem_op(src, base, off, 0x89, false, src >= 8 || base >= 8);
                break;
            case 8:
                emit_mem_op(src, base, off, 0x89, true, true);
                break;
            default:
                return;
            }
        }

        /// Emit a rel8 jump with a zero displacement. The returned value is the
        /// displacement position relative to the block start.
        std::size_t jmp_rel8_placeholder() {
            b(0xeb);
            const std::size_t disp = size_;
            b(0);
            return disp;
        }
        /// Emit a short Jcc (cc is the second byte of the corresponding 0F cc form).
        std::size_t jcc_rel8_placeholder(std::uint8_t cc) {
            b(std::uint8_t(0x70 | (cc & 0x0f)));
            const std::size_t disp = size_;
            b(0);
            return disp;
        }
        /// Patch a rel8 displacement and assert that the target is in range.
        void patch_rel8(std::size_t disp_pos, std::size_t target_off) {
            assert(disp_pos + 1 <= size_);
            const auto rel = static_cast<std::int64_t>(target_off) -
                             static_cast<std::int64_t>(disp_pos + 1);
            assert(rel >= -128 && rel <= 127);
            buf_[disp_pos] = static_cast<std::uint8_t>(static_cast<std::int8_t>(rel));
        }
        /// Emit a rel32 jump with a zero displacement. The returned value is the
        /// position of the 4-byte displacement relative to the block start, for
        /// patch_rel32. Both ends move with the block, so no relocation is needed.
        std::size_t jmp_rel32_placeholder() {
            b(0xe9);
            const std::size_t disp = size_;
            d32(0);
            return disp;
        }
        /// Emit Jcc rel32 with a zero displacement. cc is the second opcode byte
        /// (0x84=JZ, 0x85=JNZ, 0x87=JA, ...). Returns the displacement position.
        std::size_t jcc_rel32_placeholder(std::uint8_t cc) {
            b(0x0f);
            b(cc);
            const std::size_t disp = size_;
            d32(0);
            return disp;
        }
        /// Patch a rel32 displacement previously emitted at disp_pos to target_off;
        /// both positions are byte offsets relative to the start of the block.
        void patch_rel32(std::size_t disp_pos, std::size_t target_off) {
            if (disp_pos + 4 > size_)
                return;
            const auto rel = static_cast<std::int64_t>(target_off) -
                             static_cast<std::int64_t>(disp_pos + 4);
            const auto u = static_cast<std::uint32_t>(rel);
            for (unsigned i = 0; i < 4; ++i)
                buf_[disp_pos + i] = std::uint8_t(u >> (i * 8));
        }

    private:
        bool instruction_emission_ = false;
        std::size_t instruction_limit_ = 0;
        void prepare_write(std::size_t n) {
            if (!instruction_emission_) {
                ensure_capacity(size_ + n);
            } else if (size_ <= instruction_limit_ &&
                       n <= instruction_limit_ - size_) {
                assert(n <= cap_ - size_);
            } else {
                assert(false && "instruction emission exceeded reserved byte budget");
                ensure_capacity(size_ + n);
            }
        }
        void ensure_capacity(std::size_t needed) {
            if (needed <= cap_) return;
            std::size_t next = cap_ ? cap_ : 256;
            while (next < needed) next *= 2;
            auto grown = std::make_unique<std::uint8_t[]>(next);
            if (size_ != 0) std::memcpy(grown.get(), buf_.get(), size_);
            buf_ = std::move(grown);
            cap_ = next;
        }

        std::unique_ptr<std::uint8_t[]> buf_;
        std::size_t cap_ = 0;
        std::size_t size_ = 0;
    };

} // namespace cvm2::jit::x86_64
