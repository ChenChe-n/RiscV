// Focused RVV 1.0 integer vector tests for VLEN=128 / ELEN=64.
// Compile: g++ -std=c++23 -Wall -Wextra -Werror -I include tests/unit/vector_integer.cpp -o vector_integer.exe

#include <array>
#include <cstdint>
#include <cstdio>
#include <variant>

#include "cvm/cvm.hpp"
#include "../framework/framework.hpp"

namespace {
    using cvmtest::check;
    namespace isa = cvm::isa;
    using vm64 = cvm::vm<isa::rv64i, isa::v>;
    using vm32 = cvm::vm<isa::rv32i, isa::v>;
    using vm_plain = cvm::vm<isa::rv64i>;

    constexpr std::uint64_t code = 0x1000;

    constexpr std::uint32_t vsetvli(unsigned rd, unsigned rs1, unsigned vtype) {
        return ((vtype & 0x7FFu) << 20) | ((rs1 & 31u) << 15) | (7u << 12) |
               ((rd & 31u) << 7) | 0x57u;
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

    constexpr std::uint32_t vsub_vx(unsigned vd, unsigned rs1, unsigned vs2, bool vm = true) {
        return (0x02u << 26) | ((vs2 & 31u) << 20) | ((rs1 & 31u) << 15) | (4u << 12) |
               (static_cast<std::uint32_t>(vm) << 25) |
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

    void configure_full(vm64& m, unsigned vtype) {
        m.regs().x.st(1, ~std::uint64_t{0});
        check(!execute(m, vsetvli(2, 1, vtype)), "vsetvli configures vector type and full vl");
    }
}

CVMT_CASE(all_supported_sew_lmul_and_register_groups) {
    vm64 m{0x4000};
    constexpr std::array<std::array<unsigned, 2>, 22> combinations{{
        {{0, 0}}, {{0, 1}}, {{0, 2}}, {{0, 3}}, {{0, 5}}, {{0, 6}}, {{0, 7}},
        {{1, 0}}, {{1, 1}}, {{1, 2}}, {{1, 3}}, {{1, 6}}, {{1, 7}},
        {{2, 0}}, {{2, 1}}, {{2, 2}}, {{2, 3}}, {{2, 7}},
        {{3, 0}}, {{3, 1}}, {{3, 2}}, {{3, 3}}
    }};

    for (const auto pair : combinations) {
        const unsigned sew_code = pair[0];
        const unsigned lmul_code = pair[1];
        const unsigned sew = 8u << sew_code;
        const unsigned lmul = lmul_code <= 3 ? 1u << lmul_code : 1u;
        unsigned vd = 3, vs1 = 7, vs2 = 11;
        if (lmul_code == 1) { vd = 2; vs1 = 10; vs2 = 18; }
        if (lmul_code == 2) { vd = 4; vs1 = 12; vs2 = 20; }
        if (lmul_code == 3) { vd = 0; vs1 = 8; vs2 = 16; }

        for (auto& reg : m.regs().v.reg)
            reg = {};
        const unsigned vtype = (sew_code << 3) | lmul_code;
        configure_full(m, vtype);
        const std::uint64_t vl = m.regs().v.csr.vl;
        check(vl == (128u * (lmul_code <= 3 ? (1u << lmul_code) : 1u)) /
                        (sew * (lmul_code <= 3 ? 1u : (1u << (8u - lmul_code)))),
              "VLMAX matches SEW/LMUL for each supported setting");

        for (std::uint64_t i = 0; i < vl; ++i) {
            put(m.regs().v.reg, vs1, i, sew, (i + 3) & mask_for(sew));
            put(m.regs().v.reg, vs2, i, sew, (i * 2 + 7) & mask_for(sew));
        }
        check(!execute(m, vadd(vd, vs1, vs2)), "vadd.vv executes for a legal SEW/LMUL group");
        for (std::uint64_t i = 0; i < vl; ++i) {
            const auto expected = ((i + 3) + (i * 2 + 7)) & mask_for(sew);
            check(get(m.regs().v.reg, vd, i, sew) == expected,
                  "vadd.vv computes each element across the register group");
        }
        check(m.regs().v.csr.vstart == 0, "completed vadd.vv resets vstart");
        (void)lmul;
    }
}

CVMT_CASE(vstart_mask_and_agnostic_policies) {
    vm64 m{0x4000};
    const unsigned sew = 8;
    configure_full(m, (1u << 7) | (1u << 6)); // e8,m1, vma=1, vta=1
    m.regs().v.csr.vl = 5;
    m.regs().v.csr.vstart = 2;
    m.regs().v.reg[0] = {0b10101, 0};
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, 5, i, sew, 0xAA);
        put(m.regs().v.reg, 6, i, sew, 1);
        put(m.regs().v.reg, 7, i, sew, 2);
    }

    check(!execute(m, vadd(5, 6, 7, false)), "masked vadd.vv executes from vstart");
    check(get(m.regs().v.reg, 5, 0, sew) == 0xAA && get(m.regs().v.reg, 5, 1, sew) == 0xAA,
          "elements before vstart remain unchanged");
    check(get(m.regs().v.reg, 5, 2, sew) == 3, "active masked element executes");
    check(get(m.regs().v.reg, 5, 3, sew) == 0xFF,
          "masked-off element is set to ones when vma=1");
    check(get(m.regs().v.reg, 5, 4, sew) == 3, "later active element executes");
    for (unsigned i = 5; i < 16; ++i)
        check(get(m.regs().v.reg, 5, i, sew) == 0xFF,
              "tail elements are set to ones when vta=1");
    check(m.regs().v.csr.vstart == 0, "vadd.vv resets nonzero vstart on completion");

