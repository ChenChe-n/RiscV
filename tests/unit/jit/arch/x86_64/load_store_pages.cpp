#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using tag = cvm2::isa::rv64i;
    using jvm = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, tag>;
    using vm = cvm2::vm<tag>;

    constexpr std::uint64_t kCode = 0x1000;
    constexpr std::uint64_t kData = 0x10000;
    constexpr std::size_t kWindow = 8192;

    constexpr std::uint32_t load_word(unsigned rd, unsigned rs1, unsigned funct3) {
        return (rs1 << 15) | (funct3 << 12) | (rd << 7) | 0x03;
    }
    constexpr std::uint32_t store_word(unsigned rs2, unsigned rs1, unsigned funct3) {
        return (rs2 << 20) | (rs1 << 15) | (funct3 << 12) | 0x23;
    }
    constexpr std::uint32_t self_branch() { return 0x00000063; }

    template<class M>
    void prepare(M& m, std::uint32_t instruction, std::uint64_t address) {
        check(!m.mem().store(kCode, instruction), "store memory probe instruction");
        check(!m.mem().store(kCode + 4, self_branch()), "store memory probe terminator");
        std::array<std::uint8_t, kWindow> bytes{};
        for (std::size_t i = 0; i < bytes.size(); ++i)
            bytes[i] = static_cast<std::uint8_t>(i * 29u + 7u);
        check(!m.mem().write(kData, bytes.data(), bytes.size()), "initialize adjacent data pages");
        m.regs().pc = kCode;
        m.regs().x.st(1, address);
        m.regs().x.st(2, 0x8877665544332211ull);
        m.regs().x.st(3, 0x123456789abcdef0ull);
    }

    template<class M>
    std::array<std::uint8_t, kWindow> read_window(const M& m) {
        std::array<std::uint8_t, kWindow> bytes{};
        check(!m.mem().read(kData, bytes.data(), bytes.size()), "read adjacent data pages");
        return bytes;
    }

    void compare_case(std::uint32_t instruction, std::size_t offset) {
        vm reference(0x20000);
        jvm candidate(0x20000);
        prepare(reference, instruction, kData + offset);
        prepare(candidate, instruction, kData + offset);

        const auto ref_trap = reference.step();
        const auto jit_trap = candidate.step();
        check(bool(ref_trap) == bool(jit_trap), "interpreter and JIT agree on trap presence");
        check(reference.pc() == candidate.pc(), "interpreter and JIT agree on PC");
        for (unsigned reg = 0; reg < 32; ++reg)
            check(reference.regs().x.x[reg] == candidate.regs().x.x[reg],
                  "interpreter and JIT agree on every GPR");
        check(read_window(reference) == read_window(candidate),
              "interpreter and JIT agree on both pages of memory");
    }
}

CVMT_CASE(jit_x64_load_store_page_edge_interpreter_equivalence) {
    constexpr unsigned load_funct3[] = {0, 1, 2, 3, 4, 5, 6};
    constexpr unsigned store_funct3[] = {0, 1, 2, 3};
    constexpr unsigned offsets[] = {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
        4080, 4081, 4082, 4083, 4084, 4085, 4086, 4087,
        4088, 4089, 4090, 4091, 4092, 4093, 4094, 4095,
    };
    for (const unsigned f3 : load_funct3)
        for (const unsigned offset : offsets)
            compare_case(load_word(3, 1, f3), offset);
    for (const unsigned f3 : store_funct3)
        for (const unsigned offset : offsets)
            compare_case(store_word(2, 1, f3), offset);
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
