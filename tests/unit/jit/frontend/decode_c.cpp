// RV64C pure-integer ALU and integer load/store frontend decode: structural
// checks plus a differential semantic comparison against the interpreter
// (cvm2::vm<rv64i, c>).

#include <array>
#include <cstdint>
#include <format>
#include <string>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/frontend/riscv/decode.hpp"
#include "framework/framework.hpp"

using namespace cvm2::jit::frontend::riscv;
using cvm2test::check;

namespace {
    constexpr std::uint64_t code_base = 0x1000;
    constexpr std::uint64_t mem_size = 0x4000;

    using x_regs = std::array<std::uint64_t, 32>;

    // ------------------------------------------------------------ encoders
    constexpr std::uint16_t q0(unsigned funct3) {
        return static_cast<std::uint16_t>((funct3 << 13) | 0u);
    }
    constexpr std::uint16_t q1(unsigned funct3) {
        return static_cast<std::uint16_t>((funct3 << 13) | 1u);
    }
    constexpr std::uint16_t q2(unsigned funct3) {
        return static_cast<std::uint16_t>((funct3 << 13) | 2u);
    }

    // CI 六位字段：imm[4:0]=inst[6:2]，imm[5]=inst[12]。
    constexpr std::uint16_t ci_bits(unsigned rd, unsigned imm6) {
        return static_cast<std::uint16_t>(((imm6 & 0x1Fu) << 2) | ((rd & 0x1Fu) << 7) |
                                          ((imm6 & 0x20u) << 7));
    }
    // Q1 的 C.ADDI / C.LI / C.LUI / C.ADDIW。
    constexpr std::uint16_t ci(unsigned funct3, unsigned rd, unsigned imm6) {
        return static_cast<std::uint16_t>(q1(funct3) | ci_bits(rd, imm6));
    }
    // Q2 的 C.SLLI。
    constexpr std::uint16_t ci_q2(unsigned funct3, unsigned rd, unsigned imm6) {
        return static_cast<std::uint16_t>(q2(funct3) | ci_bits(rd, imm6));
    }
    // Q1 funct3=4 的 CI 子族：funct2=0/1/2 分别为 C.SRLI / C.SRAI / C.ANDI。
    constexpr std::uint16_t ci_compact(unsigned funct2, unsigned rd_prime, unsigned imm6) {
        return static_cast<std::uint16_t>(q1(4) | (funct2 << 10) | ((imm6 & 0x1Fu) << 2) |
                                          (((rd_prime - 8u) & 7u) << 7) |
                                          ((imm6 & 0x20u) << 7));
    }
    // Q1 funct3=4 funct2=3：C.SUB / C.XOR / C.OR / C.AND（bit12=0）；
    // bit12=1 为 C.SUBW / C.ADDW 或保留。
    constexpr std::uint16_t ca(unsigned funct2b, bool bit12, unsigned rd_prime,
                               unsigned rs2_prime) {
        return static_cast<std::uint16_t>(q1(4) | (3u << 10) | (bit12 ? 0x1000u : 0u) |
                                          (((rd_prime - 8u) & 7u) << 7) |
                                          ((funct2b & 3u) << 5) |
                                          (((rs2_prime - 8u) & 7u) << 2));
    }
    // Q2 funct3=4：C.MV (bit12=0) / C.ADD (bit12=1)；rs2==0 时退化为 C.JR/C.JALR。
    constexpr std::uint16_t cr(unsigned funct3, bool bit12, unsigned rd, unsigned rs2) {
        return static_cast<std::uint16_t>(q2(funct3) | (bit12 ? 0x1000u : 0u) |
                                          ((rd & 0x1Fu) << 7) | ((rs2 & 0x1Fu) << 2));
    }
    // Q0 C.ADDI4SPN：imm 为最终 10 位 nzuimm（低两位为 0）。
    constexpr std::uint16_t addi4spn(unsigned rd_prime, unsigned imm) {
        return static_cast<std::uint16_t>(q0(0) | (((imm >> 4) & 0x3u) << 11) |
                                          (((imm >> 6) & 0xFu) << 7) |
                                          (((imm >> 3) & 1u) << 5) |
                                          (((imm >> 2) & 1u) << 6) |
                                          (((rd_prime - 8u) & 7u) << 2));
    }
    // Q1 C.ADDI16SP（rd=x2）：imm 为最终 nzimm（低四位为 0）。
    constexpr std::uint16_t addi16sp(unsigned imm) {
        const unsigned raw6 = (imm >> 4) & 0x3Fu;
        return static_cast<std::uint16_t>(q1(3) | (2u << 7) | ((raw6 & 1u) << 6) |
                                          (((raw6 >> 1) & 1u) << 2) |
                                          (((raw6 >> 2) & 1u) << 5) |
                                          (((raw6 >> 3) & 3u) << 3) |
                                          (((raw6 >> 5) & 1u) << 12));
    }
    // Q0 C.LW：off 为最终字节偏移（4 的倍数）。
    constexpr std::uint16_t cl_offset(unsigned rd_prime, unsigned rs1_prime, unsigned off) {
        return static_cast<std::uint16_t>(q0(2) | ((off & 0x38u) << 7) |
                                          ((off & 0x04u) << 4) | ((off & 0x40u) >> 1) |
                                          (((rs1_prime - 8u) & 7u) << 7) |
                                          (((rd_prime - 8u) & 7u) << 2));
    }
    // Q0 C.SW：off 为最终字节偏移（4 的倍数）。
    constexpr std::uint16_t cs_offset(unsigned rs1_prime, unsigned rs2_prime, unsigned off) {
        return static_cast<std::uint16_t>(q0(6) | ((off & 0x38u) << 7) |
                                          ((off & 0x04u) << 4) | ((off & 0x40u) >> 1) |
                                          (((rs1_prime - 8u) & 7u) << 7) |
                                          (((rs2_prime - 8u) & 7u) << 2));
    }
    // Q0 funct3=1/3/5/7（C.FLD / C.LD / C.FSD / C.SD）：off 为最终字节偏移（8 的倍数）。
    constexpr std::uint16_t cld_csd(unsigned funct3, unsigned reg_prime, unsigned base_prime,
                                    unsigned off) {
        return static_cast<std::uint16_t>(q0(funct3) | ((off & 0x38u) << 7) |
                                          ((off & 0xC0u) >> 1) |
                                          (((base_prime - 8u) & 7u) << 7) |
                                          (((reg_prime - 8u) & 7u) << 2));
    }
    // Q2 栈访存 load（funct3=1/2/3 为 C.FLDSP / C.LWSP / C.LDSP），imm 为最终字节偏移。
    constexpr std::uint16_t stack_load(unsigned funct3, unsigned rd, unsigned imm,
                                       bool doubleword) {
        const unsigned off = doubleword
            ? (((imm & 0x18u) << 2) | ((imm & 0x20u) << 7) | ((imm & 0x1C0u) >> 4))
            : (((imm & 0x1Cu) << 2) | ((imm & 0x20u) << 7) | ((imm & 0xC0u) >> 4));
        return static_cast<std::uint16_t>(q2(funct3) | off | ((rd & 0x1Fu) << 7));
    }
    // Q2 栈访存 store（funct3=5/6/7 为 C.FSDSP / C.SWSP / C.SDSP），imm 为最终字节偏移。
    constexpr std::uint16_t stack_store(unsigned funct3, unsigned rs2, unsigned imm,
                                        bool doubleword) {
        const unsigned off = doubleword
            ? (((imm & 0x38u) << 7) | ((imm & 0x1C0u) << 1))
            : (((imm & 0x3Cu) << 7) | ((imm & 0xC0u) << 1));
        return static_cast<std::uint16_t>(q2(funct3) | off | ((rs2 & 0x1Fu) << 2));
    }
    // Q1 C.J / C.JAL：offset 为最终字节偏移。
    constexpr std::uint16_t cj(unsigned funct3, int offset) {
        const auto imm = static_cast<unsigned>(offset) & 0x0FFFu;
        const unsigned bits = ((imm & 0x800u) << 1) | ((imm & 0x010u) << 7) |
                              ((imm & 0x300u) << 1) | ((imm & 0x400u) >> 2) |
                              ((imm & 0x040u) << 1) | ((imm & 0x080u) >> 1) |
                              ((imm & 0x00Eu) << 2) | ((imm & 0x020u) >> 3);
        return static_cast<std::uint16_t>(q1(funct3) | bits);
    }
    // Q1 C.BEQZ / C.BNEZ：offset 为最终字节偏移。
    constexpr std::uint16_t cb(unsigned funct3, unsigned rs1_prime, int offset) {
        const auto imm = static_cast<unsigned>(offset) & 0x01FFu;
        const unsigned bits = ((imm & 0x100u) << 4) | ((imm & 0x018u) << 7) |
                              ((imm & 0x080u) >> 1) | ((imm & 0x040u) >> 1) |
                              ((imm & 0x006u) << 2) | ((imm & 0x020u) >> 3);
        return static_cast<std::uint16_t>(q1(funct3) | bits |
                                          (((rs1_prime - 8u) & 7u) << 7));
    }

