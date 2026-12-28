// RV64C base integer and D-dependent compressed instruction coverage.
// Zcb instructions are covered separately in zcb.cpp and intentionally omitted here.

#include <cstdint>
#include <cstdio>
#include <variant>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {
    namespace isa = cvm2::isa;
    using cvm2test::check;
    using machine = cvm2::test_vm<isa::rv64i, isa::c, isa::f, isa::d>;
    constexpr std::uint64_t code = 0x1000;
    constexpr std::uint64_t data = 0x2000;

    constexpr std::uint16_t q0(unsigned funct3) { return static_cast<std::uint16_t>((funct3 << 13) | 0u); }
    constexpr std::uint16_t q1(unsigned funct3) { return static_cast<std::uint16_t>((funct3 << 13) | 1u); }
    constexpr std::uint16_t q2(unsigned funct3) { return static_cast<std::uint16_t>((funct3 << 13) | 2u); }

    constexpr std::uint16_t ci(unsigned funct3, unsigned rd, unsigned imm) {
        return static_cast<std::uint16_t>(q1(funct3) | ((imm & 0x1Fu) << 2) |
                                          ((rd & 0x1Fu) << 7) | ((imm & 0x20u) << 7));
    }
    constexpr std::uint16_t ci_compact(unsigned funct3, unsigned rd_prime, unsigned imm) {
        return static_cast<std::uint16_t>(q1(funct3) | ((imm & 0x1Fu) << 2) |
                                          ((rd_prime - 8u) << 7) | ((imm & 0x20u) << 7));
    }
    constexpr std::uint16_t ci_q2(unsigned funct3, unsigned rd, unsigned imm) {
        return static_cast<std::uint16_t>(q2(funct3) | ((imm & 0x1Fu) << 2) |
                                          ((rd & 0x1Fu) << 7) | ((imm & 0x20u) << 7));
    }
    constexpr std::uint16_t ciw_addi4spn(unsigned rd_prime, unsigned nzuimm) {
        return static_cast<std::uint16_t>(q0(0) | ((nzuimm & 0xF0u) << 3) | ((nzuimm & 0x0Cu) << 9) |
                                          ((nzuimm & 0x02u) << 4) | ((nzuimm & 0x01u) << 6) |
                                          ((rd_prime - 8u) << 2));
    }
    constexpr std::uint16_t cl(unsigned funct3, unsigned rd_prime, unsigned rs1_prime, unsigned imm) {
        const auto off = ((imm & 0x38u) << 7) | ((imm & 0x04u) << 4) | ((imm & 0x40u) >> 1);
        return static_cast<std::uint16_t>(q0(funct3) | off | ((rs1_prime - 8u) << 7) |
                                          ((rd_prime - 8u) << 2));
    }
    constexpr std::uint16_t cs(unsigned funct3, unsigned rs1_prime, unsigned rs2_prime, unsigned imm) {
        const auto off = ((imm & 0x38u) << 7) | ((imm & 0x04u) << 4) | ((imm & 0x40u) >> 1);
        return static_cast<std::uint16_t>(q0(funct3) | off | ((rs1_prime - 8u) << 7) |
                                          ((rs2_prime - 8u) << 2));
    }
    constexpr std::uint16_t cldcsd(unsigned funct3, unsigned reg_prime, unsigned base_prime,
                                   unsigned imm) {
        const auto off = ((imm & 0x38u) << 7) | ((imm & 0xC0u) >> 1);
        return static_cast<std::uint16_t>(q0(funct3) | off | ((base_prime - 8u) << 7) |
                                          ((reg_prime - 8u) << 2));
    }
    constexpr std::uint16_t ca(unsigned funct2, bool bit12, unsigned rd_prime, unsigned rs2_prime) {
        return static_cast<std::uint16_t>(q1(4) | (3u << 10) | (bit12 ? 0x1000u : 0u) |
                                          ((rd_prime - 8u) << 7) | ((funct2 & 3u) << 5) |
                                          ((rs2_prime - 8u) << 2));
    }
    constexpr std::uint16_t cr(unsigned funct3, bool bit12, unsigned rd, unsigned rs2) {
        return static_cast<std::uint16_t>(q2(funct3) | (bit12 ? 0x1000u : 0u) |
                                          ((rd & 0x1Fu) << 7) | ((rs2 & 0x1Fu) << 2));
    }
    constexpr std::uint16_t stack_load(unsigned funct3, unsigned rd, unsigned imm,
                                       bool doubleword) {
        const auto off = doubleword
            ? (((imm & 0x18u) << 2) | ((imm & 0x20u) << 7) | ((imm & 0x1C0u) >> 4))
            : (((imm & 0x1Cu) << 2) | ((imm & 0x20u) << 7) | ((imm & 0xC0u) >> 4));
        return static_cast<std::uint16_t>(q2(funct3) | off | ((rd & 0x1Fu) << 7));
    }
    constexpr std::uint16_t stack_store(unsigned funct3, unsigned rs2, unsigned imm,
                                        bool doubleword) {
        const auto off = doubleword
            ? (((imm & 0x38u) << 7) | ((imm & 0x1C0u) << 1))
            : (((imm & 0x3Cu) << 7) | ((imm & 0xC0u) << 1));
        return static_cast<std::uint16_t>(q2(funct3) | off | ((rs2 & 0x1Fu) << 2));
    }
    constexpr std::uint16_t cj(unsigned funct3, int offset) {
        const auto imm = static_cast<unsigned>(offset) & 0x0FFFu;
        const auto bits = ((imm & 0x800u) << 1) | ((imm & 0x010u) << 7) |
                          ((imm & 0x300u) << 1) | ((imm & 0x400u) >> 2) |
                          ((imm & 0x040u) << 1) | ((imm & 0x080u) >> 1) |
                          ((imm & 0x00Eu) << 2) | ((imm & 0x020u) >> 3);
        return static_cast<std::uint16_t>(q1(funct3) | bits);
    }
    constexpr std::uint16_t cb(unsigned funct3, unsigned rs1_prime, int offset) {
        const auto imm = static_cast<unsigned>(offset) & 0x01FFu;
        const auto bits = ((imm & 0x100u) << 4) | ((imm & 0x018u) << 7) |
                          ((imm & 0x080u) >> 1) | ((imm & 0x040u) >> 1) |
                          ((imm & 0x006u) << 2) | ((imm & 0x020u) >> 3);
        return static_cast<std::uint16_t>(q1(funct3) | bits | ((rs1_prime - 8u) << 7));
    }
    constexpr std::uint16_t addi16sp(int immediate) {
        const auto imm = static_cast<unsigned>(immediate) & 0x03Fu;
        const auto bits = ((imm & 0x01u) << 6) | ((imm & 0x02u) << 1) |
                          ((imm & 0x04u) << 3) | ((imm & 0x18u) << 1) |
                          ((imm & 0x20u) << 7);
        return static_cast<std::uint16_t>(q1(3) | (2u << 7) | bits);
    }

    void reset(machine& m, std::uint64_t pc = code) { m.regs().pc = pc; }
    cvm2::trap_ptr step16(machine& m, std::uint16_t inst) {
        m.mem().template store<std::uint16_t>(m.pc(), inst);
        return m.step();
    }
    bool illegal(machine& m, std::uint16_t inst) {
        reset(m);
        auto trap = step16(m, inst);
        return trap && std::holds_alternative<cvm2::illegal_instruction>(*trap);
    }

    void illegal_preserves_state(machine& m, std::uint16_t inst, unsigned rd,
                                 std::uint64_t value) {
        reset(m);
        m.regs().x.st(rd, value);
        const auto trap = step16(m, inst);
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              "reserved C encoding must trap as illegal instruction");
        check(m.pc() == code, "illegal C instruction must leave PC unchanged");
        check(m.regs().x.ld(rd) == value, "illegal C instruction must not write rd");
    }
}

