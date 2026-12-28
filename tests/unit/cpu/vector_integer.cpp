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

CVMT_CASE(vsetvli_avl_zero_register_rules) {
    vm64 m{0x4000};
    constexpr unsigned vtype = (1u << 3) | 1u; // e16,m2
    m.regs().x.st(3, 3);
    check(!execute(m, vsetvli(0, 3, vtype)),
          "vsetvli with rd=x0 accepts an explicit AVL");
    check(m.regs().v.csr.vl == 3,
          "vsetvli rd=x0 sets vl to min(AVL,VLMAX)");

    check(!execute(m, vsetvli(0, 0, vtype)),
          "vsetvli rd=x0,rs1=x0 accepts the current vtype");
    check(m.regs().v.csr.vl == 3,
          "vsetvli rd=x0,rs1=x0 preserves vl when vtype is unchanged");

    check(!execute(m, vsetvli(4, 0, vtype)),
          "vsetvli with rs1=x0 selects unbounded AVL");
    check(m.regs().v.csr.vl == 16 && m.regs().x.ld(4) == 16,
          "vsetvli rs1=x0, rd!=x0 selects VLMAX as the AVL");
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

    // A masked data source cannot also be v0: the mask reads it at EEW=1,
    // while vadd.vv reads vs1 at EEW=SEW.
    m.regs().v.csr.vl = 4;
    m.regs().v.reg[0] = {0x0403'0205u, 0};
    for (unsigned i = 0; i < 4; ++i) {
        put(m.regs().v.reg, 6, i, sew, 10);
        put(m.regs().v.reg, 5, i, sew, 0xEE);
    }
    const auto masked_vs1_v0_source = execute(m, vadd(5, 0, 6, false));
    check(masked_vs1_v0_source &&
              std::holds_alternative<cvm2::illegal_instruction>(*masked_vs1_v0_source),
          "masked vadd.vv rejects vs1=v0 because its EEW conflicts with the mask");
    const auto masked_vs2_v0_source = execute(m, vadd(5, 6, 0, false));
    check(masked_vs2_v0_source &&
              std::holds_alternative<cvm2::illegal_instruction>(*masked_vs2_v0_source),
          "masked vadd.vv rejects vs2=v0 because its EEW conflicts with the mask");
    check(get(m.regs().v.reg, 5, 0, sew) == 0xEE,
          "illegal masked v0-source instruction leaves its destination unchanged");

    // Reusing a non-mask source at the same EEW is legal, as is using v0 as
    // an ordinary source when vm=1 (so v0 is not also read as the mask).
    m.regs().v.reg[0] = {0b0101, 0};
    for (unsigned i = 0; i < 4; ++i) put(m.regs().v.reg, 6, i, sew, i + 2);
    check(!execute(m, vadd(5, 6, 6, false)),
          "masked vadd.vv permits both same-EEW sources to name the same register");
    check(!execute(m, vadd(5, 0, 6)), "unmasked vadd.vv may use v0 as a data source");
    for (unsigned i = 0; i < 4; ++i)
        check(get(m.regs().v.reg, 5, i, sew) == get(m.regs().v.reg, 0, i, sew) + i + 2,
              "unmasked vadd.vv reads v0 source elements at SEW");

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
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "misaligned integral LMUL register group traps illegal");
    trap = execute(m, vadd(0, 4, 12, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked destination overlap with v0 traps illegal");

    m.regs().v.csr.vtype = std::uint64_t{1} << 63;
    trap = execute(m, vadd(4, 4, 12));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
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
    check(get(m.regs().v.reg, 5, 0, 8) == 1,
          "asymmetric vsub.vv operands produce vs2-vs1, not vs1-vs2");
    check(get(m.regs().v.reg, 5, 1, 8) == 0xA5 &&
              get(m.regs().v.reg, 5, 3, 8) == 0xA5,
          "masked-off vsub.vv elements remain undisturbed when vma=0");
    check(get(m.regs().v.reg, 5, 2, 8) == 1,
          "vsub.vv preserves the architectural vs2-vs1 operand direction");

    configure_full(m, 1u); // e8,m2: vd must be aligned to two registers
    const auto trap = execute(m, vsub(3, 4, 8));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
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
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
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
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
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

CVMT_CASE(vrsub_vi_signed_immediate_direction_mask_vstart_all_sews_and_gating) {
    vm64 m{0x4000};

    // A negative immediate must be sign-extended before subtracting each vector lane.
    configure_full(m, 0);
    m.regs().v.csr.vl = 4;
    for (unsigned i = 0; i < 4; ++i)
        put(m.regs().v.reg, 6, i, 8, i + 1);
    check(!execute(m, vrsub_vi(5, 0x1E, 6)), "vrsub.vi executes with a negative signed immediate");
    check(get(m.regs().v.reg, 5, 0, 8) == 0xFD &&
              get(m.regs().v.reg, 5, 1, 8) == 0xFC &&
              get(m.regs().v.reg, 5, 2, 8) == 0xFB &&
              get(m.regs().v.reg, 5, 3, 8) == 0xFA,
          "vrsub.vi computes sign-extended immediate minus each vs2 element");

    // Exercise mask, prestart, tail, and in-place destination/source overlap at every SEW.
    for (const unsigned sew : {8u, 16u, 32u, 64u}) {
        const unsigned sew_code = sew == 8 ? 0u : sew == 16 ? 1u : sew == 32 ? 2u : 3u;
        const unsigned lmul_code = sew == 64 ? 1u : 0u; // Keep VLMAX >= 4 at e64.
        configure_full(m, (sew_code << 3) | lmul_code | (1u << 6) | (1u << 7));
        m.regs().v.csr.vl = 3;
        m.regs().v.csr.vstart = 1;
        m.regs().v.reg[0] = {0b101, 0}; // lane 1 masked, lane 2 active
        put(m.regs().v.reg, 8, 0, sew, 0x55);
        put(m.regs().v.reg, 8, 1, sew, 5);
        put(m.regs().v.reg, 8, 2, sew, 7);
        put(m.regs().v.reg, 8, 3, sew, 0x12);

        check(!execute(m, vrsub_vi(8, 0x10, 8, false)),
              "masked vrsub.vi executes at every SEW with nonzero vstart");
        check(get(m.regs().v.reg, 8, 0, sew) == 0x55,
              "vrsub.vi preserves elements before vstart");
        check(get(m.regs().v.reg, 8, 1, sew) == mask_for(sew),
              "vrsub.vi applies vma to the masked lane after vstart");
        check(get(m.regs().v.reg, 8, 2, sew) == ((std::uint64_t{0} - 16u - 7u) & mask_for(sew)),
              "vrsub.vi sign-extends the minimum 5-bit immediate and wraps to SEW");
        check(get(m.regs().v.reg, 8, 3, sew) == mask_for(sew),
              "vrsub.vi applies vta to the tail");
        check(m.regs().v.csr.vstart == 0,
              "vrsub.vi clears vstart and retires");
    }

    // Undisturbed policies must keep masked and tail lanes unchanged.
    configure_full(m, 0);
    m.regs().v.csr.vl = 2;
    m.regs().v.reg[0] = {0b01, 0};
    put(m.regs().v.reg, 8, 0, 8, 7);
    put(m.regs().v.reg, 8, 1, 8, 0x55);
    put(m.regs().v.reg, 8, 2, 8, 0x66);
    check(!execute(m, vrsub_vi(8, 3, 8, false)),
          "vrsub.vi executes with undisturbed masked and tail policies");
    check(get(m.regs().v.reg, 8, 0, 8) == 0xFC &&
              get(m.regs().v.reg, 8, 1, 8) == 0x55 &&
              get(m.regs().v.reg, 8, 2, 8) == 0x66,
          "vrsub.vi updates active lanes and preserves masked and tail lanes when undisturbed");
    const auto masked_v0 = execute(m, vrsub_vi(0, 3, 8, false));
    check(masked_v0 && std::holds_alternative<cvm2::illegal_instruction>(*masked_v0),
          "masked vrsub.vi rejects destination overlap with v0");

    const auto masked_v0_source = execute(m, vrsub_vi(5, 3, 0, false));
    check(masked_v0_source &&
              std::holds_alternative<cvm2::illegal_instruction>(*masked_v0_source),
          "masked vrsub.vi rejects source overlap with v0");
    vm_plain plain{0x4000};
    const auto disabled = execute(plain, vrsub_vi(1, 3, 2));
    check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
          "vrsub.vi remains absent when V is disabled");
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
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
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

CVMT_CASE(vrsub_vx_sew_operand_order_mask_and_vstart) {
    vm64 m{0x4000};
    for (const unsigned sew : {8u, 16u, 32u, 64u}) {
        const unsigned sew_code = sew == 8 ? 0u : sew == 16 ? 1u : sew == 32 ? 2u : 3u;
        const unsigned lmul_code = sew == 64 ? 1u : 0u; // Keep VLMAX >= 4 at e64.
        const unsigned vtype = (sew_code << 3) | lmul_code | (1u << 6) | (1u << 7);
        configure_full(m, vtype); // vma=1, vta=1
        m.regs().v.csr.vl = 3;
        m.regs().v.csr.vstart = 1;
        m.regs().v.reg[0] = {0b101, 0}; // lane 1 masked, lane 2 active
        m.regs().x.st(1, 3);
        put(m.regs().v.reg, 8, 0, sew, 0x55);
        put(m.regs().v.reg, 8, 1, sew, 5);
        put(m.regs().v.reg, 8, 2, sew, 7);
        put(m.regs().v.reg, 8, 3, sew, 0x12);

        check(!execute(m, vrsub_vx(8, 1, 8, false)),
              "vrsub.vx executes at every SEW with masking and nonzero vstart");
        check(get(m.regs().v.reg, 8, 0, sew) == 0x55,
              "vrsub.vx preserves elements before vstart");
        check(get(m.regs().v.reg, 8, 1, sew) == mask_for(sew),
              "vrsub.vx applies vma to the masked lane after vstart");
        check(get(m.regs().v.reg, 8, 2, sew) == ((std::uint64_t{3} - std::uint64_t{7}) & mask_for(sew)),
              "vrsub.vx computes scalar minus vector element with SEW wrapping");
        check(get(m.regs().v.reg, 8, 3, sew) == mask_for(sew),
              "vrsub.vx applies vta to the tail");
        check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
              "vrsub.vx clears vstart and retires");
    }

    vm32 m32{0x4000};
    m32.regs().x.st(1, 0xFFFF'FFFEu);
    check(!execute(m32, vsetvli(2, 0, (3u << 3) | 1u)), "RV32 configures e64,m2 for vrsub.vx");
    m32.regs().v.csr.vl = 1;
    put(m32.regs().v.reg, 4, 0, 64, 1);
    check(!execute(m32, vrsub_vx(6, 1, 4)), "RV32 e64 vrsub.vx executes");
    check(get(m32.regs().v.reg, 6, 0, 64) == (std::uint64_t{0} - 3),
          "RV32 scalar sign-extends from XLEN before reversing and subtracting");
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
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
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
              get(m.regs().v.reg, 4, 2, 16) == 65446 &&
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
CVMT_CASE(vector_add_sub_all_sew_forms_masked_vstart_boundaries) {
    vm64 m{0x4000};
    constexpr std::array<unsigned, 4> sew_codes{{0, 1, 2, 3}};
    constexpr unsigned vd = 8, vs1 = 12, vs2 = 16;

    for (const unsigned sew_code : sew_codes) {
        const unsigned sew = 8u << sew_code;
        const unsigned lmul = sew == 64 ? 1u : 0u; // Keep at least two lanes at e64.
        const auto element_mask = mask_for(sew);
        configure_full(m, (sew_code << 3) | lmul);
        m.regs().v.csr.vl = 3;
        m.regs().v.csr.vstart = 1;
        m.regs().v.reg[0] = {0b0010, 0}; // lane 1 active; lane 2 masked off.

        for (unsigned op = 0; op < 2; ++op) {
            const unsigned form_count = op == 0 ? 3u : 2u; // vsub has no .vi form.
            for (unsigned form = 0; form < form_count; ++form) {
                for (unsigned lane = 0; lane < 3; ++lane) {
                    put(m.regs().v.reg, vd, lane, sew, 0x5A & element_mask);
                    put(m.regs().v.reg, vs1, lane, sew, lane == 1 ? 1 : 0);
                    put(m.regs().v.reg, vs2, lane, sew, op == 0 && lane == 1
                        ? element_mask : 0);
                }
                m.regs().x.st(1, 1);

                const auto inst = form == 0
                    ? (op == 0 ? vadd(vd, vs1, vs2, false) : vsub(vd, vs1, vs2, false))
                    : form == 1
                        ? (op == 0 ? vadd_vx(vd, 1, vs2, false) : vsub_vx(vd, 1, vs2, false))
                        : vadd_vi(vd, 1, vs2, false);
                check(!execute(m, inst), "vadd/vsub form executes at each SEW from vstart");
                check(get(m.regs().v.reg, vd, 0, sew) == (0x5A & element_mask) &&
                          get(m.regs().v.reg, vd, 2, sew) == (0x5A & element_mask),
                      "add/sub preserves prestart and masked-off destination lanes");
                check(get(m.regs().v.reg, vd, 1, sew) == (op == 0 ? 0 : element_mask),
                      "add/sub wraps at SEW for vv, vx, and vi operands");
                check(m.regs().v.csr.vstart == 0,
                      "completed add/sub clears nonzero vstart");
            }
        }
    }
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
                cvm2test::check_eq(get(m.regs().v.reg, vd, 1, sew), expected,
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
    check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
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
                    cvm2test::check_eq(get(m.regs().v.reg, vd, lane, sew), expected_for(lane),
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
        for (const unsigned funct3 : {2u, 6u}) {
            const auto disabled = execute(plain, minmax_inst(funct6, funct3, 1, 2, 3));
            check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
                  "all vector min/max forms remain illegal when isa::v is disabled");
        }
    }
}

CVMT_CASE(vector_single_width_shifts_all_forms_widths_and_policies) {
    // funct6: vsll=100101, vsrl=101000, vsra=101001.
    constexpr std::array<unsigned, 3> funct6s{{0x25, 0x28, 0x29}};
    constexpr std::array<unsigned, 4> sew_codes{{0, 1, 2, 3}}; // e8, e16, e32, e64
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
                cvm2test::check_eq(get(m.regs().v.reg, vd, 1, sew), expected,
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
            check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
                  "all vector shift forms remain illegal when isa::v is disabled");
        }
    }
}
CVMT_CASE(vector_single_width_shift_count_boundaries) {
    constexpr std::array<unsigned, 3> funct6s{{0x25, 0x28, 0x29}};
    constexpr unsigned vd = 16, vs1 = 12, vs2 = 8;
    vm64_zvkt m{0x4000};

    for (unsigned sew_code = 0; sew_code < 4; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t mask = mask_for(sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        const unsigned lmul = sew == 64 ? 1u : 0u;
        configure_full(m, (sew_code << 3) | lmul);
        m.regs().v.csr.vl = 1;
        constexpr std::array<std::uint64_t, 5> patterns{{0, 1, 0x7FFFFFFFFFFFFFFFull,
                                                         0x8000000000000000ull,
                                                         0xFFFFFFFFFFFFFFFFull}};

        for (unsigned op = 0; op < funct6s.size(); ++op) {
            for (unsigned form = 0; form < 3; ++form) {
                const std::array<std::uint64_t, 5> counts{{0, 1, sew - 1u, sew, sew + 1u}};
                for (std::uint64_t raw_count : counts) {
                    if (form == 2 && raw_count > 31u) continue; // .vi has uimm5 only.
                    const std::uint64_t amount = raw_count & (sew - 1u);
                    const unsigned funct3 = form == 0 ? 0u : form == 1 ? 4u : 3u;
                    const unsigned operand = form == 0 ? vs1 : form == 1 ? 1u :
                                             static_cast<unsigned>(raw_count);
                    if (form == 1) m.regs().x.st(1, raw_count);
                    if (form == 0) put(m.regs().v.reg, vs1, 0, sew, raw_count);

                    for (std::uint64_t raw_value : patterns) {
                        const std::uint64_t value = raw_value & mask;
                        put(m.regs().v.reg, vs2, 0, sew, value);
                        check(!execute(m, shift_inst(funct6s[op], funct3, vd, operand, vs2)),
                              "single-width shift boundary encoding executes");
                        std::uint64_t expected = 0;
                        if (op == 0) expected = (value << amount) & mask;
                        else {
                            expected = value >> amount;
                            if (op == 2 && (value & sign) != 0)
                                expected |= mask ^ (mask >> amount);
                        }
                        cvm2test::check_eq(get(m.regs().v.reg, vd, 0, sew), expected,
                            std::format("shift boundary op={} form={} sew={} raw={} value={}",
                                        op, form, sew, raw_count, value));
                    }
                }
            }
        }
    }
}

CVMT_CASE(vector_integer_high_multiply_signed_correction_boundaries) {
    vm64 m{0x4000};
    constexpr unsigned vd = 8, va = 12, vb = 16;
    for (const unsigned sew_code : {0u, 2u, 3u}) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t mask = mask_for(sew);
        const std::uint64_t neg_two = mask - 1u;
        configure_full(m, (sew_code << 3) | (sew == 64u ? 1u : 0u));
        m.regs().v.csr.vl = 3;
        put(m.regs().v.reg, va, 0, sew, neg_two);
        put(m.regs().v.reg, va, 1, sew, 3);
        put(m.regs().v.reg, va, 2, sew, neg_two);
        put(m.regs().v.reg, vb, 0, sew, 3);
        put(m.regs().v.reg, vb, 1, sew, neg_two);
        put(m.regs().v.reg, vb, 2, sew, neg_two);
        const auto vv_inst = [&](unsigned funct7, unsigned vs2, unsigned vs1) {
            return (funct7 << 25) | (vs2 << 20) | (vs1 << 15) |
                   (2u << 12) | (vd << 7) | 0x57u;
        };

        check(!execute(m, vv_inst(0x4F, vb, va)),
              "vmulh.vv executes at SEW 8/32/64");
        check(get(m.regs().v.reg, vd, 0, sew) == mask &&
                  get(m.regs().v.reg, vd, 1, sew) == mask &&
                  get(m.regs().v.reg, vd, 2, sew) == 0,
              "vmulh handles negative lhs, rhs, and both signs");

        check(!execute(m, vv_inst(0x4D, va, vb)),
              "vmulhsu.vv executes at SEW 8/32/64");
        check(get(m.regs().v.reg, vd, 0, sew) == mask &&
                  get(m.regs().v.reg, vd, 1, sew) == 2 &&
                  get(m.regs().v.reg, vd, 2, sew) == (mask - 1u),
              "vmulhsu treats vs2 as signed and vs1 as unsigned");

        m.regs().x.st(1, 3);
        put(m.regs().v.reg, va, 0, sew, neg_two);
        const std::uint32_t vx_inst = (0x4Fu << 25) | (va << 20) |
                                      (1u << 15) | (6u << 12) | (vd << 7) | 0x57u;
        check(!execute(m, vx_inst), "vmulh.vx executes with a positive scalar");
        check(get(m.regs().v.reg, vd, 0, sew) == mask,
              "vmulh.vx keeps the correct negative high product");
    }

    vm32 m32{0x4000};
    m32.regs().x.st(1, static_cast<decltype(m32.regs().x.ld(1))>(-1));
    check(!execute(m32, vsetvli(2, 1, 3u << 3)), "RV32 vmulh.vx e64 configures");
    m32.regs().v.csr.vl = 1;
    constexpr std::uint32_t rv32_vmulh_vx = (0x4Fu << 25) | (12u << 20) |
                                             (1u << 15) | (6u << 12) | (8u << 7) | 0x57u;
    put(m32.regs().v.reg, 12, 0, 64, 3);
    m32.regs().x.st(1, 0x7FFFFFFFu);
    check(!execute(m32, rv32_vmulh_vx), "RV32 vmulh.vx e64 accepts positive scalar boundary");
    check(get(m32.regs().v.reg, 8, 0, 64) == 0,
          "RV32 positive scalar boundary does not sign-extend into e64 vmulh.vx");
    m32.regs().x.st(1, 0x80000000u);
    check(!execute(m32, rv32_vmulh_vx), "RV32 vmulh.vx e64 accepts negative scalar boundary");
    check(get(m32.regs().v.reg, 8, 0, 64) == ~std::uint64_t{0},
          "RV32 minimum scalar sign-extends into e64 vmulh.vx");
}CVMT_CASE(vector_scaling_right_shifts_rounding_forms_and_gating) {
    struct operation { unsigned funct6; bool arithmetic; };
    constexpr std::array<operation, 2> operations{{{0x2A, false}, {0x2B, true}}};
    constexpr unsigned vd = 8, shift_vector = 12, vs2 = 16;
    vm64 m{0x4000};

    const auto reference = [](std::uint64_t raw, unsigned sew, unsigned amount,
                              unsigned vxrm, bool arithmetic) {
        const std::uint64_t mask = mask_for(sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        const std::uint64_t value = raw & mask;
        std::uint64_t shifted = value >> amount;
        if (arithmetic && (value & sign) != 0)
            shifted |= mask ^ (mask >> amount);

        bool increment = false;
        if (amount != 0) {
            const bool guard = ((value >> (amount - 1u)) & 1u) != 0;
            const std::uint64_t discarded_mask = (std::uint64_t{1} << amount) - 1u;
            const bool discarded_nonzero = (value & discarded_mask) != 0;
            const bool lower_nonzero = amount > 1u &&
                (value & ((std::uint64_t{1} << (amount - 1u)) - 1u)) != 0;
            const bool retained_lsb = (shifted & 1u) != 0;
            switch (vxrm) {
                case 0: increment = guard; break; // RNU
                case 1: increment = guard && (lower_nonzero || retained_lsb); break; // RNE
                case 2: increment = false; break; // RDN
                default: increment = !retained_lsb && discarded_nonzero; break; // ROD
            }
        }
        return (shifted + (increment ? 1u : 0u)) & mask;
    };

    for (unsigned sew_code = 0; sew_code <= 3; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t mask = mask_for(sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        const std::array<std::uint64_t, 4> values{{mask, sign | (mask >> 1u), sign | 1u,
                                                   (mask >> 1u) | 1u}};
        configure_full(m, sew_code << 3);
        m.regs().v.csr.vl = values.size();

        for (const auto op : operations) {
            for (unsigned form = 0; form < 3; ++form) {
                const unsigned funct3 = form == 0 ? 0u : form == 1 ? 4u : 3u;
                const unsigned max_amount = form == 2 && sew > 32u ? 31u : sew - 1u;
                for (unsigned amount_case = 0; amount_case < 3; ++amount_case) {
                    const unsigned raw_amount = amount_case == 0 ? 0u :
                        amount_case == 1 ? max_amount : (form == 2 && sew == 64u ? 1u : sew + 1u);
                    const unsigned effective_amount = raw_amount & (sew - 1u);
                    for (unsigned vxrm = 0; vxrm < 4; ++vxrm) {
                        m.regs().v.csr.vxrm = static_cast<std::uint8_t>(vxrm);
                        m.regs().v.csr.vxsat = 1;
                        m.regs().x.st(1, raw_amount);
                        for (unsigned i = 0; i < values.size(); ++i) {
                            put(m.regs().v.reg, vs2, i, sew, values[i]);
                            put(m.regs().v.reg, shift_vector, i, sew, raw_amount);
                        }

                        const unsigned operand = form == 0 ? shift_vector :
                                                 form == 1 ? 1u : raw_amount;
                        check(!execute(m, shift_inst(op.funct6, funct3, vd, operand, vs2)),
                              std::format("scaling shift funct6={} form={} SEW={} vxrm={} amount={}",
                                          op.funct6, form, sew, vxrm, raw_amount));
                        for (unsigned i = 0; i < values.size(); ++i)
                            cvm2test::check_eq(
                                get(m.regs().v.reg, vd, i, sew),
                                reference(values[i], sew, effective_amount, vxrm, op.arithmetic),
                                std::format("scaling shift result funct6={} form={} SEW={} vxrm={} lane={}",
                                            op.funct6, form, sew, vxrm, i));
                        check(m.regs().v.csr.vxsat == 1,
                              "scaling shifts leave vxsat unchanged");
                    }
                }
            }
        }
    }

    // Masked lanes, a prestart lane, and vma behavior remain consistent with
    // the other vector integer shifts.
    configure_full(m, 1u << 7); // e8,m1, vma=1, vta=0
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    m.regs().v.csr.vxrm = 2; // RDN
    m.regs().v.csr.vxsat = 1;
    m.regs().v.reg[0] = {0b0100, 0};
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, vd, i, 8, 0x55);
        put(m.regs().v.reg, vs2, i, 8, i == 2 ? 0x83 : 0x55);
    }
    check(!execute(m, shift_inst(0x2B, 3, vd, 1, vs2, false)),
          "masked vssra.vi resumes at vstart");
    check(get(m.regs().v.reg, vd, 0, 8) == 0x55,
          "scaling shift preserves prestart lane");
    check(get(m.regs().v.reg, vd, 1, 8) == 0xFF &&
              get(m.regs().v.reg, vd, 3, 8) == 0xFF,
          "scaling shift applies vma to masked lanes");
    check(get(m.regs().v.reg, vd, 2, 8) == 0xC1,
          "active vssra lane rounds signed result according to vxrm");
    check(m.regs().v.csr.vstart == 0 && m.regs().v.csr.vxsat == 1,
          "scaling shift clears vstart and preserves vxsat");

    // Unsupported funct3 values are rejected for both operations; the six
    // legal forms are absent entirely when V is not selected.
    for (const auto op : operations) {
        const auto invalid_form = execute(m, shift_inst(op.funct6, 1, vd, 1, vs2));
        check(invalid_form && std::holds_alternative<cvm2::illegal_instruction>(*invalid_form),
              "scaling shift rejects reserved funct3 encoding");
    }
    vm_plain plain{0x4000};
    for (const auto op : operations) {
        for (const unsigned funct3 : {0u, 4u, 3u}) {
            const auto disabled = execute(plain, shift_inst(op.funct6, funct3, vd, 1, vs2));
            check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
                  "scaling shifts remain illegal when isa::v is disabled");
        }
    }
}

CVMT_CASE(vector_integer_scalar_moves_element_zero_sign_extension_and_legality) {
    vm64 m{0x4000};
    for (unsigned sew_code = 0; sew_code <= 3; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t mask = mask_for(sew);
        const std::uint64_t source = (std::uint64_t{1} << (sew - 1u)) | 0x25u;
        configure_full(m, sew_code << 3);
        m.regs().v.csr.vl = 0;
        m.regs().v.csr.vstart = 3;
        put(m.regs().v.reg, 6, 0, sew, source);
        m.regs().x.st(3, 0);
        check(!execute(m, vmv_x_s(3, 6)), std::format("vmv.x.s executes at e{} with vl=0", sew));
        std::uint64_t expected = source & mask;
        if (sew < 64 && ((expected >> (sew - 1u)) & 1u) != 0)
            expected |= ~mask;
        cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().x.ld(3)), expected,
                          std::format("vmv.x.s sign extends e{} element zero", sew));
        check(m.regs().v.csr.vstart == 0, "vmv.x.s clears vstart after completion");
    }

    // vmv.s.x truncates to SEW and applies tail policy to the remaining
    // elements in the single destination register, independent of LMUL.
    for (unsigned sew_code = 0; sew_code <= 3; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t mask = mask_for(sew);
        for (const bool vta : {false, true}) {
            configure_full(m, (sew_code << 3) | (static_cast<unsigned>(vta) << 6));
            m.regs().v.csr.vl = 4;
            m.regs().v.csr.vstart = 0;
            const unsigned lanes = 128u / sew;
            for (unsigned i = 0; i < lanes; ++i)
                put(m.regs().v.reg, 7, i, sew, 0x55u & mask);
            const std::uint64_t scalar = (std::uint64_t{1} << (sew - 1u)) | 0x25u;
            m.regs().x.st(1, scalar);
            check(!execute(m, vmv_s_x(7, 1)), std::format("vmv.s.x executes at e{}", sew));
            cvm2test::check_eq(get(m.regs().v.reg, 7, 0, sew), scalar & mask,
                              std::format("vmv.s.x writes element zero at e{}", sew));
            for (unsigned i = 1; i < lanes; ++i)
                cvm2test::check_eq(get(m.regs().v.reg, 7, i, sew),
                                  vta ? mask : (0x55u & mask),
                                  std::format("vmv.s.x tail policy e{} lane{}", sew, i));
            check(m.regs().v.csr.vstart == 0, "vmv.s.x clears vstart after completion");
        }
    }

    // vmv.s.x does not change any destination element when vl=0 or when
    // vstart is at/after vl, even with tail-agnostic enabled.
    configure_full(m, (1u << 6) | 1u); // e8,m2,ta=1
    m.regs().v.csr.vl = 0;
    m.regs().v.csr.vstart = 0;
    for (unsigned i = 0; i < 16; ++i)
        put(m.regs().v.reg, 3, i, 8, 0x5Au);
    m.regs().x.st(1, 0xFFu);
    check(!execute(m, vmv_s_x(3, 1)), "vmv.s.x with vl=0 completes");
    for (unsigned i = 0; i < 16; ++i)
        check(get(m.regs().v.reg, 3, i, 8) == 0x5Au, "vl=0 leaves vmv.s.x destination unchanged");

    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 2;
    check(!execute(m, vmv_s_x(3, 1)), "vmv.s.x with vstart>=vl completes");
    for (unsigned i = 0; i < 16; ++i)
        check(get(m.regs().v.reg, 3, i, 8) == 0x5Au,
              "vstart>=vl leaves vmv.s.x destination and tail unchanged");

    configure_full(m, 1u); // e8,m2 with undisturbed tail policy.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    for (unsigned i = 0; i < 16; ++i)
        put(m.regs().v.reg, 3, i, 8, 0x40u + i);
    m.regs().x.st(1, 0xFFu);
    check(!execute(m, vmv_s_x(3, 1)), "vmv.s.x with nonzero in-range vstart completes");
    for (unsigned i = 0; i < 16; ++i)
        cvm2test::check_eq(get(m.regs().v.reg, 3, i, 8), std::uint64_t{0x40u + i},
                          "vmv.s.x preserves prestart element zero and undisturbed tails");
    check(m.regs().v.csr.vstart == 0,
          "vmv.s.x clears nonzero in-range vstart after completion");

    // RV32 transfers only XLEN bits from an e64 element and sign-extends an
    // XLEN-wide scalar when writing an e64 element.
    vm32 m32{0x4000};
    m32.regs().x.st(1, ~std::uint32_t{0});
    check(!execute(m32, vsetvli(2, 1, 3u << 3)), "configure RV32 e64 vector type");
    m32.regs().v.csr.vl = 0;
    put(m32.regs().v.reg, 6, 0, 64, 0x1234'5678'8000'0003ull);
    check(!execute(m32, vmv_x_s(3, 6)), "RV32 vmv.x.s accepts e64 and transfers low XLEN bits");
    cvm2test::check_eq(static_cast<std::uint32_t>(m32.regs().x.ld(3)), 0x8000'0003u,
                      "RV32 vmv.x.s truncates an e64 element to XLEN");
    m32.regs().x.st(1, ~std::uint32_t{0});
    check(!execute(m32, vsetvli(2, 1, (3u << 3) | (1u << 6))),
          "configure RV32 e64 vector type for vmv.s.x");
    m32.regs().v.csr.vl = 1;
    m32.regs().x.st(1, 0x8000'0003u);
    check(!execute(m32, vmv_s_x(5, 1)), "RV32 vmv.s.x accepts e64");
    cvm2test::check_eq(get(m32.regs().v.reg, 5, 0, 64), 0xFFFF'FFFF'8000'0003ull,
                      "RV32 vmv.s.x sign extends XLEN to e64");

    // Scalar moves ignore LMUL and register grouping: odd register bases are legal.
    configure_full(m, (1u << 3) | 1u); // e16,m2
    m.regs().v.csr.vl = 1;
    m.regs().x.st(1, 0x1234u);
    check(!execute(m, vmv_s_x(3, 1)), "vmv.s.x ignores LMUL alignment constraints");
    cvm2test::check_eq(get(m.regs().v.reg, 3, 0, 16), 0x1234u,
                      "vmv.s.x uses only the named vector register");

    for (const auto inst : {vmv_x_s(3, 6, false), vmv_x_s(3, 6, true, 1),
                            vmv_s_x(3, 1, false), vmv_s_x(3, 1, true, 1)}) {
        const auto invalid = execute(m, inst);
        check(invalid && std::holds_alternative<cvm2::illegal_instruction>(*invalid),
              "scalar move rejects reserved masked/operand-field encoding");
    }
    m.regs().v.csr.vtype = std::uint64_t{1} << 63;
    for (const auto inst : {vmv_x_s(3, 6), vmv_s_x(3, 1)}) {
        const auto invalid = execute(m, inst);
        check(invalid && std::holds_alternative<cvm2::illegal_instruction>(*invalid),
              "scalar move rejects vill vector type");
    }

    vm_plain plain{0x4000};
    for (const auto inst : {vmv_x_s(3, 6), vmv_s_x(3, 1)}) {
        const auto disabled = execute(plain, inst);
        check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
              "integer scalar moves remain illegal when isa::v is disabled");
    }
}

