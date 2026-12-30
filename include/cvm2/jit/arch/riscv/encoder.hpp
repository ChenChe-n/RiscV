#pragma once

/// Small RV64I+M machine-code encoder. Instructions are stored little-endian.
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace cvm2::jit::riscv {
    class encoder {
    public:
        using byte_buffer = std::vector<std::uint8_t>;
        const byte_buffer& bytes() const noexcept { return code_; }
        byte_buffer take() noexcept { return std::move(code_); }
        std::size_t size() const noexcept { return code_.size(); }
        void clear() noexcept { code_.clear(); }
        void append_bytes(const void* src, std::size_t n) {
            const auto* p = static_cast<const std::uint8_t*>(src);
            code_.insert(code_.end(), p, p + n);
        }
        // Indirect call through base: jalr x1, base, 0. ra receives the return
        // address inside the JIT block. Kept separate from the protected jalr
        // overloads so plan 3C helper calls read explicitly at their use site.
        void jalr_ra(unsigned base) { emit32(i_type(0x67, 1, 0, base, 0)); }

    protected:
        void emit32(std::uint32_t word) {
            for (unsigned i = 0; i < 4; ++i) code_.push_back(static_cast<std::uint8_t>(word >> (8 * i)));
        }
        static constexpr std::uint32_t r_type(unsigned opcode, unsigned rd, unsigned f3,
                                               unsigned rs1, unsigned rs2, unsigned f7) {
            return (f7 << 25) | ((rs2 & 31) << 20) | ((rs1 & 31) << 15) |
                   ((f3 & 7) << 12) | ((rd & 31) << 7) | opcode;
        }
        static constexpr std::uint32_t i_type(unsigned opcode, unsigned rd, unsigned f3,
                                               unsigned rs1, std::int32_t imm) {
            return ((static_cast<std::uint32_t>(imm) & 0xfff) << 20) |
                   ((rs1 & 31) << 15) | ((f3 & 7) << 12) | ((rd & 31) << 7) | opcode;
        }
        static constexpr std::uint32_t s_type_f3(unsigned f3, unsigned rs2, unsigned rs1,
                                                 std::int32_t imm) {
            const auto u = static_cast<std::uint32_t>(imm) & 0xfff;
            return ((u >> 5) << 25) | ((rs2 & 31) << 20) | ((rs1 & 31) << 15) |
                   ((f3 & 7) << 12) | ((u & 31) << 7) | 0x23;
        }
        static constexpr std::uint32_t s_type(unsigned rs2, unsigned rs1, std::int32_t imm) {
            return s_type_f3(3, rs2, rs1, imm);
        }
        // B-type: imm[12|10:5] at bits 31:25, imm[4:1|11] at bits 11:7.
        static constexpr std::uint32_t b_type(unsigned f3, unsigned rs1, unsigned rs2,
                                               std::int32_t imm) {
            const auto u = static_cast<std::uint32_t>(imm);
            return (((u >> 12) & 1u) << 31) | (((u >> 5) & 0x3fu) << 25) |
                   ((rs2 & 31) << 20) | ((rs1 & 31) << 15) | ((f3 & 7) << 12) |
                   (((u >> 1) & 0xfu) << 8) | (((u >> 11) & 1u) << 7) | 0x63;
        }
        // J-type: imm[20|10:1|11|19:12] at bits 31:12.
        static constexpr std::uint32_t j_type(unsigned rd, std::int32_t imm) {
            const auto u = static_cast<std::uint32_t>(imm);
            return (((u >> 20) & 1u) << 31) | (((u >> 1) & 0x3ffu) << 21) |
                   (((u >> 11) & 1u) << 20) | (((u >> 12) & 0xffu) << 12) |
                   ((rd & 31) << 7) | 0x6f;
        }
        void addi(unsigned rd, unsigned rs1, std::int32_t imm) { emit32(i_type(0x13, rd, 0, rs1, imm)); }
        void andi(unsigned rd, unsigned rs1, std::int32_t imm) { emit32(i_type(0x13, rd, 7, rs1, imm)); }
        void ld(unsigned rd, unsigned base, std::size_t off) { emit32(i_type(0x03, rd, 3, base, static_cast<std::int32_t>(off))); }
        void lb(unsigned rd, unsigned base, std::size_t off) { emit32(i_type(0x03, rd, 0, base, static_cast<std::int32_t>(off))); }
        void lh(unsigned rd, unsigned base, std::size_t off) { emit32(i_type(0x03, rd, 1, base, static_cast<std::int32_t>(off))); }
        void lw(unsigned rd, unsigned base, std::size_t off) { emit32(i_type(0x03, rd, 2, base, static_cast<std::int32_t>(off))); }
        void lbu(unsigned rd, unsigned base, std::size_t off) { emit32(i_type(0x03, rd, 4, base, static_cast<std::int32_t>(off))); }
        void lhu(unsigned rd, unsigned base, std::size_t off) { emit32(i_type(0x03, rd, 5, base, static_cast<std::int32_t>(off))); }
        void lwu(unsigned rd, unsigned base, std::size_t off) { emit32(i_type(0x03, rd, 6, base, static_cast<std::int32_t>(off))); }
        void sd(unsigned src, unsigned base, std::size_t off) { emit32(s_type(src, base, static_cast<std::int32_t>(off))); }
        void sb(unsigned src, unsigned base, std::size_t off) { emit32(s_type_f3(0, src, base, static_cast<std::int32_t>(off))); }
        void sh(unsigned src, unsigned base, std::size_t off) { emit32(s_type_f3(1, src, base, static_cast<std::int32_t>(off))); }
        void sw(unsigned src, unsigned base, std::size_t off) { emit32(s_type_f3(2, src, base, static_cast<std::int32_t>(off))); }
        void add(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x33, rd, 0, a, b, 0)); }
        void sub(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x33, rd, 0, a, b, 0x20)); }
        void bit_and(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x33, rd, 7, a, b, 0)); }
        void bit_or(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x33, rd, 6, a, b, 0)); }
        void bit_xor(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x33, rd, 4, a, b, 0)); }
        void slt(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x33, rd, 2, a, b, 0)); }
        void sltu(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x33, rd, 3, a, b, 0)); }
        void sll(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x33, rd, 1, a, b, 0)); }
        void srl(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x33, rd, 5, a, b, 0)); }
        void sra(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x33, rd, 5, a, b, 0x20)); }
        void mul(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x33, rd, 0, a, b, 1)); }
        // RV64 word operations compute on the low 32 bits and sign-extend the
        // result to XLEN, matching the guest *W semantics directly.
        void addw(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x3b, rd, 0, a, b, 0)); }
        void subw(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x3b, rd, 0, a, b, 0x20)); }
        void sllw(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x3b, rd, 1, a, b, 0)); }
        void srlw(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x3b, rd, 5, a, b, 0)); }
        void sraw(unsigned rd, unsigned a, unsigned b) { emit32(r_type(0x3b, rd, 5, a, b, 0x20)); }
        void addiw(unsigned rd, unsigned a, std::int32_t imm) { emit32(i_type(0x1b, rd, 0, a, imm)); }
        void slliw(unsigned rd, unsigned a, unsigned shamt) {
            emit32(i_type(0x1b, rd, 1, a, static_cast<std::int32_t>(shamt & 31)));
        }
        void srliw(unsigned rd, unsigned a, unsigned shamt) {
            emit32(i_type(0x1b, rd, 5, a, static_cast<std::int32_t>(shamt & 31)));
        }
        void sraiw(unsigned rd, unsigned a, unsigned shamt) {
            emit32(i_type(0x1b, rd, 5, a,
                          static_cast<std::int32_t>(0x400 | (shamt & 31))));
        }
        void shift_imm(unsigned rd, unsigned a, unsigned shamt, unsigned f3, unsigned f6) {
            emit32((f6 << 26) | ((shamt & 63) << 20) | ((a & 31) << 15) |
                   ((f3 & 7) << 12) | ((rd & 31) << 7) | 0x13);
        }
        void lui(unsigned rd, std::uint32_t upper20) { emit32(((upper20 & 0xfffff) << 12) | ((rd & 31) << 7) | 0x37); }
        void auipc(unsigned rd, std::uint32_t upper20) { emit32(((upper20 & 0xfffff) << 12) | ((rd & 31) << 7) | 0x17); }
        void jalr(unsigned rd, unsigned base) { emit32(i_type(0x67, rd, 0, base, 0)); }
        void jalr(unsigned rd, unsigned base, std::int32_t imm) { emit32(i_type(0x67, rd, 0, base, imm)); }
        void jal(unsigned rd, std::int32_t imm) { emit32(j_type(rd, imm)); }
        void branch(unsigned f3, unsigned rs1, unsigned rs2, std::int32_t imm) {
            emit32(b_type(f3, rs1, rs2, imm));
        }
        std::uint32_t read_word(std::size_t off) const noexcept {
            return static_cast<std::uint32_t>(code_[off]) |
                   (static_cast<std::uint32_t>(code_[off + 1]) << 8) |
                   (static_cast<std::uint32_t>(code_[off + 2]) << 16) |
                   (static_cast<std::uint32_t>(code_[off + 3]) << 24);
        }
        void write_word(std::size_t off, std::uint32_t word) noexcept {
            for (unsigned i = 0; i < 4; ++i)
                code_[off + i] = static_cast<std::uint8_t>(word >> (8 * i));
        }
    private:
        byte_buffer code_;
    };
} // namespace cvm2::jit::riscv
