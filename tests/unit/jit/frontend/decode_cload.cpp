// RV64C integer load/store frontend decode: exhaustive structural checks plus
// a differential semantic comparison against the interpreter (vm<rv64i, c>).
// The decoded fields must be directly usable as their RV64I 32-bit equivalent.

#include <array>
#include <cstdint>
#include <format>
#include <variant>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/frontend/riscv/decode.hpp"
#include "framework/framework.hpp"

using namespace cvm2::jit::frontend::riscv;
using cvm2test::check;

namespace {
    constexpr std::uint64_t code_base = 0x1000;
    constexpr std::uint64_t data_base = 0x2000;
    constexpr std::uint64_t mem_size = 0x4000;
    using x_regs = std::array<std::uint64_t, 32>;

    constexpr std::uint16_t q0(unsigned funct3) {
        return static_cast<std::uint16_t>((funct3 << 13) | 0u);
    }
    constexpr std::uint16_t q2(unsigned funct3) {
        return static_cast<std::uint16_t>((funct3 << 13) | 2u);
    }

    // Q0 C.LW / C.SW: offset[6]=inst[5], [5:3]=inst[12:10], [2]=inst[6].
    constexpr std::uint16_t c_lw_sw(unsigned funct3, unsigned reg_prime,
                                    unsigned base_prime, unsigned off) {
        return static_cast<std::uint16_t>(q0(funct3) | ((off & 0x38u) << 7) |
                                          ((off & 0x04u) << 4) | ((off & 0x40u) >> 1) |
                                          (((base_prime - 8u) & 7u) << 7) |
                                          (((reg_prime - 8u) & 7u) << 2));
    }
    // Q0 C.LD / C.SD: offset[5:3]=inst[12:10], [7:6]=inst[6:5].
    constexpr std::uint16_t c_ld_sd(unsigned funct3, unsigned reg_prime,
                                    unsigned base_prime, unsigned off) {
        return static_cast<std::uint16_t>(q0(funct3) | ((off & 0x38u) << 7) |
                                          ((off & 0xC0u) >> 1) |
                                          (((base_prime - 8u) & 7u) << 7) |
                                          (((reg_prime - 8u) & 7u) << 2));
    }
    // Q2 integer stack loads (funct3=2 C.LWSP / 3 C.LDSP).
    constexpr std::uint16_t stack_load(unsigned funct3, unsigned rd, unsigned imm,
                                       bool doubleword) {
        const unsigned off = doubleword
            ? (((imm & 0x18u) << 2) | ((imm & 0x20u) << 7) | ((imm & 0x1C0u) >> 4))
            : (((imm & 0x1Cu) << 2) | ((imm & 0x20u) << 7) | ((imm & 0xC0u) >> 4));
        return static_cast<std::uint16_t>(q2(funct3) | off | ((rd & 0x1Fu) << 7));
    }
    // Q2 integer stack stores (funct3=6 C.SWSP / 7 C.SDSP).
    constexpr std::uint16_t stack_store(unsigned funct3, unsigned rs2, unsigned imm,
                                        bool doubleword) {
        const unsigned off = doubleword
            ? (((imm & 0x38u) << 7) | ((imm & 0x1C0u) << 1))
            : (((imm & 0x3Cu) << 7) | ((imm & 0xC0u) << 1));
        return static_cast<std::uint16_t>(q2(funct3) | off | ((rs2 & 0x1Fu) << 2));
    }

    // Rebuild the equivalent RV64I 32-bit load/store from decoded fields. The
    // C immediate is an unsigned, already scaled byte offset (max 504).
    std::uint32_t encode_rv64i_memory(const decoded_instruction& d) {
        const auto imm = static_cast<std::uint32_t>(d.imm) & 0xfffu;
        if (d.op == guest_op::load)
            return (imm << 20) | (std::uint32_t(d.rs1) << 15) |
                   (std::uint32_t(d.funct3) << 12) | (std::uint32_t(d.rd) << 7) | 0x03u;
        return ((imm >> 5) << 25) | (std::uint32_t(d.rs2) << 20) |
               (std::uint32_t(d.rs1) << 15) | (std::uint32_t(d.funct3) << 12) |
               ((imm & 31u) << 7) | 0x23u;
    }

