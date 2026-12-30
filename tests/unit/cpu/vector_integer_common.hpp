#pragma once
// Focused RVV 1.0 integer vector tests for VLEN=128 / ELEN=64.
// Compile: g++ -std=c++23 -Wall -Wextra -Werror -I include tests/unit/vector_integer.cpp -o vector_integer.exe

#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <tuple>
#include <utility>
#include <variant>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    namespace isa = cvm2::isa;
    using vm64 = cvm2::test_vm<isa::rv64i, isa::v>;
    using vm64_zvkt = cvm2::test_vm<isa::rv64i, isa::v, isa::zvkt>;
    using vm32 = cvm2::test_vm<isa::rv32i, isa::v>;
    using vm_plain = cvm2::test_vm<isa::rv64i>;

    constexpr std::uint64_t code = 0x1000;

    constexpr std::uint32_t vsetvli(unsigned rd, unsigned rs1, unsigned vtype) {
        return ((vtype & 0x7FFu) << 20) | ((rs1 & 31u) << 15) | (7u << 12) |
               ((rd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t integer_extend_inst(unsigned selector, unsigned vd,
                                                unsigned vs2, bool vm = true) {
        return (0x12u << 26) | ((vs2 & 31u) << 20) | ((selector & 31u) << 15) |
               (2u << 12) | (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t vsub(unsigned vd, unsigned vs1, unsigned vs2, bool vm = true) {
        return (0x02u << 26) | ((vs2 & 31u) << 20) | ((vs1 & 31u) << 15) |
               (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t vadd(unsigned vd, unsigned vs1, unsigned vs2, bool vm = true) {
        return ((vs2 & 31u) << 20) | ((vs1 & 31u) << 15) |
               (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t vadd_vx(unsigned vd, unsigned rs1, unsigned vs2, bool vm = true) {
        return ((vs2 & 31u) << 20) | ((rs1 & 31u) << 15) | (4u << 12) |
               (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t average_inst(unsigned funct6, bool vx, unsigned vd,
                                         unsigned operand, unsigned vs2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) | ((operand & 31u) << 15) |
               ((vx ? 6u : 2u) << 12) | (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t divide_inst(unsigned funct6, bool vx, unsigned vd,
                                        unsigned operand, unsigned vs2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) |
               ((operand & 31u) << 15) | ((vx ? 4u : 0u) << 12) |
               (static_cast<std::uint32_t>(vm) << 25) | ((vd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t vsmul_inst(bool vx, unsigned vd, unsigned operand,
                                       unsigned vs2, bool vm = true) {
        return (0x27u << 26) | ((vs2 & 31u) << 20) | ((operand & 31u) << 15) |
               ((vx ? 4u : 0u) << 12) |
               (static_cast<std::uint32_t>(vm) << 25) | ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t whole_register_move_inst(unsigned vd, unsigned simm,
                                                       unsigned vs2, bool vm = true,
                                                       unsigned funct3 = 3) {
        return (0x27u << 26) | ((vs2 & 31u) << 20) | ((simm & 31u) << 15) |
               ((funct3 & 7u) << 12) | (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t vsub_vx(unsigned vd, unsigned rs1, unsigned vs2, bool vm = true) {
        return (0x02u << 26) | ((vs2 & 31u) << 20) | ((rs1 & 31u) << 15) | (4u << 12) |
               (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t vrsub_vx(unsigned vd, unsigned rs1, unsigned vs2, bool vm = true) {
        return (0x03u << 26) | ((vs2 & 31u) << 20) | ((rs1 & 31u) << 15) | (4u << 12) |
               (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t vrsub_vi(unsigned vd, unsigned simm5, unsigned vs2, bool vm = true) {
        return (0x03u << 26) | ((vs2 & 31u) << 20) | ((simm5 & 31u) << 15) |
               (3u << 12) | (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t vadd_vi(unsigned vd, unsigned simm5, unsigned vs2, bool vm = true) {
        return ((vs2 & 31u) << 20) | ((simm5 & 31u) << 15) | (3u << 12) |
               (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t logical_vv(unsigned funct6, unsigned vd, unsigned vs1,
                                        unsigned vs2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) | ((vs1 & 31u) << 15) |
               (static_cast<std::uint32_t>(vm) << 25) | ((vd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t logical_vx(unsigned funct6, unsigned vd, unsigned rs1,
                                        unsigned vs2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) | ((rs1 & 31u) << 15) |
               (4u << 12) | (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t logical_vi(unsigned funct6, unsigned vd, unsigned simm5,
                                        unsigned vs2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) | ((simm5 & 31u) << 15) |
               (3u << 12) | (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t mask_unary_inst(unsigned selector, unsigned vd, unsigned vs2,
                                            unsigned funct6, unsigned funct3 = 2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) |
               ((selector & 31u) << 15) | ((funct3 & 7u) << 12) |
               (static_cast<std::uint32_t>(vm) << 25) | ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t vmv_x_s(unsigned rd, unsigned vs2, bool vm = true,
                                    unsigned reserved_vs1 = 0) {
        return (0x10u << 26) | ((vs2 & 31u) << 20) | ((reserved_vs1 & 31u) << 15) |
               (2u << 12) | (static_cast<std::uint32_t>(vm) << 25) |
               ((rd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t vmv_s_x(unsigned vd, unsigned rs1, bool vm = true,
                                    unsigned reserved_vs2 = 0) {
        return (0x10u << 26) | ((reserved_vs2 & 31u) << 20) | ((rs1 & 31u) << 15) |
               (6u << 12) | (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t merge_inst(unsigned funct3, unsigned vd, unsigned operand,
                                       unsigned vs2, bool vm = false) {
        return (0x17u << 26) | ((vs2 & 31u) << 20) | ((operand & 31u) << 15) |
               ((funct3 & 7u) << 12) | (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t shift_inst(unsigned funct6, unsigned funct3, unsigned vd,
                                       unsigned operand, unsigned vs2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) | ((operand & 31u) << 15) |
               ((funct3 & 7u) << 12) | (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t widening_addsub_inst(unsigned funct6, unsigned funct3, unsigned vd,
                                                 unsigned operand, unsigned vs2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) | ((operand & 31u) << 15) |
               ((funct3 & 7u) << 12) | (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t minmax_inst(unsigned funct6, unsigned funct3, unsigned vd,
                                        unsigned operand, unsigned vs2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) | ((operand & 31u) << 15) |
               ((funct3 & 7u) << 12) | (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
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

    // Test-side bit addressing across the 32 physical 128-bit registers.
    void put(std::array<std::array<std::uint64_t, 2>, 32>& regs,
             unsigned base, std::uint64_t i, unsigned sew, std::uint64_t value) {
        const std::uint64_t bit = i * sew;
        const unsigned r = base + static_cast<unsigned>(bit / 128);
        const unsigned within = static_cast<unsigned>(bit % 128);
        const unsigned lane = within / 64;
        const unsigned shift = within % 64;
        const auto mask = mask_for(sew) << shift;
        regs[r][lane] = (regs[r][lane] & ~mask) | ((value << shift) & mask);
    }

    std::uint64_t get(const std::array<std::array<std::uint64_t, 2>, 32>& regs,
                      unsigned base, std::uint64_t i, unsigned sew) {
        const std::uint64_t bit = i * sew;
        const unsigned r = base + static_cast<unsigned>(bit / 128);
        const unsigned within = static_cast<unsigned>(bit % 128);
        return (regs[r][within / 64] >> (within % 64)) & mask_for(sew);
    }

    template <class VM>
    void configure_full(VM& m, unsigned vtype) {
        m.regs().x.st(1, ~std::uint64_t{0});
        check(!execute(m, vsetvli(2, 1, vtype)), "vsetvli configures vector type and full vl");
    }
}




































































































int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}









namespace {
    constexpr std::uint32_t permute_inst(unsigned funct6, unsigned funct3, unsigned vd,
                                         unsigned operand, unsigned vs2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) | ((operand & 31u) << 15) |
               ((funct3 & 7u) << 12) | (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }
}



































// The mask-prefix selector field has the ratified RVV encoding:
// vs1=1 vmsbf.m (before first), vs1=2 vmsof.m (only first), vs1=3 vmsif.m
// (through first inclusive). glibc 2.44's RVV strcpy/strcat inner loop uses
// `vmsif.m v0,v1` (0x5211a057) plus masked `vse8.v v8,(a2),v0.t` (0x00060427);
// with the previous swapped mapping the predicate covered only the NUL byte.