    // --------------------------------------------------- RV64I re-encoding
    // 由解码出的宿主无关字段重建等价 RV64I 32 位指令，供解释器差分。
    std::uint32_t encode_rv64i(const decoded_instruction& d) {
        using guest_op = cvm2::jit::frontend::riscv::guest_op;
        const std::uint32_t rd = d.rd, rs1 = d.rs1, rs2 = d.rs2;
        const auto imm = static_cast<std::uint32_t>(d.imm);
        switch (d.op) {
        case guest_op::add:
            return (rs2 << 20) | (rs1 << 15) | (rd << 7) | 0x33u;
        case guest_op::sub:
            return (0x20u << 25) | (rs2 << 20) | (rs1 << 15) | (rd << 7) | 0x33u;
        case guest_op::addw:
            return (rs2 << 20) | (rs1 << 15) | (rd << 7) | 0x3bu;
        case guest_op::subw:
            return (0x20u << 25) | (rs2 << 20) | (rs1 << 15) | (rd << 7) | 0x3bu;
        case guest_op::addiw:
            return ((imm & 0xfffu) << 20) | (rs1 << 15) | (rd << 7) | 0x1bu;
        case guest_op::bit_and:
            return (rs2 << 20) | (rs1 << 15) | (7u << 12) | (rd << 7) | 0x33u;
        case guest_op::bit_or:
            return (rs2 << 20) | (rs1 << 15) | (6u << 12) | (rd << 7) | 0x33u;
        case guest_op::bit_xor:
            return (rs2 << 20) | (rs1 << 15) | (4u << 12) | (rd << 7) | 0x33u;
        case guest_op::addi:
            return ((imm & 0xfffu) << 20) | (rs1 << 15) | (rd << 7) | 0x13u;
        case guest_op::andi:
            return ((imm & 0xfffu) << 20) | (rs1 << 15) | (7u << 12) | (rd << 7) | 0x13u;
        case guest_op::slli:
            return ((imm & 0x3fu) << 20) | (rs1 << 15) | (1u << 12) | (rd << 7) | 0x13u;
        case guest_op::srli:
            return ((imm & 0x3fu) << 20) | (rs1 << 15) | (5u << 12) | (rd << 7) | 0x13u;
        case guest_op::srai:
            return 0x40000000u | ((imm & 0x3fu) << 20) | (rs1 << 15) | (5u << 12) |
                   (rd << 7) | 0x13u;
        case guest_op::lui:
            return (imm & 0xfffff000u) | (rd << 7) | 0x37u;
        default:
            check(false, "unexpected guest_op for RV64I equivalent encoding");
            return 0;
        }
    }