    std::uint64_t mix(std::uint64_t& state) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    }

    std::uint64_t pattern(std::uint64_t off) {
        return 0xF1E2D3C4B5A69788ULL ^ (off * 0x9E3779B97F4A7C15ULL);
    }

    class memory_fixture {
    public:
        memory_fixture() { reset_window(); }

        void reset_window() {
            for (std::uint64_t off = 0; off < 0x200; off += 8) {
                const std::uint64_t v = pattern(off);
                check(!c_machine_.mem().store<std::uint64_t>(data_base + off, v),
                      "initialize C interpreter memory");
                check(!rv_machine_.mem().store<std::uint64_t>(data_base + off, v),
                      "initialize RV64I interpreter memory");
            }
        }

        void verify(std::uint16_t raw, const x_regs& state) {
            const auto d = decode(raw);
            check(d.length == 2, std::format("C memory op length must be 2: {:#06x}", raw));
            check(d.jit_able, std::format("C memory op must be jit_able: {:#06x}", raw));
            check(d.op == guest_op::load || d.op == guest_op::store,
                  std::format("C memory op classification: {:#06x}", raw));
            check(d.funct3 == 2 || d.funct3 == 3,
                  std::format("C memory op width funct3 must be 2/3: {:#06x}", raw));

            for (unsigned i = 0; i < 32; ++i) {
                const std::uint64_t value = i == 0 ? 0 : state[i];
                const auto reg = static_cast<std::uint8_t>(i);
                c_machine_.regs().x.st(reg, value);
                rv_machine_.regs().x.st(reg, value);
            }
            c_machine_.regs().pc = code_base;
            rv_machine_.regs().pc = code_base;
            check(!c_machine_.mem().store<std::uint16_t>(code_base, raw),
                  "store C instruction");
            check(!rv_machine_.mem().store<std::uint32_t>(code_base,
                                                           encode_rv64i_memory(d)),
                  "store RV64I equivalent instruction");
            reset_window();

            const auto c_trap = c_machine_.step();
            check(!c_trap, std::format("interpreter rejected C memory op {:#06x}", raw));
            const auto rv_trap = rv_machine_.step();
            check(!rv_trap,
                  std::format("interpreter rejected RV64I equivalent of {:#06x}", raw));
            check(c_machine_.pc() == code_base + 2,
                  std::format("C memory op must retire 2 bytes: {:#06x}", raw));
            check(rv_machine_.pc() == code_base + 4,
                  "RV64I equivalent must retire 4 bytes");

            for (unsigned i = 0; i < 32; ++i) {
                const auto reg = static_cast<std::uint8_t>(i);
                if (c_machine_.regs().x.ld(reg) != rv_machine_.regs().x.ld(reg))
                    check(false, std::format("x{} differs between C {:#06x} and its RV64I "
                                             "equivalent", i, raw));
            }

            if (d.op == guest_op::store) {
                const std::uint64_t ea =
                    state[d.rs1] + static_cast<std::uint64_t>(d.imm);
                const unsigned width = d.funct3 == 2 ? 4u : 8u;
                for (unsigned i = 0; i < width; ++i) {
                    std::uint8_t c_byte = 0;
                    std::uint8_t rv_byte = 0;
                    check(!c_machine_.mem().read(ea + i, &c_byte, 1),
                          "read C store byte");
                    check(!rv_machine_.mem().read(ea + i, &rv_byte, 1),
                          "read RV64I store byte");
                    const auto expected =
                        static_cast<std::uint8_t>((state[d.rs2] >> (8 * i)) & 0xff);
                    if (c_byte != rv_byte || c_byte != expected)
                        check(false, std::format("store memory mismatch for {:#06x} "
                                                 "at byte {}", raw, i));
                }
            }
        }

    private:
        cvm2::vm<cvm2::isa::rv64i, cvm2::isa::c> c_machine_{mem_size};
        cvm2::vm<cvm2::isa::rv64i> rv_machine_{mem_size};
    };

    void check_jit_fields(std::uint16_t raw, guest_op op, unsigned funct3, unsigned rd,
                          unsigned rs1, unsigned rs2, std::int64_t imm) {
        const auto d = decode(raw);
        check(d.length == 2, std::format("C length must be 2 for {:#06x}", raw));
        check(d.jit_able, std::format("C memory op must be jit_able for {:#06x}", raw));
        check(d.op == op, std::format("C memory op mismatch for {:#06x}", raw));
        if (d.funct3 != funct3 || d.rd != rd || d.rs1 != rs1 || d.rs2 != rs2 ||
            d.imm != imm)
            check(false, std::format("C memory op field mismatch for {:#06x}", raw));
    }

    // Independent offset extraction (does not reuse the decoder's helpers).
    constexpr std::int64_t c_lw_offset_value(std::uint32_t raw) noexcept {
        return static_cast<std::int64_t>((((raw >> 6) & 1u) << 2) |
                                         (((raw >> 10) & 0x7u) << 3) |
                                         (((raw >> 5) & 1u) << 6));
    }
    constexpr std::int64_t c_ld_offset_value(std::uint32_t raw) noexcept {
        return static_cast<std::int64_t>((((raw >> 10) & 0x7u) << 3) |
                                         (((raw >> 5) & 0x3u) << 6));
    }
    constexpr std::int64_t c_lwsp_offset_value(std::uint32_t raw) noexcept {
        return static_cast<std::int64_t>((((raw >> 2) & 0x3u) << 6) |
                                         (((raw >> 12) & 1u) << 5) |
                                         (((raw >> 4) & 0x7u) << 2));
    }
    constexpr std::int64_t c_ldsp_offset_value(std::uint32_t raw) noexcept {
        return static_cast<std::int64_t>((((raw >> 2) & 0x7u) << 6) |
                                         (((raw >> 12) & 1u) << 5) |
                                         (((raw >> 5) & 0x3u) << 3));
    }
    constexpr std::int64_t c_swsp_offset_value(std::uint32_t raw) noexcept {
        return static_cast<std::int64_t>((((raw >> 7) & 0x3u) << 6) |
                                         (((raw >> 9) & 0xfu) << 2));
    }
    constexpr std::int64_t c_sdsp_offset_value(std::uint32_t raw) noexcept {
        return static_cast<std::int64_t>((((raw >> 7) & 0x7u) << 6) |
                                         (((raw >> 10) & 0x7u) << 3));
    }

    // Field expectations for a given raw C load/store encoding.
    void expect_decoded_fields(std::uint32_t raw) {
        const unsigned quadrant = raw & 3u;
        const unsigned funct3 = (raw >> 13) & 7u;
        if (quadrant == 0) {
            const unsigned reg = 8u + ((raw >> 2) & 7u);
            const unsigned base = 8u + ((raw >> 7) & 7u);
            switch (funct3) {
            case 2: // C.LW
                check_jit_fields(static_cast<std::uint16_t>(raw), guest_op::load, 2, reg,
                                 base, 0, c_lw_offset_value(raw));
                return;
            case 3: // C.LD
                check_jit_fields(static_cast<std::uint16_t>(raw), guest_op::load, 3, reg,
                                 base, 0, c_ld_offset_value(raw));
                return;
            case 6: // C.SW
                check_jit_fields(static_cast<std::uint16_t>(raw), guest_op::store, 2, 0,
                                 base, reg, c_lw_offset_value(raw));
                return;
            case 7: // C.SD
                check_jit_fields(static_cast<std::uint16_t>(raw), guest_op::store, 3, 0,
                                 base, reg, c_ld_offset_value(raw));
                return;
            default:
                return;
            }
        }
        if (quadrant != 2)
            return;
        const unsigned rd = (raw >> 7) & 31u;
        const unsigned rs2 = (raw >> 2) & 31u;
        switch (funct3) {
        case 2: // C.LWSP
            if (rd == 0) {
                const auto d = decode(static_cast<std::uint16_t>(raw));
                check(!d.jit_able && d.op == guest_op::invalid,
                      std::format("C.LWSP rd=0 must stay non-JIT invalid: {:#06x}", raw));
                return;
            }
            check_jit_fields(static_cast<std::uint16_t>(raw), guest_op::load, 2, rd, 2, 0,
                             c_lwsp_offset_value(raw));
            return;
        case 3: // C.LDSP
            if (rd == 0) {
                const auto d = decode(static_cast<std::uint16_t>(raw));
                check(!d.jit_able && d.op == guest_op::invalid,
                      std::format("C.LDSP rd=0 must stay non-JIT invalid: {:#06x}", raw));
                return;
            }
            check_jit_fields(static_cast<std::uint16_t>(raw), guest_op::load, 3, rd, 2, 0,
                             c_ldsp_offset_value(raw));
            return;
        case 6: // C.SWSP
            check_jit_fields(static_cast<std::uint16_t>(raw), guest_op::store, 2, 0, 2, rs2,
                             c_swsp_offset_value(raw));
            return;
        case 7: // C.SDSP
            check_jit_fields(static_cast<std::uint16_t>(raw), guest_op::store, 3, 0, 2, rs2,
                             c_sdsp_offset_value(raw));
            return;
        default:
            return;
        }
    }
} // namespace

