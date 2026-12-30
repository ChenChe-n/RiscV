// x86-64 host differential test for RV64I word-size (*W) JIT operations:
// a program of word ops, mixed with ADDI/ADDIW/ADDW, runs in one translated
// block and must match the interpreter register for register.

#include <cstdint>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "cvm2/jit/arch/x86-64/translate/word.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using tag = cvm2::isa::rv64i;
    using jvm = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, tag>;
    using vm = cvm2::vm<tag>;

    constexpr std::uint32_t wop(unsigned rd, unsigned rs1, unsigned rs2,
                                unsigned funct3, unsigned funct7 = 0) {
        return (funct7 << 25) | (rs2 << 20) | (rs1 << 15) |
               (funct3 << 12) | (rd << 7) | 0x3B;
    }
    constexpr std::uint32_t wimm(unsigned rd, unsigned rs1, unsigned shamt,
                                 unsigned funct3, unsigned funct7 = 0) {
        return (funct7 << 25) | ((shamt & 31) << 20) | (rs1 << 15) |
               (funct3 << 12) | (rd << 7) | 0x1B;
    }
    constexpr std::uint32_t addiw(unsigned rd, unsigned rs1, int imm) {
        return ((std::uint32_t(imm) & 0xfff) << 20) |
               (rs1 << 15) | (rd << 7) | 0x1B;
    }
    constexpr std::uint32_t addi(unsigned rd, unsigned rs1, int imm) {
        return ((std::uint32_t(imm) & 0xfff) << 20) |
               (rs1 << 15) | (rd << 7) | 0x13;
    }
    constexpr std::uint32_t lui(unsigned rd, std::uint32_t imm20) {
        return (imm20 << 12) | (rd << 7) | 0x37;
    }
    template<class M>
    void load_program(M& m, std::uint64_t pc, const std::vector<std::uint32_t>& words) {
        for (std::size_t i = 0; i < words.size(); ++i)
            check(!m.mem().store(pc + i * 4, words[i]), "store word test instruction");
    }
}