    bool compressed_alu_op(guest_op op) {
        switch (op) {
        case guest_op::add:
        case guest_op::sub:
        case guest_op::addi:
        case guest_op::andi:
        case guest_op::slli:
        case guest_op::srli:
        case guest_op::srai:
        case guest_op::bit_and:
        case guest_op::bit_or:
        case guest_op::bit_xor:
        case guest_op::lui:
        case guest_op::addw:
        case guest_op::subw:
        case guest_op::addiw:
            return true;
        default:
            return false;
        }
    }

    bool compressed_load_store_op(guest_op op) {
        return op == guest_op::load || op == guest_op::store;
    }

    // 同一份初始寄存器状态下分别执行 16 位 C 指令与由解码字段重建的 RV64I
    // 32 位指令；两者退休后的通用寄存器必须逐一相同。
    class alu_fixture {
    public:
        void verify_alu(std::uint16_t raw, const x_regs& state) {
            const auto d = decode(raw);
            check(d.length == 2, std::format("C length must be 2 for {:#06x}", raw));
            check(d.jit_able, std::format("C ALU must be jit_able for {:#06x}", raw));
            check(d.rd != 0 || (d.op == guest_op::addi && d.rs1 == 0 && d.imm == 0),
                  std::format("only canonical C.ADDI x0 no-op hints may have rd=0: {:#06x}", raw));

            for (unsigned i = 0; i < 32; ++i) {
                const std::uint64_t value = i == 0 ? 0 : state[i];
                const auto reg = static_cast<std::uint8_t>(i);
                c_machine_.regs().x.st(reg, value);
                rv64i_machine_.regs().x.st(reg, value);
            }
            c_machine_.regs().pc = code_base;
            rv64i_machine_.regs().pc = code_base;
            c_machine_.mem().store<std::uint16_t>(code_base, raw);
            rv64i_machine_.mem().store<std::uint32_t>(code_base, encode_rv64i(d));

            const auto c_trap = c_machine_.step();
            check(!c_trap, std::format("interpreter rejected C ALU {:#06x}", raw));
            const auto rv_trap = rv64i_machine_.step();
            check(!rv_trap, std::format("interpreter rejected RV64I equivalent of {:#06x}", raw));
            check(c_machine_.pc() == code_base + 2,
                  std::format("C ALU must retire 2 bytes: {:#06x}", raw));
            check(rv64i_machine_.pc() == code_base + 4,
                  "RV64I equivalent must retire 4 bytes");

            for (unsigned i = 0; i < 32; ++i) {
                const auto reg = static_cast<std::uint8_t>(i);
                if (c_machine_.regs().x.ld(reg) != rv64i_machine_.regs().x.ld(reg))
                    check(false, std::format("x{} differs between C {:#06x} and its RV64I "
                                             "equivalent", i, raw));
            }
        }