    // Undisturbed policy leaves masked-off and tail elements intact.
    configure_full(m, 0); // e8,m1, vma=0, vta=0
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().v.reg[0] = {1, 0};
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, 5, i, sew, 0xA5);
        put(m.regs().v.reg, 6, i, sew, 1);
        put(m.regs().v.reg, 7, i, sew, 2);
    }
    check(!execute(m, vadd(5, 6, 7, false)), "undisturbed masked vadd.vv executes");
    check(get(m.regs().v.reg, 5, 0, sew) == 3, "active element updates under undisturbed policy");
    for (unsigned i = 1; i < 16; ++i)
        check(get(m.regs().v.reg, 5, i, sew) == 0xA5,
              "masked-off and tail elements remain unchanged when agnostic bits are clear");

    // v0 may be a source while also supplying the execution mask.
    m.regs().v.csr.vl = 4;
    m.regs().v.reg[0] = {0x0403'0205u, 0};
    for (unsigned i = 0; i < 4; ++i) {
        put(m.regs().v.reg, 6, i, sew, 10);
        put(m.regs().v.reg, 5, i, sew, 0xEE);
    }
    check(!execute(m, vadd(5, 0, 6, false)), "v0 is usable as a source and mask");
    check(get(m.regs().v.reg, 5, 0, sew) == 15 &&
              get(m.regs().v.reg, 5, 2, sew) == 13,
          "active source elements are read from v0 while it supplies the mask");
    check(get(m.regs().v.reg, 5, 1, sew) == 0xEE &&
              get(m.regs().v.reg, 5, 3, sew) == 0xEE,
          "inactive elements sourced from v0 remain undisturbed");

    // vstart >= vl suppresses all body and tail writes, even with vta=1.
    configure_full(m, 1u << 6); // e8,m1, vta=1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 4;
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, 5, i, sew, 0x5A);
        put(m.regs().v.reg, 6, i, sew, 1);
        put(m.regs().v.reg, 7, i, sew, 2);
    }
    check(!execute(m, vadd(5, 6, 7)), "vadd.vv with vstart greater than vl completes");
    for (unsigned i = 0; i < 16; ++i)
        check(get(m.regs().v.reg, 5, i, sew) == 0x5A,
              "vstart >= vl suppresses all destination writes including tail policy");
    check(m.regs().v.csr.vstart == 0, "vstart >= vl is reset after completion");

    // Fractional LMUL tail agnosticism extends through the rest of its physical register.
    configure_full(m, (1u << 6) | 5u); // e8,mf8; then set vl=1 below
    m.regs().v.csr.vl = 1;
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, 4, i, sew, 0x55);
        put(m.regs().v.reg, 5, i, sew, 1);
        put(m.regs().v.reg, 6, i, sew, 1);
    }
    check(!execute(m, vadd(4, 5, 6)), "fractional LMUL vadd.vv executes");
    check(get(m.regs().v.reg, 4, 0, sew) == 2, "fractional LMUL active element executes");
    for (unsigned i = 1; i < 16; ++i)
        check(get(m.regs().v.reg, 4, i, sew) == 0xFF,
              "fractional LMUL tail reaches the full physical register tail");
}

CVMT_CASE(overlap_and_illegal_groups) {
    vm64 m{0x4000};
    configure_full(m, (2u << 3) | 1u); // e32,m2
    constexpr unsigned sew = 32;
    m.regs().v.csr.vl = 4;
    for (unsigned i = 0; i < 4; ++i) {
        put(m.regs().v.reg, 4, i, sew, 10 + i);
        put(m.regs().v.reg, 12, i, sew, 20 + i);
    }
    check(!execute(m, vadd(4, 4, 12)), "vd may exactly overlap vs1");
    for (unsigned i = 0; i < 4; ++i)
        check(get(m.regs().v.reg, 4, i, sew) == 30 + 2 * i,
              "same-register source overlap reads each element before writing it");

    for (unsigned i = 0; i < 4; ++i) {
        put(m.regs().v.reg, 12, i, sew, 20 + i);
        put(m.regs().v.reg, 20, i, sew, 30 + i);
    }
    check(!execute(m, vadd(12, 20, 12)), "vd may exactly overlap vs2");
    for (unsigned i = 0; i < 4; ++i)
        check(get(m.regs().v.reg, 12, i, sew) == 50 + 2 * i,
              "vd/vs2 overlap produces pointwise results");

    auto trap = execute(m, vadd(3, 4, 12));
    check(trap && std::holds_alternative<cvm::illegal_instruction>(*trap),
          "misaligned integral LMUL register group traps illegal");
    trap = execute(m, vadd(0, 4, 12, false));
    check(trap && std::holds_alternative<cvm::illegal_instruction>(*trap),
          "masked destination overlap with v0 traps illegal");

    m.regs().v.csr.vtype = std::uint64_t{1} << 63;
    trap = execute(m, vadd(4, 4, 12));
    check(trap && std::holds_alternative<cvm::illegal_instruction>(*trap),
          "vadd.vv traps when vill is set");
}