CVMT_CASE(rv64c_decode_load_store_exhaustive_fields) {
    unsigned new_jit = 0;
    unsigned total_jit = 0;
    for (std::uint32_t raw = 0; raw < 0x10000u; ++raw) {
        if ((raw & 3u) == 3u)
            continue; // 32-bit prefixes are not compressed encodings
        const auto d = decode(raw);
        if (d.jit_able)
            ++total_jit;

        const unsigned quadrant = raw & 3u;
        const unsigned funct3 = (raw >> 13) & 7u;
        const bool target =
            funct3 == 2 || funct3 == 3 || funct3 == 6 || funct3 == 7;
        if ((quadrant != 0 && quadrant != 2) || !target)
            continue;

        // Every encoding in these eight funct3 groups is either JIT-enabled
        // (C.LW/LD/SW/SD, C.SWSP/SDSP, and C.LWSP/LDSP with rd != 0) or a
        // reserved C.LWSP/LDSP rd=0 encoding that must stay non-JIT.
        const bool stack_load_with_zero_rd =
            quadrant == 2 && (funct3 == 2 || funct3 == 3) &&
            ((raw >> 7) & 31u) == 0;
        if (stack_load_with_zero_rd) {
            check(!d.jit_able && d.op == guest_op::invalid,
                  std::format("reserved stack load rd=0 must stay non-JIT: {:#06x}", raw));
        } else {
            ++new_jit;
            check(d.jit_able, std::format("C memory op must be jit_able: {:#06x}", raw));
            check(d.length == 2, std::format("C memory op length must be 2: {:#06x}", raw));
            check(d.op == guest_op::load || d.op == guest_op::store,
                  std::format("C memory op classification: {:#06x}", raw));
            check(d.funct3 == 2 || d.funct3 == 3,
                  std::format("C memory op normalized width: {:#06x}", raw));
        }
        expect_decoded_fields(raw);
    }

    // Newly enabled C integer load/store encodings:
    //   Q0 C.LW/LD/SW/SD 4 * 8 * 8 * 32 = 8192
    //   Q2 C.LWSP/LDSP (rd != 0) 2 * 31 * 64 = 3968
    //   Q2 C.SWSP/SDSP 2 * 32 * 64 = 4096
    // Total 16256 loads/stores; base ALU 15771 gives 32027 total jit_able C encodings.
    check(new_jit == 16256,
          std::format("expected 16256 jit_able C load/store encodings, got {}", new_jit));
    check(total_jit == 32027,
          std::format("expected 32027 jit_able C encodings in total, got {}", total_jit));
}