    private:
        cvm2::vm<cvm2::isa::rv64i, cvm2::isa::c> c_machine_{mem_size};
        cvm2::vm<cvm2::isa::rv64i> rv64i_machine_{mem_size};
    };

    std::uint64_t mix(std::uint64_t& state) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    }
} // namespace

CVMT_CASE(rv64c_decode_exhaustive_supported_set) {
    alu_fixture fixture;
    x_regs state{};
    std::uint64_t rng = 0xD1B54A32D192ED03ull;
    unsigned jit_count = 0;
    unsigned alu_count = 0;
    unsigned memory_count = 0;

    for (unsigned raw = 0; raw < 0x10000u; ++raw) {
        if ((raw & 3u) == 3u)
            continue; // 32-bit instruction prefix, not a compressed encoding
        const auto d = decode(raw);
        check(d.length == 2, "every non-3 low prefix must decode as a 16-bit instruction");
        if (!d.jit_able)
            continue;
        ++jit_count;
        check(d.raw == raw, "decoded raw must be preserved");
        // Integer compressed load/store encodings are covered semantically by
        // decode_cload.cpp; here they only count toward the JIT-enabled total.
        if (compressed_load_store_op(d.op)) {
            ++memory_count;
            check((d.funct3 == 2 || d.funct3 == 3) &&
                      (d.op == guest_op::load || d.op == guest_op::store),
                  "jit_able C memory op must be C.LW/LD/SW/SD/LWSP/LDSP/SWSP/SDSP");
            continue;
        }
        ++alu_count;
        check(d.rd != 0 || (d.op == guest_op::addi && d.rs1 == 0 && d.imm == 0),
              "only canonical C.ADDI x0 no-op hints may have rd=0");
        check(compressed_alu_op(d.op),
              "jit_able C instruction must map to a supported pure-integer ALU op");
        for (unsigned i = 1; i < 32; ++i)
            state[i] = mix(rng);
        state[0] = 0;
        fixture.verify_alu(static_cast<std::uint16_t>(raw), state);
    }

    // 支持集计数（所有 jit_able 压缩编码，全部为 16 位）：
    //   ALU:
    //   C.ADDI4SPN   8 * 255            = 2040
    //   C.ADDI      32 * 64             = 2048 (includes 64 rd=0 hints)
    //   C.LI        31 * 64             = 1984
    //   C.ADDI16SP  63  +  C.LUI 30*63  = 1953
    //   C.SRLI/C.SRAI/C.ANDI 3 * 8 * 64 = 1536
    //   C.SUB/XOR/OR/AND 4 * 8 * 8      = 256
    //   C.SLLI      31 * 64             = 1984
    //   C.MV/C.ADD  2 * 31 * 31         = 1922
    //   C.ADDIW     31 * 64             = 1984
    //   C.SUBW/ADDW 2 * 8 * 8           = 128
    //   ALU total                       = 15835
    //   Integer memory (newly JIT-enabled, verified in decode_cload.cpp):
    //   C.LW/LD/SW/SD 4 * 8 * 8 * 32    = 8192
    //   C.LWSP/LDSP (rd != 0) 2 * 31 * 64 = 3968
    //   C.SWSP/SDSP 2 * 32 * 64         = 4096
    //   Memory total                    = 16256
    //   Grand total                     = 32091
    check(jit_count == 32091,
          std::format("expected 32091 jit_able RV64C encodings, got {}", jit_count));
    check(alu_count == 15835,
          std::format("expected 15835 jit_able RV64C ALU encodings, got {}", alu_count));
    check(memory_count == 16256,
          std::format("expected 16256 jit_able RV64C memory encodings, got {}", memory_count));
}

