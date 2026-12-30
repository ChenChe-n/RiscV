#pragma once
// Focused RVV vsetvli / vsetivli / vsetvl configuration tests.
// Compile: g++ -std=c++23 -Wall -Wextra -Werror -I include tests/unit/vector_config.cpp -o vector_config.exe

#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <variant>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    namespace isa = cvm2::isa;

    using vm64 = cvm2::test_vm<isa::rv64i, isa::v>;
    using vm32 = cvm2::test_vm<isa::rv32i, isa::v>;
    using vm_no_v = cvm2::test_vm<isa::rv64i>;

    constexpr std::uint64_t code = 0x1000;

    constexpr std::uint32_t vsetvli(unsigned rd, unsigned rs1, unsigned vtype) {
        return ((vtype & 0x7FFu) << 20) | ((rs1 & 31u) << 15) | (7u << 12) |
               ((rd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t vsetivli(unsigned rd, unsigned avl, unsigned vtype) {
        return (3u << 30) | ((vtype & 0x3FFu) << 20) | ((avl & 31u) << 15) |
               (7u << 12) | ((rd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t vsetvl(unsigned rd, unsigned rs1, unsigned rs2) {
        return (0x40u << 25) | ((rs2 & 31u) << 20) | ((rs1 & 31u) << 15) |
               (7u << 12) | ((rd & 31u) << 7) | 0x57u;
    }

    template <class VM>
    auto execute(VM& m, std::uint32_t inst) {
        m.mem().template store<std::uint32_t>(code, inst);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        return m.step();
    }
}

























int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
