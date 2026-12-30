#pragma once
#include <array>
#include <cstdint>
#include <variant>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    namespace isa = cvm2::isa;
    using vm32 = cvm2::test_vm<isa::rv32i, isa::v>;
    using vm64 = cvm2::test_vm<isa::rv64i, isa::v>;
    using vm64_zvkt = cvm2::test_vm<isa::rv64i, isa::v, isa::zvkt>;
    using vm_plain = cvm2::test_vm<isa::rv64i>;
    constexpr std::uint64_t code = 0x1000;

    constexpr std::uint32_t vsetvli(unsigned rd, unsigned rs1, unsigned vtype) {
        return ((vtype & 0x7FFu) << 20) | ((rs1 & 31u) << 15) | (7u << 12) |
               ((rd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t carry_inst(unsigned funct6, unsigned funct3, unsigned vd,
                                       unsigned operand, unsigned vs2, bool vm) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) |
               ((operand & 31u) << 15) | ((funct3 & 7u) << 12) |
               (static_cast<std::uint32_t>(vm) << 25) | ((vd & 31u) << 7) | 0x57u;
    }
    template <class VM>
    auto execute(VM& m, std::uint32_t inst) {
        m.mem().template store<std::uint32_t>(code, inst);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        return m.step();
    }
    constexpr std::uint64_t mask_for(unsigned sew) {
        return sew == 64 ? ~std::uint64_t{0} : ((std::uint64_t{1} << sew) - 1);
    }
    void put(std::array<std::array<std::uint64_t, 2>, 32>& regs, unsigned base,
             std::uint64_t i, unsigned sew, std::uint64_t value) {
        const std::uint64_t bit = i * sew;
        const unsigned r = base + static_cast<unsigned>(bit / 128);
        const unsigned within = static_cast<unsigned>(bit % 128);
        const auto mask = mask_for(sew) << (within % 64);
        regs[r][within / 64] = (regs[r][within / 64] & ~mask) |
                               ((value << (within % 64)) & mask);
    }
    [[maybe_unused]] std::uint64_t get(const std::array<std::array<std::uint64_t, 2>, 32>& regs,
                      unsigned base, std::uint64_t i, unsigned sew) {
        const std::uint64_t bit = i * sew;
        const unsigned r = base + static_cast<unsigned>(bit / 128);
        const unsigned within = static_cast<unsigned>(bit % 128);
        return (regs[r][within / 64] >> (within % 64)) & mask_for(sew);
    }
    template <class VM>
    void configure(VM& m, unsigned vtype = (1u << 6)) {
        m.regs().x.st(1, static_cast<decltype(m.regs().x.ld(1))>(~std::uint64_t{0}));
        check(!execute(m, vsetvli(2, 1, vtype)), "vsetvli configures vector type");
    }
    bool illegal(auto&& trap) {
        return trap && std::holds_alternative<cvm2::illegal_instruction>(*trap);
    }
}

































int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
