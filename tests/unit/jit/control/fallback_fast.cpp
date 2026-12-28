#include <cstdint>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using tag = cvm2::isa::rv64i;
    using vm = cvm2::vm<tag, cvm2::isa::zicsr, cvm2::isa::zicntr>;
    using jvm = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend,
                                  tag, cvm2::isa::zicsr, cvm2::isa::zicntr>;

    constexpr std::uint32_t addi(unsigned rd, unsigned rs1, int imm) {
        return ((std::uint32_t(imm) & 0xfff) << 20) | (rs1 << 15) | (rd << 7) | 0x13;
    }
    constexpr std::uint32_t branch(unsigned funct3, unsigned rs1, unsigned rs2, int imm) {
        const auto v = static_cast<std::uint32_t>(imm);
        return (((v >> 12) & 1) << 31) | (((v >> 5) & 0x3f) << 25) | (rs2 << 20) |
               (rs1 << 15) | (funct3 << 12) | (((v >> 1) & 0xf) << 8) |
               (((v >> 11) & 1) << 7) | 0x63;
    }
    constexpr std::uint32_t csrrs(unsigned rd, unsigned csr, unsigned rs1) {
        return (csr << 20) | (rs1 << 15) | (2u << 12) | (rd << 7) | 0x73;
    }
    template <class M>
    void put(M& m, std::uint64_t pc, std::uint32_t word) {
        check(!m.mem().store(pc, word), "store fallback test instruction");
    }
    void same(const vm& ref, const jvm& jit) {
        check(ref.pc() == jit.pc(), "fallback PC matches interpreter");
        for (unsigned i = 0; i < 32; ++i)
            check(ref.regs().x.x[i] == jit.regs().x.x[i], "fallback registers match interpreter");
        check(ref.regs().ctr.cycle == jit.regs().ctr.cycle, "cycle counter matches interpreter");
        check(ref.regs().ctr.instret == jit.regs().ctr.instret, "instret matches interpreter");
    }
}

CVMT_CASE(jit_fetched_fallback_branch_and_csr_parity) {
    constexpr std::uint64_t start = 0x1000;
    vm ref(0x20000);
    jvm jit(0x20000);
    const std::uint32_t program[] = {
        addi(1, 0, 0),                 // JIT prefix
        addi(2, 0, 4),
        branch(1, 1, 0, 8),            // not taken initially
        csrrs(3, 0xc00, 0),            // rdcycle, fetched interpreter fallback
        addi(1, 1, 1),                 // JIT block
        branch(1, 1, 2, -12),          // backward loop branch fallback
        csrrs(4, 0xc00, 0),
        0x00000063u,
    };
    for (std::size_t i = 0; i < sizeof(program) / sizeof(program[0]); ++i) {
        put(ref, start + i * 4, program[i]);
        put(jit, start + i * 4, program[i]);
    }
    ref.regs().pc = jit.regs().pc = start;
    for (unsigned call = 0; call < 24; ++call) {
        auto b = jit.step();
        const auto retired = jit.last_total_steps();
        for (std::uint64_t i = 0; i < retired; ++i)
            check(!ref.step(), "reference retires the JIT call's instruction count");
        check(!b, "fallback path completed without a host trap");
        same(ref, jit);
    }
    check(jit.jit_fallbacks() >= 8, "branches and CSR instructions used interpreter fallback");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