CVMT_CASE(vsub_wraparound_mask_and_group_legality) {
    vm64 m{0x4000};
    configure_full(m, 0); // e8,m1, undisturbed policies
    m.regs().v.csr.vl = 4;
    m.regs().v.reg[0] = {0b0101, 0}; // execute elements 0 and 2
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, 5, i, 8, 0xA5);
        put(m.regs().v.reg, 6, i, 8, i == 0 ? 0 : (i == 2 ? 1 : 0));
        put(m.regs().v.reg, 7, i, 8, i == 0 ? 1 : (i == 2 ? 2 : 0));
    }

    check(!execute(m, vsub(5, 6, 7, false)), "masked e8,m1 vsub.vv executes");
    check(get(m.regs().v.reg, 5, 0, 8) == 0xFF,
          "vsub.vv wraps unsigned element subtraction modulo 2^SEW");
    check(get(m.regs().v.reg, 5, 1, 8) == 0xA5 &&
              get(m.regs().v.reg, 5, 3, 8) == 0xA5,
          "masked-off vsub.vv elements remain undisturbed when vma=0");
    check(get(m.regs().v.reg, 5, 2, 8) == 0xFF,
          "vsub.vv subtracts active masked elements");

    configure_full(m, 1u); // e8,m2: vd must be aligned to two registers
    const auto trap = execute(m, vsub(3, 4, 8));
    check(trap && std::holds_alternative<cvm::illegal_instruction>(*trap),
          "vsub.vv rejects a misaligned LMUL register group");
}
CVMT_CASE(rv32_and_compile_time_gating) {
    vm32 m{0x4000};
    check(!execute(m, vsetvli(1, 0, 0)), "RV32 configures e8,m1");
    m.regs().v.csr.vl = 2;
    put(m.regs().v.reg, 2, 0, 8, 4);
    put(m.regs().v.reg, 2, 1, 8, 9);
    put(m.regs().v.reg, 3, 0, 8, 5);
    put(m.regs().v.reg, 3, 1, 8, 8);
    check(!execute(m, vadd(4, 2, 3)), "RV32 vadd.vv executes");
    check(get(m.regs().v.reg, 4, 0, 8) == 9 && get(m.regs().v.reg, 4, 1, 8) == 17,
          "RV32 vector arithmetic result is correct");

    vm_plain plain{0x4000};
    const auto trap = execute(plain, vadd(1, 2, 3));
    check(trap && std::holds_alternative<cvm::illegal_instruction>(*trap),
          "vector arithmetic is absent when V is disabled");
}

CVMT_CASE(vadd_vx_scalar_extension_mask_and_vstart) {
    vm64 m{0x4000};
    configure_full(m, (1u << 7) | (1u << 6)); // e8,m1, vma=1, vta=1
    m.regs().v.csr.vl = 5;
    m.regs().v.csr.vstart = 2;
    m.regs().v.reg[0] = {0b10101, 0};
    m.regs().x.st(1, static_cast<std::uint64_t>(-2));
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, 5, i, 8, 0xA5);
        put(m.regs().v.reg, 6, i, 8, 3);
    }

    check(!execute(m, vadd_vx(5, 1, 6, false)), "masked e8 vadd.vx executes from vstart");
    check(get(m.regs().v.reg, 5, 0, 8) == 0xA5 && get(m.regs().v.reg, 5, 1, 8) == 0xA5,
          "vadd.vx leaves elements before vstart unchanged");
    check(get(m.regs().v.reg, 5, 2, 8) == 1 && get(m.regs().v.reg, 5, 4, 8) == 1,
          "negative XLEN scalar is truncated to SEW and addition wraps");
    check(get(m.regs().v.reg, 5, 3, 8) == 0xFF,
          "vadd.vx applies vma to masked-off elements");
    for (unsigned i = 5; i < 16; ++i)
        check(get(m.regs().v.reg, 5, i, 8) == 0xFF,
              "vadd.vx applies vta to tail elements");
    check(m.regs().v.csr.vstart == 0, "completed vadd.vx resets vstart");

    const auto trap = execute(m, vadd_vx(0, 1, 6, false));
    check(trap && std::holds_alternative<cvm::illegal_instruction>(*trap),
          "masked vadd.vx with vd=v0 traps illegal");

    vm32 m32{0x4000};
    m32.regs().x.st(1, 0xFFFF'FFFEu);
    check(!execute(m32, vsetvli(2, 0, (3u << 3) | 1u)), "RV32 configures e64,m2");
    m32.regs().v.csr.vl = 1;
    put(m32.regs().v.reg, 4, 0, 64, 1);
    check(!execute(m32, vadd_vx(6, 1, 4)), "RV32 e64 vadd.vx executes");
    check(get(m32.regs().v.reg, 6, 0, 64) == ~std::uint64_t{0},
          "RV32 scalar sign-extends from XLEN when SEW is wider");
}

