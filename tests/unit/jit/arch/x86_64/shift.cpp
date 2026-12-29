#include <cstdint>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "cvm2/jit/arch/x86-64/translate/shift.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using tag = cvm2::isa::rv64i;
    using jvm = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, tag>;
    using vm = cvm2::vm<tag>;

    constexpr std::uint32_t op(unsigned rd, unsigned rs1, unsigned rs2,
                               unsigned funct3, unsigned funct7 = 0) {
        return (funct7 << 25) | (rs2 << 20) | (rs1 << 15) |
               (funct3 << 12) | (rd << 7) | 0x33;
    }
    constexpr std::uint32_t op_imm(unsigned rd, unsigned rs1, unsigned shamt,
                                   unsigned funct3, unsigned funct7 = 0) {
        return (funct7 << 25) | (shamt << 20) | (rs1 << 15) |
               (funct3 << 12) | (rd << 7) | 0x13;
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
            check(!m.mem().store(pc + i * 4, words[i]), "store shift test instruction");
    }
}

CVMT_CASE(jit_x86_64_shift_register_and_immediate) {
    constexpr std::uint64_t start = 0x4000;
    // Exercise register counts 0/31/32/63 and a count with high bits set.
    const std::vector<std::uint32_t> words = {
        addi(1, 0, 1), addi(2, 0, 0), op(3, 1, 2, 1),
        addi(2, 0, 31), op(4, 1, 2, 1),
        addi(2, 0, 32), op(5, 1, 2, 1),
        addi(2, 0, 63), op(6, 1, 2, 1),
        lui(7, 0x80000), addi(7, 7, 32), op(8, 1, 7, 1),
        addi(9, 0, -8), op_imm(10, 9, 1, 5), op_imm(11, 9, 1, 5, 0x20),
        op(12, 9, 2, 5), op(13, 9, 2, 5, 0x20),
        op_imm(0, 1, 31, 1),
        lui(15, 0x12345), op_imm(15, 15, 4, 1), op(14, 15, 15, 0),
        0x00000063
    };
    vm ref(0x10000);
    jvm jit(0x10000);
    load_program(ref, start, words);
    load_program(jit, start, words);
    ref.regs().pc = jit.regs().pc = start;
    for (std::size_t i = 0; i + 1 < words.size(); ++i) {
        check(!ref.step(), "interpreter shift step");
        check(!jit.step(), "JIT shift warm-up step");
    }
    jit.regs().pc = start;
    check(!jit.jit_step(), "execute translated shifts");
    check(jit.last_steps() == words.size() - 1, "all shifts retire once");
    for (unsigned i = 0; i < 32; ++i)
        check(ref.regs().x.x[i] == jit.regs().x.x[i], "shift matches interpreter");
    check(jit.regs().x.x[3] == 1, "register shift by zero");
    check(jit.regs().x.x[4] == (std::uint64_t(1) << 31), "register shift by 31");
    check(jit.regs().x.x[5] == (std::uint64_t(1) << 32), "register shift by 32");
    check(jit.regs().x.x[6] == (std::uint64_t(1) << 63), "register shift by 63");
    check(jit.regs().x.x[8] == (std::uint64_t(1) << 32), "register count masks high bits");
    check(jit.regs().x.x[10] == 0x7ffffffffffffffcULL, "logical right shift");
    check(jit.regs().x.x[11] == 0xfffffffffffffffcULL, "arithmetic right shift");
    check(jit.regs().x.x[12] == 1u, "register logical right shift by 63");
    check(jit.regs().x.x[13] == UINT64_MAX, "register arithmetic right shift by 63");
    check(jit.regs().x.x[15] == 0x123450000ULL, "cached LUI and immediate shift");
    check(jit.regs().x.x[14] == 0x2468a0000ULL, "cached R-type alias uses both operands");
}

CVMT_CASE(jit_x86_64_shift_rejects_other_operations) {
    cvm2::jit::x86_64::emitter out;
    cvm2::jit::frontend::riscv::decoded_instruction in{};
    in.op = cvm2::jit::frontend::riscv::guest_op::add;
    check(!cvm2::jit::x86_64::translate::shift(out, in), "non-shift rejected");
    check(out.size() == 0, "unsupported op emits nothing");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