CVMT_CASE(vector_integer_zvkt_mask_boolean_truth_tables_and_tail) {
    vm64_zvkt m{0x4000};
    constexpr std::array<unsigned, 8> funct6s{{0x19, 0x1D, 0x18, 0x1B,
                                               0x1A, 0x1E, 0x1C, 0x1F}};
    // For input pairs 00, 01, 10, 11, encode the four output bits low-to-high.
    constexpr std::array<unsigned, 8> truth_tables{{0x8, 0x7, 0x2, 0x6,
                                                    0xE, 0x1, 0xB, 0x9}};
    constexpr unsigned vd = 8, vs1 = 12, vs2 = 16;
    configure_full(m, 0); // e8,m1; mask Boolean results use one bit per lane.
    m.regs().v.csr.vl = 5;
    m.regs().v.csr.vstart = 1;

    for (unsigned op = 0; op < funct6s.size(); ++op) {
        m.regs().v.csr.vstart = 1;
        m.regs().v.reg[vd] = {};
        m.regs().v.reg[vs1] = {};
        m.regs().v.reg[vs2] = {};
        for (unsigned pair = 0; pair < 4; ++pair) {
            const bool a = (pair & 2u) != 0;
            const bool b = (pair & 1u) != 0;
            put(m.regs().v.reg, vs1, pair + 1u, 1, a);
            put(m.regs().v.reg, vs2, pair + 1u, 1, b);
        }
        const auto inst = ((funct6s[op] & 0x3Fu) << 26) | (1u << 25) |
                          (vs2 << 20) | (vs1 << 15) | (2u << 12) |
                          (vd << 7) | 0x57u;
        check(!execute(m, inst), "Zvkt mask Boolean instruction executes");
        check(get(m.regs().v.reg, vd, 0, 1) == 0,
              "mask Boolean preserves the prestart destination bit");
        for (unsigned pair = 0; pair < 4; ++pair) {
            const bool expected = ((truth_tables[op] >> pair) & 1u) != 0;
            check(get(m.regs().v.reg, vd, pair + 1u, 1) == expected,
                  std::format("Zvkt mask Boolean funct6={:#x} inputs={}{}", funct6s[op],
                              (pair >> 1) & 1u, pair & 1u));
        }
        for (unsigned lane = 5; lane < 128; ++lane)
            check(get(m.regs().v.reg, vd, lane, 1) == 1,
                  "mask Boolean sets all tail bits to agnostic one");
        check(m.regs().v.csr.vstart == 0, "mask Boolean clears vstart after completion");
    }
}

CVMT_CASE(vector_integer_mask_boolean_destination_source_overlap) {
    vm64 m{0x4000};
    constexpr std::array<unsigned, 8> funct6s{{0x19, 0x1D, 0x18, 0x1B,
                                               0x1A, 0x1E, 0x1C, 0x1F}};
    constexpr std::array<unsigned, 8> truth_tables{{0x8, 0x7, 0x2, 0x6,
                                                    0xE, 0x1, 0xB, 0x9}};
    constexpr unsigned vd_vs2 = 8, vs1 = 12;
    configure_full(m, 1u << 6); // e8,m1, tail agnostic
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 0;

    for (unsigned op = 0; op < funct6s.size(); ++op) {
        m.regs().v.reg[vd_vs2] = {};
        m.regs().v.reg[vs1] = {};
        for (unsigned pair = 0; pair < 4; ++pair) {
            put(m.regs().v.reg, vs1, pair, 1, (pair >> 1) & 1u);
            put(m.regs().v.reg, vd_vs2, pair, 1, pair & 1u);
        }

        const auto inst = ((funct6s[op] & 0x3Fu) << 26) | (1u << 25) |
                          (vd_vs2 << 20) | (vs1 << 15) | (2u << 12) |
                          (vd_vs2 << 7) | 0x57u;
        check(!execute(m, inst), "mask Boolean permits vd to overlap vs2");
        for (unsigned pair = 0; pair < 4; ++pair)
            check(get(m.regs().v.reg, vd_vs2, pair, 1) ==
                      ((truth_tables[op] >> pair) & 1u),
                  "overlapping mask Boolean reads original source bits for every truth-table input");
        for (unsigned lane = 4; lane < 128; ++lane)
            check(get(m.regs().v.reg, vd_vs2, lane, 1) == 1,
                  "overlapping mask Boolean sets tail bits to agnostic one");
        check(m.regs().v.csr.vstart == 0,
              "overlapping mask Boolean clears vstart after completion");
    }

    constexpr unsigned vd_vs1 = 12, vs2 = 8;
    m.regs().v.csr.vl = 5;
    for (unsigned op = 0; op < funct6s.size(); ++op) {
        m.regs().v.reg[vd_vs1] = {};
        m.regs().v.reg[vs2] = {};
        put(m.regs().v.reg, vd_vs1, 0, 1, 1); // preserve this prestart destination bit
        for (unsigned pair = 0; pair < 4; ++pair) {
            put(m.regs().v.reg, vd_vs1, pair + 1u, 1, (pair >> 1) & 1u);
            put(m.regs().v.reg, vs2, pair + 1u, 1, pair & 1u);
        }
        m.regs().v.csr.vstart = 1;

        const auto inst = ((funct6s[op] & 0x3Fu) << 26) | (1u << 25) |
                          (vs2 << 20) | (vd_vs1 << 15) | (2u << 12) |
                          (vd_vs1 << 7) | 0x57u;
        check(!execute(m, inst), "mask Boolean permits vd to overlap vs1");
        check(get(m.regs().v.reg, vd_vs1, 0, 1) == 1,
              "vd=vs1 mask Boolean preserves destination bits before vstart");
        for (unsigned pair = 0; pair < 4; ++pair)
            check(get(m.regs().v.reg, vd_vs1, pair + 1u, 1) ==
                      ((truth_tables[op] >> pair) & 1u),
                  "vd=vs1 mask Boolean reads original source bits for every truth-table input");
        for (unsigned lane = 5; lane < 128; ++lane)
            check(get(m.regs().v.reg, vd_vs1, lane, 1) == 1,
                  "vd=vs1 mask Boolean sets tail bits to agnostic one");
        check(m.regs().v.csr.vstart == 0,
              "vd=vs1 mask Boolean clears vstart after completion");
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
            cvm2test::check_eq(get(m.regs().v.reg, vd, 1, sew), expected_lane1, "vmerge selector chooses second source");
            cvm2test::check_eq(get(m.regs().v.reg, vd, 2, sew), expected_lane2, "vmerge selector chooses vs2 when zero despite vma");
            cvm2test::check_eq(get(m.regs().v.reg, vd, 3, sew), expected_lane3, "vmerge executes selected body lane");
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
        check(invalid_vm && std::holds_alternative<cvm2::illegal_instruction>(*invalid_vm),
              "vmerge rejects vm=1 encoding");
    }
    configure_full(m, (1u << 3) | 1u); // e16,m2
    const auto bad_group = execute(m, merge_inst(0, 1, 2, 4));
    check(bad_group && std::holds_alternative<cvm2::illegal_instruction>(*bad_group),
          "vmerge rejects misaligned vector destination group");
    const auto bad_source = execute(m, merge_inst(0, 8, 9, 10));
    check(bad_source && std::holds_alternative<cvm2::illegal_instruction>(*bad_source),
          "vmerge.vvm rejects misaligned vector source group");

    vm_plain plain{0x4000};
    for (const unsigned funct3 : funct3s) {
        const auto disabled = execute(plain, merge_inst(funct3, 1, 2, 3));
        check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
              "vmerge remains illegal when isa::v is disabled");
    }
}

CVMT_CASE(vector_integer_zvkt_merge_forms_all_widths) {
    constexpr std::array<unsigned, 3> funct3s{{0, 4, 3}}; // vvm, vxm, vim
    constexpr std::array<unsigned, 4> sew_codes{{0, 1, 2, 3}};
    vm64_zvkt m{0x4000};
    for (const unsigned sew_code : sew_codes) {
        const unsigned sew = 8u << sew_code;
        const unsigned lmul = sew == 64 ? 1u : 0u;
        const std::uint64_t element_mask = mask_for(sew);
        configure_full(m, (sew_code << 3) | lmul);
        m.regs().v.csr.vl = 4;
        m.regs().v.csr.vstart = 0;
        m.regs().v.reg[0] = {0b1010, 0};
        for (unsigned lane = 0; lane < 4; ++lane) {
            put(m.regs().v.reg, 8, lane, sew, (0x55u + lane) & element_mask);
            put(m.regs().v.reg, 12, lane, sew, (0xA0u + lane) & element_mask);
        }
        const std::uint64_t scalar = ((std::uint64_t{1} << (sew - 1u)) | 0x23u) & element_mask;
        m.regs().x.st(1, scalar);
        for (unsigned form = 0; form < funct3s.size(); ++form) {
            const unsigned operand = form == 0 ? 12u : form == 1 ? 1u : 0x1Fu;
            check(!execute(m, merge_inst(funct3s[form], 10, operand, 8)),
                  std::format("Zvkt vmerge form={} executes at SEW={}", form, sew));
            for (unsigned lane = 0; lane < 4; ++lane) {
                const std::uint64_t selected = form == 0 ? (0xA0u + lane) & element_mask
                    : form == 1 ? scalar : element_mask;
                const std::uint64_t fallback = (0x55u + lane) & element_mask;
                const std::uint64_t expected = (lane & 1u) != 0 ? selected : fallback;
                check(get(m.regs().v.reg, 10, lane, sew) == expected,
                      std::format("Zvkt vmerge form={} lane={} SEW={}", form, lane, sew));
            }
            check(m.regs().v.csr.vstart == 0, "Zvkt vmerge clears vstart");
            m.regs().v.reg[0] = {0b1010, 0};
        }
    }
}


CVMT_CASE(vector_integer_zvkt_vmsbf_overlap_is_illegal) {
    vm64_zvkt m{0x4000};
    configure_full(m, 0);
    m.regs().v.csr.vl = 6;
    m.regs().v.reg[0][0] = 1u << 4;
    const auto before = m.regs().v.reg;

    const auto rejected = execute(m, mask_unary_inst(1, 0, 0, 0x14));
    check(rejected && std::holds_alternative<cvm2::illegal_instruction>(*rejected),
          "Zvkt vmsbf.m rejects vd overlapping vs2");
    check(m.regs().v.reg == before && m.regs().v.csr.vstart == 0,
          "overlapping Zvkt vmsbf.m leaves vector state unchanged");
}
CVMT_CASE(vector_integer_zvkt_copy_forms_all_widths) {
    vm64_zvkt m{0x4000};
    for (unsigned sew_code = 0; sew_code <= 3; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const unsigned lmul = sew == 64 ? 1u : 0u;
        const std::uint64_t mask = mask_for(sew);
        configure_full(m, (sew_code << 3) | lmul);
        m.regs().v.csr.vl = 4;
        m.regs().v.csr.vstart = 0;
        for (unsigned lane = 0; lane < 4; ++lane)
            put(m.regs().v.reg, 12, lane, sew, (0x31u + lane * 17u) & mask);

        // vmv.v.v, vmv.v.x and vmv.v.i share the vm=1 vmerge encoding.
        check(!execute(m, merge_inst(0, 8, 12, 0, true)),
              std::format("Zvkt vmv.v.v executes at SEW={}", sew));
        for (unsigned lane = 0; lane < 4; ++lane)
            check(get(m.regs().v.reg, 8, lane, sew) ==
                      get(m.regs().v.reg, 12, lane, sew),
                  "Zvkt vmv.v.v copies each active source element");

        const std::uint64_t scalar = ((std::uint64_t{1} << (sew - 1u)) | 0x25u) & mask;
        m.regs().x.st(1, scalar);
        check(!execute(m, merge_inst(4, 8, 1, 0, true)),
              std::format("Zvkt vmv.v.x executes at SEW={}", sew));
        for (unsigned lane = 0; lane < 4; ++lane)
            check(get(m.regs().v.reg, 8, lane, sew) == scalar,
                  "Zvkt vmv.v.x broadcasts the scalar source");

        constexpr unsigned simm5 = 0x12; // -14, sign-extended then truncated to SEW.
        const std::uint64_t immediate = mask & ~std::uint64_t{0x0D};
        check(!execute(m, merge_inst(3, 8, simm5, 0, true)),
              std::format("Zvkt vmv.v.i executes at SEW={}", sew));
        for (unsigned lane = 0; lane < 4; ++lane)
            check(get(m.regs().v.reg, 8, lane, sew) == immediate,
                  "Zvkt vmv.v.i broadcasts its sign-extended immediate");

        m.regs().x.st(1, scalar);
        check(!execute(m, vmv_s_x(8, 1)),
              std::format("Zvkt vmv.s.x executes at SEW={}", sew));
        check(get(m.regs().v.reg, 8, 0, sew) == scalar,
              "Zvkt vmv.s.x writes the scalar to element zero");
    }

    constexpr std::array<std::array<unsigned, 2>, 4> forms{{
        {0, 1}, {1, 2}, {3, 4}, {7, 8}
    }};
    for (const auto [simm, nreg] : forms) {
        for (unsigned r = 0; r < 32; ++r) {
            m.regs().v.reg[r][0] = 0x1020304050607080ull + r;
            m.regs().v.reg[r][1] = 0x8877665544332200ull + r;
        }
        const auto source = m.regs().v.reg;
        check(!execute(m, whole_register_move_inst(16, simm, 8)),
              std::format("Zvkt vmv{}r.v executes", nreg));
        for (unsigned i = 0; i < nreg * 16; ++i)
            check(get(m.regs().v.reg, 16, i, 8) == get(source, 8, i, 8),
                  "Zvkt whole-register move copies each byte exactly");
    }
}

CVMT_CASE(vector_integer_widening_addsub_raw_encodings_and_legality) {
    struct operation { unsigned funct6; bool is_signed; bool subtract; };
    constexpr std::array<operation, 4> operations{{
        {0x30, false, false}, // vwaddu
        {0x31, true, false},  // vwadd
        {0x32, false, true},  // vwsubu
        {0x33, true, true}    // vwsub
    }};
    constexpr unsigned vd = 8, vs1 = 12, vs2 = 16;
    vm64 m{0x4000};

    for (unsigned sew_code = 0; sew_code <= 2; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const unsigned wide_sew = sew * 2;
        const std::uint64_t source_mask = mask_for(sew);
        const std::uint64_t wide_mask = mask_for(wide_sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1);
        const std::array<std::uint64_t, 4> lhs{{sign - 1, sign, source_mask, 3}};
        const std::array<std::uint64_t, 4> rhs{{2, source_mask, sign + 1, 1}};
        configure_full(m, sew_code << 3); // source LMUL=1, destination EMUL=2.
        const unsigned vl = static_cast<unsigned>(std::min<std::uint64_t>(
            m.regs().v.csr.vl, lhs.size()));
        m.regs().v.csr.vl = vl;

        for (const auto op : operations) {
            for (unsigned form = 0; form < 2; ++form) {
                for (unsigned i = 0; i < vl; ++i) {
                    put(m.regs().v.reg, vs2, i, sew, lhs[i]);
                    put(m.regs().v.reg, vs1, i, sew, rhs[i]);
                }
                constexpr std::uint64_t scalar = 3;
                m.regs().x.st(1, scalar);
                // Widening integer forms use OPMVV=2 for .vv and OPMVX=6 for .vx.
                const unsigned funct3 = form == 0 ? 2u : 6u;
                const unsigned operand = form == 0 ? vs1 : 1u;
                check(!execute(m, widening_addsub_inst(op.funct6, funct3, vd, operand, vs2)),
                      std::format("widening funct6={} form={} SEW={}", op.funct6,
                                  form == 0 ? "vv" : "vx", sew));

                for (unsigned i = 0; i < vl; ++i) {
                    const std::uint64_t a_bits = lhs[i] & source_mask;
                    const std::uint64_t b_bits = (form == 0 ? rhs[i] : scalar) & source_mask;
                    const auto sign_extend = [sign, source_mask](std::uint64_t value) {
                        value &= source_mask;
                        return (value & sign) != 0 ? (value | ~source_mask) : value;
                    };
                    const std::uint64_t a = op.is_signed ? sign_extend(a_bits) : a_bits;
                    const std::uint64_t b = op.is_signed ? sign_extend(b_bits) : b_bits;
                    const std::uint64_t expected =
                        (op.subtract ? a - b : a + b) & wide_mask;
                    cvm2test::check_eq(get(m.regs().v.reg, vd, i, wide_sew), expected,
                                      std::format("widened result funct6={} form={} SEW={} lane={}",
                                                  op.funct6, form == 0 ? "vv" : "vx", sew, i));
                }
            }
        }
    }

    configure_full(m, (1u << 6) | (1u << 7)); // e8,m1, vma=vta=1.
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0101, 0};
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, vd, i, 16, 0x1234);
        put(m.regs().v.reg, vs2, i, 8, 2);
        put(m.regs().v.reg, vs1, i, 8, 3);
    }
    check(!execute(m, widening_addsub_inst(0x30, 2, vd, vs1, vs2, false)),
          "masked widening add executes from vstart");
    check(get(m.regs().v.reg, vd, 0, 16) == 0x1234,
          "widening add preserves elements before vstart");
    check(get(m.regs().v.reg, vd, 1, 16) == 0xFFFF &&
              get(m.regs().v.reg, vd, 3, 16) == 0xFFFF,
          "widening add applies vma to masked-off elements");
    check(get(m.regs().v.reg, vd, 2, 16) == 5,
          "widening add updates active elements after vstart");
    for (unsigned i = 4; i < 16; ++i)
        check(get(m.regs().v.reg, vd, i, 16) == 0xFFFF,
              "widening add applies vta using destination EEW");
    check(m.regs().v.csr.vstart == 0, "widening add clears vstart on completion");

    configure_full(m, 0); // e8,m1 source group, e16,m2 destination group.
    m.regs().v.csr.vl = 16;
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, vd + 1, i, 8, i + 1);
        put(m.regs().v.reg, vs1, i, 8, 0x20 + i);
    }
    check(!execute(m, widening_addsub_inst(0x30, 2, vd, vs1, vd + 1)),
          "widening add permits source overlap with destination high half");
    for (unsigned i = 0; i < 16; ++i)
        cvm2test::check_eq(get(m.regs().v.reg, vd, i, 16), (i + 1) + (0x20 + i),
                          "high-half overlap reads original source elements");

    // A legal overlap forces both agnostic policies even when vma/vta are zero.
    m.regs().v.csr.vl = 4;
    m.regs().v.reg[0] = {0b0101, 0};
    for (unsigned i = 0; i < 16; ++i)
        put(m.regs().v.reg, vd, i, 16, 0x1234);
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, vd + 1, i, 8, i + 1);
        put(m.regs().v.reg, vs1, i, 8, 2);
    }
    check(!execute(m, widening_addsub_inst(0x30, 2, vd, vs1, vd + 1, false)),
          "overlapping masked widening add executes with undisturbed vtype policies");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 16), std::uint64_t{3},
                      "overlapping widening add writes active lane");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 1, 16), std::uint64_t{0xFFFF},
                      "overlap forces masked destination lanes agnostic");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 2, 16), std::uint64_t{5},
                      "overlapping widening add preserves source snapshot");
    for (unsigned i = 4; i < 16; ++i)
        check(get(m.regs().v.reg, vd, i, 16) == 0xFFFF,
              "overlap forces tail destination lanes agnostic");

    const auto low_overlap = execute(m, widening_addsub_inst(0x30, 2, vd, vs1, vd));
    check(low_overlap && std::holds_alternative<cvm2::illegal_instruction>(*low_overlap),
          "widening add rejects overlap with the low destination half");
    const auto misaligned_vd = execute(m, widening_addsub_inst(0x30, 2, vd + 1, vs1, vs2));
    check(misaligned_vd && std::holds_alternative<cvm2::illegal_instruction>(*misaligned_vd),
          "widening add rejects a misaligned doubled destination group");

    configure_full(m, (2u << 3) | 3u); // e32,m8 would widen to illegal EMUL=16.
    const auto oversized_emul = execute(m, widening_addsub_inst(0x30, 2, 0, 1, 8));
    check(oversized_emul && std::holds_alternative<cvm2::illegal_instruction>(*oversized_emul),
          "widening add rejects destination EMUL greater than eight");

    configure_full(m, 0);
    for (const unsigned reserved_funct3 : {4u}) {
        const auto bad_form = execute(
            m, widening_addsub_inst(0x30, reserved_funct3, vd, vs1, vs2));
        check(bad_form && std::holds_alternative<cvm2::illegal_instruction>(*bad_form),
              "widening add rejects non-OPMVV/OPMVX funct3");
    }
    vm_plain plain{0x4000};
    for (const auto op : operations) {
        for (const unsigned funct3 : {2u, 6u}) {
            const auto disabled = execute(
                plain, widening_addsub_inst(op.funct6, funct3, vd, vs1, vs2));
            check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
                  "widening add/sub remains illegal when isa::v is disabled");
        }
    }
}

CVMT_CASE(vector_integer_widening_addsub_fractional_lmul_same_base_overlap_is_illegal) {
    vm64 m{0x4000};
    configure_full(m, 0x7); // e8,mf2; widening destination EMUL=m1.

    const auto trap = execute(m, widening_addsub_inst(0x30, 2, 8, 12, 8));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "vwaddu.vv rejects fractional-LMUL same-base destination/source overlap");
}