CVMT_CASE(rv64c_decode_alu_edge_immediates_and_registers) {
    alu_fixture fixture;
    x_regs state{};
    std::uint64_t rng = 0x9E3779B97F4A7C15ull;

    auto verify_semantics = [&](std::uint16_t raw) {
        for (unsigned i = 1; i < 32; ++i)
            state[i] = mix(rng);
        state[0] = 0;
        fixture.verify_alu(raw, state);
    };
    auto expect = [&](std::uint16_t raw, guest_op op, unsigned rd, unsigned rs1, unsigned rs2,
                      std::int64_t imm) {
        const auto d = decode(raw);
        check(d.length == 2, std::format("C length must be 2 for {:#06x}", raw));
        check(d.jit_able, std::format("C ALU must be jit_able for {:#06x}", raw));
        check(d.op == op, std::format("C ALU op mismatch for {:#06x}", raw));
        if (d.rd != rd || d.rs1 != rs1 || d.rs2 != rs2 || d.imm != imm)
            check(false, std::format("C ALU field mismatch for {:#06x}", raw));
        verify_semantics(raw);
    };

    // C.ADDI4SPN：最小/典型/最大非零立即数，以及不同 rd'。
    expect(addi4spn(8, 4), guest_op::addi, 8, 2, 0, 4);
    expect(addi4spn(9, 0x24), guest_op::addi, 9, 2, 0, 0x24);
    expect(addi4spn(10, 0x3FC), guest_op::addi, 10, 2, 0, 0x3FC);
    expect(addi4spn(15, 1020), guest_op::addi, 15, 2, 0, 1020);

    // C.ADDI：六位有符号立即数的边界与 rd 两端。
    expect(ci(0, 1, 0x20), guest_op::addi, 1, 1, 0, -32);
    expect(ci(0, 1, 0x3F), guest_op::addi, 1, 1, 0, -1);
    expect(ci(0, 1, 0), guest_op::addi, 1, 1, 0, 0);
    expect(ci(0, 1, 31), guest_op::addi, 1, 1, 0, 31);
    expect(ci(0, 31, 31), guest_op::addi, 31, 31, 0, 31);
    expect(ci(0, 31, 0x20), guest_op::addi, 31, 31, 0, -32);

    // C.LI：rs1 必须为 x0。
    expect(ci(2, 31, 0x20), guest_op::addi, 31, 0, 0, -32);
    expect(ci(2, 5, 0), guest_op::addi, 5, 0, 0, 0);
    expect(ci(2, 5, 31), guest_op::addi, 5, 0, 0, 31);

    // C.LUI：imm = sext6(imm6) << 12，rd 不得为 x0/x2。
    expect(ci(3, 1, 1), guest_op::lui, 1, 0, 0, 4096);
    expect(ci(3, 1, 31), guest_op::lui, 1, 0, 0, 31 * 4096);
    expect(ci(3, 5, 0x20), guest_op::lui, 5, 0, 0, -32 * 4096);
    expect(ci(3, 31, 0x3F), guest_op::lui, 31, 0, 0, -4096);
    expect(ci(3, 1, 0x21), guest_op::lui, 1, 0, 0, -31 * 4096);

    // C.ADDI16SP：scale 16，最小/最大非零立即数。
    expect(addi16sp(16), guest_op::addi, 2, 2, 0, 16);
    expect(addi16sp(0x20), guest_op::addi, 2, 2, 0, 0x20);
    expect(addi16sp(496), guest_op::addi, 2, 2, 0, 496);
    expect(addi16sp(static_cast<unsigned>(-16)), guest_op::addi, 2, 2, 0, -16);
    expect(addi16sp(static_cast<unsigned>(-512)), guest_op::addi, 2, 2, 0, -512);

    // 移位：RV64C 的六位移位量允许 0、31、32、63；imm 为非负移位量。
    for (unsigned shamt : {0u, 1u, 31u, 32u, 63u}) {
        expect(ci_compact(0, 8, shamt), guest_op::srli, 8, 8, 0, shamt);
        expect(ci_compact(1, 8, shamt), guest_op::srai, 8, 8, 0, shamt);
        expect(ci_compact(0, 15, shamt), guest_op::srli, 15, 15, 0, shamt);
        expect(ci_compact(1, 15, shamt), guest_op::srai, 15, 15, 0, shamt);
        expect(ci_q2(0, 1, shamt), guest_op::slli, 1, 1, 0, shamt);
        expect(ci_q2(0, 31, shamt), guest_op::slli, 31, 31, 0, shamt);
    }

    // C.ANDI：六位有符号立即数。
    for (unsigned imm6 : {0u, 1u, 31u, 0x20u, 0x3Fu}) {
        expect(ci_compact(2, 8, imm6), guest_op::andi, 8, 8, 0, sign_extend(imm6, 6));
        expect(ci_compact(2, 15, imm6), guest_op::andi, 15, 15, 0, sign_extend(imm6, 6));
    }

    // C.SUB / C.XOR / C.OR / C.AND：rd' 与 rs2' 都在紧凑寄存器组。
    expect(ca(0, false, 8, 15), guest_op::sub, 8, 8, 15, 0);
    expect(ca(1, false, 8, 15), guest_op::bit_xor, 8, 8, 15, 0);
    expect(ca(2, false, 8, 15), guest_op::bit_or, 8, 8, 15, 0);
    expect(ca(3, false, 8, 15), guest_op::bit_and, 8, 8, 15, 0);
    expect(ca(0, false, 15, 8), guest_op::sub, 15, 15, 8, 0);
    expect(ca(3, false, 15, 15), guest_op::bit_and, 15, 15, 15, 0);

    // C.MV：add rd, x0, rs2；C.ADD：add rd, rd, rs2。
    expect(cr(4, false, 1, 31), guest_op::add, 1, 0, 31, 0);
    expect(cr(4, false, 31, 1), guest_op::add, 31, 0, 1, 0);
    expect(cr(4, true, 1, 31), guest_op::add, 1, 1, 31, 0);
    expect(cr(4, true, 31, 1), guest_op::add, 31, 31, 1, 0);
    expect(cr(4, true, 1, 1), guest_op::add, 1, 1, 1, 0);
}