CVMT_CASE(jit_x86_64_word_operations_match_interpreter) {
    constexpr std::uint64_t start = 0x4000;
    // Inputs cover negative values, bit 31 set, upper garbage and counts that
    // exercise the five-bit masking (0/1/31/32/63) of *W register shifts.
    const std::vector<std::uint32_t> words = {
        addi(1, 0, -1),                    // x1  = -1
        lui(2, 0x80000),                   // x2  = 0xffffffff80000000
        addi(4, 0, 0),                     // x4  = 0
        addi(5, 0, 1),                     // x5  = 1
        addi(6, 0, 31),                    // x6  = 31
        addi(7, 0, 32),                    // x7  = 32 (masked to 0)
        addi(8, 0, 63),                    // x8  = 63 (masked to 31)
        addi(9, 0, -7),                    // x9  = -7
        lui(10, 0x12345), addi(10, 10, 0x678), // x10 = 0x12345678
        lui(11, 0x80000), addi(11, 11, -1),    // x11 = 0xffffffff7fffffff

        wop(12, 1, 10, 0),                 // addw
        wop(13, 10, 11, 0, 0x20),          // subw
        addiw(14, 10, -1),                 // addiw
        addiw(15, 11, 0),                  // addiw clears upper 32 bits
        wop(14, 14, 15, 0),                // cached x14/x15 sources and x14 destination
        wop(15, 14, 14, 0),                // cached x14 source, x15 destination
        addiw(14, 14, 1),                  // rd aliases rs1 in cached x14
        wop(15, 15, 15, 0),                // rd aliases both cached sources x15

        wop(16, 10, 5, 1),                 // sllw by 1
        wop(17, 10, 7, 1),                 // sllw by 32 -> 0
        wop(18, 1, 6, 1),                  // sllw -1 by 31
        wop(19, 10, 4, 1),                 // sllw by 0

        wop(20, 1, 5, 5),                  // srlw by 1
        wop(21, 2, 4, 5),                  // srlw by 0 keeps bit31 -> sign-extends
        wop(22, 10, 7, 5),                 // srlw by 32 -> 0
        wop(23, 1, 6, 5),                  // srlw by 31

        wop(24, 2, 5, 5, 0x20),            // sraw by 1
        wop(25, 10, 7, 5, 0x20),           // sraw by 32 -> 0
        wop(26, 9, 5, 5, 0x20),            // sraw -7 by 1
        wop(27, 1, 6, 5, 0x20),            // sraw -1 by 31

        wimm(28, 1, 31, 1),                // slliw
        wimm(29, 1, 31, 5),                // srliw
        wimm(30, 2, 1, 5, 0x20),           // sraiw

        wop(3, 1, 8, 5),                   // srlw -1 by 63 -> count 31 -> 1
        addi(8, 0, 64),                    // x8 = 64
        wop(8, 10, 8, 1),                  // sllw x10 by 64 -> count 0 -> x10

        wop(0, 1, 10, 0),                  // x0 destinations must be suppressed
        wop(0, 10, 11, 0, 0x20),
        addiw(0, 10, 1),
        wop(0, 10, 5, 1),
        wop(0, 1, 5, 5),
        wop(0, 2, 5, 5, 0x20),
        wimm(0, 1, 1, 1),
        wimm(0, 1, 1, 5),
        wimm(0, 2, 1, 5, 0x20),

        addi(31, 0, 5),                    // mixed ALU chain stays in one block
        addiw(31, 31, 7),
        wop(31, 31, 31, 0),
        addiw(31, 31, -1),

        0x00000063                         // non-JIT sentinel, never executed
    };
    vm ref(0x10000);
    jvm jit(0x10000);
    load_program(ref, start, words);
    load_program(jit, start, words);
    ref.regs().pc = jit.regs().pc = start;
    const std::size_t retired_words = words.size() - 1;
    for (std::size_t i = 0; i < retired_words; ++i) {
        check(!ref.step(), "interpreter word step");
        check(!jit.step(), "JIT word warm-up step");
    }
    check(jit.blocks_created() == 1, "all word operations append to one block");
    check(jit.instructions_translated() == retired_words,
          "every word operation is translated into that block");

    jit.regs().pc = start;
    check(!jit.jit_step(), "execute translated word operations");
    check(jit.last_steps() == retired_words, "all word operations retire in one JIT entry");

    for (unsigned i = 0; i < 32; ++i)
        check(ref.regs().x.x[i] == jit.regs().x.x[i], "word op matches interpreter register");
    check(jit.regs().x.x[0] == 0, "x0 remains zero after word destinations");

    check(jit.regs().x.x[12] == 0x12345677ULL, "ADDW truncates to 32 bits");
    check(jit.regs().x.x[13] == 0xffffffff92345679ULL, "SUBW sign-extends bit 31");
    check(jit.regs().x.x[14] == 0xffffffff92345677ULL, "cached ADDIW aliases rs1 and sign-extends");
    check(jit.regs().x.x[15] == 0x48d159d8ULL, "cached ADDW aliases both sources");
    check(jit.regs().x.x[16] == 0x2468acf0ULL, "SLLW shifts low 32 bits");
    check(jit.regs().x.x[17] == 0x12345678ULL, "SLLW masks count 32 to zero");
    check(jit.regs().x.x[18] == 0xffffffff80000000ULL, "SLLW sign-extends bit 31");
    check(jit.regs().x.x[19] == 0x12345678ULL, "SLLW by zero");
    check(jit.regs().x.x[20] == 0x7fffffffULL, "SRLW shifts unsigned low 32 bits");
    check(jit.regs().x.x[21] == 0xffffffff80000000ULL, "SRLW by zero sign-extends bit 31");
    check(jit.regs().x.x[22] == 0x12345678ULL, "SRLW masks count 32 to zero");
    check(jit.regs().x.x[23] == 1ULL, "SRLW by 31");
    check(jit.regs().x.x[24] == 0xffffffffc0000000ULL, "SRAW shifts signed low 32 bits");
    check(jit.regs().x.x[25] == 0x12345678ULL, "SRAW masks count 32 to zero");
    check(jit.regs().x.x[26] == 0xfffffffffffffffcULL, "SRAW negative value");
    check(jit.regs().x.x[27] == 0xffffffffffffffffULL, "SRAW -1 by 31");
    check(jit.regs().x.x[28] == 0xffffffff80000000ULL, "SLLIW sign-extends bit 31");
    check(jit.regs().x.x[29] == 1ULL, "SRLIW shifts unsigned low 32 bits");
    check(jit.regs().x.x[30] == 0xffffffffc0000000ULL, "SRAIW sign-extends input");
    check(jit.regs().x.x[3] == 1ULL, "SRLW masks register count 63 to 31");
    check(jit.regs().x.x[8] == 0x12345678ULL, "SLLW masks register count 64 to zero");
    check(jit.regs().x.x[31] == 23ULL, "ADDI+ADDIW+ADDW chain in the same block");
}

CVMT_CASE(jit_x86_64_word_rejects_other_operations) {
    cvm2::jit::x86_64::emitter out;
    cvm2::jit::frontend::riscv::decoded_instruction in{};
    in.op = cvm2::jit::frontend::riscv::guest_op::add;
    check(!cvm2::jit::x86_64::translate::word(out, in), "non-word op rejected");
    check(out.size() == 0, "unsupported op emits nothing");
    in.op = cvm2::jit::frontend::riscv::guest_op::sll;
    check(!cvm2::jit::x86_64::translate::word(out, in), "64-bit shift rejected");
    check(out.size() == 0, "64-bit shift emits nothing");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