CVMT_CASE(vector_integer_widening_addsub_max_emul_high_overlap) {
    vm64 m{0x4000};
    constexpr unsigned vd = 16, vs1 = 8, vs2 = 20;
    configure_full(m, (2u << 3) | 2u); // e32,m4 widens to e64,m8.
    m.regs().v.csr.vl = 16;

    for (unsigned lane = 0; lane < 16; ++lane) {
        put(m.regs().v.reg, vs1, lane, 32, 0x1000u + lane * 0x100u);
        put(m.regs().v.reg, vs2, lane, 32, 0xF0000000u + lane);
    }
    check(!execute(m, widening_addsub_inst(0x30, 2, vd, vs1, vs2)),
          "vwaddu accepts e64,m8 destination with vs2 in its high half");
    for (unsigned lane = 0; lane < 16; ++lane) {
        const std::uint64_t lhs = 0x1000u + lane * 0x100u;
        const std::uint64_t rhs = 0xF0000000u + lane;
        cvm2test::check_eq(get(m.regs().v.reg, vd, lane, 64), lhs + rhs,
                          std::format("max-EMUL widening overlap preserves source snapshot lane={}",
                                      lane));
    }
}

CVMT_CASE(vector_integer_widening_addsub_wide_source_forms) {
    struct operation {
        unsigned funct6;
        bool is_signed;
        bool subtract;
    };
    constexpr std::array<operation, 4> operations{{
        {0x34, false, false}, {0x35, true, false},
        {0x36, false, true}, {0x37, true, true}
    }};
    constexpr unsigned vd = 8, narrow = 12, wide = 16;
    vm64 m{0x4000};

    for (unsigned sew_code = 0; sew_code <= 2; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const unsigned wide_sew = sew * 2u;
        const std::uint64_t narrow_mask = mask_for(sew);
        const std::uint64_t wide_mask = mask_for(wide_sew);
        const std::uint64_t narrow_sign = std::uint64_t{1} << (sew - 1u);
        const std::uint64_t wide_sign = std::uint64_t{1} << (wide_sew - 1u);
        const std::array<std::uint64_t, 4> left{{wide_sign - 1u, wide_sign, wide_mask, 3u}};
        const std::array<std::uint64_t, 4> right{{1u, narrow_sign, narrow_mask, 2u}};
        configure_full(m, sew_code << 3); // narrow LMUL=1, wide/dest EMUL=2.
        m.regs().v.csr.vl = left.size();

        for (const auto op : operations) {
            for (unsigned scalar_form = 0; scalar_form < 2; ++scalar_form) {
                for (unsigned i = 0; i < left.size(); ++i) {
                    put(m.regs().v.reg, wide, i, wide_sew, left[i]);
                    put(m.regs().v.reg, narrow, i, sew, right[i]);
                }
                const std::uint64_t scalar = narrow_sign;
                m.regs().x.st(1, scalar);
                const unsigned funct3 = scalar_form == 0 ? 2u : 6u; // .wv/.wx
                const unsigned operand = scalar_form == 0 ? narrow : 1u;
                const auto inst = widening_addsub_inst(op.funct6, funct3, vd, operand, wide);
                check(!execute(m, inst),
                      std::format("wide-source widening funct6={} form={} SEW={}", op.funct6,
                                  scalar_form == 0 ? "wv" : "wx", sew));

                for (unsigned i = 0; i < left.size(); ++i) {
                    const std::uint64_t narrow_value =
                        (scalar_form == 0 ? right[i] : scalar) & narrow_mask;
                    const std::uint64_t extended = op.is_signed &&
                            (narrow_value & narrow_sign) != 0
                        ? (narrow_value | ~narrow_mask) : narrow_value;
                    const std::uint64_t expected =
                        (op.subtract ? left[i] - extended : left[i] + extended) & wide_mask;
                    cvm2test::check_eq(get(m.regs().v.reg, vd, i, wide_sew), expected,
                                      std::format("wide-source result funct6={} form={} SEW={} lane={}",
                                                  op.funct6, scalar_form == 0 ? "wv" : "wx", sew, i));
                }
            }
        }
    }

    configure_full(m, 0); // e8,m1 narrow source; e16,m2 wide source and destination.
    m.regs().v.csr.vl = 4;
    check(!execute(m, widening_addsub_inst(0x34, 2, vd, 18, 16)),
          "wide-source widening permits disjoint narrow and wide source groups");
    const auto source_eew_overlap =
        execute(m, widening_addsub_inst(0x34, 2, vd, 16, 16));
    check(source_eew_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*source_eew_overlap),
          "wide-source widening rejects overlapping source groups with different EEWs");
    m.regs().v.csr.vstart = 0;
    m.regs().v.reg[0] = {0b0101, 0};
    for (unsigned i = 0; i < 16; ++i)
        put(m.regs().v.reg, vd, i, 16, 0x1234);
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, wide, i, 16, 0x100 + i);
        put(m.regs().v.reg, vd + 1, i, 8, i + 1);
    }
    check(!execute(m, widening_addsub_inst(0x34, 2, vd, vd + 1, wide, false)),
          "wide-source add accepts legal high-end narrow-source overlap");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 16), std::uint64_t{0x101},
                      "wide-source overlap reads original narrow lane");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 1, 16), std::uint64_t{0xFFFF},
                      "wide-source overlap forces masked lanes agnostic");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 2, 16), std::uint64_t{0x105},
                      "wide-source overlap computes active lane");
    for (unsigned i = 4; i < 16; ++i)
        check(get(m.regs().v.reg, vd, i, 16) == 0xFFFF,
              "wide-source overlap forces tail lanes agnostic");

    const auto illegal_low_overlap =
        execute(m, widening_addsub_inst(0x34, 2, vd, vd, wide));
    check(illegal_low_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*illegal_low_overlap),
          "wide-source add rejects low-end narrow-source overlap");

    // Same-width destination/source overlap is valid for .wx.
    m.regs().v.csr.vtype = 0;
    m.regs().v.csr.vl = 1;
    put(m.regs().v.reg, vd, 0, 16, 100);
    m.regs().x.st(1, 2);
    check(!execute(m, widening_addsub_inst(0x34, 6, vd, 1, vd)),
          "wide-source scalar add permits same-width vd/vs2 overlap");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 16), std::uint64_t{102},
                      "wide-source scalar overlap result");

    for (const unsigned invalid_funct3 : {0u, 4u}) {
        const auto bad_form = execute(
            m, widening_addsub_inst(0x34, invalid_funct3, vd, narrow, wide));
        check(bad_form && std::holds_alternative<cvm2::illegal_instruction>(*bad_form),
              "wide-source widening rejects non-OPMVV/OPMVX funct3");
    }
    vm_plain plain{0x4000};
    for (const auto op : operations) {
        for (const unsigned funct3 : {2u, 6u}) {
            const auto disabled = execute(
                plain, widening_addsub_inst(op.funct6, funct3, vd, narrow, wide));
            check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
                  "wide-source widening add/sub is illegal when isa::v is disabled");
        }
    }
}

CVMT_CASE(vector_integer_zvkt_multiply_width_and_signedness_boundaries) {
    vm64_zvkt m{0x4000};
    constexpr unsigned vd = 8, vs1 = 12, vs2 = 16;
    constexpr std::array<unsigned, 4> multiply_ops{{0x25, 0x24, 0x27, 0x26}};

    for (unsigned sew_code = 0; sew_code < 4; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t mask = mask_for(sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        configure_full(m, sew_code << 3);
        m.regs().v.csr.vl = 2;
        put(m.regs().v.reg, vs2, 0, sew, sign);
        put(m.regs().v.reg, vs2, 1, sew, mask);
        put(m.regs().v.reg, vs1, 0, sew, 2);
        put(m.regs().v.reg, vs1, 1, sew, 2);
        m.regs().x.st(1, 2);

        for (unsigned op = 0; op < multiply_ops.size(); ++op) {
            for (unsigned form = 0; form < 2; ++form) {
                const unsigned operand = form == 0 ? vs1 : 1u;
                check(!execute(m, average_inst(multiply_ops[op], form != 0,
                                               vd, operand, vs2)),
                      "Zvkt multiply executes every SEW and vv/vx form");
                const std::uint64_t expected0 = op == 0 ? 0 :
                    op == 1 ? 1 : mask;
                const std::uint64_t expected1 = op == 0 ? mask - 1u :
                    op == 1 ? 1 : mask;
                check(get(m.regs().v.reg, vd, 0, sew) == expected0 &&
                          get(m.regs().v.reg, vd, 1, sew) == expected1,
                      "Zvkt multiply low/high halves preserve signed and unsigned boundaries");
            }
        }
    }

    for (unsigned sew_code = 0; sew_code < 3; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const unsigned wide_sew = sew * 2u;
        const std::uint64_t mask = mask_for(sew);
        const std::uint64_t wide_mask = mask_for(wide_sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        configure_full(m, sew_code << 3);
        m.regs().v.csr.vl = 2;
        put(m.regs().v.reg, vs2, 0, sew, sign);
        put(m.regs().v.reg, vs2, 1, sew, mask);
        put(m.regs().v.reg, vs1, 0, sew, 2);
        put(m.regs().v.reg, vs1, 1, sew, 2);
        m.regs().x.st(1, 2);

        for (const auto& [funct6, signed_vs2] :
             {std::pair{0x38u, false}, std::pair{0x3Au, true}, std::pair{0x3Bu, true}}) {
            for (unsigned form = 0; form < 2; ++form) {
                const unsigned operand = form == 0 ? vs1 : 1u;
                check(!execute(m, widening_addsub_inst(funct6, form == 0 ? 2u : 6u,
                                                       vd, operand, vs2)),
                      "Zvkt widening multiply executes each signedness and form");
                const std::uint64_t expected0 = signed_vs2
                    ? (wide_mask - (std::uint64_t{1} << sew) + 1u)
                    : (std::uint64_t{1} << sew);
                const std::uint64_t expected1 = signed_vs2
                    ? wide_mask - 1u : (mask * 2u) & wide_mask;
                check(get(m.regs().v.reg, vd, 0, wide_sew) == expected0 &&
                          get(m.regs().v.reg, vd, 1, wide_sew) == expected1,
                      "Zvkt widening multiply returns full-width signed and unsigned products");
            }
        }
    }

    configure_full(m, (2u << 3) | (1u << 7)); // e32,m1; vma=1.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0][0] = 0b101u; // lane 1 masked; lane 2 active.
    put(m.regs().v.reg, vd, 0, 32, 0x11223344u);
    put(m.regs().v.reg, vd, 1, 32, 0x55667788u);
    put(m.regs().v.reg, vd, 2, 32, 0x99AABBCCu);
    put(m.regs().v.reg, vs2, 1, 32, 0xDEADBEEFu);
    put(m.regs().v.reg, vs2, 2, 32, 9u);
    put(m.regs().v.reg, vs1, 1, 32, 7u);
    put(m.regs().v.reg, vs1, 2, 32, 3u);
    check(!execute(m, average_inst(0x25, false, vd, vs1, vs2, false)),
          "Zvkt multiply applies mask and vstart controls");
    check(get(m.regs().v.reg, vd, 0, 32) == 0x11223344u &&
              get(m.regs().v.reg, vd, 1, 32) == 0xFFFFFFFFu &&
              get(m.regs().v.reg, vd, 2, 32) == 27u && m.regs().v.csr.vstart == 0,
          "Zvkt multiply preserves prestart, applies vma, and computes active lanes");
}

CVMT_CASE(vector_integer_low_multiply_is_available_with_v_without_zvkt) {
    constexpr unsigned vd = 8, vs1 = 12, vs2 = 16;
    constexpr std::array<unsigned, 4> sew_codes{{0, 1, 2, 3}};
    vm64 m{0x4000}; // V only; deliberately no Zvkt.

    for (const unsigned sew_code : sew_codes) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t mask = mask_for(sew);
        configure_full(m, sew_code << 3);
        m.regs().v.csr.vl = 3;
        const std::array<std::uint64_t, 3> lhs{{mask, mask >> 1, 3}};
        const std::array<std::uint64_t, 3> rhs{{2, 3, mask}};
        for (unsigned i = 0; i < lhs.size(); ++i) {
            put(m.regs().v.reg, vs2, i, sew, lhs[i]);
            put(m.regs().v.reg, vs1, i, sew, rhs[i]);
        }
        m.regs().x.st(1, 3);

        check(!execute(m, average_inst(0x25, false, vd, vs1, vs2)),
              "base V vmul.vv executes without Zvkt");
        for (unsigned i = 0; i < lhs.size(); ++i)
            cvm2test::check_eq(get(m.regs().v.reg, vd, i, sew), (lhs[i] * rhs[i]) & mask,
                              "base V vmul.vv returns the low SEW product bits");

        check(!execute(m, average_inst(0x25, true, vd, 1, vs2)),
              "base V vmul.vx executes without Zvkt");
        for (unsigned i = 0; i < lhs.size(); ++i)
            cvm2test::check_eq(get(m.regs().v.reg, vd, i, sew), (lhs[i] * 3u) & mask,
                              "base V vmul.vx returns the low SEW product bits");
    }
}
CVMT_CASE(vector_integer_widening_multiply_forms_and_overlap) {
    struct operation {
        unsigned funct6;
        bool signed_a;
        bool signed_b;
    };
    constexpr std::array<operation, 3> operations{{
        {0x38, false, false}, // vwmulu
        {0x3A, true, false},  // vwmulsu: signed vs2, unsigned vs1/scalar
        {0x3B, true, true}    // vwmul
    }};
    constexpr unsigned vd = 8, vs1 = 12, vs2 = 16;
    vm64 m{0x4000};

    const auto sign_extend = [](std::uint64_t value, unsigned sew) {
        const std::uint64_t mask = mask_for(sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        value &= mask;
        return (value & sign) != 0 ? value | ~mask : value;
    };
    for (unsigned sew_code = 0; sew_code <= 2; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const unsigned wide_sew = sew * 2u;
        const std::uint64_t narrow_mask = mask_for(sew);
        const std::uint64_t wide_mask = mask_for(wide_sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        const std::array<std::uint64_t, 4> lhs{{sign - 1u, sign, narrow_mask, 3u}};
        const std::array<std::uint64_t, 4> rhs{{2u, narrow_mask, sign, 4u}};
        configure_full(m, sew_code << 3);
        m.regs().v.csr.vl = lhs.size();

        for (const auto op : operations) {
            for (unsigned scalar_form = 0; scalar_form < 2; ++scalar_form) {
                for (unsigned i = 0; i < lhs.size(); ++i) {
                    put(m.regs().v.reg, vs2, i, sew, lhs[i]);
                    put(m.regs().v.reg, vs1, i, sew, rhs[i]);
                }
                const std::uint64_t scalar = narrow_mask;
                m.regs().x.st(1, scalar);
                const unsigned funct3 = scalar_form == 0 ? 2u : 6u;
                const unsigned operand = scalar_form == 0 ? vs1 : 1u;
                check(!execute(m, widening_addsub_inst(op.funct6, funct3, vd, operand, vs2)),
                      std::format("widening multiply funct6={} form={} SEW={}", op.funct6,
                                  scalar_form == 0 ? "vv" : "vx", sew));
                for (unsigned i = 0; i < lhs.size(); ++i) {
                    const std::uint64_t a_bits = lhs[i] & narrow_mask;
                    const std::uint64_t b_bits =
                        (scalar_form == 0 ? rhs[i] : scalar) & narrow_mask;
                    const std::uint64_t a = op.signed_a ? sign_extend(a_bits, sew) : a_bits;
                    const std::uint64_t b = op.signed_b ? sign_extend(b_bits, sew) : b_bits;
                    const std::uint64_t expected = (a * b) & wide_mask;
                    cvm2test::check_eq(
                        get(m.regs().v.reg, vd, i, wide_sew), expected,
                        std::format("widening multiply result funct6={} form={} SEW={} lane={}",
                                    op.funct6, scalar_form == 0 ? "vv" : "vx", sew, i));
                }
            }
        }
    }

    // Signed×unsigned uses signed vs2 and unsigned vs1, and remains distinct
    // from its operand-reversed interpretation at the sign boundary.
    configure_full(m, 0); // e8,m1 -> e16,m2
    m.regs().v.csr.vl = 1;
    put(m.regs().v.reg, vs2, 0, 8, 0x80);
    put(m.regs().v.reg, vs1, 0, 8, 0xFF);
    check(!execute(m, widening_addsub_inst(0x3A, 2, vd, vs1, vs2)),
          "vwmulsu.vv executes signed-vs2 by unsigned-vs1");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 16), std::uint64_t{0x8080},
                      "vwmulsu preserves mixed signedness and operand direction");

    // A legal high-end narrow-source overlap forces mask/tail agnostic even
    // though vma/vta are clear; vstart still preserves prestart lanes.
    configure_full(m, 0);
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b1101, 0};
    for (unsigned i = 0; i < 16; ++i)
        put(m.regs().v.reg, vd, i, 16, 0x1234);
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, vs2, i, 8, i + 2);
        put(m.regs().v.reg, vd + 1, i, 8, i + 3);
    }
    check(!execute(m, widening_addsub_inst(0x38, 2, vd, vd + 1, vs2, false)),
          "vwmulu accepts legal high-end source overlap from vstart");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 16), std::uint64_t{0x1234},
                      "widening multiply preserves elements before vstart");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 1, 16), std::uint64_t{0xFFFF},
                      "widening multiply overlap forces masked lanes agnostic");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 2, 16), std::uint64_t{20},
                      "widening multiply overlap uses original source snapshot");
    for (unsigned i = 4; i < 16; ++i)
        check(get(m.regs().v.reg, vd, i, 16) == 0xFFFF,
              "widening multiply overlap forces tail lanes agnostic");
    check(m.regs().v.csr.vstart == 0, "widening multiply clears vstart after completion");

    // Exercise the second source overlap check independently: vs2 may occupy
    // the high end of the wider destination group as well.
    configure_full(m, 0);
    m.regs().v.csr.vl = 4;
    for (unsigned i = 0; i < 16; ++i)
        put(m.regs().v.reg, vd, i, 16, 0x1234);
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, vd + 1, i, 8, i + 1);
        put(m.regs().v.reg, vs1, i, 8, 2);
    }
    check(!execute(m, widening_addsub_inst(0x38, 2, vd, vs1, vd + 1)),
          "widening multiply permits legal high-end vd/vs2 overlap");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 3, 16), std::uint64_t{8},
                      "vd/vs2 overlap reads the original narrow source lane");

    const auto illegal_overlap = execute(
        m, widening_addsub_inst(0x38, 2, vd, vs1, vd));
    check(illegal_overlap && std::holds_alternative<cvm2::illegal_instruction>(*illegal_overlap),
          "widening multiply rejects low-end destination/source overlap");
    configure_full(m, 7u); // e8,mf2 -> e16,m1; fractional overlap is reserved.
    const auto fractional_overlap = execute(
        m, widening_addsub_inst(0x38, 2, vd, vs1, vd));
    check(fractional_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*fractional_overlap),
          "widening multiply rejects fractional-LMUL source/destination overlap");
    configure_full(m, 0);
    const auto masked_vd_zero = execute(
        m, widening_addsub_inst(0x38, 2, 0, vs1, vs2, false));
    check(masked_vd_zero &&
              std::holds_alternative<cvm2::illegal_instruction>(*masked_vd_zero),
          "masked widening multiply rejects destination v0");
    configure_full(m, (2u << 3) | 3u); // e32,m8 would widen to EMUL=16.
    const auto oversized = execute(m, widening_addsub_inst(0x38, 2, 0, vs1, vs2));
    check(oversized && std::holds_alternative<cvm2::illegal_instruction>(*oversized),
          "widening multiply rejects destination EMUL greater than eight");
    for (const unsigned invalid_funct3 : {0u, 4u}) {
        const auto bad_form = execute(
            m, widening_addsub_inst(0x38, invalid_funct3, vd, vs1, vs2));
        check(bad_form && std::holds_alternative<cvm2::illegal_instruction>(*bad_form),
              "widening multiply rejects invalid OPMVV/OPMVX forms");
    }
    vm_plain plain{0x4000};
    for (const auto op : operations) {
        for (const unsigned funct3 : {2u, 6u}) {
            const auto disabled = execute(
                plain, widening_addsub_inst(op.funct6, funct3, vd, vs1, vs2));
            check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
                  "widening multiply remains illegal when isa::v is disabled");
        }
    }
}

CVMT_CASE(vector_integer_widening_multiply_max_emul_overlap_boundaries) {
    vm64 m{0x4000};
    constexpr unsigned vd = 8, high_source = 12, other_source = 20;
    configure_full(m, (2u << 3) | 2u); // e32,m4 -> e64,m8.
    m.regs().v.csr.vl = 16;
    for (unsigned lane = 0; lane < 16; ++lane) {
        put(m.regs().v.reg, high_source, lane, 32, lane + 2u);
        put(m.regs().v.reg, other_source, lane, 32, lane + 3u);
    }

    check(!execute(m, widening_addsub_inst(0x38, 2, vd, other_source, high_source)),
          "vwmulu accepts high-end overlap at destination EMUL=m8");
    for (unsigned lane = 0; lane < 16; ++lane)
        cvm2test::check_eq(get(m.regs().v.reg, vd, lane, 64),
                          static_cast<std::uint64_t>(lane + 2u) * (lane + 3u),
                          "max-EMUL vwmulu overlap reads the original narrow source");

    m.regs().v.csr.vstart = 3;
    const auto registers_before = m.regs().v.reg;
    const auto illegal_low_overlap =
        execute(m, widening_addsub_inst(0x38, 2, vd, other_source, vd));
    check(illegal_low_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*illegal_low_overlap),
          "vwmulu rejects low-end overlap at destination EMUL=m8");
    check(m.regs().v.reg == registers_before && m.regs().v.csr.vstart == 3 &&
              m.regs().pc == code,
          "rejected max-EMUL vwmulu overlap preserves vector registers, vstart, and PC");
}
CVMT_CASE(vector_integer_widening_multiply_accumulate) {
    struct operation {
        unsigned funct6;
        bool signed_vs2;
        bool signed_rhs;
        bool has_vv;
    };
    constexpr std::array<operation, 4> operations{{
        {0x3C, false, false, true}, // vwmaccu
        {0x3D, true, true, true},   // vwmacc
        {0x3F, false, true, true},  // vwmaccsu
        {0x3E, true, false, false}  // vwmaccus.vx only
    }};
    constexpr unsigned vd = 8, vs1 = 12, vs2 = 16;
    vm64 m{0x4000};
    const auto sign_extend = [](std::uint64_t value, unsigned sew) {
        const std::uint64_t mask = mask_for(sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        value &= mask;
        return (value & sign) != 0 ? value | ~mask : value;
    };

    for (unsigned sew_code = 0; sew_code <= 2; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const unsigned wide_sew = sew * 2u;
        const std::uint64_t narrow_mask = mask_for(sew);
        const std::uint64_t wide_mask = mask_for(wide_sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        const std::array<std::uint64_t, 4> lhs{{sign - 1u, sign, narrow_mask, 3u}};
        const std::array<std::uint64_t, 4> rhs{{2u, narrow_mask, sign, 4u}};
        configure_full(m, sew_code << 3);
        m.regs().v.csr.vl = lhs.size();

        for (const auto op : operations) {
            const unsigned form_count = op.has_vv ? 2u : 1u;
            for (unsigned form_index = 0; form_index < form_count; ++form_index) {
                const unsigned scalar_form = op.has_vv ? form_index : 1u;
                for (unsigned i = 0; i < lhs.size(); ++i) {
                    put(m.regs().v.reg, vs2, i, sew, lhs[i]);
                    put(m.regs().v.reg, vs1, i, sew, rhs[i]);
                    put(m.regs().v.reg, vd, i, wide_sew, wide_mask - 3u * i);
                }
                const std::uint64_t scalar = narrow_mask;
                m.regs().x.st(1, scalar);
                const unsigned funct3 = scalar_form == 0 ? 2u : 6u;
                const unsigned operand = scalar_form == 0 ? vs1 : 1u;
                check(!execute(m, widening_addsub_inst(op.funct6, funct3, vd, operand, vs2)),
                      std::format("widening MAC funct6={} form={} SEW={}", op.funct6,
                                  scalar_form == 0 ? "vv" : "vx", sew));

                for (unsigned i = 0; i < lhs.size(); ++i) {
                    const std::uint64_t a_bits = lhs[i] & narrow_mask;
                    const std::uint64_t b_bits =
                        (scalar_form == 0 ? rhs[i] : scalar) & narrow_mask;
                    const std::uint64_t a = op.signed_vs2 ? sign_extend(a_bits, sew) : a_bits;
                    const std::uint64_t b = op.signed_rhs ? sign_extend(b_bits, sew) : b_bits;
                    const std::uint64_t accumulator = wide_mask - 3u * i;
                    const std::uint64_t expected = (accumulator + a * b) & wide_mask;
                    cvm2test::check_eq(
                        get(m.regs().v.reg, vd, i, wide_sew), expected,
                        std::format("widening MAC result funct6={} form={} SEW={} lane={}",
                                    op.funct6, scalar_form == 0 ? "vv" : "vx", sew, i));
                }
            }
        }
    }

    // vwmaccsu.vv signs vs1; vwmaccus.vx signs vs2. The opposite operand
    // remains unsigned in each case, and the old wide destination is included.
    configure_full(m, 0);
    m.regs().v.csr.vl = 1;
    put(m.regs().v.reg, vs2, 0, 8, 0xFF);
    put(m.regs().v.reg, vs1, 0, 8, 0x80);
    put(m.regs().v.reg, vd, 0, 16, 100);
    check(!execute(m, widening_addsub_inst(0x3F, 2, vd, vs1, vs2)),
          "vwmaccsu.vv executes unsigned-vs2 by signed-vs1");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 16), std::uint64_t{0x80E4},
                      "vwmaccsu adds full mixed-sign product to old accumulator");
    put(m.regs().v.reg, vs2, 0, 8, 0x80);
    put(m.regs().v.reg, vd, 0, 16, 100);
    m.regs().x.st(1, 0xFF);
    check(!execute(m, widening_addsub_inst(0x3E, 6, vd, 1, vs2)),
          "vwmaccus.vx executes signed-vs2 by unsigned scalar");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 16), std::uint64_t{0x80E4},
                      "vwmaccus adds full mixed-sign product to old accumulator");
    const auto reserved_vv = execute(m, widening_addsub_inst(0x3E, 2, vd, vs1, vs2));
    check(reserved_vv && std::holds_alternative<cvm2::illegal_instruction>(*reserved_vv),
          "vwmaccus.vv is reserved");

    // A widening MAC reads vd as a wide accumulator source. Narrow source
    // overlap would read the same register at two EEWs and is reserved.
    configure_full(m, 0);
    m.regs().v.csr.vl = 2;
    for (unsigned lane = 0; lane < 2; ++lane) {
        put(m.regs().v.reg, vd, lane, 16, 0x1234u + lane);
        put(m.regs().v.reg, vd + 1, lane, 8, 3u + lane);
        put(m.regs().v.reg, vs1, lane, 8, 2u + lane);
    }
    const auto before = m.regs().v.reg;
    const auto high_vs1 = execute(m, widening_addsub_inst(0x3C, 2, vd, vd + 1, vs1));
    check(high_vs1 && std::holds_alternative<cvm2::illegal_instruction>(*high_vs1) &&
              m.regs().v.reg == before,
          "widening MAC rejects a narrow vs1 overlapping the wide accumulator source");
    const auto high_vs2 = execute(m, widening_addsub_inst(0x3C, 2, vd, vs1, vd + 1));
    check(high_vs2 && std::holds_alternative<cvm2::illegal_instruction>(*high_vs2) &&
              m.regs().v.reg == before,
          "widening MAC rejects a narrow vs2 overlapping the wide accumulator source");
    const auto high_vx = execute(m, widening_addsub_inst(0x3C, 6, vd, 1, vd + 1));
    check(high_vx && std::holds_alternative<cvm2::illegal_instruction>(*high_vx) &&
              m.regs().v.reg == before,
          "widening MAC rejects a narrow vector source overlapping the accumulator in vx form");

    // At e8,mf2 the wide accumulator has EMUL=m1. Even though both groups
    // occupy one physical register, vd/vs2 overlap reads that register at
    // EEW=16 and EEW=8 and must remain reserved.
    configure_full(m, 7); // e8,mf2 -> widening accumulator EMUL=m1.
    m.regs().v.csr.vl = 2;
    const auto fractional_before = m.regs().v.reg;
    const auto fractional_overlap =
        execute(m, widening_addsub_inst(0x3C, 2, vd, vs1, vd));
    check(fractional_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*fractional_overlap) &&
              m.regs().v.reg == fractional_before,
          "e8,mf2 vwmaccu rejects vd=vs2 cross-EEW overlap without changing vector state");

    configure_full(m, 0);
    m.regs().v.csr.vl = 1;
    m.regs().v.reg[0][0] = 0; // The only active range is fully masked off.
    const auto vs1_v0 = execute(m, widening_addsub_inst(0x3C, 2, vd, 0, vs2, false));
    const auto vs2_v0 = execute(m, widening_addsub_inst(0x3C, 2, vd, vs1, 0, false));
    check(vs1_v0 && std::holds_alternative<cvm2::illegal_instruction>(*vs1_v0) &&
              vs2_v0 && std::holds_alternative<cvm2::illegal_instruction>(*vs2_v0),
          "masked widening MAC rejects v0 as either data source even when every lane is inactive");

    vm_plain plain{0x4000};
    for (const auto op : operations) {
        for (const unsigned funct3 : {2u, 6u}) {
            const auto disabled = execute(
                plain, widening_addsub_inst(op.funct6, funct3, vd, vs1, vs2));
            check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
                  "widening MAC remains illegal when isa::v is disabled");
        }
    }
}

