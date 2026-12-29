#include <cstdint>
#include <initializer_list>

#include "cvm2/jit/frontend/riscv/decode.hpp"
#include "framework/framework.hpp"

using namespace cvm2::jit::frontend::riscv;
using cvm2test::check;

namespace {
constexpr std::uint32_t r(std::uint32_t f7, std::uint32_t rs2, std::uint32_t rs1,
                          std::uint32_t f3, std::uint32_t rd, std::uint32_t opc = 0x33) {
    return (f7 << 25) | (rs2 << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | opc;
}
constexpr std::uint32_t i(std::uint32_t imm, std::uint32_t rs1, std::uint32_t f3,
                          std::uint32_t rd, std::uint32_t opc) {
    return ((imm & 0xfff) << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | opc;
}
constexpr std::uint32_t s(std::uint32_t imm, std::uint32_t rs2, std::uint32_t rs1,
                          std::uint32_t f3) {
    return ((imm >> 5) << 25) | (rs2 << 20) | (rs1 << 15) | (f3 << 12) |
           ((imm & 31) << 7) | 0x23;
}
constexpr std::uint32_t b(std::uint32_t imm, std::uint32_t rs2, std::uint32_t rs1,
                          std::uint32_t f3) {
    return (((imm >> 12) & 1) << 31) | (((imm >> 5) & 0x3f) << 25) |
           (rs2 << 20) | (rs1 << 15) | (f3 << 12) | (((imm >> 1) & 0xf) << 8) |
           (((imm >> 11) & 1) << 7) | 0x63;
}
constexpr std::uint32_t j(std::uint32_t imm, std::uint32_t rd) {
    return (((imm >> 20) & 1) << 31) | (((imm >> 1) & 0x3ff) << 21) |
           (((imm >> 11) & 1) << 20) | (((imm >> 12) & 0xff) << 12) | (rd << 7) | 0x6f;
}
void expect(std::uint32_t raw, guest_op op, bool jit, std::int64_t imm = 0) {
    const auto d = decode(raw);
    check(d.length == 4, "instruction length is four");
    check(d.op == op, "decoded operation matches expected operation");
    check(d.jit_able == jit, "JIT classification matches expectation");
    check(d.imm == imm, "decoded immediate matches expectation");
}
}

CVMT_CASE(riscv_decode_jit_alu_shift_upper) {
    // Every base register ALU operation and all immediate ALU operations.
    expect(r(0, 2, 1, 0, 3), guest_op::add, true);
    expect(r(0x20, 2, 1, 0, 3), guest_op::sub, true);
    expect(r(0, 2, 1, 7, 3), guest_op::bit_and, true);
    expect(r(0, 2, 1, 6, 3), guest_op::bit_or, true);
    expect(r(0, 2, 1, 4, 3), guest_op::bit_xor, true);
    expect(r(0, 2, 1, 2, 3), guest_op::slt, true);
    expect(r(0, 2, 1, 3, 3), guest_op::sltu, true);
    expect(r(0, 2, 1, 1, 3), guest_op::sll, true);
    expect(r(0, 2, 1, 5, 3), guest_op::srl, true);
    expect(r(0x20, 2, 1, 5, 3), guest_op::sra, true);
    expect(i(0xfff, 1, 0, 3, 0x13), guest_op::addi, true, -1);
    expect(i(2, 1, 7, 3, 0x13), guest_op::andi, true, 2);
    expect(i(2, 1, 6, 3, 0x13), guest_op::ori, true, 2);
    expect(i(2, 1, 4, 3, 0x13), guest_op::xori, true, 2);
    expect(i(2, 1, 2, 3, 0x13), guest_op::slti, true, 2);
    expect(i(2, 1, 3, 3, 0x13), guest_op::sltiu, true, 2);
    expect(i(63, 1, 1, 3, 0x13), guest_op::slli, true, 63);
    expect(i(32, 1, 5, 3, 0x13), guest_op::srli, true, 32);
    expect(i(0x420, 1, 5, 3, 0x13), guest_op::srai, true, 32);
    expect(0x800000b7, guest_op::lui, true, -2147483648LL);
    expect(0x80000097, guest_op::auipc, true, -2147483648LL);

    const auto x0 = decode(i(7, 1, 0, 0, 0x13));
    check(x0.op == guest_op::addi && x0.rd == 0 && x0.jit_able,
          "rd=x0 remains ordinary decoded metadata");
}

CVMT_CASE(riscv_decode_non_jit_groups) {
    // Loads LB/LH/LW/LD/LBU/LHU/LWU and stores SB/SH/SW/SD.
    for (unsigned f3 = 0; f3 <= 6; ++f3) expect(i(0xfff, 1, f3, 0, 0x03), guest_op::load, false, -1);
    for (unsigned f3 = 0; f3 <= 3; ++f3) expect(s(0xffe, 2, 1, f3), guest_op::store, false, -2);
    for (unsigned f3 : {0u, 1u, 4u, 5u, 6u, 7u})
        expect(b(0x1ffe, 2, 1, f3), guest_op::branch, false, -2);
    for (unsigned f3 : {0u, 1u, 4u, 5u, 6u, 7u})
        expect(b(0x0ffe, 2, 1, f3), guest_op::branch, false, 4094);
    expect(j(0x1ffffe, 1), guest_op::jal, false, -2);
    expect(i(0xfff, 1, 0, 2, 0x67), guest_op::jalr, false, -1);
    expect(0x0000000f, guest_op::misc, false);
    expect(0x0000100f, guest_op::misc, false);
    expect(0x00000073, guest_op::system, false);
    expect(0x00009073, guest_op::system, false);
}

CVMT_CASE(riscv_decode_compressed_and_invalid) {
    const auto compressed = decode(0x00000001);
    check(compressed.length == 2 && compressed.op == guest_op::addi &&
              compressed.rd == 0 && compressed.rs1 == 0 && compressed.imm == 0 &&
              compressed.jit_able,
          "C.NOP is a canonical JIT-able addi x0,x0,0");
    check(!decode_for<cvm2::isa::rv64i>(0x0001).jit_able &&
              decode_for<cvm2::isa::rv64i, cvm2::isa::c>(0x0001).jit_able,
          "C.NOP JIT admission follows the configured C extension");
    check(decode(i(0x400, 0, 1, 0, 0x13)).op == guest_op::invalid,
          "illegal SLLI funct6 rejected");
    check(decode(i(0x220, 0, 5, 0, 0x13)).op == guest_op::invalid,
          "illegal shift funct6 rejected");
    check(decode(r(1, 0, 0, 0, 0)).op == guest_op::invalid,
          "unsupported OP encoding rejected");
    check(decode(i(0, 0, 7, 0, 0x03)).op == guest_op::invalid,
          "reserved load funct3 rejected");
    check(decode(s(0, 0, 0, 4)).op == guest_op::invalid,
          "reserved store funct3 rejected");
    check(decode(b(0, 0, 0, 2)).op == guest_op::invalid,
          "reserved branch funct3 rejected");
    check(decode(i(0, 0, 1, 0, 0x67)).op == guest_op::invalid,
          "reserved JALR funct3 rejected");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
