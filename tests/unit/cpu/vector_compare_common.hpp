#pragma once
#include <array>
#include <cstdint>
#include <cstddef>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    namespace isa = cvm2::isa;
    using vm64_zvkt = cvm2::test_vm<isa::rv64i, isa::v, isa::zvkt>;
    using vm64_v = cvm2::test_vm<isa::rv64i, isa::v>;
    using vm32_v = cvm2::test_vm<isa::rv32i, isa::v>;
    using vm64_plain = cvm2::test_vm<isa::rv64i>;
    constexpr std::uint64_t code = 0x1000;
    constexpr unsigned vd = 8, vs1 = 10, vs2 = 12;

    constexpr std::uint32_t vsetvli(unsigned rd, unsigned rs1, unsigned vtype) {
        return ((vtype & 0x7FFu) << 20) | ((rs1 & 31u) << 15) | (7u << 12) |
               ((rd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t compare_inst(unsigned funct6, unsigned funct3, unsigned dst,
                                          unsigned operand, unsigned rhs, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((rhs & 31u) << 20) |
               ((operand & 31u) << 15) | ((funct3 & 7u) << 12) |
               (static_cast<std::uint32_t>(vm) << 25) | ((dst & 31u) << 7) | 0x57u;
    }
    template <class VM>
    auto execute(VM& m, std::uint32_t inst) {
        m.mem().template store<std::uint32_t>(code, inst);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        return m.step();
    }
    constexpr std::uint64_t element_mask(unsigned sew) {
        return sew == 64 ? ~std::uint64_t{0} : ((std::uint64_t{1} << sew) - 1);
    }
    void put(std::array<std::array<std::uint64_t, 2>, 32>& regs, unsigned base,
             std::uint64_t lane, unsigned sew, std::uint64_t value) {
        const std::uint64_t bit = lane * sew;
        const unsigned reg = base + static_cast<unsigned>(bit / 128);
        const unsigned offset = static_cast<unsigned>(bit % 128);
        const unsigned word = offset / 64;
        const unsigned shift = offset % 64;
        const auto mask = element_mask(sew) << shift;
        regs[reg][word] = (regs[reg][word] & ~mask) | ((value << shift) & mask);
    }
    template <class VM>
    void configure(VM& m, unsigned vtype) {
        m.regs().x.st(1, ~std::uint64_t{0});
        check(!execute(m, vsetvli(2, 1, vtype)), "vsetvli configures comparison test");
    }

    enum class relation { equal, not_equal, less_u, less_s, less_equal_u, less_equal_s, greater_u, greater_s };
    struct form_case {
        unsigned funct6;
        unsigned funct3;
        relation op;
        bool immediate;
        bool vector;
    };
    constexpr std::array forms{
        form_case{0x18, 0, relation::equal, false, true},
        form_case{0x18, 4, relation::equal, false, false},
        form_case{0x18, 3, relation::equal, true, false},
        form_case{0x19, 0, relation::not_equal, false, true},
        form_case{0x19, 4, relation::not_equal, false, false},
        form_case{0x19, 3, relation::not_equal, true, false},
        form_case{0x1A, 0, relation::less_u, false, true},
        form_case{0x1A, 4, relation::less_u, false, false},
        form_case{0x1B, 0, relation::less_s, false, true},
        form_case{0x1B, 4, relation::less_s, false, false},
        form_case{0x1C, 0, relation::less_equal_u, false, true},
        form_case{0x1C, 4, relation::less_equal_u, false, false},
        form_case{0x1C, 3, relation::less_equal_u, true, false},
        form_case{0x1D, 0, relation::less_equal_s, false, true},
        form_case{0x1D, 4, relation::less_equal_s, false, false},
        form_case{0x1D, 3, relation::less_equal_s, true, false},
        form_case{0x1E, 4, relation::greater_u, false, false},
        form_case{0x1E, 3, relation::greater_u, true, false},
        form_case{0x1F, 4, relation::greater_s, false, false},
        form_case{0x1F, 3, relation::greater_s, true, false},
    };
    [[maybe_unused]] bool expected(relation op, std::uint64_t lhs, std::uint64_t rhs, unsigned sew) {
        const auto sign = std::uint64_t{1} << (sew - 1);
        const bool signed_op = op == relation::less_s || op == relation::less_equal_s ||
                               op == relation::greater_s;
        if (signed_op) {
            lhs ^= sign;
            rhs ^= sign;
        }
        switch (op) {
        case relation::equal: return lhs == rhs;
        case relation::not_equal: return lhs != rhs;
        case relation::less_u:
        case relation::less_s: return rhs < lhs;
        case relation::less_equal_u:
        case relation::less_equal_s: return rhs <= lhs;
        case relation::greater_u:
        case relation::greater_s: return rhs > lhs;
        }
        return false;
    }
}


















int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}