CVMT_CASE(vector_integer_widening_mac_rejects_mixed_eew_accumulator_overlap) {
    constexpr unsigned vd = 8, source = 9;
    vm64 m{0x4000};
    configure_full(m, 0); // SEW=8, LMUL=1; widening accumulator group is LMUL=2.
    m.regs().v.csr.vl = 4;
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(m.regs().v.reg, vd, lane, 16, 0x3100u + 17u * lane);
        put(m.regs().v.reg, source, lane, 8, 0x80u + lane);
    }
    const auto before = m.regs().v.reg;
    for (const unsigned funct6 : {0x3Cu, 0x3Du, 0x3Fu}) {
        const auto trap = execute(m, widening_addsub_inst(funct6, 2, vd, source, source));
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
                  m.regs().v.reg == before,
              std::format("widening MAC funct6={} rejects narrow sources overlapping its accumulator", funct6));
    }
}

CVMT_CASE(vector_integer_vwmaccus_vx_rejects_mixed_eew_accumulator_overlap) {
    constexpr unsigned vd = 8, vs2 = 9;
    vm64 m{0x4000};
    configure_full(m, 0); // e8,m1; vs2 overlaps the e16,m2 accumulator group.
    m.regs().v.csr.vl = 4;
    m.regs().x.st(1, 0xFF);
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(m.regs().v.reg, vd, lane, 16, 0x1200u + lane);
        put(m.regs().v.reg, vs2, lane, 8, 0x80u + lane);
    }
    const auto before = m.regs().v.reg;
    const auto trap = execute(m, widening_addsub_inst(0x3E, 6, vd, 1, vs2));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
              m.regs().v.reg == before,
          "vwmaccus.vx rejects a narrow source overlapping its wide accumulator source");
}

CVMT_CASE(vector_integer_narrowing_clip_rounding_and_saturation) {
    struct operation { unsigned funct6; bool is_unsigned; };
    constexpr std::array<operation, 2> operations{{{0x2E, true}, {0x2F, false}}};
    constexpr unsigned vd = 8, shift_vector = 12, wide_source = 16;
    vm64 m{0x4000};

    const auto reference = [](std::uint64_t raw, unsigned sew, unsigned shift,
                              unsigned vxrm, bool is_unsigned) {
        const unsigned wide_sew = sew * 2u;
        const std::uint64_t wide_mask = mask_for(wide_sew);
        const std::uint64_t dest_mask = mask_for(sew);
        raw &= wide_mask;
        bool increment = false;
        if (shift != 0) {
            const bool guard = ((raw >> (shift - 1u)) & 1u) != 0;
            const std::uint64_t discarded_mask = (std::uint64_t{1} << shift) - 1u;
            const bool discarded = (raw & discarded_mask) != 0;
            const bool lower = shift > 1u &&
                (raw & ((std::uint64_t{1} << (shift - 1u)) - 1u)) != 0;
            std::uint64_t quotient_bits = raw >> shift;
            if (!is_unsigned && ((raw >> (wide_sew - 1u)) & 1u) != 0)
                quotient_bits |= wide_mask ^ (wide_mask >> shift);
            const bool lsb = (quotient_bits & 1u) != 0;
            switch (vxrm) {
                case 0: increment = guard; break;
                case 1: increment = guard && (lower || lsb); break;
                case 2: increment = false; break;
                default: increment = !lsb && discarded; break;
            }
        }
        bool saturated = false;
        std::uint64_t result = 0;
        if (is_unsigned) {
            const std::uint64_t rounded = (raw >> shift) + (increment ? 1u : 0u);
            saturated = rounded > dest_mask;
            result = saturated ? dest_mask : rounded;
        } else {
            const std::uint64_t sign = std::uint64_t{1} << (wide_sew - 1u);
            std::uint64_t extended_raw = raw;
            if ((raw & sign) != 0)
                extended_raw |= ~wide_mask;
            const std::int64_t signed_raw = std::bit_cast<std::int64_t>(extended_raw);
            std::int64_t rounded = shift == 0 ? signed_raw : (signed_raw >> shift);
            rounded += increment ? 1 : 0;
            const std::int64_t min_value = -(std::int64_t{1} << (sew - 1u));
            const std::int64_t max_value = (std::int64_t{1} << (sew - 1u)) - 1;
            saturated = rounded < min_value || rounded > max_value;
            if (rounded < min_value) rounded = min_value;
            if (rounded > max_value) rounded = max_value;
            result = static_cast<std::uint64_t>(rounded) & dest_mask;
        }
        return std::pair{result, saturated};
    };

    for (unsigned sew_code = 0; sew_code <= 2; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const unsigned wide_sew = sew * 2u;
        const std::uint64_t wide_mask = mask_for(wide_sew);
        const std::uint64_t wide_sign = std::uint64_t{1} << (wide_sew - 1u);
        const std::array<std::uint64_t, 4> values{{wide_sign - 1u, wide_sign, wide_mask, 5u}};
        configure_full(m, sew_code << 3);
        m.regs().v.csr.vl = values.size();

        for (const auto op : operations) {
            for (unsigned form = 0; form < 3; ++form) {
                const unsigned funct3 = form == 0 ? 0u : form == 1 ? 4u : 3u;
                const unsigned shift_operand = form == 0 ? shift_vector : form == 1 ? 1u : 1u;
                const std::uint64_t scalar_shift = wide_sew + 1u;
                m.regs().x.st(1, scalar_shift);
                for (unsigned vxrm = 0; vxrm < 4; ++vxrm) {
                    m.regs().v.csr.vxrm = static_cast<std::uint8_t>(vxrm);
                    m.regs().v.csr.vxsat = 0;
                    for (unsigned i = 0; i < values.size(); ++i) {
                        put(m.regs().v.reg, wide_source, i, wide_sew, values[i]);
                        put(m.regs().v.reg, shift_vector, i, sew,
                            i == 0 ? 0u : static_cast<std::uint64_t>(wide_sew + 1u));
                    }
                    const unsigned immediate_shift = 1u;
                    const unsigned operand = form == 2 ? immediate_shift : shift_operand;
                    check(!execute(m, widening_addsub_inst(
                                        op.funct6, funct3, vd, operand, wide_source)),
                          std::format("vnclip funct6={} form={} vxrm={} SEW={}", op.funct6,
                                      form == 0 ? "wv" : form == 1 ? "wx" : "wi", vxrm, sew));
                    bool expected_vxsat = false;
                    for (unsigned i = 0; i < values.size(); ++i) {
                        const unsigned shift = form == 0
                            ? static_cast<unsigned>((i == 0 ? 0u : wide_sew + 1u) & (wide_sew - 1u))
                            : static_cast<unsigned>((form == 1 ? scalar_shift : immediate_shift) &
                                                    (wide_sew - 1u));
                        const auto [expected, saturated] =
                            reference(values[i], sew, shift, vxrm, op.is_unsigned);
                        expected_vxsat = expected_vxsat || saturated;
                        cvm2test::check_eq(get(m.regs().v.reg, vd, i, sew), expected,
                                          std::format("vnclip result funct6={} form={} vxrm={} SEW={} lane={}",
                                                      op.funct6, form, vxrm, sew, i));
                    }
                    cvm2test::check_eq(m.regs().v.csr.vxsat,
                                      static_cast<std::uint8_t>(expected_vxsat),
                                      "vnclip accumulates saturation from active lanes");
                }
            }
        }
    }

    // Exact halfway cases distinguish all four vxrm modes, including negative values.
    configure_full(m, 0);
    m.regs().v.csr.vl = 1;
    put(m.regs().v.reg, wide_source, 0, 16, 5);
    for (unsigned mode = 0; mode < 4; ++mode) {
        m.regs().v.csr.vxrm = static_cast<std::uint8_t>(mode);
        check(!execute(m, widening_addsub_inst(0x2E, 3, vd, 1, wide_source)),
              "vnclipu.wi executes a positive halfway rounding case");
        const std::array<std::uint64_t, 4> expected{{3, 2, 2, 3}};
        cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 8), expected[mode],
                          "vnclipu halfway result follows vxrm");
    }
    put(m.regs().v.reg, wide_source, 0, 16, 0xFFFB); // -5
    for (unsigned mode = 0; mode < 4; ++mode) {
        m.regs().v.csr.vxrm = static_cast<std::uint8_t>(mode);
        check(!execute(m, widening_addsub_inst(0x2F, 3, vd, 1, wide_source)),
              "vnclip.wi executes a negative halfway rounding case");
        const std::array<std::uint64_t, 4> expected{{0xFE, 0xFE, 0xFD, 0xFD}};
        cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 8), expected[mode],
                          "vnclip negative halfway result follows vxrm");
    }

    // vstart and mask suppress both destination writes and vxsat updates.
    configure_full(m, 0);
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b1010, 0};
    m.regs().v.csr.vxsat = 0;
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, vd, i, 8, 0x55);
        put(m.regs().v.reg, wide_source, i, 16, i == 2 ? 0xFFFF : i + 0x10);
    }
    check(!execute(m, widening_addsub_inst(0x2E, 3, vd, 0, wide_source, false)),
          "masked vnclipu.wi resumes from vstart");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 8), std::uint64_t{0x55},
                      "vnclip preserves prestart destination lane");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 2, 8), std::uint64_t{0x55},
                      "masked overflowing vnclip lane remains undisturbed");
    check(m.regs().v.csr.vxsat == 0,
          "masked overflowing lane does not set vxsat");
    m.regs().v.csr.vxsat = 1;
    m.regs().v.csr.vstart = 1;
    check(!execute(m, widening_addsub_inst(0x2E, 3, vd, 0, wide_source, false)),
          "non-saturating masked vnclipu.wi executes with vxsat already set");
    check(m.regs().v.csr.vxsat == 1,
          "vnclip preserves a previously set vxsat flag");
    check(m.regs().v.csr.vstart == 0, "vnclip clears vstart after completion");

    // Narrowing overlap is legal only when source and destination start alike.
    configure_full(m, 0);
    m.regs().v.csr.vl = 4;
    m.regs().v.reg[0] = {0b0011, 0};
    for (unsigned i = 0; i < 16; ++i)
        put(m.regs().v.reg, vd, i, 8, 0x44);
    for (unsigned i = 0; i < 16; ++i)
        put(m.regs().v.reg, vd, i, 16, i + 0x100);
    check(!execute(m, widening_addsub_inst(0x2E, 3, vd, 0, vd, false)),
          "vnclipu.wi permits same-base source/destination overlap");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 8), std::uint64_t{0xFF},
                      "vnclip overlap reads original wide source");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 2, 8), std::uint64_t{0xFF},
                      "vnclip overlap forces masked lanes agnostic");
    for (unsigned i = 4; i < 16; ++i)
        check(get(m.regs().v.reg, vd, i, 8) == 0xFF,
              "vnclip overlap forces tail lanes agnostic");
    const auto partial_overlap = execute(
        m, widening_addsub_inst(0x2E, 3, vd + 1, 0, vd));
    check(partial_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*partial_overlap),
          "vnclip rejects partial wide-source overlap");
    const auto invalid_vv_zero = execute(
        m, widening_addsub_inst(0x2E, 0, vd, 0, vd, false));
    check(invalid_vv_zero &&
              std::holds_alternative<cvm2::illegal_instruction>(*invalid_vv_zero),
          "vnclip rejects v0 shift source when masked");
    const auto invalid_wide_v0 = execute(
        m, widening_addsub_inst(0x2E, 3, vd, 0, 0, false));
    check(invalid_wide_v0 &&
              std::holds_alternative<cvm2::illegal_instruction>(*invalid_wide_v0),
          "vnclip rejects v0 wide source when masked");
    const auto conflicting_sources = execute(
        m, widening_addsub_inst(0x2E, 0, vd, vd, vd));
    check(conflicting_sources &&
              std::holds_alternative<cvm2::illegal_instruction>(*conflicting_sources),
          "vnclip.wv rejects overlapping sources read at different EEWs");

    vm_plain plain{0x4000};
    for (const auto op : operations) {
        for (const unsigned funct3 : {0u, 3u, 4u}) {
            const auto disabled = execute(
                plain, widening_addsub_inst(op.funct6, funct3, vd, 1, wide_source));
            check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
                  "vnclip remains illegal when isa::v is disabled");
        }
    }
}

CVMT_CASE(vector_integer_narrowing_clip_fractional_lmul_same_base_overlap) {
    vm64 m{0x4000};
    constexpr unsigned vd = 8;
    configure_full(m, 7u); // e8,mf2; wide source EMUL is m1.
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().v.reg[0] = {0b01, 0}; // lane 0 active; lane 1 masked.
    put(m.regs().v.reg, vd, 0, 16, 0x0034);
    put(m.regs().v.reg, vd, 1, 16, 0x0078);
    check(!execute(m, widening_addsub_inst(0x2E, 3, vd, 0, vd, false)),
          "vnclipu.wi permits same-base overlap at fractional LMUL");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 8), std::uint64_t{0x34},
                      "fractional-LMUL clip overlap reads the original wide source");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 1, 8), std::uint64_t{0xFF},
                      "fractional-LMUL overlap makes masked destination agnostic");
    for (unsigned lane = 2; lane < 8; ++lane)
        cvm2test::check_eq(get(m.regs().v.reg, vd, lane, 8), std::uint64_t{0xFF},
                          "fractional-LMUL overlap makes tail destination agnostic");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "fractional-LMUL clip overlap clears vstart");
}
CVMT_CASE(vector_integer_narrowing_clip_wv_same_base_overlap) {
    vm64 m{0x4000};
    constexpr unsigned vd_vs2 = 8, shift_vector = 12;
    configure_full(m, 0); // e8,m1; the wide source has EMUL=m2.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().v.reg[0] = {0b0101, 0}; // lanes 0 and 2 active.
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(m.regs().v.reg, vd_vs2, lane, 16,
            lane == 0 ? 0x0034 : lane == 1 ? 0x0056 : lane == 2 ? 0x0078 : 0x009A);
        put(m.regs().v.reg, shift_vector, lane, 8, 0);
    }

    check(!execute(m, widening_addsub_inst(0x2E, 0, vd_vs2, shift_vector, vd_vs2, false)),
          "vnclipu.wv permits same-base destination and wide-source overlap");
    cvm2test::check_eq(get(m.regs().v.reg, vd_vs2, 0, 8), std::uint64_t{0x34},
                      "vnclipu.wv overlap reads original active wide source lane 0");
    cvm2test::check_eq(get(m.regs().v.reg, vd_vs2, 2, 8), std::uint64_t{0x78},
                      "vnclipu.wv overlap reads original active wide source lane 2");
    cvm2test::check_eq(get(m.regs().v.reg, vd_vs2, 1, 8), std::uint64_t{0xFF},
                      "vnclipu.wv overlap forces masked destination agnostic");
    for (unsigned lane = 3; lane < 16; ++lane)
        check(get(m.regs().v.reg, vd_vs2, lane, 8) == 0xFF,
              "vnclipu.wv overlap forces tail destination agnostic");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "vnclipu.wv overlap clears vstart");
}

CVMT_CASE(vector_integer_narrowing_clip_wv_multi_register_low_overlap) {
    vm64 m{0x4000};
    constexpr unsigned vd_vs2 = 8, shift_vector = 12;
    configure_full(m, 1u); // e8,m2; destination EMUL=m2, wide source EMUL=m4.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().v.reg[0] = {0b0101, 0}; // lanes 0 and 2 active.
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(m.regs().v.reg, vd_vs2, lane, 16,
            lane == 0 ? 0x0034 : lane == 1 ? 0x0056 : lane == 2 ? 0x0078 : 0x009A);
        put(m.regs().v.reg, shift_vector, lane, 8, 0);
    }

    check(!execute(m, widening_addsub_inst(0x2E, 0, vd_vs2, shift_vector, vd_vs2, false)),
          "vnclipu.wv permits low-end overlap with an m4 wide source group");
    cvm2test::check_eq(get(m.regs().v.reg, vd_vs2, 0, 8), std::uint64_t{0x34},
                      "m4 clip overlap reads original wide source lane 0");
    cvm2test::check_eq(get(m.regs().v.reg, vd_vs2, 2, 8), std::uint64_t{0x78},
                      "m4 clip overlap reads original wide source lane 2");
    cvm2test::check_eq(get(m.regs().v.reg, vd_vs2, 1, 8), std::uint64_t{0xFF},
                      "m4 clip overlap applies masked agnostic policy");
    for (unsigned lane = 3; lane < 32; ++lane)
        cvm2test::check_eq(get(m.regs().v.reg, vd_vs2, lane, 8), std::uint64_t{0xFF},
                          "m4 clip overlap applies tail agnostic policy");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "m4 clip overlap clears vstart");
}

CVMT_CASE(vector_integer_narrowing_wide_source_emul_boundaries) {
    vm64 m{0x4000};
    constexpr unsigned vd = 8;
    struct operation { unsigned funct6; unsigned funct3; unsigned operand; };
    constexpr std::array<operation, 4> ops{{
        {0x2C, 3, 1}, // vnsrl.wi
        {0x2D, 3, 1}, // vnsra.wi
        {0x2E, 3, 1}, // vnclipu.wi
        {0x2F, 3, 1}, // vnclip.wi
    }};

    configure_full(m, (2u << 3) | 3u); // e32,m8 makes wide-source EMUL=16.
    for (const auto op : ops) {
        const auto trap = execute(m, shift_inst(op.funct6, op.funct3, vd,
                                                 op.operand, 0));
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              "narrowing operation rejects wide-source EMUL greater than eight");
    }

    configure_full(m, 2u); // e8,m4 makes wide-source EMUL=8.
    for (const auto op : ops) {
        const auto misaligned = execute(m, shift_inst(op.funct6, op.funct3, vd,
                                                       op.operand, 12));
        check(misaligned && std::holds_alternative<cvm2::illegal_instruction>(*misaligned),
              "narrowing operation rejects misaligned wide-source EMUL=8");
        check(!execute(m, shift_inst(op.funct6, op.funct3, vd, op.operand, 16)),
              "narrowing operation accepts aligned wide-source EMUL=8");
    }
}

CVMT_CASE(vector_integer_zvkt_narrowing_shift_boundaries) {
    constexpr std::array<unsigned, 2> funct6s{{0x2C, 0x2D}};
    constexpr unsigned vd = 8, shift_vector = 12, wide_source = 16;
    vm64_zvkt m{0x4000};

    for (unsigned sew_code = 0; sew_code < 3; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const unsigned wide_sew = sew * 2u;
        const unsigned lmul = sew_code == 2 ? 1u : 0u;
        const std::uint64_t wide_mask = mask_for(wide_sew);
        const std::uint64_t dest_mask = mask_for(sew);
        const std::uint64_t sign = std::uint64_t{1} << (wide_sew - 1u);
        const std::array<std::uint64_t, 5> amounts{{0, 1, wide_sew - 1u,
                                                    wide_sew, wide_sew + 1u}};
        const std::array<std::uint64_t, 5> values{{0, 1, sign - 1u, sign, wide_mask}};

        for (unsigned op = 0; op < funct6s.size(); ++op) {
            for (unsigned form = 0; form < 3; ++form) {
                for (std::uint64_t raw_amount : amounts) {
                    if (form == 2 && raw_amount > 31u) continue;
                    const unsigned funct3 = form == 0 ? 0u : form == 1 ? 4u : 3u;
                    const unsigned operand = form == 0 ? shift_vector : form == 1 ? 1u :
                                             static_cast<unsigned>(raw_amount);
                    configure_full(m, (sew_code << 3) | lmul);
                    m.regs().v.csr.vl = 1;
                    if (form == 1) m.regs().x.st(1, raw_amount);
                    const unsigned amount = static_cast<unsigned>(raw_amount & (wide_sew - 1u));

                    for (std::uint64_t raw_value : values) {
                        const std::uint64_t value = raw_value & wide_mask;
                        put(m.regs().v.reg, wide_source, 0, wide_sew, value);
                        if (form == 0)
                            put(m.regs().v.reg, shift_vector, 0, sew, raw_amount);
                        check(!execute(m, shift_inst(funct6s[op], funct3, vd, operand, wide_source)),
                              std::format("Zvkt narrowing shift executes op={} form={} SEW={} amount={}",
                                          op, form, sew, raw_amount));
                        std::uint64_t expected = value >> amount;
                        if (op == 1 && (value & sign) != 0)
                            expected |= wide_mask ^ (wide_mask >> amount);
                        cvm2test::check_eq(get(m.regs().v.reg, vd, 0, sew), expected & dest_mask,
                            std::format("Zvkt narrowing shift result op={} form={} SEW={} amount={} value={}",
                                        op, form, sew, raw_amount, value));
                    }
                }
            }
        }
    }
}

CVMT_CASE(vector_integer_narrowing_shift_forms_and_overlap) {
    struct operation { unsigned funct6; bool arithmetic; };
    constexpr std::array<operation, 2> operations{{{0x2C, false}, {0x2D, true}}};
    constexpr unsigned vd = 8, shift_vector = 12, wide_source = 16;
    vm64 m{0x4000};
    for (unsigned sew_code = 0; sew_code <= 2; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const unsigned wide_sew = sew * 2u;
        const std::uint64_t wide_sign = std::uint64_t{1} << (wide_sew - 1u);
        const std::uint64_t wide_mask = mask_for(wide_sew);
        const std::array<std::uint64_t, 4> values{{wide_sign - 1u, wide_sign,
                                                   wide_mask, 0x12345u & wide_mask}};
        configure_full(m, sew_code << 3);
        m.regs().v.csr.vl = values.size();
        for (const auto op : operations) {
            for (unsigned form = 0; form < 3; ++form) {
                for (unsigned i = 0; i < values.size(); ++i) {
                    put(m.regs().v.reg, wide_source, i, wide_sew, values[i]);
                    put(m.regs().v.reg, shift_vector, i, sew, i == 0 ? 0 : wide_sew + 1u);
                }
                m.regs().x.st(1, wide_sew + 1u);
                const unsigned funct3 = form == 0 ? 0u : form == 1 ? 4u : 3u;
                const unsigned operand = form == 2 ? 1u : form == 0 ? shift_vector : 1u;
                check(!execute(m, widening_addsub_inst(op.funct6, funct3, vd, operand, wide_source)),
                      std::format("narrowing shift funct6={} form={} SEW={}", op.funct6,
                                  form == 0 ? "wv" : form == 1 ? "wx" : "wi", sew));
                for (unsigned i = 0; i < values.size(); ++i) {
                    const unsigned shift = form == 0
                        ? static_cast<unsigned>((i == 0 ? 0u : wide_sew + 1u) & (wide_sew - 1u))
                        : static_cast<unsigned>((form == 1 ? wide_sew + 1u : 1u) &
                                                (wide_sew - 1u));
                    std::uint64_t expected = values[i] >> shift;
                    if (op.arithmetic && ((values[i] >> (wide_sew - 1u)) & 1u) != 0)
                        expected |= wide_mask ^ (wide_mask >> shift);
                    cvm2test::check_eq(get(m.regs().v.reg, vd, i, sew), expected & mask_for(sew),
                                      std::format("narrowing shift result funct6={} form={} SEW={} lane={}",
                                                  op.funct6, form, sew, i));
                }
            }
        }
    }

    configure_full(m, 0);
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0011, 0};
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, vd, i, 8, 0x55);
        put(m.regs().v.reg, wide_source, i, 16, i == 1 ? 0xFFFF : 0x1234);
    }
    check(!execute(m, widening_addsub_inst(0x2D, 3, vd, 0x1F, wide_source, false)),
          "masked vnsra.wi executes from vstart");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 8), std::uint64_t{0x55},
                      "narrowing shift preserves prestart lane");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 1, 8), std::uint64_t{0xFF},
                      "narrowing shift applies arithmetic sign fill");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 2, 8), std::uint64_t{0x55},
                      "narrowing shift preserves masked lane under vma=0");
    check(m.regs().v.csr.vstart == 0, "narrowing shift clears vstart on completion");

    // vd and vs2 may overlap only at the same base; that overlap forces tail
    // and masked lanes agnostic even with undisturbed policy bits.
    configure_full(m, 0);
    m.regs().v.csr.vl = 4;
    m.regs().v.reg[0] = {0b0011, 0};
    for (unsigned i = 0; i < 16; ++i)
        put(m.regs().v.reg, vd, i, 16, 0x0180);
    check(!execute(m, widening_addsub_inst(0x2C, 3, vd, 0, vd, false)),
          "vnsrl.wi permits same-base narrowing overlap");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 8), std::uint64_t{0x80},
                      "narrowing shift overlap snapshots wide source");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 2, 8), std::uint64_t{0xFF},
                      "narrowing shift overlap forces masked lane agnostic");
    for (unsigned i = 4; i < 16; ++i)
        check(get(m.regs().v.reg, vd, i, 8) == 0xFF,
              "narrowing shift overlap forces tail agnostic");
    const auto partial_overlap = execute(m, widening_addsub_inst(0x2C, 3, vd + 1, 0, vd));
    check(partial_overlap && std::holds_alternative<cvm2::illegal_instruction>(*partial_overlap),
          "narrowing shift rejects partial overlap");
    const auto conflicting_sources = execute(m, widening_addsub_inst(0x2C, 0, vd, vd, vd));
    check(conflicting_sources &&
              std::holds_alternative<cvm2::illegal_instruction>(*conflicting_sources),
          "narrowing shift rejects mixed-EEW source overlap");

    vm_plain plain{0x4000};
    for (const auto op : operations) {
        for (const unsigned funct3 : {2u, 3u, 6u}) {
            const auto disabled = execute(
                plain, widening_addsub_inst(op.funct6, funct3, vd, 1, wide_source));
            check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
                  "narrowing shifts remain illegal when isa::v is disabled");
        }
    }
}

