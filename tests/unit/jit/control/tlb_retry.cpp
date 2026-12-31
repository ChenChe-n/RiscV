#include <cstdint>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using tag = cvm2::isa::rv64i;
    using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, tag>;
    using vm_t = cvm2::vm<tag>;
    using device_jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend,
                                           cvm2::isa::rv64i, cvm2::isa::zicsr,
                                           cvm2::isa::vio_uart>;
    using device_vm_t = cvm2::vm<cvm2::isa::rv64i, cvm2::isa::zicsr,
                                  cvm2::isa::vio_uart>;

    constexpr std::uint32_t addi(unsigned rd, unsigned rs1, int imm) {
        return ((std::uint32_t(imm) & 0xfff) << 20) | (rs1 << 15) | (rd << 7) | 0x13;
    }
    constexpr std::uint32_t lui(unsigned rd, std::uint32_t imm20) {
        return (imm20 << 12) | (rd << 7) | 0x37;
    }
    constexpr std::uint32_t load(unsigned rd, unsigned rs1, unsigned f3 = 2) {
        return (rs1 << 15) | (f3 << 12) | (rd << 7) | 0x03;
    }
    constexpr std::uint32_t store(unsigned rs2, unsigned rs1, unsigned f3 = 2) {
        return (rs2 << 20) | (rs1 << 15) | (f3 << 12) | 0x23;
    }
    constexpr std::uint32_t store_imm(unsigned rs2, unsigned rs1, unsigned imm, unsigned f3) {
        return ((imm >> 5) << 25) | (rs2 << 20) | (rs1 << 15) | (f3 << 12) |
               ((imm & 31) << 7) | 0x23;
    }

    template <class M>
    void put_program(M& m, const std::vector<std::uint32_t>& p) {
        for (std::size_t i = 0; i < p.size(); ++i)
            check(!m.mem().store(0x1000 + i * 4, p[i]), "install TLB retry program");
    }

    template <class A, class B>
    void same_arch_state(const A& expected, const B& actual) {
        check(expected.pc() == actual.pc(), "retry PC matches interpreter");
        for (unsigned i = 0; i < 32; ++i)
            check(expected.regs().x.x[i] == actual.regs().x.x[i],
                  "retry register matches interpreter");
    }
}

CVMT_CASE(control_tlb_retry_refills_and_continues_block) {
    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint64_t data = 0x10000;
    constexpr unsigned translated = 6;
    const std::vector<std::uint32_t> program = {
        lui(5, 0x10),              // x5 = data page
        addi(6, 0, 0x321),
        store(6, 5),               // cold-page write
        load(7, 5),                // same page, retry must already be warm
        addi(8, 7, 1),
        addi(9, 8, 1),
        0x00000063                 // interpreter branch terminator
    };
    vm_t ref(0x40000);
    jit_t jit(0x40000);
    put_program(ref, program);
    put_program(jit, program);

    // Make the data page resident, then execute once to populate translated code
    // and its data TLB entry. The later explicit mapping write invalidates translations.
    std::uint32_t zero = 0;
    check(!jit.mem().write(data, &zero, sizeof(zero)), "make data page resident");
    ref.regs().pc = start;
    jit.regs().pc = start;
    for (std::size_t i = 0; i < program.size(); ++i) {
        check(!ref.step(), "interpreter warm pass");
        check(!jit.step(), "JIT warm pass");
        same_arch_state(ref, jit);
    }

    // Explicitly invalidate translations while retaining the cached code. The cold store must
    // refill and retry in the same block; the load and following ALU instructions
    // then run without an interpreter step.
    check(!jit.mem().write_mapping(data + 0x100, &zero, sizeof(zero)),
          "invalidate data TLB version");
    ref.regs().pc = start;
    for (unsigned i = 0; i < translated + 1; ++i)
        check(!ref.step(), "interpreter comparison pass");
    jit.set_jit_stop_pc(start + translated * 4);
    jit.regs().pc = start;
    check(!jit.jit_step(), "JIT retries cold data TLB entry");
    jit.set_jit_stop_pc(~std::uint64_t{0});
    check(jit.last_steps() == translated + 1, "every translated instruction and native branch retire in JIT");
    check(jit.last_total_steps() == translated + 1, "refill and native branch add no interpreter step");
    check(jit.pc() == start + translated * 4, "block continues to its branch");
    same_arch_state(ref, jit);
    std::uint32_t actual = 0;
    check(!jit.mem().read(data, &actual, sizeof(actual)), "read retried store result");
    check(actual == 0x321, "retried store writes expected memory");
}

CVMT_CASE(control_tlb_retry_fault_uses_interpreter_once) {
    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint64_t invalid_data = 0x100000;
    const std::vector<std::uint32_t> program = {
        lui(5, 0x100),             // outside the 0x40000-byte RAM
        load(7, 5),
        0x00000063
    };
    vm_t ref(0x40000);
    jit_t jit(0x40000);
    put_program(ref, program);
    put_program(jit, program);
    ref.regs().pc = jit.regs().pc = start;
    check(!ref.step(), "interpreter prepares invalid data address");
    check(!jit.step(), "JIT prepares invalid data address");
    same_arch_state(ref, jit);

    auto expected_trap = ref.step();
    auto actual_trap = jit.jit_step();
    check(expected_trap != nullptr && actual_trap != nullptr,
          "unmapped load traps in both engines");
    const auto* expected_fault = std::get_if<cvm2::memory_fault>(expected_trap.get());
    const auto* actual_fault = std::get_if<cvm2::memory_fault>(actual_trap.get());
    check(expected_fault != nullptr && actual_fault != nullptr,
          "unmapped load reports a memory fault");
    check(expected_fault->addr == invalid_data && actual_fault->addr == invalid_data &&
              expected_fault->kind == actual_fault->kind,
          "interpreter fallback delivers the same fault address and access kind");
    check(jit.last_steps() == 0 && jit.last_total_steps() == 0,
          "faulting fallback does not retire or repeat the load");
}

CVMT_CASE(control_tlb_retry_mmio_store_uses_interpreter_once) {
    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint64_t uart = 0x10010000;
    const std::vector<std::uint32_t> program = {
        lui(5, 0x10010),
        addi(6, 0, 0x41),
        store_imm(6, 5, 0, 0),
        0x00000063
    };
    device_vm_t ref(0x40000);
    device_jit_t jit(0x40000);
    put_program(ref, program);
    put_program(jit, program);
    ref.regs().pc = jit.regs().pc = start;
    for (unsigned i = 0; i < 2; ++i) {
        check(!ref.step(), "interpreter prepares UART store");
        check(!jit.step(), "JIT prepares UART store");
        same_arch_state(ref, jit);
    }
    check(jit.regs().x.x[5] == uart, "guest address targets the UART MMIO window");
    check(!ref.step(), "interpreter writes UART once");
    check(!jit.jit_step(), "non-direct MMIO page falls back to interpreter");
    check(jit.last_steps() == 0 && jit.last_total_steps() == 1,
          "MMIO store is interpreted exactly once after refill rejection");
    check(ref.io().template get<cvm2::isa::vio_uart>().output() == "A" &&
              jit.io().template get<cvm2::isa::vio_uart>().output() == "A",
          "interpreter and JIT produce one identical UART side effect");
    same_arch_state(ref, jit);
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
