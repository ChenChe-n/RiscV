// RISC-V backend host test for RV64C integer load/store translations.
//
// Runs natively on any host (the RISC-V emitter only produces instruction
// words; nothing generated is executed here). It checks that normalized C
// decode fields are accepted, that the fast path is emitted for all eight C
// forms, and that the store exit's next-guest-PC uses the 2-byte instruction
// length (the length-2 and length-4 translations differ only in that PC
// immediate at the same guest offset).

#include <cstddef>
#include <cstdint>
#include <vector>

#include "cvm2/jit/arch/riscv/backend.hpp"
#include "cvm2/jit/arch/riscv/translate/load_store.hpp"
#include "cvm2/jit/frontend/riscv/decode.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2::jit::frontend::riscv::decoded_instruction;
    using cvm2::jit::frontend::riscv::decode;
    using cvm2::jit::frontend::riscv::guest_op;
    using cvm2::jit::riscv::emitter;

    // Encoders for the eight RV64C integer load/store forms.
    constexpr std::uint16_t q0(unsigned funct3) {
        return static_cast<std::uint16_t>((funct3 << 13) | 0u);
    }
    constexpr std::uint16_t q2(unsigned funct3) {
        return static_cast<std::uint16_t>((funct3 << 13) | 2u);
    }
    constexpr std::uint16_t c_lw_sw(unsigned funct3, unsigned reg_prime,
                                    unsigned base_prime, unsigned off) {
        return static_cast<std::uint16_t>(q0(funct3) | ((off & 0x38u) << 7) |
                                          ((off & 0x04u) << 4) | ((off & 0x40u) >> 1) |
                                          (((base_prime - 8u) & 7u) << 7) |
                                          (((reg_prime - 8u) & 7u) << 2));
    }
    constexpr std::uint16_t c_ld_sd(unsigned funct3, unsigned reg_prime,
                                    unsigned base_prime, unsigned off) {
        return static_cast<std::uint16_t>(q0(funct3) | ((off & 0x38u) << 7) |
                                          ((off & 0xC0u) >> 1) |
                                          (((base_prime - 8u) & 7u) << 7) |
                                          (((reg_prime - 8u) & 7u) << 2));
    }
    constexpr std::uint16_t stack_load(unsigned funct3, unsigned rd, unsigned imm,
                                       bool doubleword) {
        const unsigned off = doubleword
            ? (((imm & 0x18u) << 2) | ((imm & 0x20u) << 7) | ((imm & 0x1C0u) >> 4))
            : (((imm & 0x1Cu) << 2) | ((imm & 0x20u) << 7) | ((imm & 0xC0u) >> 4));
        return static_cast<std::uint16_t>(q2(funct3) | off | ((rd & 0x1Fu) << 7));
    }
    constexpr std::uint16_t stack_store(unsigned funct3, unsigned rs2, unsigned imm,
                                        bool doubleword) {
        const unsigned off = doubleword
            ? (((imm & 0x38u) << 7) | ((imm & 0x1C0u) << 1))
            : (((imm & 0x3Cu) << 7) | ((imm & 0xC0u) << 1));
        return static_cast<std::uint16_t>(q2(funct3) | off | ((rs2 & 0x1Fu) << 2));
    }

    using bytes_t = std::vector<unsigned char>;

    std::uint32_t word_at(const bytes_t& bytes, std::size_t index) {
        const auto p = index * 4;
        return std::uint32_t(bytes[p]) | (std::uint32_t(bytes[p + 1]) << 8) |
               (std::uint32_t(bytes[p + 2]) << 16) |
               (std::uint32_t(bytes[p + 3]) << 24);
    }

    bytes_t emit_bytes(const decoded_instruction& in, std::uint64_t guest_offset) {
        emitter e;
        e.set_va_context(16);
        e.set_guest_offset(guest_offset);
        check(cvm2::jit::riscv::backend::emit_instruction(e, in),
              "RISC-V backend accepts the load/store instruction");
        check(e.size() != 0 && e.size() % 4 == 0,
              "load/store translation emits whole host instruction words");
        return e.bytes();
    }

    decoded_instruction manual(guest_op op, unsigned funct3, unsigned rd, unsigned rs1,
                               unsigned rs2, std::int64_t imm, std::uint8_t length) {
        decoded_instruction in{};
        in.op = op;
        in.funct3 = static_cast<std::uint8_t>(funct3);
        in.rd = static_cast<std::uint8_t>(rd);
        in.rs1 = static_cast<std::uint8_t>(rs1);
        in.rs2 = static_cast<std::uint8_t>(rs2);
        in.imm = imm;
        in.length = length;
        in.jit_able = true;
        return in;
    }

    struct cload_case {
        std::uint16_t raw;
        guest_op op;
        unsigned funct3;
        unsigned rd;
        unsigned rs1;
        unsigned rs2;
        std::int64_t imm;
    };
    const cload_case cload_cases[] = {
        {c_lw_sw(2, 10, 8, 0x44), guest_op::load, 2, 10, 8, 0, 0x44},
        {c_ld_sd(3, 10, 8, 0xD8), guest_op::load, 3, 10, 8, 0, 0xD8},
        {stack_load(2, 10, 0x44, false), guest_op::load, 2, 10, 2, 0, 0x44},
        {stack_load(3, 10, 0xD8, true), guest_op::load, 3, 10, 2, 0, 0xD8},
        {c_lw_sw(6, 9, 8, 0x44), guest_op::store, 2, 0, 8, 9, 0x44},
        {c_ld_sd(7, 9, 8, 0xD8), guest_op::store, 3, 0, 8, 9, 0xD8},
        {stack_store(6, 9, 0x44, false), guest_op::store, 2, 0, 2, 9, 0x44},
        {stack_store(7, 9, 0xD8, true), guest_op::store, 3, 0, 2, 9, 0xD8},
    };
} // namespace