CVMT_CASE(rv64c_decode_non_jit_classification) {
    auto expect_non_jit = [](std::uint16_t raw, guest_op op) {
        const auto d = decode(raw);
        check(d.length == 2, std::format("C length must be 2 for {:#06x}", raw));
        check(!d.jit_able, std::format("instruction must stay non-JIT: {:#06x}", raw));
        check(d.op == op, std::format("non-JIT classification mismatch for {:#06x}", raw));
        return d;
    };
    // 整数压缩访存已进入 JIT（字段与宽度归一化为 RV64I 32 位 load/store）。
    auto expect_jit_memory = [](std::uint16_t raw, guest_op op, unsigned funct3) {
        const auto d = decode(raw);
        check(d.length == 2, std::format("C length must be 2 for {:#06x}", raw));
        check(d.jit_able, std::format("C memory op must be jit_able: {:#06x}", raw));
        check(d.op == op, std::format("C memory op classification mismatch for {:#06x}", raw));
        check(d.funct3 == funct3,
              std::format("C memory op normalized width mismatch for {:#06x}", raw));
        return d;
    };

    // C.NOP and canonical C.ADDI x0 hints JIT as a canonical no-op.
    check(ci(0, 0, 0) == 0x0001, "encoder must produce canonical C.NOP 0x0001");
    {
        const auto d = decode(0x0001);
        check(d.length == 2 && d.op == guest_op::addi && d.jit_able && d.rd == 0 &&
                  d.rs1 == 0 && d.imm == 0,
              "C.NOP decodes as a JIT-able canonical no-op");
    }
    {
        const auto d = decode(0x00000001u); // 32-bit fetch form of the same encoding
        check(d.length == 2 && d.op == guest_op::addi && d.jit_able && d.rd == 0 &&
                  d.rs1 == 0 && d.imm == 0,
              "decode(0x00000001) is a JIT-able canonical no-op");
    }

    // Every C.ADDI x0 immediate hint is canonicalized to the same JIT no-op.
    for (unsigned imm6 = 0; imm6 < 64; ++imm6) {
        const auto d = decode(ci(0, 0, imm6));
        check(d.length == 2 && d.op == guest_op::addi && d.jit_able && d.rd == 0 &&
                  d.rs1 == 0 && d.imm == 0,
              std::format("C.ADDI x0 hint imm={} decodes as a JIT-able canonical no-op", imm6));
    }
    expect_non_jit(ci(2, 0, 1), guest_op::invalid);
    expect_non_jit(ci(3, 0, 1), guest_op::invalid);
    expect_non_jit(ci_q2(0, 0, 1), guest_op::invalid);
    expect_non_jit(cr(4, false, 0, 1), guest_op::invalid);
    expect_non_jit(cr(4, true, 0, 1), guest_op::invalid);

    // 保留编码。
    expect_non_jit(addi4spn(8, 0), guest_op::invalid);
    expect_non_jit(addi4spn(15, 0), guest_op::invalid);
    expect_non_jit(addi16sp(0), guest_op::invalid);
    expect_non_jit(ci(3, 1, 0), guest_op::invalid);        // C.LUI nzimm==0
    expect_non_jit(q0(4), guest_op::invalid);              // Q0 funct3=100 保留
    expect_non_jit(stack_load(2, 0, 0, false), guest_op::invalid); // C.LWSP rd=x0
    expect_non_jit(stack_load(3, 0, 0, true), guest_op::invalid);  // C.LDSP rd=x0
    expect_non_jit(cr(4, false, 0, 0), guest_op::invalid); // C.JR rs1=x0

    // RV64 字运算的合法 C encodings 映射到既有 word ops。
    {
        const auto d = decode(ci(1, 5, 0));
        check(d.length == 2 && d.jit_able && d.op == guest_op::addiw && d.rd == 5 &&
                  d.rs1 == 5 && d.rs2 == 0 && d.imm == 0,
              "C.ADDIW accepts imm=0 and maps operands");
    }
    {
        const auto d = decode(ci(1, 5, 0x3F));
        check(d.jit_able && d.op == guest_op::addiw && d.imm == -1,
              "C.ADDIW sign-extends imm");
    }
    expect_non_jit(ci(1, 0, 1), guest_op::invalid);
    {
        const auto d = decode(ca(0, true, 10, 11));
        check(d.length == 2 && d.jit_able && d.op == guest_op::subw && d.rd == 10 &&
                  d.rs1 == 10 && d.rs2 == 11, "C.SUBW compact operands");
    }
    {
        const auto d = decode(ca(1, true, 10, 11));
        check(d.length == 2 && d.jit_able && d.op == guest_op::addw && d.rd == 10 &&
                  d.rs1 == 10 && d.rs2 == 11, "C.ADDW compact operands");
    }
    expect_non_jit(ca(2, true, 10, 11), guest_op::invalid);
    expect_non_jit(ca(3, true, 10, 11), guest_op::invalid);

    // 浮点压缩访存（C.FLD/FSD/FLDSP/FSDSP）：不进入整数前端。
    expect_non_jit(cld_csd(1, 10, 8, 0xD8), guest_op::invalid);
    expect_non_jit(cld_csd(5, 9, 8, 0xD8), guest_op::invalid);
    expect_non_jit(stack_load(1, 10, 0xD8, true), guest_op::invalid);
    expect_non_jit(stack_store(5, 9, 0xD8, true), guest_op::invalid);

    // 整数访存：JIT 可用，分类为 load/store，宽度归一化为 funct3=2/3（LW/LD
    // 或 SW/SD），立即数按规范缩放后的字节偏移。
    {
        const auto d = expect_jit_memory(cl_offset(10, 8, 0x44), guest_op::load, 2);
        check(d.rd == 10 && d.rs1 == 8 && d.rs2 == 0 && d.imm == 0x44, "C.LW fields");
    }
    {
        const auto d = expect_jit_memory(cs_offset(8, 9, 0x44), guest_op::store, 2);
        check(d.rs1 == 8 && d.rs2 == 9 && d.rd == 0 && d.imm == 0x44, "C.SW fields");
    }
    {
        const auto d = expect_jit_memory(cld_csd(3, 10, 8, 0xD8), guest_op::load, 3);
        check(d.rd == 10 && d.rs1 == 8 && d.rs2 == 0 && d.imm == 0xD8, "C.LD fields");
    }
    {
        const auto d = expect_jit_memory(cld_csd(7, 9, 8, 0xD8), guest_op::store, 3);
        check(d.rs1 == 8 && d.rs2 == 9 && d.rd == 0 && d.imm == 0xD8, "C.SD fields");
    }
    {
        const auto d = expect_jit_memory(stack_load(2, 10, 0x44, false), guest_op::load, 2);
        check(d.rd == 10 && d.rs1 == 2 && d.rs2 == 0 && d.imm == 0x44, "C.LWSP fields");
    }
    {
        const auto d = expect_jit_memory(stack_load(3, 10, 0xD8, true), guest_op::load, 3);
        check(d.rd == 10 && d.rs1 == 2 && d.rs2 == 0 && d.imm == 0xD8, "C.LDSP fields");
    }
    {
        const auto d = expect_jit_memory(stack_store(6, 9, 0x44, false), guest_op::store, 2);
        check(d.rs1 == 2 && d.rs2 == 9 && d.rd == 0 && d.imm == 0x44, "C.SWSP fields");
    }
    {
        const auto d = expect_jit_memory(stack_store(7, 9, 0xD8, true), guest_op::store, 3);
        check(d.rs1 == 2 && d.rs2 == 9 && d.rd == 0 && d.imm == 0xD8, "C.SDSP fields");
    }

    // 控制流：分类为 jal / branch / jalr / system，且全部非 JIT。
    {
        const auto d = expect_non_jit(cj(5, 12), guest_op::jal);
        check(d.rd == 0 && d.rs1 == 0 && d.rs2 == 0 && d.imm == 12, "C.J fields");
    }
    {
        const auto d = expect_non_jit(cj(5, -2), guest_op::jal);
        check(d.rd == 0 && d.imm == -2, "C.J negative offset");
    }
    {
        const auto d = expect_non_jit(cb(6, 8, 16), guest_op::branch);
        check(d.rs1 == 8 && d.rs2 == 0 && d.funct3 == 0 && d.imm == 16, "C.BEQZ fields");
    }
    {
        const auto d = expect_non_jit(cb(7, 15, -2), guest_op::branch);
        check(d.rs1 == 15 && d.rs2 == 0 && d.funct3 == 1 && d.imm == -2,
              "C.BNEZ fields");
    }
    {
        const auto d = expect_non_jit(cr(4, false, 10, 0), guest_op::jalr);
        check(d.rd == 0 && d.rs1 == 10 && d.rs2 == 0 && d.imm == 0, "C.JR fields");
    }
    {
        const auto d = expect_non_jit(cr(4, true, 10, 0), guest_op::jalr);
        check(d.rd == 1 && d.rs1 == 10 && d.rs2 == 0 && d.imm == 0, "C.JALR fields");
    }
    {
        const auto d = expect_non_jit(cr(4, true, 0, 0), guest_op::system);
        check(d.rd == 0 && d.rs1 == 0 && d.rs2 == 0, "C.EBREAK fields");
    }
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