CVMT_CASE(vsub_vx_scalar_extension_mask_and_vstart) {
    vm64 m{0x4000};
    configure_full(m, (1u << 7) | (1u << 6)); // e8,m1, vma=1, vta=1
    m.regs().v.csr.vl = 5;
    m.regs().v.csr.vstart = 2;
    m.regs().v.reg[0] = {0b10101, 0};
    m.regs().x.st(1, static_cast<std::uint64_t>(-2));
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, 5, i, 8, 0xA5);
        put(m.regs().v.reg, 6, i, 8, 3);
    }

    check(!execute(m, vsub_vx(5, 1, 6, false)), "masked e8 vsub.vx executes from vstart");
    check(get(m.regs().v.reg, 5, 0, 8) == 0xA5 && get(m.regs().v.reg, 5, 1, 8) == 0xA5,
          "vsub.vx leaves elements before vstart unchanged");
    check(get(m.regs().v.reg, 5, 2, 8) == 5 && get(m.regs().v.reg, 5, 4, 8) == 5,
          "negative XLEN scalar is truncated to e8 and subtraction wraps");
    check(get(m.regs().v.reg, 5, 3, 8) == 0xFF,
          "vsub.vx applies vma to masked-off elements");
    for (unsigned i = 5; i < 16; ++i)
        check(get(m.regs().v.reg, 5, i, 8) == 0xFF,
              "vsub.vx applies vta to tail elements");
    check(m.regs().v.csr.vstart == 0, "completed vsub.vx resets vstart");

    const auto trap = execute(m, vsub_vx(0, 1, 6, false));
    check(trap && std::holds_alternative<cvm::illegal_instruction>(*trap),
          "masked vsub.vx with vd=v0 traps illegal");

    vm32 m32{0x4000};
    m32.regs().x.st(1, 0xFFFF'FFFEu);
    check(!execute(m32, vsetvli(2, 0, (3u << 3) | 1u)), "RV32 configures e64,m2 for vsub.vx");
    m32.regs().v.csr.vl = 1;
    put(m32.regs().v.reg, 4, 0, 64, 1);
    check(!execute(m32, vsub_vx(6, 1, 4)), "RV32 e64 vsub.vx executes");
    check(get(m32.regs().v.reg, 6, 0, 64) == 3,
          "RV32 scalar sign-extends from XLEN when SEW is wider");
}

CVMT_CASE(vadd_vi_signed_immediate_mask_tail_and_vstart) {
    vm64 m{0x4000};
    configure_full(m, (1u << 7) | (1u << 6)); // e8,m1, vma=1, vta=1
    m.regs().v.csr.vl = 5;
    m.regs().v.csr.vstart = 2;
    m.regs().v.reg[0] = {0b10101, 0};
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, 5, i, 8, 0xA5);
        put(m.regs().v.reg, 6, i, 8, 0);
    }

    check(!execute(m, vadd_vi(5, 0x1F, 6, false)), "masked e8 vadd.vi executes from vstart");
    check(get(m.regs().v.reg, 5, 0, 8) == 0xA5 && get(m.regs().v.reg, 5, 1, 8) == 0xA5,
          "vadd.vi leaves elements before vstart unchanged");
    check(get(m.regs().v.reg, 5, 2, 8) == 0xFF && get(m.regs().v.reg, 5, 4, 8) == 0xFF,
          "5-bit immediate -1 is sign-extended and wraps e8 addition");
    check(get(m.regs().v.reg, 5, 3, 8) == 0xFF,
          "vadd.vi applies vma to masked-off elements");
    for (unsigned i = 5; i < 16; ++i)
        check(get(m.regs().v.reg, 5, i, 8) == 0xFF,
              "vadd.vi applies vta to tail elements");
    check(m.regs().v.csr.vstart == 0, "completed vadd.vi resets vstart");

    const auto trap = execute(m, vadd_vi(0, 1, 6, false));
    check(trap && std::holds_alternative<cvm::illegal_instruction>(*trap),
          "masked vadd.vi with vd=v0 traps illegal");
}