CVMT_CASE(vector_integer_narrowing_shift_fractional_lmul_same_base_overlap) {
    vm64 m{0x4000};
    configure_full(m, 7u); // e8,mf2; wide EEW=16 gives EMUL=m1.
    m.regs().v.csr.vl = 1;
    put(m.regs().v.reg, 8, 0, 16, 0x0134);

    check(!execute(m, widening_addsub_inst(0x2C, 3, 8, 0, 8)),
          "vnsrl.wi permits same-base overlap at fractional LMUL");
    check(get(m.regs().v.reg, 8, 0, 8) == 0x34,
          "fractional-LMUL narrowing shift reads the wide source before writeback");
}

CVMT_CASE(vector_integer_narrowing_wv_overlap_mask_vstart_and_agnostic) {
    constexpr unsigned vd = 8, shift_vector = 12;
    vm64 m{0x4000};
    configure_full(m, 0); // e8,m1 with undisturbed vma/vta.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b100, 0}; // lane 1 masked, lane 2 active.
    for (unsigned lane = 0; lane < 8; ++lane)
        put(m.regs().v.reg, vd, lane, 16, 0x1234);
    put(m.regs().v.reg, vd, 0, 16, 0x1234);
    put(m.regs().v.reg, vd, 1, 16, 0x5678);
    put(m.regs().v.reg, vd, 2, 16, 0x12AB);
    put(m.regs().v.reg, shift_vector, 2, 8, 4);
    const std::uint64_t prestart = get(m.regs().v.reg, vd, 0, 8);
    const std::uint64_t masked_old = get(m.regs().v.reg, vd, 1, 8);
    std::array<std::uint64_t, 8> tail_old{};
    for (unsigned lane = 3; lane < tail_old.size(); ++lane)
        tail_old[lane] = get(m.regs().v.reg, vd, lane, 8);
    const auto inst = widening_addsub_inst(0x2C, 0, vd, shift_vector, vd, false);

    check(!execute(m, inst),
          "vnsrl.wv accepts legal same-base narrow destination and wide source overlap");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 8), prestart,
                      "vnsrl.wv overlap preserves the prestart destination lane");
    const auto masked = get(m.regs().v.reg, vd, 1, 8);
    check(masked == masked_old || masked == 0xFF,
          "vnsrl.wv overlap permits the masked lane's agnostic old or all-one value");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 2, 8), std::uint64_t{0x2A},
                      "vnsrl.wv overlap reads the original wide source at the active lane");
    for (unsigned lane = 3; lane < tail_old.size(); ++lane) {
        const auto tail = get(m.regs().v.reg, vd, lane, 8);
        check(tail == tail_old[lane] || tail == 0xFF,
              "vnsrl.wv overlap permits old or all-one tail data");
    }
    check(m.regs().v.csr.vstart == 0,
          "vnsrl.wv overlap clears vstart after masked restart completion");
}

CVMT_CASE(vector_integer_narrowing_wv_rejects_partial_mixed_eew_source_overlap) {
    struct operation {
        unsigned funct6;
        const char* name;
    };
    constexpr std::array<operation, 2> operations{{
        {0x2C, "vnsrl.wv"},
        {0x2E, "vnclipu.wv"},
    }};

    vm64 m{0x4000};
    constexpr unsigned vd = 8, wide_source = 16;
    configure_full(m, 1u); // e8,m2: wide source is EEW16/EMUL=m4.
    for (const auto& op : operations) {
        m.regs().v.reg = {};
        m.regs().v.csr.vl = 1;
        m.regs().v.csr.vstart = 5;
        put(m.regs().v.reg, vd, 0, 8, 0xA5);
        put(m.regs().v.reg, wide_source, 0, 16, 0x0340);
        put(m.regs().v.reg, 18, 0, 8, 4); // v18-v19 overlap wide v16-v19.
        const auto before = m.regs().v.reg;
        const auto overlap = execute(
            m, widening_addsub_inst(op.funct6, 0, vd, 18, wide_source));
        check(overlap && std::holds_alternative<cvm2::illegal_instruction>(*overlap),
              std::format("{} rejects partial overlap between narrow and wide source groups", op.name));
        check(m.regs().v.reg == before && m.regs().v.csr.vstart == 5 && m.regs().pc == code,
              std::format("{} partial source overlap traps without changing vector state", op.name));

        put(m.regs().v.reg, 20, 0, 8, 4); // v20-v21 are disjoint from v16-v19.
        m.regs().v.csr.vstart = 0;
        check(!execute(m, widening_addsub_inst(op.funct6, 0, vd, 20, wide_source)),
              std::format("{} accepts disjoint mixed-EEW source groups", op.name));
        cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 8), std::uint64_t{0x34},
                          std::format("{} computes from disjoint source groups", op.name));
    }
}

CVMT_CASE(vector_integer_narrowing_overlap_at_v0_depends_on_vm) {
    vm64 m{0x4000};
    configure_full(m, 0); // SEW=8, LMUL=1.
    m.regs().v.csr.vl = 2;
    put(m.regs().v.reg, 0, 0, 16, 0x0180);
    put(m.regs().v.reg, 0, 1, 16, 0x02C0);

    check(!execute(m, widening_addsub_inst(0x2C, 3, 0, 0, 0, true)),
          "unmasked vnsrl permits vd=vs2=v0 narrowing overlap");
    cvm2test::check_eq(get(m.regs().v.reg, 0, 0, 8), std::uint64_t{0x80},
                      "v0 narrowing overlap preserves the first wide source result");
    cvm2test::check_eq(get(m.regs().v.reg, 0, 1, 8), std::uint64_t{0xC0},
                      "v0 narrowing overlap preserves the second wide source result");

    for (unsigned lane = 2; lane < 16; ++lane) {
        const std::uint64_t old_value = (lane & 1u) == 0 ? 0x80u : 0x01u;
        const std::uint64_t result = get(m.regs().v.reg, 0, lane, 8);
        check(result == old_value || result == 0xFFu,
              "v0 narrowing overlap makes tail agnostic while permitting old or all-one data");
    }

    const auto masked = execute(m, widening_addsub_inst(0x2C, 3, 0, 0, 0, false));
    check(masked && std::holds_alternative<cvm2::illegal_instruction>(*masked),
          "masked vnsrl rejects vd=vs2=v0 because v0 also supplies the mask");
}
CVMT_CASE(vector_integer_saturating_add_sub_and_vxsat) {
    struct operation { unsigned funct6; bool signed_op; bool subtract; bool has_vi; };
    constexpr std::array<operation, 4> operations{{
        {0x20, false, false, true}, {0x21, true, false, true},
        {0x22, false, true, false}, {0x23, true, true, false}
    }};
    constexpr unsigned vd = 8, vs1 = 12, vs2 = 16;
    vm64 m{0x4000};

    for (const unsigned sew_code : {0u, 1u, 2u, 3u}) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t mask = mask_for(sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        const std::array<std::uint64_t, 4> lhs{{mask, 0, sign - 1u, sign}};
        const std::array<std::uint64_t, 4> rhs{{1, 1, 1, 1}};
        configure_full(m, (sew_code << 3) | (1u << 6) | (1u << 7)); // vma=vta=1
        m.regs().v.csr.vl = lhs.size();
        for (unsigned i = 0; i < lhs.size(); ++i) {
            put(m.regs().v.reg, vs2, i, sew, lhs[i]);
            put(m.regs().v.reg, vs1, i, sew, rhs[i]);
        }

        for (const auto op : operations) {
            const unsigned forms = op.has_vi ? 3u : 2u;
            for (unsigned form = 0; form < forms; ++form) {
                const unsigned funct3 = form == 0 ? 2u : form == 1 ? 6u : 3u;
                const unsigned operand = form == 0 ? vs1 : form == 1 ? 1u : 1u;
                m.regs().x.st(1, 1);
                m.regs().v.csr.vxsat = 0;
                check(!execute(m, widening_addsub_inst(op.funct6, funct3, vd, operand, vs2)),
                      std::format("saturating funct6={} form={} SEW={}", op.funct6, form, sew));
                const unsigned lanes = static_cast<unsigned>(lhs.size());
                bool saturated = false;
                for (unsigned i = 0; i < lanes; ++i) {
                    const std::uint64_t a = lhs[i] & mask;
                    const std::uint64_t b = form == 2 ? 1u : rhs[i];
                    std::uint64_t expected = 0;
                    bool lane_saturated = false;
                    if (!op.signed_op) {
                        if (!op.subtract) {
                            const std::uint64_t sum = a + b;
                            lane_saturated = sew == 64 ? sum < a : sum > mask;
                            expected = lane_saturated ? mask : sum & mask;
                        } else {
                            lane_saturated = a < b;
                            expected = lane_saturated ? 0 : a - b;
                        }
                    } else {
                        const std::uint64_t raw = op.subtract ? (a - b) & mask : (a + b) & mask;
                        lane_saturated = op.subtract
                            ? (((a ^ b) & (a ^ raw) & sign) != 0)
                            : (((~(a ^ b)) & (a ^ raw) & sign) != 0);
                        expected = lane_saturated
                            ? ((a & sign) != 0 ? sign : sign - 1u) : raw;
                    }
                    saturated = saturated || lane_saturated;
                    cvm2test::check_eq(get(m.regs().v.reg, vd, i, sew), expected,
                                      std::format("saturating result funct6={} form={} lane={}",
                                                  op.funct6, form, i));
                }
                cvm2test::check_eq(m.regs().v.csr.vxsat,
                                  static_cast<std::uint8_t>(saturated),
                                  std::format("saturating vxsat funct6={} form={} SEW={}",
                                              op.funct6, form, sew));
            }
        }
    }

    // Sticky vxsat and masked/prestart lanes.
    configure_full(m, 0);
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b1011, 0};
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, vs2, i, 8, i == 0 || i == 2 ? 0xFF : 1);
        put(m.regs().v.reg, vs1, i, 8, 1);
        put(m.regs().v.reg, vd, i, 8, 0x55);
    }
    m.regs().v.csr.vxsat = 0;
    check(!execute(m, widening_addsub_inst(0x20, 2, vd, vs1, vs2, false)),
          "masked vsaddu resumes at vstart");
    check(m.regs().v.csr.vxsat == 0,
          "prestart and masked overflowing lanes do not set vxsat");
    check(get(m.regs().v.reg, vd, 0, 8) == 0x55,
          "saturating arithmetic preserves prestart lanes");
    m.regs().v.csr.vxsat = 1;
    check(!execute(m, widening_addsub_inst(0x20, 2, vd, vs1, vs2)),
          "non-saturating vsaddu executes with vxsat set");
    check(m.regs().v.csr.vxsat == 1, "vxsat remains sticky until software clears it");

    const auto unsupported_sub_imm = execute(
        m, widening_addsub_inst(0x22, 3, vd, 1, vs2));
    check(unsupported_sub_imm &&
              std::holds_alternative<cvm2::illegal_instruction>(*unsupported_sub_imm),
          "saturating subtract rejects immediate form");
    const auto masked_vd_zero = execute(
        m, widening_addsub_inst(0x20, 2, 0, vs1, vs2, false));
    check(masked_vd_zero &&
              std::holds_alternative<cvm2::illegal_instruction>(*masked_vd_zero),
          "masked saturating arithmetic rejects vd=v0");
    const auto masked_data_v0 = execute(
        m, widening_addsub_inst(0x20, 2, vd, 0, vs2, false));
    check(masked_data_v0 &&
              std::holds_alternative<cvm2::illegal_instruction>(*masked_data_v0),
          "masked saturating arithmetic rejects v0 as data source");
    vm_plain plain{0x4000};
    for (const auto op : operations) {
        for (const unsigned funct3 : op.has_vi ? std::array<unsigned, 3>{2, 3, 6}
                                               : std::array<unsigned, 3>{2, 6, 7}) {
            if (!op.has_vi && funct3 == 7) continue;
            const auto disabled = execute(
                plain, widening_addsub_inst(op.funct6, funct3, vd, vs1, vs2));
            check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
                  "saturating arithmetic remains illegal when isa::v is disabled");
        }
    }
}

CVMT_CASE(vector_integer_saturating_scalar_sign_extension_rv32_e64) {
    constexpr unsigned vd = 8, vs2 = 16, rs1 = 1;
    vm32 m{0x4000};
    m.regs().x.st(2, 2);
    m.regs().x.st(rs1, 0xFFFFFFFFu);
    check(!execute(m, vsetvli(3, 2, 3u << 3)), "RV32 configures e64,m1 for saturating scalar arithmetic");
    m.regs().v.csr.vl = 1;
    put(m.regs().v.reg, vs2, 0, 64, 1);

    struct operation { unsigned funct6; std::uint64_t expected; std::uint8_t vxsat; };
    constexpr std::array<operation, 4> cases{{
        {0x20, 0xFFFFFFFFFFFFFFFFull, 1}, // vsaddu.vx: 1 + sign-extended -1 exceeds unsigned SEW.
        {0x21, 0, 0},                             // vsadd.vx: 1 + (-1) = 0.
        {0x22, 0, 1},                             // vssubu.vx: 1 - unsigned max underflows.
        {0x23, 2, 0}                              // vssub.vx: 1 - (-1) = 2.
    }};
    for (const auto op : cases) {
        m.regs().v.csr.vxsat = 0;
        check(!execute(m, widening_addsub_inst(op.funct6, 6, vd, rs1, vs2)),
              std::format("RV32 e64 funct6={} saturating .vx executes", op.funct6));
        cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 64), op.expected,
                          std::format("RV32 e64 funct6={} sign-extends scalar to SEW", op.funct6));
        cvm2test::check_eq(m.regs().v.csr.vxsat, op.vxsat,
                          std::format("RV32 e64 funct6={} sets vxsat from sign-extended result", op.funct6));
    }
}

CVMT_CASE(vector_integer_saturating_add_same_width_overlap_sew_lmul) {
    constexpr unsigned vd = 8, other = 16;
    vm64 m{0x4000};
    struct setting { unsigned sew_code; unsigned lmul_code; };
    constexpr std::array<setting, 4> settings{{
        {0, 7}, // e8,mf2
        {1, 0}, // e16,m1
        {2, 1}, // e32,m2
        {3, 2}  // e64,m4
    }};

    for (const auto setting : settings) {
        const unsigned sew = 8u << setting.sew_code;
        const auto mask = mask_for(sew);
        configure_full(m, (setting.sew_code << 3) | setting.lmul_code);
        m.regs().v.csr.vl = 2;

        // vd aliases vs2. The original source values must be read before writeback.
        put(m.regs().v.reg, vd, 0, sew, mask);
        put(m.regs().v.reg, vd, 1, sew, 7);
        put(m.regs().v.reg, other, 0, sew, 1);
        put(m.regs().v.reg, other, 1, sew, 9);
        m.regs().v.csr.vxsat = 0;
        check(!execute(m, widening_addsub_inst(0x20, 2, vd, other, vd)),
              "vsaddu.vv permits vd=vs2 for each tested SEW/LMUL");
        check(get(m.regs().v.reg, vd, 0, sew) == mask &&
                  get(m.regs().v.reg, vd, 1, sew) == 16,
              "saturating add computes from the original vd/vs2 source lanes");
        check(m.regs().v.csr.vxsat == 1,
              "overlapping saturating add sets vxsat on overflow");

        // vd aliases vs1, independently exercising the other vector source.
        put(m.regs().v.reg, vd, 0, sew, 1);
        put(m.regs().v.reg, vd, 1, sew, 9);
        put(m.regs().v.reg, other, 0, sew, mask);
        put(m.regs().v.reg, other, 1, sew, 7);
        m.regs().v.csr.vxsat = 0;
        check(!execute(m, widening_addsub_inst(0x20, 2, vd, vd, other)),
              "vsaddu.vv permits vd=vs1 for each tested SEW/LMUL");
        check(get(m.regs().v.reg, vd, 0, sew) == mask &&
                  get(m.regs().v.reg, vd, 1, sew) == 16,
              "saturating add computes from the original vd/vs1 source lanes");
        check(m.regs().v.csr.vxsat == 1,
              "vs1-overlapping saturating add sets vxsat on overflow");
    }
}

CVMT_CASE(vector_integer_reductions_seed_mask_and_overlap) {
    struct operation { unsigned funct6; unsigned kind; };
    constexpr std::array<operation, 8> operations{{
        {0x00, 0}, {0x01, 1}, {0x02, 2}, {0x03, 3},
        {0x04, 4}, {0x05, 5}, {0x06, 6}, {0x07, 7}
    }};
    constexpr unsigned vd = 8, seed_reg = 12, source_reg = 16;
    vm64 m{0x4000};
    for (const unsigned sew_code : {0u, 1u, 2u, 3u}) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t mask = mask_for(sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        configure_full(m, (sew_code << 3) | (1u << 6)); // vta=1
        m.regs().v.csr.vl = 4;
        m.regs().v.csr.vstart = 0;
        m.regs().v.reg[0] = {0b1101, 0};
        const std::array<std::uint64_t, 4> values{{mask, sign, 0x35, 0x80}};
        for (unsigned i = 0; i < 4; ++i) {
            put(m.regs().v.reg, source_reg, i, sew, values[i]);
            put(m.regs().v.reg, seed_reg, i, sew, i == 0 ? 0x12 : 0x77);
            put(m.regs().v.reg, vd, i, sew, 0x66);
        }
        for (const auto op : operations) {
            const std::uint64_t seed = 0x12 & mask;
            std::uint64_t expected = seed;
            for (unsigned i = 0; i < 4; ++i) {
                if (((0b1101u >> i) & 1u) == 0) continue;
                const std::uint64_t value = values[i] & mask;
                switch (op.kind) {
                    case 0: expected = (expected + value) & mask; break;
                    case 1: expected &= value; break;
                    case 2: expected |= value; break;
                    case 3: expected ^= value; break;
                    case 4: expected = std::min(expected, value); break;
                    case 5:
                        if (((value ^ sign) < (expected ^ sign))) expected = value;
                        break;
                    case 6: expected = std::max(expected, value); break;
                    default:
                        if (((value ^ sign) > (expected ^ sign))) expected = value;
                        break;
                }
            }
            check(!execute(m, widening_addsub_inst(op.funct6, 2, vd, seed_reg, source_reg, false)),
                  std::format("integer reduction funct6={} SEW={}", op.funct6, sew));
            cvm2test::check_eq(get(m.regs().v.reg, vd, 0, sew), expected,
                              std::format("integer reduction result funct6={} SEW={}", op.funct6, sew));
            const unsigned tail_end = 128u / sew; // LMUL=m1 in this test.
            for (unsigned i = 1; i < tail_end; ++i)
                cvm2test::check_eq(get(m.regs().v.reg, vd, i, sew), mask,
                                  "integer reduction applies vta to destination tail");
            check(m.regs().v.csr.vstart == 0, "integer reduction leaves vstart clear");
        }
    }

    // A masked-off vector contributes nothing, so the seed is the result.
    configure_full(m, 0);
    m.regs().v.csr.vl = 4;
    m.regs().v.reg[0] = {0, 0};
    put(m.regs().v.reg, seed_reg, 0, 8, 0xA5);
    for (unsigned i = 0; i < 4; ++i) put(m.regs().v.reg, source_reg, i, 8, 0xFF);
    check(!execute(m, widening_addsub_inst(0, 2, vd, seed_reg, source_reg, false)),
          "fully masked reduction executes");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 8), std::uint64_t{0xA5},
                      "fully masked reduction returns seed");

    // The reduction destination may alias either source or v0. Snapshotting
    // ensures source data and mask bits are consumed before the scalar result.
    configure_full(m, 0);
    m.regs().v.csr.vl = 2;
    m.regs().v.reg[0] = {0b11, 0};
    put(m.regs().v.reg, vd, 0, 8, 10); // seed and destination alias
    put(m.regs().v.reg, source_reg, 0, 8, 1);
    put(m.regs().v.reg, source_reg, 1, 8, 2);
    check(!execute(m, widening_addsub_inst(0, 2, vd, vd, source_reg)),
          "reduction permits destination and seed overlap");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 8), std::uint64_t{13},
                      "reduction seed is read before aliased destination write");

    put(m.regs().v.reg, seed_reg, 0, 8, 4);
    put(m.regs().v.reg, vd, 0, 8, 9);
    put(m.regs().v.reg, vd, 1, 8, 3);
    check(!execute(m, widening_addsub_inst(0, 2, vd, seed_reg, vd)),
          "reduction permits destination and source overlap");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 8), std::uint64_t{16},
                      "reduction source is read before aliased destination write");

    m.regs().v.csr.vtype = 1u << 6;
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().v.reg[0] = {0b11, 0};
    put(m.regs().v.reg, seed_reg, 0, 8, 5);
    put(m.regs().v.reg, source_reg, 0, 8, 1);
    put(m.regs().v.reg, source_reg, 1, 8, 2);
    const auto masked_v0_reduction_source =
        execute(m, widening_addsub_inst(0, 2, vd, seed_reg, 0, false));
    check(masked_v0_reduction_source &&
              std::holds_alternative<cvm2::illegal_instruction>(*masked_v0_reduction_source),
          "masked integer reduction rejects v0 as its data source with conflicting EEW");
    check(!execute(m, widening_addsub_inst(0, 2, 0, seed_reg, source_reg, false)),
          "masked reduction permits scalar destination v0");
    cvm2test::check_eq(get(m.regs().v.reg, 0, 0, 8), std::uint64_t{8},
                      "reduction snapshots v0 mask before writing its scalar result");

    configure_full(m, 0);
    m.regs().v.csr.vl = 0;
    put(m.regs().v.reg, vd, 0, 8, 0x5A);
    check(!execute(m, widening_addsub_inst(0, 2, vd, seed_reg, source_reg)),
          "zero-length reduction completes");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 8), std::uint64_t{0x5A},
                      "zero-length reduction leaves destination unchanged");
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 1;
    const auto bad_vstart = execute(m, widening_addsub_inst(0, 2, vd, seed_reg, source_reg));
    check(bad_vstart && std::holds_alternative<cvm2::illegal_instruction>(*bad_vstart) &&
              m.regs().v.csr.vstart == 0,
          "integer reduction rejects nonzero vstart and reports it cleared");
    const auto bad_funct3 = execute(m, widening_addsub_inst(0x02, 1, vd, seed_reg, source_reg));
    check(bad_funct3 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct3),
          "integer reduction rejects non-OPMVV funct3");

    // A reduction's scalar destination is one register even when source LMUL>1.
    configure_full(m, (1u << 6) | 1u); // e8,m2,vta=1
    m.regs().v.csr.vl = 1;
    put(m.regs().v.reg, seed_reg, 0, 8, 1);
    put(m.regs().v.reg, source_reg, 0, 8, 2);
    m.regs().v.reg[vd + 1] = {0x1122334455667788ull, 0x8877665544332211ull};
    const auto next_register_before = m.regs().v.reg[vd + 1];
    check(!execute(m, widening_addsub_inst(0, 2, vd, seed_reg, source_reg)),
          "single-width reduction executes with LMUL=m2");
    check(m.regs().v.reg[vd + 1] == next_register_before,
          "single-width reduction tail policy does not overwrite the adjacent register");

    vm_plain plain{0x4000};
    for (const auto op : operations) {
        const auto disabled = execute(
            plain, widening_addsub_inst(op.funct6, 2, vd, seed_reg, source_reg));
        check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
              "integer reduction remains illegal when isa::v is disabled");
    }
}

