// RV64I word-size integer (*W) frontend decode: OP-IMM-32 (0x1B) and OP-32
// (0x3B) legality, immediates, shift-count width, and category routing guards.

#include <cstdint>
#include <initializer_list>

#include "cvm2/jit/frontend/riscv/decode.hpp"
#include "framework/framework.hpp"

using namespace cvm2::jit::frontend::riscv;
using cvm2test::check;

namespace {
constexpr std::uint32_t r(std::uint32_t f7, std::uint32_t rs2, std::uint32_t rs1,
                          std::uint32_t f3, std::uint32_t rd, std::uint32_t opc) {
    return (f7 << 25) | (rs2 << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | opc;
}
constexpr std::uint32_t i(std::uint32_t imm, std::uint32_t rs1, std::uint32_t f3,
                          std::uint32_t rd, std::uint32_t opc) {
    return ((imm & 0xfff) << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | opc;
}
void expect(std::uint32_t raw, guest_op op, bool jit, std::int64_t imm = 0) {
    const auto d = decode(raw);
    check(d.length == 4, "instruction length is four");
    check(d.op == op, "decoded operation matches expected operation");
    check(d.jit_able == jit, "JIT classification matches expectation");
    check(d.imm == imm, "decoded immediate matches expectation");
}
void expect_rejected(std::uint32_t raw) {
    const auto d = decode(raw);
    check(d.length == 4, "rejected word encoding is still a 32-bit instruction");
    check(d.op == guest_op::invalid, "illegal word encoding must not classify");
    check(!d.jit_able, "illegal word encoding must not be JIT-able");
}
} // namespace

CVMT_CASE(riscv_decode_rv64w_register_ops) {
    expect(r(0, 2, 1, 0, 3, 0x3B), guest_op::addw, true);
    expect(r(0x20, 2, 1, 0, 3, 0x3B), guest_op::subw, true);
    expect(r(0, 2, 1, 1, 3, 0x3B), guest_op::sllw, true);
    expect(r(0, 2, 1, 5, 3, 0x3B), guest_op::srlw, true);
    expect(r(0x20, 2, 1, 5, 3, 0x3B), guest_op::sraw, true);

    const auto subw = decode(r(0x20, 0x1f, 0x1e, 0, 0x1d, 0x3B));
    check(subw.rd == 0x1d && subw.rs1 == 0x1e && subw.rs2 == 0x1f &&
              subw.funct3 == 0 && subw.funct7 == 0x20,
          "SUBW preserves rd/rs1/rs2/funct fields");
    const auto sraw = decode(r(0x20, 0x1f, 0x1e, 5, 0x1d, 0x3B));
    check(sraw.rd == 0x1d && sraw.rs1 == 0x1e && sraw.rs2 == 0x1f &&
              sraw.funct3 == 5 && sraw.funct7 == 0x20,
          "SRAW preserves rd/rs1/rs2/funct fields");
}

CVMT_CASE(riscv_decode_rv64w_immediate_ops) {
    // ADDIW carries a full 12-bit signed immediate in inst[31:20].
    expect(i(0x000, 1, 0, 3, 0x1B), guest_op::addiw, true, 0);
    expect(i(0x001, 1, 0, 3, 0x1B), guest_op::addiw, true, 1);
    expect(i(0x7ff, 1, 0, 3, 0x1B), guest_op::addiw, true, 2047);
    expect(i(0x800, 1, 0, 3, 0x1B), guest_op::addiw, true, -2048);
    expect(i(0xfff, 1, 0, 3, 0x1B), guest_op::addiw, true, -1);
    expect(i(0x123, 5, 0, 7, 0x1B), guest_op::addiw, true, 0x123);

    // SLLIW/SRLIW/SRAIW use funct7=0/0/0x20 and a five-bit shamt in inst[24:20].
    for (unsigned shamt = 0; shamt < 32; ++shamt) {
        expect(r(0x00, shamt, 1, 1, 3, 0x1B), guest_op::slliw, true, shamt);
        expect(r(0x00, shamt, 1, 5, 3, 0x1B), guest_op::srliw, true, shamt);
        expect(r(0x20, shamt, 1, 5, 3, 0x1B), guest_op::sraiw, true, shamt);
    }
    const auto sraiw = decode(r(0x20, 0x1f, 0x1e, 5, 0x1d, 0x1B));
    check(sraiw.rd == 0x1d && sraiw.rs1 == 0x1e && sraiw.imm == 31 &&
              sraiw.funct3 == 5 && sraiw.funct7 == 0x20,
          "SRAIW preserves fields and decodes shamt=31");
}

CVMT_CASE(riscv_decode_rv64w_rejects_illegal_encodings) {
    // SLLIW/SRLIW: bit 25 is the shamt MSB for RV32 only; on RV64 it belongs
    // to funct7, so any set bit in funct7 makes the encoding illegal.
    expect_rejected(r(0x01, 5, 1, 1, 3, 0x1B));  // SLLIW with shamt bit5=1
    expect_rejected(r(0x20, 5, 1, 1, 3, 0x1B));  // SLLIW with funct7=0x20
    expect_rejected(r(0x40, 5, 1, 1, 3, 0x1B));  // SLLIW with bit31 set
    expect_rejected(r(0x01, 5, 1, 5, 3, 0x1B));  // SRLIW with shamt bit5=1
    expect_rejected(r(0x21, 5, 1, 5, 3, 0x1B));  // SRAIW with an extra bit
    expect_rejected(r(0x60, 5, 1, 5, 3, 0x1B));

    // OP-IMM-32 only defines funct3=0/1/5.
    for (unsigned f3 : {2u, 3u, 4u, 6u, 7u})
        expect_rejected(r(0, 0, 1, f3, 3, 0x1B));

    // OP-32 base integer encodings only; M-extension funct7=0x01 (*W mul/div)
    // and other funct7/funct3 combinations must stay out of the JIT.
    for (unsigned f3 : {0u, 1u, 5u})
        expect_rejected(r(0x01, 2, 1, f3, 3, 0x3B));
    for (unsigned f3 : {2u, 3u, 4u, 6u, 7u})
        expect_rejected(r(0, 2, 1, f3, 3, 0x3B));
    expect_rejected(r(0x20, 2, 1, 1, 3, 0x3B));  // funct7=0x20, funct3=1
    expect_rejected(r(0x20, 2, 1, 2, 3, 0x3B));
    expect_rejected(r(0x10, 2, 1, 0, 3, 0x3B));
    expect_rejected(r(0x40, 2, 1, 0, 3, 0x3B));

    // Compressed word operations normalize to the existing RV64I word ops.
    const auto addiw_c = decode(0x2285); // c.addiw x5, 1
    check(addiw_c.length == 2 && addiw_c.op == guest_op::addiw && addiw_c.jit_able &&
              addiw_c.rd == 5 && addiw_c.rs1 == 5 && addiw_c.imm == 1,
          "C.ADDIW maps to ADDIW");
    const auto subw_c = decode(0x9D0D); // c.subw x10, x11
    check(subw_c.length == 2 && subw_c.op == guest_op::subw && subw_c.jit_able &&
              subw_c.rd == 10 && subw_c.rs1 == 10 && subw_c.rs2 == 11,
          "C.SUBW maps to SUBW");
    const auto addw_c = decode(0x9D2D); // c.addw x10, x11
    check(addw_c.length == 2 && addw_c.op == guest_op::addw && addw_c.jit_able &&
              addw_c.rd == 10 && addw_c.rs1 == 10 && addw_c.rs2 == 11,
          "C.ADDW maps to ADDW");
}

CVMT_CASE(riscv_decode_rv64w_classification_and_existing_ops_unchanged) {
    check(is_word(guest_op::addw) && is_word(guest_op::subw) &&
              is_word(guest_op::addiw) && is_word(guest_op::sllw) &&
              is_word(guest_op::srlw) && is_word(guest_op::sraw) &&
              is_word(guest_op::slliw) && is_word(guest_op::srliw) &&
              is_word(guest_op::sraiw),
          "is_word covers all nine RV64I word operations");
    check(!is_word(guest_op::add) && !is_word(guest_op::slli) &&
              !is_word(guest_op::addi) && !is_word(guest_op::invalid),
          "non-word operations are not classified as word");
    check(!is_alu(guest_op::addw) && !is_alu(guest_op::addiw) &&
              !is_shift(guest_op::sllw) && !is_shift(guest_op::sraw) &&
              !is_shift(guest_op::slliw) && !is_shift(guest_op::sraiw),
          "word operations are disjoint from the ALU and shift categories");

    // Existing base operations keep their decode classification.
    expect(r(0, 2, 1, 0, 3, 0x33), guest_op::add, true);
    expect(r(0x20, 2, 1, 0, 3, 0x33), guest_op::sub, true);
    expect(i(2, 1, 0, 3, 0x13), guest_op::addi, true, 2);
    expect(i(63, 1, 1, 3, 0x13), guest_op::slli, true, 63);
    expect(i(63, 1, 5, 3, 0x13), guest_op::srli, true, 63);
    expect(i(0x420, 1, 5, 3, 0x13), guest_op::srai, true, 32);
    expect(r(1, 2, 1, 0, 3, 0x33), guest_op::invalid, false); // M extension
    expect(i(15, 1, 2, 0, 0x03), guest_op::load, false, 15);
    expect(i(0, 2, 3, 0, 0x23), guest_op::store, false, 0);
    expect(i(0, 1, 0, 2, 0x67), guest_op::jalr, false, 0);
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