CVMT_CASE(integer_ops_sew_lmul_overlap_mask_and_vstart_matrix) {
    vm64 m{0x4000};

    // e16,mf2: legal vd==vs1 overlap, with vstart skipping an inactive lane.
    configure_full(m, (1u << 3) | 7u); // e16,mf2, undisturbed policies
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0101, 0}; // lanes 0 and 2 active
    for (unsigned i = 0; i < 8; ++i) {
        put(m.regs().v.reg, 4, i, 16, 100 + i);
        put(m.regs().v.reg, 5, i, 16, 10 + i);
    }
    check(!execute(m, vsub(4, 4, 5, false)),
          "e16,mf2 vsub.vv permits vd==vs1 with mask and vstart");
    check(get(m.regs().v.reg, 4, 0, 16) == 100 &&
              get(m.regs().v.reg, 4, 1, 16) == 101 &&
              get(m.regs().v.reg, 4, 2, 16) == 90 &&
              get(m.regs().v.reg, 4, 3, 16) == 103,
          "vsub.vv preserves prestart and masked lanes while updating active lanes");

    // e32,m1: legal vd==vs2 overlap; mask lane 2 and resume at lane 1.
    configure_full(m, 2u << 3); // e32,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0011, 0};
    for (unsigned i = 0; i < 4; ++i) {
        put(m.regs().v.reg, 6, i, 32, 20 + i);
        put(m.regs().v.reg, 7, i, 32, 100 + i);
    }
    m.regs().x.st(1, 7);
    check(!execute(m, vadd_vx(6, 1, 6, false)),
          "e32,m1 vadd.vx permits vd==vs2 with mask and vstart");
    check(get(m.regs().v.reg, 6, 0, 32) == 20 &&
              get(m.regs().v.reg, 6, 1, 32) == 28 &&
              get(m.regs().v.reg, 6, 2, 32) == 22,
          "vadd.vx preserves prestart and masked lanes while updating active lanes");

    // e64,m2: legal vd==vs2 overlap; lane 0 is skipped and lane 2 remains active.
    configure_full(m, (3u << 3) | 1u); // e64,m2
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0101, 0};
    put(m.regs().v.reg, 8, 0, 64, 0x1111);
    put(m.regs().v.reg, 8, 1, 64, 0x2222);
    put(m.regs().v.reg, 8, 2, 64, 0x30);
    m.regs().x.st(2, 0x10);
    check(!execute(m, vsub_vx(8, 2, 8, false)),
          "e64,m2 vsub.vx permits vd==vs2 with mask and vstart");
    check(get(m.regs().v.reg, 8, 0, 64) == 0x1111 &&
              get(m.regs().v.reg, 8, 1, 64) == 0x2222 &&
              get(m.regs().v.reg, 8, 2, 64) == 0x20,
          "vsub.vx preserves prestart and masked lanes while updating an active e64 lane");

    // e16,m2: legal vd==vs2 overlap, with an active lane after vstart.
    configure_full(m, (1u << 3) | 1u); // e16,m2
    m.regs().v.csr.vl = 6;
    m.regs().v.csr.vstart = 2;
    m.regs().v.reg[0] = {0b0011'0101, 0}; // lanes 0,2,4,5 active
    for (unsigned i = 0; i < 8; ++i)
        put(m.regs().v.reg, 12, i, 16, 0x100 + i);
    check(!execute(m, vadd_vi(12, 3, 12, false)),
          "e16,m2 vadd.vi permits vd==vs2 with mask and vstart");
    check(get(m.regs().v.reg, 12, 0, 16) == 0x100 &&
              get(m.regs().v.reg, 12, 1, 16) == 0x101 &&
              get(m.regs().v.reg, 12, 2, 16) == 0x105 &&
              get(m.regs().v.reg, 12, 3, 16) == 0x103 &&
              get(m.regs().v.reg, 12, 4, 16) == 0x107 &&
              get(m.regs().v.reg, 12, 5, 16) == 0x108,
          "vadd.vi preserves prestart and masked lanes and updates active lanes");
}
CVMT_CASE(logical_vv_vx_vi_encoding_width_overlap_mask_and_vstart) {
    constexpr std::array<unsigned, 3> funct6s{{0x09, 0x0A, 0x0B}};
    constexpr std::array<unsigned, 3> sew_codes{{0, 2, 3}}; // e8, e32, e64

    vm64 m{0x4000};
    for (unsigned op = 0; op < funct6s.size(); ++op) {
        for (unsigned form = 0; form < 3; ++form) {
            for (const unsigned sew_code : sew_codes) {
                const unsigned sew = 8u << sew_code;
                const unsigned lmul = sew == 64 ? 1u : 0u; // m2 for e64, m1 otherwise
                configure_full(m, (sew_code << 3) | lmul | (1u << 6) | (1u << 7));
                m.regs().v.csr.vl = 3;
                m.regs().v.csr.vstart = 1;
                m.regs().v.reg[0] = {0b0010, 0}; // lane 1 active, lane 2 masked off
                const unsigned vd = 8;
                const unsigned vs1 = 12;
                const unsigned vs2 = vd; // legal vd==vs2 overlap
                const auto mask = mask_for(sew);
                const std::uint64_t immediate = mask; // simm5=-1 sign-extends to SEW
                const std::uint64_t scalar = 0xA5C3'69F0'1357'2468ull & mask;
                const unsigned vlmax = 128 * (lmul == 1 ? 2 : 1) / sew;
                for (unsigned i = 0; i < vlmax; ++i) {
                    put(m.regs().v.reg, vd, i, sew, 0x55 & mask);
                    put(m.regs().v.reg, vs1, i, sew, (i + 3) & mask);
                }
                m.regs().x.st(1, scalar);

                const std::uint32_t inst = form == 0
                    ? logical_vv(funct6s[op], vd, vs1, vs2, false)
                    : form == 1 ? logical_vx(funct6s[op], vd, 1, vs2, false)
                                : logical_vi(funct6s[op], vd, 0x1F, vs2, false);
                check(!execute(m, inst), "logical instruction accepts V 1.0 funct6 and form encoding");
                const std::uint64_t lhs = form == 0 ? ((1u + 3u) & mask)
                                              : form == 1 ? scalar : immediate;
                const std::uint64_t rhs = 0x55 & mask;
                const std::uint64_t expected = op == 0 ? (lhs & rhs)
                                                : op == 1 ? (lhs | rhs)
                                                          : (lhs ^ rhs);
                check(get(m.regs().v.reg, vd, 0, sew) == (0x55 & mask),
                      "logical instruction preserves elements before vstart");
                cvmtest::check_eq(get(m.regs().v.reg, vd, 1, sew), expected,
                         std::format("logical result op={} form={} sew={}", op, form, sew));
                check(get(m.regs().v.reg, vd, 2, sew) == mask,
                      "logical instruction applies vma to masked-off lanes");
                check(m.regs().v.csr.vstart == 0,
                      "logical instruction clears vstart after completion");
                const unsigned tail_end = 128 * (lmul == 1 ? 2 : 1) / sew;
                for (unsigned i = 3; i < tail_end; ++i)
                    check(get(m.regs().v.reg, vd, i, sew) == mask,
                          "logical instruction applies vta to tail lanes");
            }
        }
    }

    vm_plain plain{0x4000};
    const auto disabled = execute(plain, logical_vv(0x09, 1, 2, 3));
    check(disabled && std::holds_alternative<cvm::illegal_instruction>(*disabled),
          "logical vector instructions remain illegal when isa::v is disabled");
}