CVMT_CASE(vector_integer_widening_reductions_sign_mask_overlap_and_gating) {
    constexpr unsigned vd = 8, seed_reg = 12, source_reg = 16;
    vm64 m{0x4000};
    for (const unsigned sew_code : {0u, 1u, 2u}) {
        const unsigned sew = 8u << sew_code;
        const unsigned wide_sew = sew * 2u;
        const std::uint64_t narrow_mask = mask_for(sew);
        const std::uint64_t wide_mask = mask_for(wide_sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        const std::array<std::uint64_t, 4> values{{sign, narrow_mask, 1, sign - 1u}};
        const std::uint64_t seed = wide_mask - 3u;
        configure_full(m, (sew_code << 3) | (1u << 6)); // eSEW,m1,vta=1
        m.regs().v.csr.vl = 4;
        m.regs().v.csr.vstart = 0;
        m.regs().v.reg[0] = {0b1011, 0}; // lanes 0, 1, and 3 participate
        put(m.regs().v.reg, seed_reg, 0, wide_sew, seed);
        for (unsigned i = 0; i < values.size(); ++i) {
            put(m.regs().v.reg, source_reg, i, sew, values[i]);
            put(m.regs().v.reg, vd, i, wide_sew, 0x55u);
        }

        std::uint64_t expected_unsigned = seed;
        std::uint64_t expected_signed = seed;
        for (const unsigned i : {0u, 1u, 3u}) {
            const std::uint64_t value = values[i] & narrow_mask;
            expected_unsigned = (expected_unsigned + value) & wide_mask;
            const std::uint64_t extended = (value & sign) != 0 ? value | ~narrow_mask : value;
            expected_signed = (expected_signed + extended) & wide_mask;
        }
        const auto unsigned_destination_before = m.regs().v.reg;
        check(!execute(m, widening_addsub_inst(0x30, 0, vd, seed_reg, source_reg, false)),
              "vwredsumu.vs executes with mask and widening accumulator");
        cvm2test::check_eq(get(m.regs().v.reg, vd, 0, wide_sew), expected_unsigned,
                          "vwredsumu.vs zero-extends active elements and wraps at 2*SEW");
        for (unsigned i = 1; i < 128u / wide_sew; ++i) {
            const auto tail = get(m.regs().v.reg, vd, i, wide_sew);
            const auto old_tail = get(unsigned_destination_before, vd, i, wide_sew);
            check(tail == wide_mask || tail == old_tail,
                  "vwredsumu.vs tail-agnostic elements may be all ones or undisturbed");
        }

        put(m.regs().v.reg, vd, 0, wide_sew, 0x55u);
        const auto signed_destination_before = m.regs().v.reg;
        check(!execute(m, widening_addsub_inst(0x31, 0, vd, seed_reg, source_reg, false)),
              "vwredsum.vs executes with mask and widening accumulator");
        cvm2test::check_eq(get(m.regs().v.reg, vd, 0, wide_sew), expected_signed,
                          "vwredsum.vs sign-extends active elements and wraps at 2*SEW");
        for (unsigned i = 1; i < 128u / wide_sew; ++i) {
            const auto tail = get(m.regs().v.reg, vd, i, wide_sew);
            const auto old_tail = get(signed_destination_before, vd, i, wide_sew);
            check(tail == wide_mask || tail == old_tail,
                  "vwredsum.vs tail-agnostic elements may be all ones or undisturbed");
        }
    }

    // vl=0 suppresses both the scalar result and tail-agnostic writes.
    configure_full(m, (1u << 6) | (1u << 3)); // e16,m1,vta=1
    m.regs().v.csr.vl = 0;
    m.regs().v.csr.vstart = 0;
    for (unsigned i = 0; i < 8; ++i) put(m.regs().v.reg, vd, i, 32, 0x12340000u + i);
    const auto before = m.regs().v.reg[vd];
    check(!execute(m, widening_addsub_inst(0x30, 0, vd, seed_reg, source_reg)),
          "widening reduction accepts vl=0");
    check(m.regs().v.reg[vd] == before,
          "widening reduction with vl=0 leaves scalar result and tails unchanged");

    // With vl>0, a fully masked reduction still writes the seed.
    m.regs().v.csr.vl = 3;
    m.regs().v.reg[0] = {0, 0};
    put(m.regs().v.reg, seed_reg, 0, 32, 0x12345678u);
    check(!execute(m, widening_addsub_inst(0x30, 0, vd, seed_reg, source_reg, false)),
          "fully masked vwredsumu.vs executes");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 32), 0x12345678u,
                      "fully masked widening reduction returns its seed");

    // Reduction destinations may overlap either source and the mask register.
    configure_full(m, 0);
    m.regs().v.csr.vl = 2;
    m.regs().v.reg[0] = {0b11, 0};
    put(m.regs().v.reg, seed_reg, 0, 16, 10);
    put(m.regs().v.reg, source_reg, 0, 8, 1);
    put(m.regs().v.reg, source_reg, 1, 8, 2);
    check(!execute(m, widening_addsub_inst(0x30, 0, seed_reg, seed_reg, source_reg)),
          "widening reduction permits vd=vs1");
    cvm2test::check_eq(get(m.regs().v.reg, seed_reg, 0, 16), 13u,
                      "widening reduction reads an aliased seed before writing vd");
    put(m.regs().v.reg, source_reg, 0, 8, 1);
    put(m.regs().v.reg, source_reg, 1, 8, 2);
    put(m.regs().v.reg, seed_reg, 0, 16, 10);
    check(!execute(m, widening_addsub_inst(0x30, 0, source_reg, seed_reg, source_reg)),
          "widening reduction permits vd=vs2");
    cvm2test::check_eq(get(m.regs().v.reg, source_reg, 0, 16), 13u,
                      "widening reduction snapshots the aliased vector source");
    put(m.regs().v.reg, seed_reg, 0, 16, 10);
    put(m.regs().v.reg, source_reg, 0, 8, 1);
    put(m.regs().v.reg, source_reg, 1, 8, 2);
    m.regs().v.reg[0] = {0b11, 0};
    check(!execute(m, widening_addsub_inst(0x30, 0, 0, seed_reg, source_reg, false)),
          "masked widening reduction permits scalar result in v0");
    cvm2test::check_eq(get(m.regs().v.reg, 0, 0, 16), 13u,
                      "masked widening reduction snapshots v0 before writing its result");

    // Exercise every supported source LMUL with e8 (VLEN=128, ELEN=64).
    for (const unsigned lmul_code : {0u, 1u, 2u, 3u, 5u, 6u, 7u}) {
        configure_full(m, lmul_code);
        m.regs().v.csr.vl = 1;
        put(m.regs().v.reg, 20, 0, 16, 1);
        put(m.regs().v.reg, 8, 0, 8, 0xFF);
        check(!execute(m, widening_addsub_inst(0x30, 0, 24, 20, 8)),
              std::format("vwredsumu.vs accepts e8 LMUL encoding {}", lmul_code));
        cvm2test::check_eq(get(m.regs().v.reg, 24, 0, 16), 0x100u,
                          "widening scalar result uses EMUL=1 for every source LMUL");
    }
    configure_full(m, 1u); // e8,m2
    m.regs().v.csr.vl = 1;
    const auto misaligned_source_group = execute(m, widening_addsub_inst(0x30, 0, 8, 20, 9));
    check(misaligned_source_group &&
              std::holds_alternative<cvm2::illegal_instruction>(*misaligned_source_group),
          "widening reduction rejects a misaligned m2 vs2 group");
    const auto overflowing_source_group = execute(m, widening_addsub_inst(0x30, 0, 8, 20, 31));
    check(overflowing_source_group &&
              std::holds_alternative<cvm2::illegal_instruction>(*overflowing_source_group),
          "widening reduction rejects a vs2 group extending past v31");

    // Source operands cannot read one physical register at different EEWs.
    configure_full(m, 1u << 3 | 1u); // e16,m2; vs2 v8 occupies v8-v9
    m.regs().v.csr.vl = 1;
    put(m.regs().v.reg, 9, 0, 32, 1);
    put(m.regs().v.reg, 10, 0, 32, 2);
    const auto source_overlap = execute(m, widening_addsub_inst(0x30, 0, vd, 9, 8));
    check(source_overlap && std::holds_alternative<cvm2::illegal_instruction>(*source_overlap),
          "widening reduction rejects vs1 inside the vs2 group at another EEW");
    check(!execute(m, widening_addsub_inst(0x30, 0, vd, 10, 8)),
          "widening reduction accepts non-overlapping wide scalar seed");

    const auto masked_seed_v0 = execute(m, widening_addsub_inst(0x30, 0, vd, 0, 8, false));
    const auto masked_source_v0 = execute(m, widening_addsub_inst(0x30, 0, vd, 10, 0, false));
    check(masked_seed_v0 && std::holds_alternative<cvm2::illegal_instruction>(*masked_seed_v0) &&
              masked_source_v0 && std::holds_alternative<cvm2::illegal_instruction>(*masked_source_v0),
          "masked widening reduction rejects v0 as a wide or narrow data source");

    const auto bad_sew = [&] {
        m.regs().v.csr.vtype = 3u << 3; // e64 would require unsupported e128 result.
        return execute(m, widening_addsub_inst(0x30, 0, vd, 10, 8));
    }();
    check(bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew),
          "widening reduction rejects e64 when ELEN=64");
    configure_full(m, 0);
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 1;
    const auto bad_vstart = execute(m, widening_addsub_inst(0x30, 0, vd, seed_reg, source_reg));
    check(bad_vstart && std::holds_alternative<cvm2::illegal_instruction>(*bad_vstart) &&
              m.regs().v.csr.vstart == 0,
          "vwredsumu.vs rejects nonzero vstart and reports it cleared");
    m.regs().v.csr.vstart = 1;
    const auto bad_signed_vstart =
        execute(m, widening_addsub_inst(0x31, 0, vd, seed_reg, source_reg));
    check(bad_signed_vstart &&
              std::holds_alternative<cvm2::illegal_instruction>(*bad_signed_vstart) &&
              m.regs().v.csr.vstart == 0,
          "vwredsum.vs rejects nonzero vstart and reports it cleared");
    const auto bad_funct3 = execute(m, widening_addsub_inst(0x30, 4, vd, seed_reg, source_reg));
    check(bad_funct3 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct3),
          "widening reduction rejects the single-width reduction encoding");

    vm_plain plain{0x4000};
    const auto disabled = execute(plain, widening_addsub_inst(0x30, 0, vd, seed_reg, source_reg));
    check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
          "widening reductions remain illegal when isa::v is disabled");
}

CVMT_CASE(vector_integer_divide_zero_and_signed_overflow_edges) {
    constexpr unsigned vd = 8, divisor_reg = 12, dividend_reg = 16;
    constexpr std::array<unsigned, 4> funct6{{0x20, 0x21, 0x22, 0x23}};
    constexpr std::uint64_t sign = std::uint64_t{1} << 63;
    constexpr std::uint64_t mask = ~std::uint64_t{0};
    vm64 m{0x4000};
    configure_full(m, 3u << 3); // e64,m1
    m.regs().v.csr.vl = 3;
    const std::array<std::uint64_t, 3> dividends{{sign, sign, 7}};
    const std::array<std::uint64_t, 3> divisors{{0, mask, 3}};
    for (unsigned lane = 0; lane < dividends.size(); ++lane) {
        put(m.regs().v.reg, dividend_reg, lane, 64, dividends[lane]);
        put(m.regs().v.reg, divisor_reg, lane, 64, divisors[lane]);
    }

    for (const unsigned op : funct6) {
        check(!execute(m, divide_inst(op, false, vd, divisor_reg, dividend_reg)),
              std::format("vector divide/remainder funct6={:02x} handles extreme operands", op));
        const std::array<std::uint64_t, 3> expected = op == 0x20
            ? std::array<std::uint64_t, 3>{{mask, 0, 2}}
            : op == 0x21
                ? std::array<std::uint64_t, 3>{{mask, sign, 2}}
                : op == 0x22
                    ? std::array<std::uint64_t, 3>{{sign, sign, 1}}
                    : std::array<std::uint64_t, 3>{{sign, 0, 1}};
        for (unsigned lane = 0; lane < expected.size(); ++lane)
            cvm2test::check_eq(get(m.regs().v.reg, vd, lane, 64), expected[lane],
                              std::format("divide/remainder funct6={:02x} lane={}", op, lane));
    }

    // Scalar forms share the same extreme cases: divisor zero, then -1 for INT64_MIN.
    m.regs().x.st(1, 0);
    for (const unsigned op : funct6) {
        check(!execute(m, divide_inst(op, true, vd, 1, dividend_reg)),
              std::format("vector-scalar divide/remainder funct6={:02x} accepts zero divisor", op));
        for (unsigned lane = 0; lane < dividends.size(); ++lane) {
            const std::uint64_t expected = op == 0x20 || op == 0x21 ? mask : dividends[lane];
            cvm2test::check_eq(get(m.regs().v.reg, vd, lane, 64), expected,
                              std::format("zero-divisor funct6={:02x} lane={}", op, lane));
        }
    }
    m.regs().x.st(1, mask);
    check(!execute(m, divide_inst(0x21, true, vd, 1, dividend_reg)),
          "vdiv.vx handles INT64_MIN divided by -1");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 64), sign,
                      "signed quotient overflow returns the dividend bit pattern");
    check(!execute(m, divide_inst(0x23, true, vd, 1, dividend_reg)),
          "vrem.vx handles INT64_MIN remainder -1");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 64), std::uint64_t{0},
                      "signed remainder overflow case returns zero");
}
CVMT_CASE(vsmul_vv_vx_rounding_saturation_and_policies) {
    constexpr unsigned vd = 8, vs1 = 12, vs2 = 16;
    vm64 m{0x4000};

    for (unsigned sew_code = 0; sew_code <= 3; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        configure_full(m, sew_code << 3);
        m.regs().v.csr.vl = 4;
        const std::uint64_t half = std::uint64_t{1} << (sew - 2u);
        for (unsigned vxrm = 0; vxrm < 4; ++vxrm) {
            m.regs().v.csr.vxrm = static_cast<std::uint8_t>(vxrm);
            m.regs().v.csr.vxsat = 0;
            for (unsigned i = 0; i < 4; ++i) {
                put(m.regs().v.reg, vs2, i, sew, i == 0 ? 5u : i == 1 ? mask_for(sew) - 4u :
                    i == 2 ? 3u : (std::uint64_t{1} << (sew - 1u)));
                put(m.regs().v.reg, vs1, i, sew, i == 3 ?
                    (std::uint64_t{1} << (sew - 1u)) : half);
            }
            check(!execute(m, vsmul_inst(false, vd, vs1, vs2)),
                  "vsmul.vv executes at each supported SEW");
            const std::array<std::uint64_t, 4> positive_half{{3, 2, 2, 3}};
            const std::array<std::uint64_t, 4> negative_half{{0xFE, 0xFE, 0xFD, 0xFD}};
            cvm2test::check_eq(get(m.regs().v.reg, vd, 0, sew), positive_half[vxrm],
                              "vsmul.vv positive halfway follows vxrm");
            cvm2test::check_eq(get(m.regs().v.reg, vd, 1, sew), negative_half[vxrm] | (mask_for(sew) & ~std::uint64_t{0xFF}),
                              "vsmul.vv negative halfway follows vxrm");
            const std::array<std::uint64_t, 4> positive_one_half{{2, 2, 1, 1}};
            cvm2test::check_eq(get(m.regs().v.reg, vd, 2, sew), positive_one_half[vxrm],
                              "vsmul.vv rounds a small signed product");
            check(get(m.regs().v.reg, vd, 3, sew) == ((std::uint64_t{1} << (sew - 1u)) - 1u),
                  "vsmul.vv saturates min times min to signed max");
            check(m.regs().v.csr.vxsat == 1, "vsmul sets sticky vxsat for min times min");

            m.regs().x.st(1, 5);
            for (unsigned i = 0; i < 4; ++i)
                put(m.regs().v.reg, vs2, i, sew, half);
            m.regs().v.csr.vxsat = 1;
            check(!execute(m, vsmul_inst(true, vd, 1, vs2)), "vsmul.vx executes at each supported SEW");
            cvm2test::check_eq(get(m.regs().v.reg, vd, 0, sew), positive_half[vxrm],
                              "vsmul.vx follows vxrm");
            check(m.regs().v.csr.vxsat == 1, "vsmul preserves an already-set vxsat");
        }
    }

    configure_full(m, 1u << 6); // e8,m1, vma=0, vta=1
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    m.regs().v.csr.vxrm = 1; // RNE: 5 * 64 / 128 is 2.5, rounded to 2.
    m.regs().v.reg[0] = {0b0100, 0};
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, vd, i, 8, 0x55);
        put(m.regs().v.reg, vs2, i, 8, 5);
        put(m.regs().v.reg, vs1, i, 8, 64);
    }
    m.regs().v.csr.vxsat = 0;
    check(!execute(m, vsmul_inst(false, vd, vs1, vs2, false)),
          "masked vsmul.vv resumes at vstart");
    check(get(m.regs().v.reg, vd, 0, 8) == 0x55 && get(m.regs().v.reg, vd, 1, 8) == 0x55,
          "vsmul preserves prestart and masked-off lanes");
    check(get(m.regs().v.reg, vd, 1, 8) == 0x55,
          "vsmul preserves masked-off lanes when vma=0");
    check(get(m.regs().v.reg, vd, 2, 8) == 2 && get(m.regs().v.reg, vd, 4, 8) == 0xFF,
          "vsmul computes active lanes and applies tail agnostic policy");
    check(m.regs().v.csr.vstart == 0, "vsmul clears vstart after completion");
    const auto masked_v0_destination = execute(m, vsmul_inst(false, 0, vs1, vs2, false));
    check(masked_v0_destination && std::holds_alternative<cvm2::illegal_instruction>(*masked_v0_destination),
          "masked vsmul rejects destination v0");
    const auto invalid_form = execute(m, vsmul_inst(false, vd, vs1, vs2) | (1u << 12));
    check(invalid_form && std::holds_alternative<cvm2::illegal_instruction>(*invalid_form),
          "vsmul rejects invalid funct3 encoding");

    configure_full(m, 0);
    m.regs().v.csr.vl = 2;
    put(m.regs().v.reg, vd, 0, 8, 5);
    put(m.regs().v.reg, vd, 1, 8, 5);
    put(m.regs().v.reg, vs1, 0, 8, 64);
    put(m.regs().v.reg, vs1, 1, 8, 64);
    check(!execute(m, vsmul_inst(false, vd, vs1, vd)), "vsmul permits vd==vs2 overlap");
    check(get(m.regs().v.reg, vd, 0, 8) == 2 && get(m.regs().v.reg, vd, 1, 8) == 2,
          "vsmul overlap reads original source lanes");

    vm_plain plain{0x4000};
    const auto disabled_vv = execute(plain, vsmul_inst(false, vd, vs1, vs2));
    const auto disabled_vx = execute(plain, vsmul_inst(true, vd, 1, vs2));
    check(disabled_vv && std::holds_alternative<cvm2::illegal_instruction>(*disabled_vv) &&
              disabled_vx && std::holds_alternative<cvm2::illegal_instruction>(*disabled_vx),
          "vsmul remains illegal when isa::v is disabled");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}




CVMT_CASE(vector_averaging_arithmetic_all_forms_widths_and_rounding) {
    struct operation { unsigned funct6; bool is_signed; bool is_add; };
    constexpr std::array<operation, 4> ops{{
        {0x08, false, true}, {0x09, true, true},
        {0x0A, false, false}, {0x0B, true, false}
    }};
    const auto expected = [](std::uint64_t a, std::uint64_t b, unsigned sew,
                             unsigned vxrm, bool is_signed, bool is_add) {
        const std::uint64_t mask = mask_for(sew);
        const bool remainder = ((a ^ b) & 1u) != 0;
        std::uint64_t quotient;
        if (!is_signed) {
            quotient = is_add ? (a >> 1) + (b >> 1) + ((a & 1u) + (b & 1u)) / 2u
                              : ((a - b) & mask) >> 1;
        } else {
            const std::uint64_t sign = std::uint64_t{1} << (sew - 1);
            const std::uint64_t inverse_b = (~b) & mask;
            const std::uint64_t xor_term = is_add ? (a ^ b) : (a ^ inverse_b);
            const std::uint64_t shifted = (xor_term >> 1) | ((xor_term & sign) ? sign : 0u);
            quotient = is_add ? ((a & b) + shifted) & mask : ((a & inverse_b) + shifted) & mask;
            if (!is_add && ((a ^ b) & 1u) == 0)
                quotient = (quotient + 1u) & mask;
        }
        if (remainder && (vxrm == 0 || (vxrm == 1 && (quotient & 1u)) || vxrm == 3))
            quotient = vxrm == 3 ? (quotient | 1u) : (quotient + 1u) & mask;
        return quotient;
    };
    constexpr std::array<unsigned, 4> widths{8, 16, 32, 64};
    for (unsigned sew_code = 0; sew_code < widths.size(); ++sew_code) {
        const unsigned sew = widths[sew_code];
        for (const auto op : ops) {
            for (unsigned form = 0; form < 2; ++form) {
                for (unsigned vxrm = 0; vxrm < 4; ++vxrm) {
                    vm64 m{0x4000};
                    configure_full(m, sew_code << 3);
                    const unsigned active_lanes = sew == 64 ? 2u : 4u;
                    m.regs().v.csr.vl = active_lanes;
                    m.regs().v.csr.vxrm = static_cast<std::uint8_t>(vxrm);
                    m.regs().v.csr.vxsat = 1;
                    const auto mask = mask_for(sew);
                    const std::array<std::uint64_t, 4> lhs{{0, mask, mask >> 1, (std::uint64_t{1} << (sew - 1))}};
                    const std::array<std::uint64_t, 4> rhs{{1, mask, mask >> 1, 1}};
                    for (unsigned i = 0; i < active_lanes; ++i) {
                        put(m.regs().v.reg, 5, i, sew, lhs[i]);
                        put(m.regs().v.reg, 6, i, sew, rhs[i]);
                    }
                    m.regs().x.st(1, rhs[1]);
                    const auto inst = average_inst(op.funct6, form != 0, 7,
                                                   form ? 1 : 6, 5);
                    check(!execute(m, inst), "averaging instruction executes");
                    for (unsigned i = 0; i < active_lanes; ++i) {
                        const auto b = form ? rhs[1] & mask : rhs[i];
                        const auto got = get(m.regs().v.reg, 7, i, sew);
                        const auto want = expected(lhs[i], b, sew, vxrm, op.is_signed, op.is_add);
                        check(got == want,
                              std::format("averaging funct6={:02x} form={} SEW={} vxrm={} lane={} a={:x} b={:x} got={:x} want={:x}",
                                          op.funct6, form, sew, vxrm, i, lhs[i], b, got, want));
                    }
                    check(m.regs().v.csr.vxsat == 1, "averaging leaves vxsat unchanged");
                    check(m.regs().v.csr.vstart == 0, "averaging clears vstart on completion");
                }
            }
        }
    }
}

CVMT_CASE(vector_averaging_mask_vstart_tail_and_edge_behavior) {
    vm64 m{0x4000};
    configure_full(m, (1u << 6) | (1u << 7)); // e8, vta=vma=1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.csr.vxrm = 2;
    m.regs().v.csr.vxsat = 0;
    put(m.regs().v.reg, 5, 0, 8, 0x12);
    put(m.regs().v.reg, 5, 1, 8, 0xFF);
    put(m.regs().v.reg, 5, 2, 8, 0x80);
    put(m.regs().v.reg, 6, 0, 8, 0x01);
    put(m.regs().v.reg, 6, 1, 8, 0x01);
    put(m.regs().v.reg, 6, 2, 8, 0x01);
    put(m.regs().v.reg, 0, 0, 1, 1);
    put(m.regs().v.reg, 0, 1, 1, 0);
    put(m.regs().v.reg, 0, 2, 1, 1);
    put(m.regs().v.reg, 7, 0, 8, 0xAA);
    put(m.regs().v.reg, 7, 1, 8, 0xBB);
    check(!execute(m, average_inst(0x0B, false, 7, 6, 5, false)),
          "masked vasub.vv resumes at vstart");
    check(get(m.regs().v.reg, 7, 0, 8) == 0xAA, "averaging preserves prestart lane");
    check(get(m.regs().v.reg, 7, 1, 8) == 0xFF, "averaging applies vma to masked lane");
    check(get(m.regs().v.reg, 7, 2, 8) == 0xBF, "signed subtract edge rounds toward minus infinity");
    check(get(m.regs().v.reg, 7, 3, 8) == 0xFF, "averaging applies tail agnostic policy");
    check(m.regs().v.csr.vxsat == 0, "averaging does not set vxsat");
}


namespace {
    constexpr std::uint32_t permute_inst(unsigned funct6, unsigned funct3, unsigned vd,
                                         unsigned operand, unsigned vs2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) | ((operand & 31u) << 15) |
               ((funct3 & 7u) << 12) | (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }
}

CVMT_CASE(vector_integer_slide_permutation_lanes_bounds_mask_and_overlap) {
    vm64 m{0x4000};
    configure_full(m, 0); // e8,m1, vlmax=16
    for (unsigned i = 0; i < 16; ++i) put(m.regs().v.reg, 6, i, 8, 0x10 + i);
    m.regs().x.st(3, 2);
    check(!execute(m, permute_inst(0x0E, 4, 8, 3, 6)), "vslideup.vx executes with scalar offset");
    for (unsigned i = 0; i < 2; ++i)
        check(get(m.regs().v.reg, 8, i, 8) == 0, "vslideup leaves vacated low lanes undisturbed");
    for (unsigned i = 2; i < 16; ++i)
        check(get(m.regs().v.reg, 8, i, 8) == 0x10 + i - 2, "vslideup shifts source lanes upward");

    configure_full(m, 0);
    check(!execute(m, permute_inst(0x0E, 3, 9, 1, 6)), "vslideup.vi accepts immediate offset");
    check(get(m.regs().v.reg, 9, 1, 8) == 0x10 && get(m.regs().v.reg, 9, 15, 8) == 0x1E,
          "vslideup.vi uses zero-extended immediate");
    check(!execute(m, permute_inst(0x0E, 3, 10, 16, 6)), "vslideup.vi offset at VLMAX executes");
    for (unsigned i = 0; i < 16; ++i)
        check(get(m.regs().v.reg, 10, i, 8) == 0, "vslideup offset at VLMAX leaves all lanes undisturbed");
    const auto illegal_up_overlap = execute(m, permute_inst(0x0E, 4, 6, 3, 6));
    check(illegal_up_overlap && std::holds_alternative<cvm2::illegal_instruction>(*illegal_up_overlap),
          "vslideup rejects overlapping destination and source groups");

    configure_full(m, 1u << 7); // vma=1
    for (unsigned i = 0; i < 16; ++i) put(m.regs().v.reg, 8, i, 8, 0xA0 + i);
    put(m.regs().v.reg, 0, 0, 1, 1); put(m.regs().v.reg, 0, 1, 1, 0);
    put(m.regs().v.reg, 0, 2, 1, 1); put(m.regs().v.reg, 0, 3, 1, 1);
    m.regs().v.csr.vl = 4; m.regs().v.csr.vstart = 1; m.regs().x.st(3, 1);
    check(!execute(m, permute_inst(0x0E, 4, 8, 3, 6, false)), "masked vslideup.vx resumes at vstart");
    check(get(m.regs().v.reg, 8, 0, 8) == 0xA0 && get(m.regs().v.reg, 8, 1, 8) == 0xFF &&
          get(m.regs().v.reg, 8, 2, 8) == 0x11 && get(m.regs().v.reg, 8, 3, 8) == 0x12,
          "vslideup mask, vacated lane, and vstart policies are applied");
    check(m.regs().v.csr.vstart == 0, "vslideup clears vstart");

    configure_full(m, 0);
    m.regs().v.csr.vl = 4; m.regs().x.st(3, 2);
    check(!execute(m, permute_inst(0x0F, 4, 8, 3, 6)), "vslidedown.vx executes");
    check(get(m.regs().v.reg, 8, 0, 8) == 0x12 && get(m.regs().v.reg, 8, 1, 8) == 0x13 &&
          get(m.regs().v.reg, 8, 2, 8) == 0x14 && get(m.regs().v.reg, 8, 3, 8) == 0x15,
          "vslidedown reads source lanes through VLMAX");
    m.regs().x.st(3, 16);
    check(!execute(m, permute_inst(0x0F, 4, 9, 3, 6)), "vslidedown offset at VLMAX executes");
    for (unsigned i = 0; i < 4; ++i)
        check(get(m.regs().v.reg, 9, i, 8) == 0, "vslidedown offset at VLMAX produces zero");
    check(!execute(m, permute_inst(0x0F, 3, 10, 2, 6)), "vslidedown.vi executes");
    check(get(m.regs().v.reg, 10, 0, 0 + 8) == 0x12 && get(m.regs().v.reg, 10, 2, 0 + 8) == 0x14,
          "vslidedown.vi shifts and zero-fills");

    configure_full(m, (1u << 6) | (1u << 7)); // vta=vma=1
    for (unsigned i = 0; i < 16; ++i) put(m.regs().v.reg, 8, i, 8, 0xA0 + i);
    put(m.regs().v.reg, 0, 1, 1, 0); put(m.regs().v.reg, 0, 2, 1, 0);
    m.regs().v.csr.vl = 3; m.regs().v.csr.vstart = 1;
    check(!execute(m, permute_inst(0x0F, 4, 8, 3, 6, false)), "masked vslidedown resumes at vstart");
    check(get(m.regs().v.reg, 8, 0, 8) == 0xA0 && get(m.regs().v.reg, 8, 1, 8) == 0xFF &&
          get(m.regs().v.reg, 8, 2, 8) == 0xFF && get(m.regs().v.reg, 8, 3, 8) == 0xFF,
          "vslidedown applies prestart, vma, and vta");
}

CVMT_CASE(vector_integer_slide1_scalar_mask_vstart_and_tail) {
    vm64 m{0x4000};
    configure_full(m, 1u << 6); // e8,m1, vta=1
    for (unsigned i = 0; i < 16; ++i) put(m.regs().v.reg, 6, i, 8, i + 1);
    m.regs().x.st(3, 0x1AB);
    check(!execute(m, permute_inst(0x0E, 6, 8, 3, 6)), "vslide1up.vx allows source overlap");
    check(get(m.regs().v.reg, 8, 0, 8) == 0xAB && get(m.regs().v.reg, 8, 1, 8) == 1 &&
          get(m.regs().v.reg, 8, 15, 8) == 15, "vslide1up inserts scalar and shifts source lanes");
    configure_full(m, 0);
    check(!execute(m, permute_inst(0x0F, 6, 6, 3, 6)), "vslide1down permits overlapping source");
    check(get(m.regs().v.reg, 6, 0, 8) == 2 && get(m.regs().v.reg, 6, 14, 8) == 16 &&
          get(m.regs().v.reg, 6, 15, 8) == 0xAB, "vslide1down uses original overlapping source and scalar tail");

    configure_full(m, (1u << 6) | (1u << 7));
    for (unsigned i = 0; i < 16; ++i) put(m.regs().v.reg, 8, i, 8, 0xA0 + i);
    put(m.regs().v.reg, 0, 0, 1, 1); put(m.regs().v.reg, 0, 1, 1, 0);
    put(m.regs().v.reg, 0, 2, 1, 1);
    m.regs().v.csr.vl = 3; m.regs().v.csr.vstart = 1;
    check(!execute(m, permute_inst(0x0E, 6, 8, 3, 6, false)), "masked vslide1up resumes at vstart");
    check(get(m.regs().v.reg, 8, 0, 8) == 0xA0 && get(m.regs().v.reg, 8, 1, 8) == 0xFF &&
          get(m.regs().v.reg, 8, 2, 8) == 3 && get(m.regs().v.reg, 8, 3, 8) == 0xFF,
          "vslide1up applies vstart, vma, and vta");

    vm32 m32{0x4000};
    m32.regs().x.st(1, ~std::uint32_t{0});
    check(!execute(m32, vsetvli(2, 1, 3u << 3)), "RV32 vslide1up configures e64");
    m32.regs().v.csr.vl = 2;
    put(m32.regs().v.reg, 8, 0, 64, 0x1234);
    m32.regs().x.st(3, 0x7FFFFFFFu);
    check(!execute(m32, permute_inst(0x0E, 6, 8, 3, 6)),
          "RV32 vslide1up accepts positive scalar boundary at e64");
    check(get(m32.regs().v.reg, 8, 0, 64) == 0x000000007FFFFFFFull,
          "RV32 positive vslide1 scalar is zero-extended to e64");
    m32.regs().x.st(3, 0x80000000u);
    check(!execute(m32, permute_inst(0x0E, 6, 8, 3, 6)),
          "RV32 vslide1up accepts negative scalar boundary at e64");
    check(get(m32.regs().v.reg, 8, 0, 64) == 0xFFFFFFFF80000000ull,
          "RV32 negative vslide1 scalar is sign-extended to e64");
}