CVMT_CASE(jit_riscv_cload_golden_and_length_dispatch) {
    for (const auto& c : cload_cases) {
        const auto d = decode(c.raw);
        check(d.length == 2 && d.jit_able, "C load/store decodes as JIT-able length 2");
        check(d.op == c.op && d.funct3 == c.funct3 && d.rd == c.rd && d.rs1 == c.rs1 &&
                  d.rs2 == c.rs2 && d.imm == c.imm,
              "C load/store decoded fields are normalized to RV64I load/store fields");

        const auto c_bytes = emit_bytes(d, 0x40);
        const auto rv_bytes = emit_bytes(
            manual(c.op, c.funct3, c.rd, c.rs1, c.rs2, c.imm, 4), 0x40);
        check(c_bytes.size() == rv_bytes.size(),
              "C and RV64I load/store translations have the same length");

        if (c.op == guest_op::load) {
            // Loads never embed the instruction length; the C translation must
            // be byte-identical to the normalized RV64I translation.
            check(c_bytes == rv_bytes,
                  "C load translation equals its normalized RV64I load equivalent");
        } else {
            // Stores embed the next guest PC in the success exit. At the same
            // guest offset, the length-2 and length-4 sequences must differ only
            // in that one immediate: 0x40+2 = 0x42 versus 0x40+4 = 0x44.
            std::vector<std::size_t> differing_words;
            const std::size_t words = c_bytes.size() / 4;
            for (std::size_t i = 0; i < words; ++i) {
                if (word_at(c_bytes, i) != word_at(rv_bytes, i))
                    differing_words.push_back(i);
            }
            check(differing_words.size() == 1,
                  "C store translation differs from its RV64I equivalent only at next-SP");
            const auto index = differing_words.front();
            check(word_at(c_bytes, index) == 0x04200313u &&
                      word_at(rv_bytes, index) == 0x04400313u,
                  "store exit encodes guest_offset+2 for C and guest_offset+4 for RV64I");
        }
    }
}

CVMT_CASE(jit_riscv_cload_golden_ea_prefix) {
    // C.LWSP x10, 0x44(sp): EA = x2 + 0x44. The first three host words are
    // ld a5, 16(s2) ; addi t0, x0, 0x44 ; add a5, a5, t0.
    {
        const auto bytes = emit_bytes(
            decode(stack_load(2, 10, 0x44, false)), 0x40);
        check(bytes.size() >= 12, "C.LWSP emits the whole fast path");
        check(word_at(bytes, 0) == 0x01093783u, "C.LWSP load_guest x2 golden word");
        check(word_at(bytes, 1) == 0x04400293u, "C.LWSP immediate materialization golden");
        check(word_at(bytes, 2) == 0x005787b3u, "C.LWSP EA add golden word");
    }
    // C.LW x10, 0x44(x8): the compact base maps to guest x8 (offset 64 in x18).
    {
        const auto bytes = emit_bytes(
            decode(c_lw_sw(2, 10, 8, 0x44)), 0x40);
        check(bytes.size() >= 12, "C.LW emits the whole fast path");
        check(word_at(bytes, 0) == 0x04093783u, "C.LW load_guest x8 golden word");
        check(word_at(bytes, 1) == 0x04400293u, "C.LW immediate materialization golden");
        check(word_at(bytes, 2) == 0x005787b3u, "C.LW EA add golden word");
    }
}

CVMT_CASE(jit_riscv_cload_rejects_other_lengths) {
    for (const auto& c : cload_cases) {
        const auto d = decode(c.raw);
        for (std::uint8_t bad : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{3},
                                 std::uint8_t{5}, std::uint8_t{8}}) {
            auto in = d;
            in.length = bad;
            emitter e;
            e.set_va_context(16);
            e.set_guest_offset(0x40);
            check(!cvm2::jit::riscv::translate::load_store(e, in),
                  "RISC-V load/store rejects lengths other than 2 and 4");
            check(e.size() == 0, "rejected length emits no bytes");
        }
    }
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