CVMT_CASE(rv64c_q0_integer_and_d_memory_families) {
    machine m{0x5000};
    m.regs().x.st(2, data);
    m.regs().x.st(8, data);
    m.regs().x.st(9, 0xAABB'CCDD'1122'3344ull);
    m.regs().x.st(10, 0x8877'6655'4433'2211ull);

    check(!step16(m, ciw_addi4spn(9, 0x09)) && m.regs().x.ld(9) == data + 0x24,
          "C.ADDI4SPN uses the scattered nonzero immediate");
    reset(m);
    m.regs().x.st(8, data);
    m.mem().template store<std::uint32_t>(data + 0x44, 0x8001'2345u);
    check(!step16(m, cl(2, 10, 8, 0x44)) && m.regs().x.ld(10) == 0xFFFF'FFFF'8001'2345ull,
          "C.LW sign-extends and uses its scattered offset");
    reset(m);
    m.regs().x.st(8, data);
    m.mem().template store<std::uint64_t>(data + 0xD8, 0x0123'4567'89AB'CDEFULL);
    check(!step16(m, cldcsd(3, 11, 8, 0xD8)) && m.regs().x.ld(11) == 0x0123'4567'89AB'CDEFULL,
          "C.LD loads the full register-group value");
    reset(m);
    m.regs().x.st(8, data);
    m.regs().x.st(9, 0xAABB'CCDD'1122'3344ull);
    const auto sw_trap = step16(m, cs(6, 8, 9, 0x44));
    check(!sw_trap, "C.SW should execute without a trap");
    check(m.mem().template load<std::uint32_t>(data + 0x44).value == 0x1122'3344u,
          "C.SW stores the low word at its scattered offset");
    reset(m);
    m.regs().x.st(8, data);
    m.regs().x.st(10, 0x8877'6655'4433'2211ull);
    check(!step16(m, cldcsd(7, 10, 8, 0xD8)) &&
              m.mem().template load<std::uint64_t>(data + 0xD8).value == 0x8877'6655'4433'2211ull,
          "C.SD stores the full doubleword");

    reset(m);
    m.regs().x.st(8, data);
    m.regs().f.st(9, 0x3FF0'0000'0000'0000ull);
    m.mem().template store<std::uint64_t>(data + 0xD8, 0x4009'0000'0000'0000ull);
    check(!step16(m, cldcsd(1, 10, 8, 0xD8)) &&
              m.regs().f.ld(10) == 0x4009'0000'0000'0000ull,
          "C.FLD is available with D and loads the compressed doubleword");
    reset(m);
    m.regs().x.st(8, data);
    check(!step16(m, cldcsd(5, 9, 8, 0xD8)) &&
              m.mem().template load<std::uint64_t>(data + 0xD8).value == 0x3FF0'0000'0000'0000ull,
          "C.FSD is available with D and stores the compressed doubleword");
}

CVMT_CASE(rv64c_q1_integer_alu_and_control_families) {
    machine m{0x5000};
    m.regs().x.st(10, 9);
    check(!step16(m, ci(0, 10, 3)) && m.regs().x.ld(10) == 12, "C.ADDI updates rd");
    reset(m);
    m.regs().x.st(0, 0);
    check(!step16(m, ci(0, 0, 0)) && m.pc() == code + 2 && m.regs().x.ld(0) == 0,
          "C.NOP hint advances without changing x0");
    reset(m);
    m.regs().x.st(10, 0x7FFF'FFFFu);
    check(!step16(m, ci(1, 10, 1)) && m.regs().x.ld(10) == 0xFFFF'FFFF'8000'0000ull,
          "C.ADDIW wraps at 32 bits and sign-extends");
    reset(m);
    check(!step16(m, ci(2, 11, 0x3F)) && m.regs().x.ld(11) == ~std::uint64_t{0},
          "C.LI sign-extends its six-bit immediate");
    reset(m);
    m.regs().x.st(2, 0x3000);
    check(!step16(m, addi16sp(2)) && m.regs().x.ld(2) == 0x3020,
          "C.ADDI16SP scales and adds its nonzero immediate");
    reset(m);
    check(!step16(m, ci(3, 11, 1)) && m.regs().x.ld(11) == 0x1000,
          "C.LUI constructs a sign-extended upper immediate");

    reset(m);
    m.regs().x.st(10, 0x8000'0000'0000'0000ull);
    check(!step16(m, ci_compact(4, 10, 1)) && m.regs().x.ld(10) == 0x4000'0000'0000'0000ull,
          "C.SRLI uses the six-bit RV64 shift amount");
    reset(m);
    m.regs().x.st(10, 0x8000'0000'0000'0000ull);
    check(!step16(m, ci_compact(4, 10, 0x21) | (1u << 10)) &&
              m.regs().x.ld(10) == 0xFFFF'FFFF'C000'0000ull,
          "C.SRAI sign-fills at the RV64 width");
    reset(m);
    m.regs().x.st(10, 0xFFFF'0000'1234'5678ull);
    check(!step16(m, ci_compact(4, 10, 0x3F) | (2u << 10)) &&
              m.regs().x.ld(10) == 0xFFFF'0000'1234'5678ull,
          "C.ANDI sign-extends its negative immediate before masking");
    reset(m);
    m.regs().x.st(10, 0xF0);
    m.regs().x.st(11, 0x30);
    check(!step16(m, ca(0, false, 10, 11)) && m.regs().x.ld(10) == 0xC0,
          "C.SUB operates on the compact-register group");
    reset(m);
    m.regs().x.st(10, 0xAA);
    m.regs().x.st(11, 0x0F);
    check(!step16(m, ca(1, false, 10, 11)) && m.regs().x.ld(10) == 0xA5,
          "C.XOR operates on the compact-register group");
    reset(m);
    m.regs().x.st(10, 0xA0);
    m.regs().x.st(11, 0x0F);
    check(!step16(m, ca(2, false, 10, 11)) && m.regs().x.ld(10) == 0xAF,
          "C.OR operates on the compact-register group");
    reset(m);
    m.regs().x.st(10, 0xAF);
    m.regs().x.st(11, 0x0F);
    check(!step16(m, ca(3, false, 10, 11)) && m.regs().x.ld(10) == 0x0F,
          "C.AND operates on the compact-register group");
    reset(m);
    m.regs().x.st(10, 0x7FFF'FFFFull);
    m.regs().x.st(11, 0xFFFF'FFFFull);
    check(!step16(m, ca(0, true, 10, 11)) && m.regs().x.ld(10) == 0xFFFF'FFFF'8000'0000ull,
          "C.SUBW sign-extends its negative 32-bit result");
    reset(m);
    m.regs().x.st(10, 0x7FFF'FFFFull);
    m.regs().x.st(11, 1);
    check(!step16(m, ca(1, true, 10, 11)) && m.regs().x.ld(10) == 0xFFFF'FFFF'8000'0000ull,
          "C.ADDW sign-extends its 32-bit result");

    reset(m);
    check(!step16(m, cj(5, 12)) && m.pc() == code + 12, "C.J applies the scattered forward offset");
    reset(m);
    m.regs().x.st(10, 0);
    check(!step16(m, cb(6, 10, -8)) && m.pc() == code - 8, "C.BEQZ branches backward when zero");
    reset(m);
    m.regs().x.st(10, 0);
    check(!step16(m, cb(7, 10, 10)) && m.pc() == code + 2,
          "C.BNEZ falls through when its compact source is zero-false");
}

CVMT_CASE(rv64c_q2_stack_register_and_d_memory_families) {
    machine m{0x5000};
    m.regs().x.st(10, 3);
    check(!step16(m, ci_q2(0, 10, 40)) && m.regs().x.ld(10) == (std::uint64_t{3} << 40),
          "C.SLLI uses the six-bit RV64 shift amount");
    reset(m);
    m.regs().x.st(2, data);
    m.mem().template store<std::uint32_t>(data + 0x7C, 0x8000'0001u);
    check(!step16(m, stack_load(2, 10, 0x7C, false)) &&
              m.regs().x.ld(10) == 0xFFFF'FFFF'8000'0001ull,
          "C.LWSP sign-extends the loaded word");
    reset(m);
    m.regs().x.st(2, data);
    m.mem().template store<std::uint64_t>(data + 0xF8, 0x0123'4567'89AB'CDEFULL);
    check(!step16(m, stack_load(3, 11, 0xF8, true)) &&
              m.regs().x.ld(11) == 0x0123'4567'89AB'CDEFULL,
          "C.LDSP loads from the stack-relative offset");
    reset(m);
    m.regs().x.st(2, data);
    m.regs().x.st(12, 0xCAFE'BABE'1234'5678ull);
    check(!step16(m, stack_store(6, 12, 0x7C, false)) &&
              m.mem().template load<std::uint32_t>(data + 0x7C).value == 0x1234'5678u,
          "C.SWSP stores the low word from an integer register");
    reset(m);
    m.regs().x.st(2, data);
    m.regs().x.st(12, 0xCAFE'BABE'1234'5678ull);
    check(!step16(m, stack_store(7, 12, 0xF8, true)) &&
              m.mem().template load<std::uint64_t>(data + 0xF8).value == 0xCAFE'BABE'1234'5678ull,
          "C.SDSP stores a full doubleword");

    reset(m);
    m.regs().x.st(10, 0x3001);
    check(!step16(m, cr(4, false, 10, 0)) && m.pc() == 0x3000,
          "C.JR clears target bit zero and does not write a link");
    reset(m);
    m.regs().x.st(10, 0x3000);
    check(!step16(m, cr(4, false, 11, 10)) && m.regs().x.ld(11) == 0x3000,
          "C.MV copies a nonzero source register");
    reset(m);
    m.regs().x.st(10, 0x3000);
    check(!step16(m, cr(4, true, 10, 0)) && m.pc() == 0x3000 &&
              m.regs().x.ld(1) == code + 2,
          "C.JALR jumps and writes the sequential return address");
    reset(m);
    m.regs().x.st(10, 4);
    m.regs().x.st(11, 7);
    check(!step16(m, cr(4, true, 10, 11)) && m.regs().x.ld(10) == 11,
          "C.ADD adds the encoded source to rd");
    reset(m);
    const auto ebreak = step16(m, cr(4, true, 0, 0));
    check(ebreak && std::holds_alternative<cvm2::environment_call>(*ebreak) && m.pc() == code,
          "C.EBREAK traps without advancing the PC");

    reset(m);
    m.regs().x.st(2, data);
    m.regs().f.st(10, 0x4009'0000'0000'0000ull);
    m.mem().template store<std::uint64_t>(data + 0xF8, 0x3FF0'0000'0000'0000ull);
    check(!step16(m, stack_load(1, 11, 0xF8, true)) &&
              m.regs().f.ld(11) == 0x3FF0'0000'0000'0000ull,
          "C.FLDSP loads a doubleword into an FP register");
    reset(m);
    m.regs().x.st(2, data);
    check(!step16(m, stack_store(5, 10, 0xF8, true)) &&
              m.mem().template load<std::uint64_t>(data + 0xF8).value == 0x4009'0000'0000'0000ull,
          "C.FSDSP stores a doubleword from an FP register");
}

CVMT_CASE(rv64c_reserved_encodings_and_extension_gating) {
    machine m{0x5000};
    check(illegal(m, ciw_addi4spn(9, 0)), "C.ADDI4SPN with zero immediate is reserved");
    check(illegal(m, addi16sp(0)), "C.ADDI16SP with zero immediate is reserved");
    check(illegal(m, ci(3, 0, 1)), "C.LUI with rd=x0 is reserved");
    check(illegal(m, ci(3, 11, 0)), "C.LUI with zero immediate is reserved");
    check(illegal(m, ci(1, 0, 1)), "C.ADDIW with rd=x0 is reserved");
    check(illegal(m, stack_load(2, 0, 4, false)), "C.LWSP with rd=x0 is reserved");
    check(illegal(m, stack_load(3, 0, 8, true)), "C.LDSP with rd=x0 is reserved");
    check(illegal(m, cr(4, false, 0, 0)), "C.JR with rs1=x0 is reserved");
    check(illegal(m, ca(2, true, 10, 11)), "C.ALU with bit12=1 and funct2=10 is reserved");
    check(illegal(m, ca(3, true, 10, 11)), "C.ALU with bit12=1 and funct2=11 is reserved");
    illegal_preserves_state(m, ca(2, true, 10, 11), 10, 0x1234'5678'9ABC'DEF0ull);
    using c_only = cvm2::vcpu<isa::rv64i, isa::c>;
    constexpr auto c_fld = cldcsd(1, 10, 8, 0);
    constexpr auto c_fsdsp = stack_store(5, 10, 0, true);
    check(cvm2::detail::exec::lookup(c_only::inst_map, c_fld) == nullptr,
          "C.FLD is unavailable without D");
    check(cvm2::detail::exec::lookup(c_only::inst_map, c_fsdsp) == nullptr,
          "C.FSDSP is unavailable without D");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}