CVMT_CASE(vector_integer_zvkt_slide1_scalar_data_boundaries_all_widths) {
    constexpr unsigned vd = 8, vs2 = 12, rs1 = 3;
    vm64_zvkt m{0x4000};
    for (unsigned sew_code = 0; sew_code <= 3; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t mask = mask_for(sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        const std::array<std::uint64_t, 4> scalar_values{{0, sign, mask, 0xA5A5A5A5A5A5A5A5ull & mask}};
        configure_full(m, sew_code << 3);
        constexpr unsigned vl = 4;
        m.regs().v.csr.vl = vl;
        for (unsigned lane = 0; lane < vl; ++lane)
            put(m.regs().v.reg, vs2, lane, sew, (0x123456789ABCDEF0ull + lane * 0x1111111111111111ull) & mask);

        for (const std::uint64_t scalar : scalar_values) {
            m.regs().x.st(rs1, scalar);
            check(!execute(m, permute_inst(0x0E, 6, vd, rs1, vs2)),
                  std::format("Zvkt vslide1up.vx accepts scalar data SEW={}", sew));
            cvm2test::check_eq(get(m.regs().v.reg, vd, 0, sew), scalar & mask,
                              "Zvkt vslide1up inserts the full scalar data value");
            for (unsigned lane = 1; lane < vl; ++lane)
                cvm2test::check_eq(get(m.regs().v.reg, vd, lane, sew),
                                  (0x123456789ABCDEF0ull + (lane - 1u) * 0x1111111111111111ull) & mask,
                                  "Zvkt vslide1up shifts vector data independently of inserted value");

            check(!execute(m, permute_inst(0x0F, 6, vd, rs1, vs2)),
                  std::format("Zvkt vslide1down.vx accepts scalar data SEW={}", sew));
            for (unsigned lane = 0; lane + 1 < vl; ++lane)
                cvm2test::check_eq(get(m.regs().v.reg, vd, lane, sew),
                                  (0x123456789ABCDEF0ull + (lane + 1u) * 0x1111111111111111ull) & mask,
                                  "Zvkt vslide1down shifts vector data independently of inserted value");
            cvm2test::check_eq(get(m.regs().v.reg, vd, vl - 1, sew), scalar & mask,
                              "Zvkt vslide1down inserts the full scalar data value");
        }
    }
}

CVMT_CASE(vector_integer_zvkt_slide_data_operands_all_widths_and_forms) {
    constexpr unsigned vd = 8, vs2 = 12, rs1 = 3;
    vm64_zvkt m{0x4000};
    for (unsigned sew_code = 0; sew_code <= 3; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const unsigned vlmax = 16u >> sew_code;
        const unsigned vl = vlmax < 4 ? vlmax : 4;
        const std::uint64_t mask = mask_for(sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        const std::array<std::uint64_t, 4> values{{0, sign, mask, (sign - 1u) & mask}};
        const std::uint64_t sentinel = 0xA5A5A5A5A5A5A5A5ull & mask;
        configure_full(m, sew_code << 3);
        m.regs().v.csr.vl = vl;
        for (unsigned lane = 0; lane < vlmax; ++lane)
            put(m.regs().v.reg, vs2, lane, sew, values[lane % values.size()]);

        // Immediate and scalar offsets are control operands. Exercise each
        // decode form while varying the vector source data operands.
        for (const auto& [form, offset] : std::array<std::pair<unsigned, unsigned>, 2>{{
                 {3, 1}, {4, 2}}}) {
            m.regs().x.st(rs1, offset);
            for (unsigned lane = 0; lane < vl; ++lane)
                put(m.regs().v.reg, vd, lane, sew, sentinel);
            const unsigned operand = form == 3 ? offset : rs1;
            check(!execute(m, permute_inst(0x0E, form, vd, operand, vs2)),
                  std::format("Zvkt vslideup form={} executes at SEW={}", form, sew));
            for (unsigned lane = 0; lane < vl; ++lane)
                cvm2test::check_eq(get(m.regs().v.reg, vd, lane, sew),
                                  lane < offset ? sentinel : values[(lane - offset) % values.size()],
                                  "Zvkt vslideup copies vector data at each active lane");

            check(!execute(m, permute_inst(0x0F, form, vd, operand, vs2)),
                  std::format("Zvkt vslidedown form={} executes at SEW={}", form, sew));
            for (unsigned lane = 0; lane < vl; ++lane) {
                const unsigned source_lane = lane + offset;
                const std::uint64_t expected = source_lane < vlmax
                    ? values[source_lane % values.size()] : 0ull;
                cvm2test::check_eq(get(m.regs().v.reg, vd, lane, sew), expected,
                                  "Zvkt vslidedown copies vector data and zero-fills past VLMAX");
            }
        }
    }
}

CVMT_CASE(vector_integer_gather_forms_indices_mask_and_vstart) {
    vm64 m{0x4000};
    configure_full(m, 0);
    for (unsigned i = 0; i < 16; ++i) put(m.regs().v.reg, 6, i, 8, 0x20 + i);
    const std::array<unsigned, 4> indices{3, 0, 15, 16};
    for (unsigned i = 0; i < 4; ++i) put(m.regs().v.reg, 4, i, 8, indices[i]);
    m.regs().v.csr.vl = 4;
    check(!execute(m, permute_inst(0x0C, 0, 8, 4, 6)), "vrgather.vv executes");
    check(get(m.regs().v.reg, 8, 0, 8) == 0x23 && get(m.regs().v.reg, 8, 1, 8) == 0x20 &&
          get(m.regs().v.reg, 8, 2, 8) == 0x2F && get(m.regs().v.reg, 8, 3, 8) == 0,
          "vrgather.vv indexes source and zero-fills index at VLMAX");
    m.regs().x.st(3, 5);
    check(!execute(m, permute_inst(0x0C, 4, 9, 3, 6)), "vrgather.vx executes");
    check(get(m.regs().v.reg, 9, 0, 8) == 0x25 && get(m.regs().v.reg, 9, 3, 8) == 0x25,
          "vrgather.vx broadcasts selected source lane");
    check(!execute(m, permute_inst(0x0C, 3, 10, 31, 6)), "vrgather.vi accepts maximum immediate");
    check(get(m.regs().v.reg, 10, 0, 8) == 0, "vrgather.vi out-of-range index yields zero");

    configure_full(m, (1u << 6) | (1u << 7));
    for (unsigned i = 0; i < 16; ++i) put(m.regs().v.reg, 8, i, 8, 0xA0 + i);
    put(m.regs().v.reg, 0, 0, 1, 1); put(m.regs().v.reg, 0, 1, 1, 0);
    put(m.regs().v.reg, 0, 2, 1, 1); put(m.regs().v.reg, 4, 1, 8, 2);
    put(m.regs().v.reg, 4, 2, 8, 2);
    m.regs().v.csr.vl = 3; m.regs().v.csr.vstart = 1;
    check(!execute(m, permute_inst(0x0C, 0, 8, 4, 6, false)), "masked vrgather.vv resumes at vstart");
    check(get(m.regs().v.reg, 8, 0, 8) == 0xA0 && get(m.regs().v.reg, 8, 1, 8) == 0xFF &&
          get(m.regs().v.reg, 8, 2, 8) == 0x22 && get(m.regs().v.reg, 8, 3, 8) == 0xFF,
          "vrgather applies vstart, vma, and vta");
    const auto overlap = execute(m, permute_inst(0x0C, 0, 6, 4, 6));
    check(overlap && std::holds_alternative<cvm2::illegal_instruction>(*overlap),
          "vrgather.vv rejects destination overlap with source");

    const auto masked_v0_data_source = execute(m, permute_inst(0x0C, 0, 8, 4, 0, false));
    check(masked_v0_data_source &&
              std::holds_alternative<cvm2::illegal_instruction>(*masked_v0_data_source),
          "masked vrgather.vv rejects v0 as a data source with conflicting EEW");
}

CVMT_CASE(vector_integer_zvkt_gather_data_patterns_and_restart) {
    constexpr unsigned vd = 8, index_reg = 4, source_reg = 6;
    constexpr std::array<unsigned, 4> indices{3, 1, 2, 0};
    constexpr std::array<std::array<std::uint8_t, 16>, 2> patterns{{
        {{0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87,
          0x98, 0xA9, 0xBA, 0xCB, 0xDC, 0xED, 0xFE, 0x0F}},
        {{0xF1, 0xE2, 0xD3, 0xC4, 0xB5, 0xA6, 0x97, 0x88,
          0x79, 0x6A, 0x5B, 0x4C, 0x3D, 0x2E, 0x1F, 0x00}},
    }};
    vm64_zvkt m{0x4000};
    configure_full(m, (1u << 6) | (1u << 7)); // e8,m1, vta=1, vma=1
    m.regs().v.csr.vl = 4;
    m.regs().x.st(3, 3);

    for (unsigned pattern = 0; pattern < patterns.size(); ++pattern) {
        for (unsigned lane = 0; lane < indices.size(); ++lane)
            put(m.regs().v.reg, index_reg, lane, 8, indices[lane]);
        for (unsigned lane = 0; lane < patterns[pattern].size(); ++lane)
            put(m.regs().v.reg, source_reg, lane, 8, patterns[pattern][lane]);

        check(!execute(m, permute_inst(0x0C, 0, vd, index_reg, source_reg)),
              "Zvkt vrgather.vv executes with varied source data");
        for (unsigned lane = 0; lane < indices.size(); ++lane)
            check(get(m.regs().v.reg, vd, lane, 8) == patterns[pattern][indices[lane]],
                  std::format("Zvkt vrgather.vv pattern={} lane={} got={:#x} expected={:#x}",
                              pattern, lane, get(m.regs().v.reg, vd, lane, 8),
                              patterns[pattern][indices[lane]]));

        check(!execute(m, permute_inst(0x0C, 4, vd, 3, source_reg)),
              "Zvkt vrgather.vx executes with varied source data");
        for (unsigned lane = 0; lane < indices.size(); ++lane)
            check(get(m.regs().v.reg, vd, lane, 8) == patterns[pattern][3],
                  "Zvkt vrgather.vx broadcasts the selected data element");

        check(!execute(m, permute_inst(0x0C, 3, vd, 2, source_reg)),
              "Zvkt vrgather.vi executes with varied source data");
        for (unsigned lane = 0; lane < indices.size(); ++lane)
            check(get(m.regs().v.reg, vd, lane, 8) == patterns[pattern][2],
                  "Zvkt vrgather.vi broadcasts the selected data element");

        for (unsigned lane = 0; lane < indices.size(); ++lane)
            put(m.regs().v.reg, index_reg, lane, 16, indices[lane]);
        check(!execute(m, permute_inst(0x0E, 0, vd, index_reg, source_reg)),
              "Zvkt vrgatherei16.vv executes with varied source data");
        for (unsigned lane = 0; lane < indices.size(); ++lane)
            check(get(m.regs().v.reg, vd, lane, 8) == patterns[pattern][indices[lane]],
                  "Zvkt vrgatherei16 selects the indexed data pattern");
    }

    // Keep the index and mask controls fixed; the active data lanes resume at vstart.
    for (unsigned lane = 0; lane < 16; ++lane) {
        put(m.regs().v.reg, source_reg, lane, 8, patterns[1][lane]);
        put(m.regs().v.reg, vd, lane, 8, 0xA5);
    }
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(m.regs().v.reg, index_reg, lane, 8, indices[lane]);
        put(m.regs().v.reg, 0, lane, 1, lane == 1 || lane == 3);
    }
    m.regs().v.csr.vstart = 1;
    check(!execute(m, permute_inst(0x0C, 0, vd, index_reg, source_reg, false)),
          "Zvkt masked vrgather.vv resumes from nonzero vstart");
    check(get(m.regs().v.reg, vd, 0, 8) == 0xA5 &&
              get(m.regs().v.reg, vd, 1, 8) == patterns[1][1] &&
              get(m.regs().v.reg, vd, 2, 8) == 0xFF &&
              get(m.regs().v.reg, vd, 3, 8) == patterns[1][0] &&
              get(m.regs().v.reg, vd, 4, 8) == 0xFF &&
              m.regs().v.csr.vstart == 0,
          "Zvkt gather preserves prestart, applies mask/tail policies, and clears vstart");
}

CVMT_CASE(vector_integer_vrgatherei16_indices_mask_vstart_overlap_and_gating) {
    vm64 m{0x4000};
    configure_full(m, (1u << 6) | (1u << 7)); // e8,m1, vma=1, vta=1
    for (unsigned i = 0; i < 16; ++i) put(m.regs().v.reg, 12, i, 8, 0x40 + i);
    const std::array<unsigned, 4> indices{15, 16, 0xFFFF, 3};
    for (unsigned i = 0; i < indices.size(); ++i) put(m.regs().v.reg, 4, i, 16, indices[i]);
    m.regs().v.csr.vl = 4;
    check(!execute(m, permute_inst(0x0E, 0, 8, 4, 12)), "vrgatherei16.vv executes for e8 data");
    check(get(m.regs().v.reg, 8, 0, 8) == 0x4F &&
          get(m.regs().v.reg, 8, 1, 8) == 0 &&
          get(m.regs().v.reg, 8, 2, 8) == 0 &&
          get(m.regs().v.reg, 8, 3, 8) == 0x43,
          "vrgatherei16 uses unsigned 16-bit indices and zero-fills indices outside VLMAX");

    configure_full(m, (1u << 6) | (1u << 7));
    for (unsigned i = 0; i < 16; ++i) put(m.regs().v.reg, 12, i, 8, 0x60 + i);
    for (unsigned i = 0; i < 4; ++i) put(m.regs().v.reg, 4, i, 16, i + 1);
    put(m.regs().v.reg, 0, 0, 1, 1);
    put(m.regs().v.reg, 0, 1, 1, 0);
    put(m.regs().v.reg, 0, 2, 1, 1);
    put(m.regs().v.reg, 4, 2, 16, 0xFFFF);
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    check(!execute(m, permute_inst(0x0E, 0, 8, 4, 12, false)),
          "masked vrgatherei16 resumes from vstart");
    check(get(m.regs().v.reg, 8, 0, 8) == 0x4F &&
          get(m.regs().v.reg, 8, 1, 8) == 0xFF &&
          get(m.regs().v.reg, 8, 2, 8) == 0 &&
          get(m.regs().v.reg, 8, 3, 8) == 0xFF,
          "vrgatherei16 applies prestart, mask agnostic, gather bounds, and tail policies");
    check(m.regs().v.csr.vstart == 0, "vrgatherei16 clears vstart after completion");

    configure_full(m, (1u << 3) | (1u << 6)); // e16,m1, vta=1
    for (unsigned i = 0; i < 8; ++i) put(m.regs().v.reg, 12, i, 16, 0x120 + i);
    const std::array<unsigned, 4> e16_indices{7, 8, 0xFFFF, 2};
    for (unsigned i = 0; i < e16_indices.size(); ++i) put(m.regs().v.reg, 4, i, 16, e16_indices[i]);
    m.regs().v.csr.vl = 4;
    check(!execute(m, permute_inst(0x0E, 0, 8, 4, 12)), "vrgatherei16.vv executes for e16 data");
    check(get(m.regs().v.reg, 8, 0, 16) == 0x127 &&
          get(m.regs().v.reg, 8, 1, 16) == 0 &&
          get(m.regs().v.reg, 8, 2, 16) == 0 &&
          get(m.regs().v.reg, 8, 3, 16) == 0x122,
          "e16 gather indexes are 16-bit and out-of-range values produce zero");

    const auto bad_funct3 = execute(m, permute_inst(0x0E, 1, 8, 4, 12));
    check(bad_funct3 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct3),
          "vrgatherei16 rejects reserved funct3 encoding");
    const auto data_overlap = execute(m, permute_inst(0x0E, 0, 12, 4, 12));
    check(data_overlap && std::holds_alternative<cvm2::illegal_instruction>(*data_overlap),
          "vrgatherei16 rejects vd overlap with vs2");
    const auto index_overlap = execute(m, permute_inst(0x0E, 0, 4, 4, 12));
    check(index_overlap && std::holds_alternative<cvm2::illegal_instruction>(*index_overlap),
          "vrgatherei16 rejects vd overlap with the index group");

    configure_full(m, 1u); // e8,m2: 16-bit indices have EMUL=m4
    const auto misaligned_index_group = execute(m, permute_inst(0x0E, 0, 8, 6, 16));
    check(misaligned_index_group &&
          std::holds_alternative<cvm2::illegal_instruction>(*misaligned_index_group),
          "vrgatherei16 rejects misaligned index EMUL group");

    // With SEW=32 the index group has EMUL=mf2 and the data group EMUL=m1.
    // Disjoint groups are legal, while using one register for both sources
    // would read it at EEW=16 and EEW=32 in the same instruction.
    configure_full(m, 2u << 3); // e32,m1
    m.regs().v.csr.vl = 2;
    put(m.regs().v.reg, 4, 0, 16, 1);
    put(m.regs().v.reg, 4, 1, 16, 0);
    put(m.regs().v.reg, 12, 0, 32, 0x1234);
    put(m.regs().v.reg, 12, 1, 32, 0x5678);
    check(!execute(m, permute_inst(0x0E, 0, 8, 4, 12)),
          "vrgatherei16 permits disjoint index and data groups at SEW=32");
    const auto mixed_eew_source_overlap =
        execute(m, permute_inst(0x0E, 0, 8, 12, 12));
    check(mixed_eew_source_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*mixed_eew_source_overlap),
          "vrgatherei16 rejects vs1/vs2 overlap at SEW=32 when their EEWs differ");

    configure_full(m, 1u << 3); // e16,m1; data and index EEW are both 16.
    m.regs().v.csr.vl = 2;
    put(m.regs().v.reg, 12, 0, 16, 1);
    put(m.regs().v.reg, 12, 1, 16, 0);
    check(!execute(m, permute_inst(0x0E, 0, 8, 12, 12)),
          "vrgatherei16 permits overlapping same-EEW data and index sources");
    check(get(m.regs().v.reg, 8, 0, 16) == 0 && get(m.regs().v.reg, 8, 1, 16) == 1,
          "vrgatherei16 reads same-EEW overlapping sources correctly");

    vm_plain plain{0x4000};
    const auto disabled = execute(plain, permute_inst(0x0E, 0, 8, 4, 12));
    check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
          "vrgatherei16 is gated when V is disabled");
}

CVMT_CASE(vector_integer_zvkt_vrgatherei16_e64_fractional_index_emul) {
    vm64_zvkt m{0x4000};
    configure_full(m, 3u << 3); // e64,m1; 16-bit index EMUL=mf4
    m.regs().v.csr.vl = 2;
    put(m.regs().v.reg, 12, 0, 64, 0x0123'4567'89AB'CDEF);
    put(m.regs().v.reg, 12, 1, 64, 0xFEDC'BA98'7654'3210);
    put(m.regs().v.reg, 4, 0, 16, 0); // first source element
    put(m.regs().v.reg, 4, 1, 16, 1); // VLMAX - 1
    check(!execute(m, permute_inst(0x0E, 0, 8, 4, 12)),
          "Zvkt vrgatherei16 accepts e64 with fractional index EMUL");
    check(get(m.regs().v.reg, 8, 0, 64) == 0x0123'4567'89AB'CDEF &&
              get(m.regs().v.reg, 8, 1, 64) == 0xFEDC'BA98'7654'3210,
          "e64 vrgatherei16 selects index zero and VLMAX-1");

    put(m.regs().v.reg, 4, 0, 16, 2); // VLMAX
    put(m.regs().v.reg, 4, 1, 16, 0xFFFF);
    m.regs().pc = code;
    check(!execute(m, permute_inst(0x0E, 0, 8, 4, 12)),
          "e64 vrgatherei16 executes with out-of-range 16-bit indices");
    check(get(m.regs().v.reg, 8, 0, 64) == 0 && get(m.regs().v.reg, 8, 1, 64) == 0,
          "e64 vrgatherei16 zero-fills VLMAX and 0xffff indices");
}

CVMT_CASE(vector_integer_compress_multi_register_overlap_boundaries) {
    vm64 m{0x4000};
    configure_full(m, 1u << 6 | 1u); // e8,m2, tail agnostic.
    m.regs().v.csr.vl = 4;
    constexpr unsigned vd = 8, selector = 12, data = 16;
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(m.regs().v.reg, data, lane, 8, 0x40u + lane);
        put(m.regs().v.reg, selector, lane, 1, (lane == 0 || lane == 2));
    }

    check(!execute(m, permute_inst(0x17, 2, vd, selector, data)),
          "vcompress permits disjoint aligned LMUL=m2 source groups");
    check(get(m.regs().v.reg, vd, 0, 8) == 0x40 &&
              get(m.regs().v.reg, vd, 1, 8) == 0x42 &&
              get(m.regs().v.reg, vd, 2, 8) == 0xFF,
          "LMUL=m2 vcompress packs selected lanes and applies tail policy");

    const auto compress_mask_group_overlap = execute(m, permute_inst(0x17, 2, vd, vd + 1, data));
    check(compress_mask_group_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*compress_mask_group_overlap),
          "vcompress rejects selection mask overlap with the high register of vd group");
    const auto compress_data_group_overlap = execute(m, permute_inst(0x17, 2, data, selector, data));
    check(compress_data_group_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*compress_data_group_overlap),
          "vcompress rejects overlap with the aligned LMUL=m2 data group");
    const auto compress_destination_overflow = execute(m, permute_inst(0x17, 2, 31, selector, data));
    check(compress_destination_overflow &&
              std::holds_alternative<cvm2::illegal_instruction>(*compress_destination_overflow),
          "vcompress rejects a destination group extending beyond v31");
}

CVMT_CASE(vector_integer_compress_data_and_selector_source_alias) {
    vm64 m{0x4000};
    configure_full(m, 1u << 6 | 1u); // e8,m2, tail agnostic.
    m.regs().v.csr.vl = 4;
    constexpr unsigned vd = 8, source_and_selector = 16;
    put(m.regs().v.reg, source_and_selector, 0, 8, 0x05);
    put(m.regs().v.reg, source_and_selector, 1, 8, 0x02);
    put(m.regs().v.reg, source_and_selector, 2, 8, 0x03);
    put(m.regs().v.reg, source_and_selector, 3, 8, 0x04);

    check(!execute(m, permute_inst(0x17, 2, vd, source_and_selector, source_and_selector)),
          "vcompress permits vs2 and selector mask to share a source register");
    check(get(m.regs().v.reg, vd, 0, 8) == 0x05 &&
              get(m.regs().v.reg, vd, 1, 8) == 0x03 &&
              get(m.regs().v.reg, vd, 2, 8) == 0xFF,
          "vcompress reads aliased data and selector operands before destination writeback");
}

CVMT_CASE(vector_integer_compress_iota_vid_and_v_gating) {
    vm64 m{0x4000};
    configure_full(m, 1u << 6); // e8,m1, vta=1
    for (unsigned i = 0; i < 16; ++i) put(m.regs().v.reg, 6, i, 8, 0x30 + i);
    for (unsigned i = 0; i < 16; ++i) put(m.regs().v.reg, 4, i, 1, (i % 2) == 0);
    m.regs().v.csr.vl = 6;
    check(!execute(m, permute_inst(0x17, 2, 8, 4, 6)), "vcompress.vm executes with vm=1");
    check(get(m.regs().v.reg, 8, 0, 8) == 0x30 && get(m.regs().v.reg, 8, 1, 8) == 0x32 &&
          get(m.regs().v.reg, 8, 2, 8) == 0x34 && get(m.regs().v.reg, 8, 3, 8) == 0xFF,
          "vcompress packs selected lanes and applies tail agnostic policy");

    const auto before_reserved_vm = m.regs().v.reg;
    const auto reserved_vm = execute(m, permute_inst(0x17, 2, 8, 4, 6, false));
    check(reserved_vm && std::holds_alternative<cvm2::illegal_instruction>(*reserved_vm),
          "vcompress.vm rejects the reserved vm=0 encoding");
    check(m.regs().pc == code && m.regs().v.csr.vstart == 0 &&
              m.regs().v.reg == before_reserved_vm,
          "reserved vcompress encoding traps without changing vector state");

    m.regs().v.csr.vstart = 1;
    const auto bad_compress_start = execute(m, permute_inst(0x17, 2, 8, 4, 6));
    check(bad_compress_start && std::holds_alternative<cvm2::illegal_instruction>(*bad_compress_start),
          "vcompress rejects nonzero vstart");

    configure_full(m, 0);
    const auto compress_data_overlap = execute(m, permute_inst(0x17, 2, 6, 4, 6));
    check(compress_data_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*compress_data_overlap),
          "vcompress rejects destination overlap with its data source");
    const auto compress_mask_overlap = execute(m, permute_inst(0x17, 2, 4, 4, 6));
    check(compress_mask_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*compress_mask_overlap),
          "vcompress rejects destination overlap with its selection mask");

    configure_full(m, 0);
    m.regs().v.csr.vl = 6;
    for (unsigned i = 0; i < 6; ++i) put(m.regs().v.reg, 4, i, 1, (i == 1 || i == 2 || i == 5));
    check(!execute(m, permute_inst(0x14, 2, 8, 0x10, 4)), "viota.m executes");
    const std::array<unsigned, 6> iota{0, 0, 1, 2, 2, 2};
    for (unsigned i = 0; i < iota.size(); ++i)
        check(get(m.regs().v.reg, 8, i, 8) == iota[i], "viota counts selected mask bits before each lane");
    m.regs().v.csr.vstart = 1;
    const auto bad_iota_start = execute(m, permute_inst(0x14, 2, 8, 0x10, 4));
    check(bad_iota_start && std::holds_alternative<cvm2::illegal_instruction>(*bad_iota_start),
          "viota rejects nonzero vstart");

    configure_full(m, 1u << 6);
    m.regs().v.csr.vl = 4; m.regs().v.csr.vstart = 1;
    check(!execute(m, permute_inst(0x14, 2, 8, 0x11, 0)), "vid.v executes from nonzero vstart");
    check(get(m.regs().v.reg, 8, 0, 8) == 0 && get(m.regs().v.reg, 8, 1, 8) == 1 &&
          get(m.regs().v.reg, 8, 2, 8) == 2 && get(m.regs().v.reg, 8, 3, 8) == 3 &&
          get(m.regs().v.reg, 8, 4, 8) == 0xFF, "vid writes lane indices from vstart and applies vta");

    vm_plain plain{0x4000};
    const auto disabled = execute(plain, permute_inst(0x0C, 3, 8, 0, 6));
    check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
          "integer permutation instructions are gated when V is disabled");
}