CVMT_CASE(vector_signed_unsigned_minmax_all_forms_widths_and_policies) {
    // funct6: vminu=000100, vmin=000101, vmaxu=000110, vmax=000111.
    constexpr std::array<unsigned, 4> funct6s{{0x04, 0x05, 0x06, 0x07}};
    constexpr std::array<unsigned, 3> sew_codes{{0, 2, 3}}; // e8, e32, e64
    constexpr unsigned vd = 8;
    constexpr unsigned vs1 = 16;
    constexpr unsigned vs2 = vd; // Legal destination/source overlap.
    vm64 m{0x4000};

    for (unsigned op = 0; op < funct6s.size(); ++op) {
        for (unsigned form = 0; form < 2; ++form) {
            for (const unsigned sew_code : sew_codes) {
                const unsigned sew = 8u << sew_code;
                const unsigned vlmax = 128u * 4u / sew; // m4 keeps all tested widths at vl>=8.
                const std::uint64_t sign = std::uint64_t{1} << (sew - 1);
                const std::uint64_t mask = mask_for(sew);
                const std::array<std::uint64_t, 5> left{{sign, mask, 0, 1, sign - 1}};
                const std::array<std::uint64_t, 5> right{{sign - 1, 1, sign, mask, sign}};
                const std::uint64_t scalar = sign; // Boundary value for signed and unsigned comparisons.

                configure_full(m, (sew_code << 3) | 2u | (1u << 6) | (1u << 7)); // m4, vma=vta=1
                m.regs().v.csr.vl = 5;
                m.regs().v.csr.vstart = 1;
                m.regs().v.reg[0] = {0b1'1010, 0}; // lanes 1, 3, 4 active; lane 2 is masked
                m.regs().x.st(1, scalar);
                for (unsigned i = 0; i < vlmax; ++i) {
                    put(m.regs().v.reg, vd, i, sew, (0x55u + i) & mask);
                    put(m.regs().v.reg, vs1, i, sew, i < left.size() ? left[i] : 0);
                    put(m.regs().v.reg, vs2, i, sew, i < right.size() ? right[i] : 0);
                }
                const auto before_lane0 = get(m.regs().v.reg, vd, 0, sew);

                const std::uint32_t inst = minmax_inst(funct6s[op], form == 0 ? 0u : 4u,
                                                       vd, form == 0 ? vs1 : 1u, vs2, false);
                check(!execute(m, inst), "RVV min/max accepts specified funct6 and vv/vx encoding");

                auto expected_for = [&](unsigned lane) {
                    const std::uint64_t lhs = form == 0 ? left[lane] : scalar;
                    const std::uint64_t rhs = right[lane];
                    const bool is_signed = (op == 1 || op == 3);
                    const bool is_max = (op == 2 || op == 3);
                    const std::uint64_t ordered_lhs = is_signed ? lhs ^ sign : lhs;
                    const std::uint64_t ordered_rhs = is_signed ? rhs ^ sign : rhs;
                    const bool take_lhs = is_max ? ordered_lhs > ordered_rhs
                                                 : ordered_lhs < ordered_rhs;
                    return take_lhs ? lhs : rhs;
                };

                check(get(m.regs().v.reg, vd, 0, sew) == before_lane0,
                      "min/max leaves elements before vstart unchanged");
                for (const unsigned lane : {1u, 3u, 4u}) {
                    cvmtest::check_eq(get(m.regs().v.reg, vd, lane, sew), expected_for(lane),
                        std::format("minmax op={} form={} sew={} lane={}", op, form, sew, lane));
                }
                check(get(m.regs().v.reg, vd, 2, sew) == mask,
                      "min/max applies vma to masked-off elements");
                for (unsigned lane = 5; lane < vlmax; ++lane)
                    check(get(m.regs().v.reg, vd, lane, sew) == mask,
                          "min/max applies vta to tail elements");
                check(m.regs().v.csr.vstart == 0,
                      "min/max clears nonzero vstart after completion");
            }
        }
    }

    vm_plain plain{0x4000};
    for (const unsigned funct6 : funct6s) {
        for (const unsigned funct3 : {0u, 4u}) {
            const auto disabled = execute(plain, minmax_inst(funct6, funct3, 1, 2, 3));
            check(disabled && std::holds_alternative<cvm::illegal_instruction>(*disabled),
                  "all vector min/max forms remain illegal when isa::v is disabled");
        }
    }
}

CVMT_CASE(vector_single_width_shifts_all_forms_widths_and_policies) {
    // funct6: vsll=100101, vsrl=101000, vsra=101001.
    constexpr std::array<unsigned, 3> funct6s{{0x25, 0x28, 0x29}};
    constexpr std::array<unsigned, 3> sew_codes{{0, 2, 3}}; // e8, e32, e64
    constexpr unsigned vd = 8;
    constexpr unsigned vs1 = 12;
    constexpr unsigned vs2 = vd; // Legal vd==vs2 overlap.
    vm64 m{0x4000};

    for (unsigned op = 0; op < funct6s.size(); ++op) {
        for (unsigned form = 0; form < 3; ++form) {
            for (const unsigned sew_code : sew_codes) {
                const unsigned sew = 8u << sew_code;
                const unsigned lmul = sew == 64 ? 1u : 0u;
                const std::uint64_t mask = mask_for(sew);
                const std::uint64_t sign = std::uint64_t{1} << (sew - 1);
                const std::uint64_t value = sign | 1u;
                const unsigned shift_bits = sew_code + 3;
                const std::uint64_t raw_amount = form == 0 ? mask : form == 1 ? 0xFFFFu : 31u;
                const std::uint64_t amount = raw_amount & ((std::uint64_t{1} << shift_bits) - 1);

                configure_full(m, (sew_code << 3) | lmul | (1u << 6) | (1u << 7));
                m.regs().v.csr.vl = 3;
                m.regs().v.csr.vstart = 1;
                m.regs().v.reg[0] = {0b0010, 0}; // lane 1 active; lane 2 masked off
                for (unsigned i = 0; i < 8; ++i) {
                    put(m.regs().v.reg, vd, i, sew, 0x55u & mask);
                    put(m.regs().v.reg, vs1, i, sew, i == 1 ? raw_amount : 0);
                }
                put(m.regs().v.reg, vs2, 0, sew, 0x55u & mask);
                put(m.regs().v.reg, vs2, 1, sew, value);
                put(m.regs().v.reg, vs2, 2, sew, 0x33u & mask);
                m.regs().x.st(1, 0xFFFFu);

                const unsigned funct3 = form == 0 ? 0u : form == 1 ? 4u : 3u;
                const unsigned operand = form == 0 ? vs1 : form == 1 ? 1u : 31u;
                check(!execute(m, shift_inst(funct6s[op], funct3, vd, operand, vs2, false)),
                      "RVV single-width shift encoding executes");

                std::uint64_t expected = 0;
                if (op == 0)
                    expected = (value << amount) & mask;
                else if (op == 1)
                    expected = value >> amount;
                else {
                    expected = value >> amount;
                    if ((value & sign) != 0)
                        expected |= mask ^ (mask >> amount);
                }
                cvmtest::check_eq(get(m.regs().v.reg, vd, 1, sew), expected,
                    std::format("shift op={} form={} sew={} amount={}", op, form, sew, amount));
                check(get(m.regs().v.reg, vd, 0, sew) == (0x55u & mask),
                      "shift leaves elements before vstart unchanged");
                check(get(m.regs().v.reg, vd, 2, sew) == mask,
                      "shift applies vma to masked-off element");
                check(m.regs().v.csr.vstart == 0, "completed shift clears vstart");
                const unsigned vlmax = 128u * (lmul == 1 ? 2u : 1u) / sew;
                for (unsigned i = 3; i < vlmax; ++i)
                    check(get(m.regs().v.reg, vd, i, sew) == mask,
                          "shift applies vta to tail elements");
            }
        }
    }

    vm_plain plain{0x4000};
    for (const unsigned funct6 : funct6s) {
        for (const unsigned funct3 : {0u, 4u, 3u}) {
            const auto disabled = execute(plain, shift_inst(funct6, funct3, 1, 2, 3));
            check(disabled && std::holds_alternative<cvm::illegal_instruction>(*disabled),
                  "all vector shift forms remain illegal when isa::v is disabled");
        }
    }
}
CVMT_CASE(vector_integer_merge_all_forms_selector_overlap_and_policies) {
    constexpr std::array<unsigned, 3> funct3s{{0, 4, 3}}; // vvm, vxm, vim
    constexpr std::array<unsigned, 3> sew_codes{{0, 2, 3}}; // e8, e32, e64
    constexpr unsigned vd = 8;
    constexpr unsigned vs1 = 12;
    constexpr unsigned vs2 = vd; // legal destination/source overlap
    vm64 m{0x4000};

    for (unsigned form = 0; form < funct3s.size(); ++form) {
        for (const unsigned sew_code : sew_codes) {
            const unsigned sew = 8u << sew_code;
            const unsigned lmul = sew == 64 ? 1u : 0u;
            const std::uint64_t mask = mask_for(sew);
            configure_full(m, (sew_code << 3) | lmul | (1u << 6) | (1u << 7)); // ta, ma
            m.regs().v.csr.vl = 4;
            m.regs().v.csr.vstart = 1;
            m.regs().v.reg[0] = {0b1010, 0}; // lane 1/3 select second; lane 2 selects vs2
            const std::uint64_t scalar = (std::uint64_t{1} << (sew - 1)) | 3u;
            const std::uint64_t immediate = mask; // vim operand 0x1f is sign-extended -1
            const unsigned vlmax = 128u * (lmul == 1 ? 2u : 1u) / sew;
            for (unsigned i = 0; i < vlmax; ++i) {
                put(m.regs().v.reg, vd, i, sew, 0x55u & mask);
                put(m.regs().v.reg, vs1, i, sew, (0x20u + i) & mask);
            }
            // Restore selector after initializing vectors, as v0 is independent state.
            m.regs().v.reg[0] = {0b1010, 0};
            m.regs().x.st(1, scalar);
            const unsigned operand = form == 0 ? vs1 : form == 1 ? 1u : 0x1Fu;

            const auto merge_trap = execute(m, merge_inst(funct3s[form], vd, operand, vs2));
            check(!merge_trap, std::format("vmerge form={} sew={} trap_index={}", form, sew,
                                            merge_trap ? merge_trap->index() : 999u));
            check(get(m.regs().v.reg, vd, 0, sew) == (0x55u & mask),
                  "vmerge preserves elements before vstart");
            const std::uint64_t expected_lane1 = form == 0 ? 0x21u & mask
                                                  : form == 1 ? scalar & mask : immediate;
            const std::uint64_t expected_lane2 = 0x55u & mask;
            const std::uint64_t expected_lane3 = form == 0 ? 0x23u & mask
                                                  : form == 1 ? scalar & mask : immediate;
            cvmtest::check_eq(get(m.regs().v.reg, vd, 1, sew), expected_lane1, "vmerge selector chooses second source");
            cvmtest::check_eq(get(m.regs().v.reg, vd, 2, sew), expected_lane2, "vmerge selector chooses vs2 when zero despite vma");
            cvmtest::check_eq(get(m.regs().v.reg, vd, 3, sew), expected_lane3, "vmerge executes selected body lane");
            check(m.regs().v.csr.vstart == 0, "vmerge clears vstart after completion");
            for (unsigned i = 4; i < vlmax; ++i)
                check(get(m.regs().v.reg, vd, i, sew) == mask, "vmerge applies vta to tail lanes");
        }
    }

    // Write v0 as data while its original selector bits control all body lanes.
    configure_full(m, (1u << 7) | (1u << 6)); // e8,m1, ta=1, ma=1
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 0;
    m.regs().v.reg[0] = {0b1010, 0};
    for (unsigned i = 0; i < 16; ++i)
        put(m.regs().v.reg, 2, i, 8, 0x40u + i);
    m.regs().v.reg[0] = {0b1010, 0};
    check(!execute(m, merge_inst(0, 0, 2, 0)), "vmerge.vvm permits vd=v0 and snapshots selector");
    check(get(m.regs().v.reg, 0, 0, 8) == 0x0A &&
              get(m.regs().v.reg, 0, 1, 8) == 0x41 &&
              get(m.regs().v.reg, 0, 2, 8) == 0 &&
              get(m.regs().v.reg, 0, 3, 8) == 0x43,
          "vd=v0 does not let earlier lane writes corrupt later selector bits");

    // RV32 scalar sign-extends into an e64 destination element.
    vm32 m32{0x4000};
    m32.regs().x.st(1, static_cast<std::uint32_t>(0x8000'0003u));
    m32.regs().pc = 0x1000;
    m32.mem().template store<std::uint32_t>(code, vsetvli(2, 1, (3u << 3) | (1u << 6)));
    check(!m32.step(), "configure RV32 e64 vector type");
    m32.regs().x.st(3, static_cast<std::uint32_t>(0x8000'0003u));
    m32.regs().v.csr.vl = 1;
    m32.regs().v.reg[0] = {1, 0};
    put(m32.regs().v.reg, 4, 0, 64, 0);
    check(!execute(m32, merge_inst(4, 4, 3, 6)), "vmerge.vxm executes on RV32 e64");
    check(get(m32.regs().v.reg, 4, 0, 64) == 0xFFFF'FFFF'8000'0003ull,
          "vmerge.vxm sign-extends an XLEN-wide scalar when SEW exceeds XLEN");

    for (unsigned form = 0; form < funct3s.size(); ++form) {
        const auto invalid_vm = execute(m, merge_inst(funct3s[form], 1, 2, 3, true));
        check(invalid_vm && std::holds_alternative<cvm::illegal_instruction>(*invalid_vm),
              "vmerge rejects vm=1 encoding");
    }
    configure_full(m, (1u << 3) | 1u); // e16,m2
    const auto bad_group = execute(m, merge_inst(0, 1, 2, 4));
    check(bad_group && std::holds_alternative<cvm::illegal_instruction>(*bad_group),
          "vmerge rejects misaligned vector destination group");
    const auto bad_source = execute(m, merge_inst(0, 8, 9, 10));
    check(bad_source && std::holds_alternative<cvm::illegal_instruction>(*bad_source),
          "vmerge.vvm rejects misaligned vector source group");

    vm_plain plain{0x4000};
    for (const unsigned funct3 : funct3s) {
        const auto disabled = execute(plain, merge_inst(funct3, 1, 2, 3));
        check(disabled && std::holds_alternative<cvm::illegal_instruction>(*disabled),
              "vmerge remains illegal when isa::v is disabled");
    }
}

int main(int argc, char** argv) {
    return cvmtest::main_all(argc, argv);
}