CVMT_CASE(rv64c_decode_load_store_semantics_exhaustive) {
    memory_fixture fixture;
    x_regs state{};
    std::uint64_t rng = 0x94D049BB133111EBull;
    unsigned checked = 0;

    for (std::uint32_t raw = 0; raw < 0x10000u; ++raw) {
        if ((raw & 3u) == 3u)
            continue;
        const auto d = decode(raw);
        if (!d.jit_able || (d.op != guest_op::load && d.op != guest_op::store))
            continue;
        for (unsigned i = 1; i < 32; ++i)
            state[i] = mix(rng);
        state[0] = 0;
        // Compact bases x8-x15 and SP are the only possible effective-address
        // registers; keep them aligned and inside the initialized data window.
        state[2] = data_base;
        for (unsigned i = 8; i <= 15; ++i)
            state[i] = data_base;
        fixture.verify(static_cast<std::uint16_t>(raw), state);
        ++checked;
    }
    check(checked == 16256,
          std::format("expected 16256 semantically verified C memory ops, got {}", checked));
}

CVMT_CASE(rv64c_decode_load_store_offsets_scaling_and_sp) {
    memory_fixture fixture;
    x_regs state{};
    std::uint64_t rng = 0x2545F4914F6CDD1Dull;

    auto verify = [&](std::uint16_t raw, guest_op op, unsigned funct3, unsigned rd,
                      unsigned rs1, unsigned rs2, std::int64_t imm) {
        check_jit_fields(raw, op, funct3, rd, rs1, rs2, imm);
        for (unsigned i = 1; i < 32; ++i)
            state[i] = mix(rng);
        state[0] = 0;
        state[2] = data_base;
        for (unsigned i = 8; i <= 15; ++i)
            state[i] = data_base;
        fixture.verify(raw, state);
    };

    // Q0 compact-register forms: smallest non-zero and maximum scaled offsets.
    verify(c_lw_sw(2, 10, 8, 4), guest_op::load, 2, 10, 8, 0, 4);
    verify(c_lw_sw(2, 15, 15, 124), guest_op::load, 2, 15, 15, 0, 124);
    verify(c_lw_sw(6, 9, 8, 4), guest_op::store, 2, 0, 8, 9, 4);
    verify(c_lw_sw(6, 15, 14, 124), guest_op::store, 2, 0, 14, 15, 124);
    verify(c_ld_sd(3, 10, 8, 8), guest_op::load, 3, 10, 8, 0, 8);
    verify(c_ld_sd(3, 15, 15, 248), guest_op::load, 3, 15, 15, 0, 248);
    verify(c_ld_sd(7, 9, 8, 8), guest_op::store, 3, 0, 8, 9, 8);
    verify(c_ld_sd(7, 15, 14, 248), guest_op::store, 3, 0, 14, 15, 248);

    // Q2 stack forms: SP is always x2; offsets scale by 4 (LWSP/SWSP) or 8
    // (LDSP/SDSP), with the maximum 252 / 504.
    verify(stack_load(2, 10, 4, false), guest_op::load, 2, 10, 2, 0, 4);
    verify(stack_load(2, 31, 252, false), guest_op::load, 2, 31, 2, 0, 252);
    verify(stack_load(3, 10, 8, true), guest_op::load, 3, 10, 2, 0, 8);
    verify(stack_load(3, 31, 504, true), guest_op::load, 3, 31, 2, 0, 504);
    verify(stack_store(6, 9, 4, false), guest_op::store, 2, 0, 2, 9, 4);
    verify(stack_store(6, 0, 252, false), guest_op::store, 2, 0, 2, 0, 252);
    verify(stack_store(7, 9, 8, true), guest_op::store, 3, 0, 2, 9, 8);
    verify(stack_store(7, 0, 504, true), guest_op::store, 3, 0, 2, 0, 504);

    // C.SWSP / C.SDSP with rs2=x0 are legal stores of zero and must stay JIT-able.
    check(decode(stack_store(6, 0, 0, false)).jit_able,
          "C.SWSP x0, 0(sp) is legal and jit_able");
    check(decode(stack_store(7, 0, 0, true)).jit_able,
          "C.SDSP x0, 0(sp) is legal and jit_able");
}

CVMT_CASE(rv64c_decode_stack_load_rd_zero_stays_reserved) {
    for (std::uint16_t raw : {stack_load(2, 0, 4, false), stack_load(2, 0, 252, false),
                              stack_load(3, 0, 8, true), stack_load(3, 0, 504, true)}) {
        const auto d = decode(raw);
        check(d.length == 2 && d.op == guest_op::invalid && !d.jit_able,
              "C.LWSP/C.LDSP with rd=x0 must stay non-JIT invalid");
    }

    // The interpreter must still deliver the precise illegal-instruction trap.
    cvm2::vm<cvm2::isa::rv64i, cvm2::isa::c> machine{mem_size};
    machine.regs().pc = code_base;
    machine.regs().x.st(2, data_base);
    for (std::uint16_t raw : {stack_load(2, 0, 4, false), stack_load(3, 0, 8, true)}) {
        check(!machine.mem().store<std::uint16_t>(code_base, raw),
              "store reserved C stack load");
        machine.regs().pc = code_base;
        const auto trap = machine.step();
        check(trap != nullptr && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              "reserved C stack load must trap illegal_instruction");
        check(machine.pc() == code_base,
              "illegal compressed stack load leaves pc at the instruction");
    }
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