CVMT_CASE(vector_whole_register_moves_byte_restart_alignment_and_gating) {
    vm64 m{0x4000};
    const std::array<std::array<unsigned, 2>, 4> forms{{
        {0, 1}, {1, 2}, {3, 4}, {7, 8}
    }};
    for (const auto& form : forms) {
        const unsigned simm = form[0];
        const unsigned nreg = form[1];
        for (unsigned r = 0; r < 32; ++r) {
            m.regs().v.reg[r][0] = 0x1020304050607080ull + r;
            m.regs().v.reg[r][1] = 0x8877665544332200ull + r;
        }
        m.regs().v.csr.vtype = std::uint64_t{1} << 63; // legal vill encoding
        m.regs().v.csr.vl = 0;
        m.regs().v.csr.vstart = 0;
        const auto source_before = m.regs().v.reg;
        check(!execute(m, whole_register_move_inst(16, simm, 8)),
              "whole-register move accepts each legal NREG with vill and vl=0");
        for (unsigned i = 0; i < nreg * 16; ++i)
            check(get(m.regs().v.reg, 16, i, 8) == get(source_before, 8, i, 8),
                  "whole-register move copies every byte in the register group");
        check(m.regs().v.csr.vtype == (std::uint64_t{1} << 63) &&
              m.regs().v.csr.vl == 0 && m.regs().v.csr.vstart == 0,
              "whole-register move ignores vtype and vl and clears vstart");
    }

    for (unsigned r = 0; r < 32; ++r) {
        m.regs().v.reg[r][0] = 0x1111000000000000ull + r;
        m.regs().v.reg[r][1] = 0x2222000000000000ull + r;
    }
    m.regs().v.csr.vtype = 0; // e8: vstart counts byte elements for this restart case.
    m.regs().v.csr.vl = 1;
    m.regs().v.csr.vstart = 5;
    const auto restart_source = m.regs().v.reg;
    const auto restart_destination = m.regs().v.reg;
    check(!execute(m, whole_register_move_inst(16, 1, 8)),
          "whole-register move resumes from a nonzero byte vstart");
    for (unsigned i = 0; i < 32; ++i) {
        const auto expected = i < 5 ? get(restart_destination, 16, i, 8)
                                    : get(restart_source, 8, i, 8);
        check(get(m.regs().v.reg, 16, i, 8) == expected,
              "whole-register move preserves prestart bytes and copies remaining bytes");
    }
    check(m.regs().v.csr.vstart == 0 && m.regs().v.csr.vtype == 0 &&
          m.regs().v.csr.vl == 1,
          "whole-register move restart leaves vtype and vl unchanged");

    for (const unsigned sew : {32u, 64u}) {
        configure_full(m, sew == 32 ? (2u << 3) : (3u << 3));
        m.regs().v.csr.vl = 1;
        const unsigned start = sew == 32 ? 3u : 1u;
        m.regs().v.csr.vstart = start;
        for (unsigned r = 0; r < 2; ++r) {
            for (unsigned lane = 0; lane < 2; ++lane) {
                m.regs().v.reg[8 + r][lane] =
                    0x1020304050607080ull + (r * 2 + lane) * 0x1111111111111111ull;
                m.regs().v.reg[16 + r][lane] =
                    0xFFEEDDCCBBAA9988ull - (r * 2 + lane) * 0x0101010101010101ull;
            }
        }
        const auto width_source = m.regs().v.reg;
        const auto width_destination = m.regs().v.reg;
        const std::uint64_t evl = 2 * 128 / sew;
        check(!execute(m, whole_register_move_inst(16, 1, 8)),
              "whole-register move resumes using current SEW element indices");
        for (std::uint64_t i = 0; i < evl; ++i) {
            const auto expected = i < start ? get(width_destination, 16, i, sew)
                                            : get(width_source, 8, i, sew);
            check(get(m.regs().v.reg, 16, i, sew) == expected,
                  "whole-register move uses SEW-sized elements for vstart restart");
        }
        check(m.regs().v.csr.vstart == 0 && m.regs().v.csr.vl == 1,
              "SEW-dependent whole-register move clears vstart and ignores vl");
    }

    m.regs().v.csr.vtype = 0; // e8 NREG=2 permits vstart=7.
    m.regs().v.csr.vstart = 7;
    const auto same_group_before = m.regs().v.reg;
    check(!execute(m, whole_register_move_inst(8, 1, 8)),
          "whole-register move with identical groups is a no-op");
    check(m.regs().v.reg == same_group_before && m.regs().v.csr.vstart == 0,
          "identical whole-register groups preserve data and complete vstart");

    const auto expect_illegal = [&](std::uint32_t inst, const char* message) {
        const auto result = execute(m, inst);
        check(result && std::holds_alternative<cvm2::illegal_instruction>(*result), message);
    };
    m.regs().v.csr.vstart = 0;
    expect_illegal(whole_register_move_inst(8, 2, 8),
                   "whole-register move rejects reserved simm");
    expect_illegal(whole_register_move_inst(6, 3, 8),
                   "vmv4r rejects misaligned destination group");
    expect_illegal(whole_register_move_inst(8, 7, 12),
                   "vmv8r rejects misaligned source group");
    expect_illegal(whole_register_move_inst(8, 0, 8, false),
                   "whole-register move requires vm=1");
    m.regs().v.csr.vtype = 0; // e8 NREG=2 has EVL=32 elements.
    m.regs().v.csr.vstart = 32;
    expect_illegal(whole_register_move_inst(16, 1, 8),
                   "whole-register move rejects vstart at EVL");

    vm_plain plain{0x4000};
    const auto disabled = execute(plain, whole_register_move_inst(0, 0, 0));
    check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
          "whole-register moves are statically gated when V is disabled");
}


CVMT_CASE(vector_integer_sign_and_zero_extend_forms) {
    vm64 m{0x4000};
    configure_full(m, 1u << 3); // e16,m1, VL=8.
    constexpr unsigned source = 4;
    constexpr unsigned dest = 12;
    constexpr std::array<std::uint8_t, 8> values{
        0x00, 0x01, 0x7f, 0x80, 0x81, 0xfe, 0xff, 0x55};
    for (unsigned i = 0; i < values.size(); ++i)
        put(m.regs().v.reg, source, i, 8, values[i]);

    constexpr std::array<std::array<unsigned, 3>, 6> forms{{
        {{6, 2, 16}}, {{4, 4, 32}}, {{2, 8, 64}},
        {{7, 2, 16}}, {{5, 4, 32}}, {{3, 8, 64}}
    }};
    for (const auto form : forms) {
        const unsigned selector = form[0];
        const unsigned sew = form[2];
        // Set the required SEW, preserving LMUL=1.
        configure_full(m, ((sew / 8u == 2u ? 1u : sew / 8u == 4u ? 2u : 3u) << 3));
        check(!execute(m, integer_extend_inst(selector, dest, source)),
              "integer extension form executes at its minimum SEW");
        for (unsigned i = 0; i < 16u / (sew / 8u); ++i) {
            const std::uint64_t input = values[i];
            const bool is_signed = selector & 1u;
            const std::uint64_t expected = is_signed && (input & 0x80u)
                ? input | (~std::uint64_t{0} << 8u) : input;
            check(get(m.regs().v.reg, dest, i, sew) == (expected & mask_for(sew)),
                  "integer extension applies source width and signedness");
        }
    }

    configure_full(m, 1u << 3); // e16,m1
    m.regs().v.reg[0][0] = 0b0101u;
    for (unsigned i = 0; i < 8; ++i)
        put(m.regs().v.reg, dest, i, 16, 0x1234);
    for (unsigned i = 0; i < values.size(); ++i)
        put(m.regs().v.reg, source, i, 8, values[i]);
    check(!execute(m, integer_extend_inst(7, dest, source, false)),
          "masked vsext.vf2 executes");
    check(get(m.regs().v.reg, dest, 0, 16) == 0 &&
          get(m.regs().v.reg, dest, 1, 16) == 0x1234 &&
          get(m.regs().v.reg, dest, 2, 16) == 0x7f &&
          get(m.regs().v.reg, dest, 3, 16) == 0x1234,
          "masked extension honors v0 and sign extension");

    const auto reserved_selector = execute(m, integer_extend_inst(1, dest, source));
    check(reserved_selector && std::holds_alternative<cvm2::illegal_instruction>(*reserved_selector),
          "integer extension rejects reserved selectors");

    configure_full(m, 2u << 3); // e32,m1: vf8 would require unsupported EEW=4.
    const auto too_narrow = execute(m, integer_extend_inst(2, dest, source));
    check(too_narrow && std::holds_alternative<cvm2::illegal_instruction>(*too_narrow),
          "integer extension rejects source EEW below eight bits");
    configure_full(m, 1u << 3);
    const auto masked_v0_source = execute(m, integer_extend_inst(7, dest, 0, false));
    check(masked_v0_source &&
              std::holds_alternative<cvm2::illegal_instruction>(*masked_v0_source),
          "masked integer extension rejects source overlap with v0 mask");

    // e16,m2: vf2 source EMUL=m1 may overlap only the high half of vd.
    configure_full(m, (1u << 3) | 1u);
    put(m.regs().v.reg, 9, 0, 8, 0x80);
    check(!execute(m, integer_extend_inst(7, 8, 9)),
          "integer extension permits legal high-half overlap");
    check(get(m.regs().v.reg, 8, 0, 16) == 0xff80,
          "legal extension overlap reads the original source");
    const auto low_overlap = execute(m, integer_extend_inst(7, 8, 8));
    check(low_overlap && std::holds_alternative<cvm2::illegal_instruction>(*low_overlap),
          "integer extension rejects low-half destination overlap");
}


CVMT_CASE(vector_integer_zvkt_extend_signedness_boundaries) {
    vm64_zvkt m{0x4000};
    constexpr unsigned source = 4, dest = 12;
    constexpr std::array<std::array<unsigned, 2>, 3> forms{{
        {{6, 16}}, {{4, 32}}, {{2, 64}}
    }};

    for (const auto form : forms) {
        const unsigned zero_selector = form[0];
        const unsigned sew = form[1];
        const unsigned lanes = 128u / sew;
        const std::uint64_t source_mask = 0xFFu;
        const std::array<std::uint64_t, 4> values{0x00, 0x7F, 0x80, 0xFF};
        configure_full(m, (sew == 16 ? 1u : sew == 32 ? 2u : 3u) << 3);
        m.regs().v.csr.vl = lanes;
        for (unsigned lane = 0; lane < lanes; ++lane)
            put(m.regs().v.reg, source, lane, 8, values[(lane + 4u - lanes) % 4u]);

        for (const unsigned selector : {zero_selector, zero_selector + 1u}) {
            check(!execute(m, integer_extend_inst(selector, dest, source)),
                  "Zvkt zero/sign extension executes at each supported ratio");
            for (unsigned lane = 0; lane < lanes; ++lane) {
                const std::uint64_t input = values[(lane + 4u - lanes) % 4u];
                const bool sign = (selector & 1u) != 0 && (input & 0x80u) != 0;
                const std::uint64_t expected = sign
                    ? input | (mask_for(sew) ^ source_mask)
                    : input;
                check(get(m.regs().v.reg, dest, lane, sew) == expected,
                      "Zvkt extension preserves sign-bit boundary results");
            }
        }
    }
}

CVMT_CASE(vector_integer_carry_mask_alias_restart_and_encoding) {
    constexpr unsigned vd = 0, vs2 = 8;
    constexpr auto carry_inst = [](unsigned funct6, unsigned funct3, unsigned vd,
                                   unsigned operand, unsigned source, bool vm) {
        return ((funct6 & 0x3Fu) << 26) | ((source & 31u) << 20) |
               ((operand & 31u) << 15) | ((funct3 & 7u) << 12) |
               (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    };

    vm64 m{0x4000};
    configure_full(m, 0); // e8,m1; mask-result tails are agnostic.
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    // vm=0 supplies carry-in from v0; it does not predicate execution.
    // Destination v0 aliases that carry-in source and must use the snapshot.
    m.regs().v.reg[0][0] = 0b1011; // prestart=1, lane1 carry=1, lane2=0, lane3=1.
    for (unsigned lane = 0; lane < 4; ++lane)
        put(m.regs().v.reg, vs2, lane, 8, 0xFF);
    const auto vmadc_vi_v0 = carry_inst(0x11, 3, vd, 0, vs2, false);
    check(!execute(m, vmadc_vi_v0), "vmadc.vi uses v0 as carry-in while writing v0");
    check((m.regs().v.reg[0][0] & 0xFFFFu) == 0xFFFBu,
          "vmadc.vi snapshots aliased carry-in, resumes at vstart, and agnostic-fills mask tails");
    check(m.regs().v.csr.vstart == 0,
          "vmadc.vi clears vstart after completing the restarted mask result");

    // Carry-in instructions reserve vm=1; accepting it would silently change
    // the encoded operation into an instruction with no carry-in.
    m.regs().v.csr.vstart = 0;
    const auto before = m.regs().v.reg;
    const auto bad_vadc_vm = execute(m, carry_inst(0x10, 0, 8, 12, vs2, true));
    check(bad_vadc_vm && std::holds_alternative<cvm2::illegal_instruction>(*bad_vadc_vm),
          "vadc.vv rejects the reserved vm=1 encoding");
    check(m.regs().v.reg == before && m.regs().v.csr.vstart == 0,
          "reserved vadc encoding leaves vector state unchanged");
}

CVMT_CASE(vector_mask_unary_population_first_and_prefix_forms) {
    vm64 m{0x4000};
    configure_full(m, 0); // e8,m1, VLMAX=16
    m.regs().v.csr.vl = 8;
    m.regs().v.csr.vstart = 0;
    m.regs().v.reg[4][0] = 0xB4; // set bits at 2,4,5,7
    check(!execute(m, mask_unary_inst(16, 5, 4, 0x10)), "vcpop.m executes");
    check(m.regs().x.ld(5) == 4 && m.regs().v.csr.vstart == 0,
          "vcpop.m counts set mask elements from zero to vl");
    m.regs().v.csr.vstart = 0;
    check(!execute(m, mask_unary_inst(17, 6, 4, 0x10)), "vfirst.m executes");
    check(m.regs().x.ld(6) == 2, "vfirst.m returns the first set index");
    m.regs().v.reg[4][0] = 0;
    check(!execute(m, mask_unary_inst(17, 6, 4, 0x10)), "vfirst.m executes with no set element");
    check(m.regs().x.ld(6) == ~std::uint64_t{0}, "vfirst.m returns XLEN all-ones when no bit is set");
    m.regs().v.reg[0][0] = (1u << 2) | (1u << 7);
    m.regs().v.reg[4][0] = 0xB4;
    check(!execute(m, mask_unary_inst(16, 5, 4, 0x10, 2, false)) && m.regs().x.ld(5) == 2,
          "masked vcpop.m counts only set bits in active lanes");
    check(!execute(m, mask_unary_inst(17, 6, 4, 0x10, 2, false)) && m.regs().x.ld(6) == 2,
          "masked vfirst.m finds the first set bit in an active lane");

    // These mask scalar operations cannot be restarted from a nonzero vstart.
    for (const unsigned selector : {16u, 17u}) {
        m.regs().v.csr.vstart = 1;
        m.regs().x.st(5, 0x1234);
        m.regs().x.st(6, 0x5678);
        const auto before = m.regs().v.reg;
        const auto rejected = execute(m, mask_unary_inst(selector, 5, 4, 0x10));
        check(rejected && std::holds_alternative<cvm2::illegal_instruction>(*rejected),
              "vcpop.m and vfirst.m reject nonzero vstart");
        check(m.regs().v.csr.vstart == 0 && m.regs().v.reg == before &&
                  m.regs().x.ld(5) == 0x1234,
              "rejected mask scalar instruction preserves architectural state");
    }
    m.regs().v.csr.vstart = 0;

    configure_full(m, 0); // tail undisturbed policy; mask-result tail bits are still agnostic.
    m.regs().v.csr.vl = 8;
    m.regs().v.csr.vstart = 0;
    m.regs().v.reg[4][0] = (1u << 2) | (1u << 5);
    m.regs().v.reg[8][0] = 1u; // initial destination contents are overwritten for active lanes.
    check(!execute(m, mask_unary_inst(1, 8, 4, 0x14, 2, true)), "vmsbf.m executes from vstart zero");
    check((m.regs().v.reg[8][0] & 0xFFFFu) == 0xFF03u,
          "vmsbf.m sets prefix before first one and agnostic-fills tail");
    check(m.regs().v.csr.vstart == 0, "vmsbf.m clears vstart");

    m.regs().v.csr.vstart = 0;
    m.regs().v.reg[8][0] = 0;
    check(!execute(m, mask_unary_inst(3, 8, 4, 0x14)), "vmsif.m executes");
    check((m.regs().v.reg[8][0] & 0xFFFFu) == 0xFF07u,
          "vmsif.m includes the first set bit");
    m.regs().v.reg[8][0] = 0;
    check(!execute(m, mask_unary_inst(2, 8, 4, 0x14)), "vmsof.m executes");
    check((m.regs().v.reg[8][0] & 0xFFFFu) == 0xFF04u,
          "vmsof.m sets only the first set bit");
    m.regs().v.reg[4][0] = 0;
    check(!execute(m, mask_unary_inst(1, 8, 4, 0x14)), "vmsbf.m executes with empty source mask");
    check((m.regs().v.reg[8][0] & 0xFFFFu) == 0xFFFFu,
          "vmsbf.m fills active and tail prefix bits when no bit is set");
    // With no source bit, vmsif marks all active lanes; vmsof marks none.
    m.regs().v.reg[4][0] = 0;
    for (const auto& [selector, expected] : {std::pair{3u, 0xFFFFu}, std::pair{2u, 0xFF00u}}) {
        m.regs().v.reg[8][0] = 0;
        check(!execute(m, mask_unary_inst(selector, 8, 4, 0x14)),
              "mask prefix executes with no source bit");
        check((m.regs().v.reg[8][0] & 0xFFFFu) == expected,
              "no-bit vmsif sets active lanes while vmsof leaves them clear");
    }

    // Exercise the first and last active positions for all three forms.
    for (const auto& [source, expected_before, expected_including, expected_only] : {
             std::tuple{std::uint64_t{1} << 0, 0xFF00u, 0xFF01u, 0xFF01u},
             std::tuple{std::uint64_t{1} << 7, 0xFF7Fu, 0xFFFFu, 0xFF80u}}) {
        m.regs().v.reg[4][0] = source;
        const std::array cases{std::pair{1u, expected_before},
                               std::pair{3u, expected_including},
                               std::pair{2u, expected_only}};
        for (const auto& [selector, expected] : cases) {
            m.regs().v.reg[8][0] = 0;
            check(!execute(m, mask_unary_inst(selector, 8, 4, 0x14)),
                  "mask prefix executes with first/late source bit");
            check((m.regs().v.reg[8][0] & 0xFFFFu) == expected,
                  "mask prefix result matches first/late-bit lane and tail semantics");
        }
    }
    // Masked prefix operations find the first set bit among active lanes only.
    constexpr std::array masked_vma0{std::pair{1u, 0x07u}, std::pair{2u, 0x0Du},
                                     std::pair{3u, 0x0Fu}};
    for (const auto& [selector, active_result] : masked_vma0) {
        configure_full(m, 0); // vma=0: masked-off destination lanes are undisturbed.
        m.regs().v.csr.vl = 8;
        m.regs().v.reg[0][0] = 0b10101010;
        m.regs().v.reg[4][0] = (1u << 3) | (1u << 6); // lane 6 is masked off.
        m.regs().v.reg[8][0] = 0xA5;
        check(!execute(m, mask_unary_inst(selector, 8, 4, 0x14, 2, false)),
              "masked prefix executes with vma=0");
        check((m.regs().v.reg[8][0] & 0xFFu) == active_result,
              "masked prefix ignores masked source bits and preserves masked-off lanes");
    }

    constexpr std::array masked_vma1{std::pair{1u, 0x57u}, std::pair{2u, 0x5Du},
                                     std::pair{3u, 0x5Fu}};
    for (const auto& [selector, active_result] : masked_vma1) {
        configure_full(m, 1u << 7); // vma=1 makes masked-off body elements agnostic.
        m.regs().v.csr.vl = 8;
        m.regs().v.reg[0][0] = 0b10101010;
        m.regs().v.reg[4][0] = 1u << 3;
        m.regs().v.reg[8][0] = 0;
        check(!execute(m, mask_unary_inst(selector, 8, 4, 0x14, 2, false)),
              "masked prefix executes with vma=1");
        check((m.regs().v.reg[8][0] & 0xFFu) == active_result,
              "masked prefix sets masked-off lanes under vma");
    }
    const auto bad_selector = execute(m, mask_unary_inst(4, 8, 4, 0x14));
    check(bad_selector && std::holds_alternative<cvm2::illegal_instruction>(*bad_selector),
          "mask prefix dispatcher rejects reserved selectors");

    for (const unsigned selector : {1u, 2u, 3u}) {
        m.regs().v.csr.vstart = 1;
        m.regs().v.reg[8][0] = 0x1357;
        const auto before = m.regs().v.reg;
        const auto rejected = execute(m, mask_unary_inst(selector, 8, 4, 0x14));
        check(rejected && std::holds_alternative<cvm2::illegal_instruction>(*rejected),
              "vmsbf.m, vmsif.m, and vmsof.m reject nonzero vstart");
        check(m.regs().v.csr.vstart == 0 && m.regs().v.reg == before,
              "rejected mask prefix instruction reports vstart zero");
    }

    for (const unsigned selector : {1u, 2u, 3u}) {
        m.regs().v.csr.vstart = 3;
        const auto before = m.regs().v.reg;
        const auto rejected = execute(m, mask_unary_inst(selector, 8, 8, 0x14));
        check(rejected && std::holds_alternative<cvm2::illegal_instruction>(*rejected) &&
                  m.regs().v.csr.vstart == 0 && m.regs().v.reg == before,
              "mask prefix reports zero vstart even when overlap is also illegal");
    }

    m.regs().v.csr.vstart = 4;
    m.regs().v.csr.vtype = std::uint64_t{1} << 63;
    const auto invalid_type_before = m.regs().v.reg;
    const auto invalid_type_trap = execute(m, mask_unary_inst(1, 8, 4, 0x14));
    check(invalid_type_trap &&
              std::holds_alternative<cvm2::illegal_instruction>(*invalid_type_trap) &&
              m.regs().v.csr.vstart == 0 && m.regs().v.reg == invalid_type_before,
          "mask prefix reports zero vstart when illegal vtype is also present");
    configure_full(m, 1u << 7);

    m.regs().v.csr.vstart = 0;
    for (const unsigned selector : {1u, 2u, 3u}) {
        const auto before = m.regs().v.reg;
        const auto rejected = execute(m, mask_unary_inst(selector, 8, 8, 0x14));
        check(rejected && std::holds_alternative<cvm2::illegal_instruction>(*rejected),
              "mask prefix instructions reject vd overlapping vs2");
        check(m.regs().v.reg == before,
              "overlapping mask prefix instruction preserves vector state");
    }

    const auto before_v0_destination = m.regs().v.reg;
    const auto bad_mask_destination = execute(m, mask_unary_inst(1, 0, 4, 0x14, 2, false));
    check(bad_mask_destination &&
              std::holds_alternative<cvm2::illegal_instruction>(*bad_mask_destination) &&
              m.regs().v.reg == before_v0_destination,
          "masked prefix instructions reject v0 as destination");
}

// The mask-prefix selector field has the ratified RVV encoding:
// vs1=1 vmsbf.m (before first), vs1=2 vmsof.m (only first), vs1=3 vmsif.m
// (through first inclusive). glibc 2.44's RVV strcpy/strcat inner loop uses
// `vmsif.m v0,v1` (0x5211a057) plus masked `vse8.v v8,(a2),v0.t` (0x00060427);
// with the previous swapped mapping the predicate covered only the NUL byte.
CVMT_CASE(vector_integer_mask_prefix_glibc_encodings) {
    vm64 m{0x4000};
    constexpr std::uint32_t vmsbf = 0x5210a057u; // vmsbf.m v0, v1
    constexpr std::uint32_t vmsof = 0x52112057u; // vmsof.m v0, v1
    constexpr std::uint32_t vmsif = 0x5211a057u; // vmsif.m v0, v1
    configure_full(m, (1u << 7) | (1u << 6));    // e8, m1, vma=1, vta=1
    check(m.regs().v.csr.vl == 16, "e8,m1 has vl 16");

    for (auto& r : m.regs().v.reg)
        r = {};
    m.regs().v.reg[1][0] = std::uint64_t{1} << 2; // first set source bit at lane 2
    check(!execute(m, vmsbf), "vmsbf.m executes");
    check((m.regs().v.reg[0][0] & 0xFFFFu) == 0x0003u,
          "vmsbf.m sets lanes strictly before the first set bit");
    m.regs().v.reg[0][0] = 0;
    check(!execute(m, vmsof), "vmsof.m executes");
    check((m.regs().v.reg[0][0] & 0xFFFFu) == 0x0004u,
          "vmsof.m sets only the first set bit");
    m.regs().v.reg[0][0] = 0;
    check(!execute(m, vmsif), "vmsif.m executes");
    check((m.regs().v.reg[0][0] & 0xFFFFu) == 0x0007u,
          "vmsif.m sets lanes up to and including the first set bit");

    // Replicate glibc's strcpy inner sequence with the literal encodings.
    m.regs().v.reg[8][0] = 0xCCCCCCCCCC006261ull; // bytes: 61 62 00 cc cc ...
    m.regs().v.reg[8][1] = ~std::uint64_t{0};
    m.regs().v.reg[1][0] = std::uint64_t{1} << 2; // vmseq found NUL at lane 2
    m.regs().v.reg[0][0] = 0;
    constexpr std::uint64_t dst_pa = 0x2000;
    for (unsigned i = 0; i < 8; ++i)
        m.mem().template store<std::uint8_t>(dst_pa + i, 0xEEu);
    m.regs().x.st(12, dst_pa); // a2
    check(!execute(m, vmsif), "glibc vmsif.m encoding executes");
    check((m.regs().v.reg[0][0] & 0xFFFFu) == 0x0007u,
          "glibc vmsif.m predicate covers all bytes through the NUL");
    check(!execute(m, 0x00060427u), "glibc masked vse8.v v8,(a2),v0.t executes");
    check(m.mem().template load<std::uint8_t>(dst_pa + 0).value == 0x61u &&
              m.mem().template load<std::uint8_t>(dst_pa + 1).value == 0x62u &&
              m.mem().template load<std::uint8_t>(dst_pa + 2).value == 0x00u,
          "glibc vmsif.m + masked vse8.v copies every byte through the NUL");
    check(m.mem().template load<std::uint8_t>(dst_pa + 3).value == 0xEEu &&
              m.mem().template load<std::uint8_t>(dst_pa + 4).value == 0xEEu,
          "glibc masked vse8.v leaves lanes outside the predicate untouched");
}