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
    std::uint64_t get(const std::array<std::array<std::uint64_t, 2>, 32>& regs,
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

CVMT_CASE(vector_carry_chain_arithmetic_and_mask_results) {
    constexpr unsigned vd = 8, vs1 = 10, vs2 = 12;
    vm64 m{0x4000};
    configure(m);
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    // Carry-in bits are consumed from v0 even though vm=0 means no predicate mask.
    m.regs().v.reg[0][0] = 0b0101;
    put(m.regs().v.reg, vs1, 0, 8, 200); put(m.regs().v.reg, vs2, 0, 8, 1);
    put(m.regs().v.reg, vs1, 1, 8, 255); put(m.regs().v.reg, vs2, 1, 8, 0);
    put(m.regs().v.reg, vs1, 2, 8, 3);   put(m.regs().v.reg, vs2, 2, 8, 4);
    put(m.regs().v.reg, vs1, 3, 8, 2);   put(m.regs().v.reg, vs2, 3, 8, 1);
    put(m.regs().v.reg, vd, 0, 8, 0xA1); put(m.regs().v.reg, vd, 1, 8, 0xA2);
    put(m.regs().v.reg, vd, 2, 8, 0xA3); put(m.regs().v.reg, vd, 3, 8, 0xA4);
    check(!execute(m, carry_inst(0x10, 0, vd, vs1, vs2, false)), "vadc.vv vm=0 executes");
    check(get(m.regs().v.reg, vd, 0, 8) == 0xA1 && get(m.regs().v.reg, vd, 1, 8) == 0xFF &&
          get(m.regs().v.reg, vd, 2, 8) == 8 && get(m.regs().v.reg, vd, 3, 8) == 3,
          "vadc honors vstart and adds v0 carry-in per lane");
    check(get(m.regs().v.reg, vd, 4, 8) == 0xFF && m.regs().v.csr.vstart == 0,
          "vadc applies vta to tails and clears vstart");
    check(illegal(execute(m, carry_inst(0x10, 0, vd, vs1, vs2, true))),
          "vadc rejects vm=1 because carry-in form requires vm=0");

    configure(m, (1u << 7)); // e8,m1; vta=0
    m.regs().v.csr.vl = 4;
    m.regs().v.reg[0][0] = 0b0011;
    put(m.regs().v.reg, vs1, 0, 8, 255); put(m.regs().v.reg, vs2, 0, 8, 1);
    put(m.regs().v.reg, vs1, 1, 8, 255); put(m.regs().v.reg, vs2, 1, 8, 0);
    put(m.regs().v.reg, vs1, 2, 8, 1);   put(m.regs().v.reg, vs2, 2, 8, 2);
    put(m.regs().v.reg, vs1, 3, 8, 0);   put(m.regs().v.reg, vs2, 3, 8, 0);
    m.regs().v.reg[vd] = {0xA5A5A5A5A5A5A5A5ull, 0x5A5A5A5A5A5A5A5Aull};
    check(!execute(m, carry_inst(0x11, 0, vd, vs1, vs2, false)), "vmadc.vv with carry-in executes");
    check((m.regs().v.reg[vd][0] & 0xF) == 0b0011,
          "vmadc writes carry-out mask bits using v0 carry-in");
    check(!execute(m, carry_inst(0x11, 0, vd, vs1, vs2, true)), "vmadc.vv without carry-in executes");
    check((m.regs().v.reg[vd][0] & 0xF) == 0b0001,
          "vmadc vm=1 omits carry-in");
    check((m.regs().v.reg[vd][0] >> 4) & 1u,
          "vmadc forces mask-result tail bits agnostic when vta=0");

    m.regs().v.csr.vstart = 0;
    m.regs().v.reg[0][0] = 0b0101;
    put(m.regs().v.reg, vs1, 0, 8, 1); put(m.regs().v.reg, vs2, 0, 8, 5);
    put(m.regs().v.reg, vs1, 1, 8, 1); put(m.regs().v.reg, vs2, 1, 8, 2);
    put(m.regs().v.reg, vs1, 2, 8, 255); put(m.regs().v.reg, vs2, 2, 8, 0);
    put(m.regs().v.reg, vs1, 3, 8, 3); put(m.regs().v.reg, vs2, 3, 8, 3);
    check(!execute(m, carry_inst(0x12, 0, vd, vs1, vs2, false)), "vsbc.vv executes");
    check(get(m.regs().v.reg, vd, 0, 8) == 3 && get(m.regs().v.reg, vd, 1, 8) == 1 &&
          get(m.regs().v.reg, vd, 2, 8) == 0 && get(m.regs().v.reg, vd, 3, 8) == 0,
          "vsbc computes vs2-vs1-v0 borrow-in");

    m.regs().v.reg[0][0] = 0b0011;
    put(m.regs().v.reg, vs1, 0, 8, 4); put(m.regs().v.reg, vs2, 0, 8, 3);
    put(m.regs().v.reg, vs1, 1, 8, 5); put(m.regs().v.reg, vs2, 1, 8, 5);
    put(m.regs().v.reg, vs1, 2, 8, 1); put(m.regs().v.reg, vs2, 2, 8, 2);
    put(m.regs().v.reg, vs1, 3, 8, 0); put(m.regs().v.reg, vs2, 3, 8, 1);
    check(!execute(m, carry_inst(0x13, 0, vd, vs1, vs2, false)), "vmsbc.vv with borrow-in executes");
    check((m.regs().v.reg[vd][0] & 0xF) == 0b0011,
          "vmsbc writes borrow-out mask bits with borrow-in");
    check(!execute(m, carry_inst(0x13, 0, vd, vs1, vs2, true)), "vmsbc.vv without borrow-in executes");
    check((m.regs().v.reg[vd][0] & 0xF) == 0b0001,
          "vmsbc vm=1 omits borrow-in");
}

CVMT_CASE(vector_carry_chain_scalar_legality_gating_and_vx_forms) {
    constexpr unsigned vd = 8, vs2 = 12;
    vm64 m{0x4000};
    configure(m, 3u << 3); // e64,m1
    m.regs().v.csr.vl = 2;
    m.regs().x.st(3, 1);
    m.regs().v.reg[0][0] = 0b01;
    put(m.regs().v.reg, vs2, 0, 64, ~std::uint64_t{0});
    put(m.regs().v.reg, vs2, 1, 64, 5);
    check(!execute(m, carry_inst(0x10, 4, vd, 3, vs2, false)), "vadc.vx executes");
    check(get(m.regs().v.reg, vd, 0, 64) == 1 && get(m.regs().v.reg, vd, 1, 64) == 6,
          "vadc.vx handles 64-bit wrap and carry-in");
    check(!execute(m, carry_inst(0x11, 4, vd, 3, vs2, true)), "vmadc.vx vm=1 executes");
    check((m.regs().v.reg[vd][0] & 3u) == 1,
          "vmadc.vx vm=1 reports carry without carry-in");
    check(illegal(execute(m, carry_inst(0x12, 4, 0, 3, vs2, false))),
          "vsbc rejects destination v0");
    check(illegal(execute(m, carry_inst(0x10, 4, vd, 3, vs2, true))),
          "vadc rejects vm=1");
    check(illegal(execute(m, carry_inst(0x12, 4, vd, 3, vs2, true))),
          "vsbc rejects vm=1 because borrow-in form requires vm=0");
    check(!execute(m, carry_inst(0x10, 3, vd, 31, vs2, false)),
          "vadc.vi accepts signed immediate -1");
    check(get(m.regs().v.reg, vd, 1, 64) == 4,
          "vadc.vi sign-extends imm5 before addition");
    check(!execute(m, carry_inst(0x11, 3, 0, 31, vs2, false)),
          "vmadc.vi permits vd=v0 when writing mask results");
    check(illegal(execute(m, carry_inst(0x12, 3, vd, 3, vs2, false))),
          "vsbc rejects immediate form");
    check(illegal(execute(m, carry_inst(0x13, 3, vd, 3, vs2, false))),
          "vmsbc rejects immediate form");
    check(illegal(execute(m, carry_inst(0x10, 0, vd, 0, vs2, false))),
          "vadc carry-in form rejects v0 as SEW data source");
    check(illegal(execute(m, carry_inst(0x11, 0, vd, 3, 0, false))),
          "vmadc carry-in form rejects v0 as SEW data source");
    vm_plain plain{0x4000};
    check(illegal(execute(plain, carry_inst(0x10, 0, vd, 3, vs2, false))),
          "carry chain remains unavailable without isa::v");
}

CVMT_CASE(vector_carry_chain_rv32_scalar_sign_extends_to_sew64) {
    vm32 m{0x4000};
    configure(m, (3u << 3) | 1u); // e64,m2; VLMAX=4 with VLEN=128.
    m.regs().v.csr.vl = 2;
    m.regs().x.st(3, std::uint32_t{0x8000'0000u}); // RV32 sign bit is set.
    constexpr unsigned vd = 16, vs2 = 8;
    m.regs().v.reg[0][0] = 0b10; // Carry/borrow input is set only for lane 1.
    put(m.regs().v.reg, vs2, 0, 64, 0);
    put(m.regs().v.reg, vs2, 1, 64, 0x7FFF'FFFFull);
    cvm2test::check_eq(m.regs().x.ld(3), std::uint32_t{0x8000'0000u},
                      "RV32 scalar source retains its sign bit");
    cvm2test::check_eq(cvm2::detail::exec::vector::sign_extend_scalar<decltype(m.regs())>(
                          m.regs().x.ld(3), 64), 0xFFFF'FFFF'8000'0000ull,
                      "RV32 scalar helper sign-extends to SEW64");
    cvm2test::check_eq(get(m.regs().v.reg, vs2, 0, 64), 0ull,
                      "SEW64 vector source lane 0 is initialized");

    check(!execute(m, carry_inst(0x10, 4, vd, 3, vs2, false)),
          "RV32 vadc.vx accepts an e64,m2 vector type");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 64), 0xFFFF'FFFF'8000'0000ull,
                      "vadc.vx sign-extends RV32 scalar at lane 0");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 1, 64), 0ull,
                      "vadc.vx adds lane 1 carry-in after sign extension");

    put(m.regs().v.reg, vs2, 0, 64, 0x8000'0000ull);
    check(!execute(m, carry_inst(0x12, 4, vd, 3, vs2, false)),
          "RV32 vsbc.vx executes with SEW64 borrow-in");
    check(get(m.regs().v.reg, vd, 0, 64) == 0x0000'0001'0000'0000ull &&
              get(m.regs().v.reg, vd, 1, 64) == 0x0000'0000'FFFF'FFFEull,
          "vsbc.vx sign-extends the RV32 scalar and subtracts per-lane borrow-in");

    put(m.regs().v.reg, vs2, 0, 64, 0);
    cvm2test::check_eq(m.regs().v.reg[0][0] & 3u, 2ull,
                      "vmadc input carry mask has only lane 1 set");
    check(!execute(m, carry_inst(0x11, 4, 20, 3, vs2, false)),
          "RV32 vmadc.vx executes with carry-in");
    cvm2test::check_eq(m.regs().v.reg[20][0] & 3u, 2ull,
                      "vmadc.vx reports carry from the sign-extended scalar");
    check(!execute(m, carry_inst(0x11, 4, 20, 3, vs2, true)),
          "RV32 vmadc.vx executes without carry-in");
    check((m.regs().v.reg[20][0] & 3u) == 0,
          "vmadc.vx vm=1 omits carry-in while retaining RV32 scalar sign extension");

    put(m.regs().v.reg, vs2, 0, 64, 0x8000'0000ull);
    put(m.regs().v.reg, vs2, 1, 64, 0xFFFF'FFFF'8000'0000ull); // Equal to extended scalar.
    check(!execute(m, carry_inst(0x13, 4, 20, 3, vs2, false)),
          "RV32 vmsbc.vx executes with borrow-in");
    check((m.regs().v.reg[20][0] & 3u) == 0b11,
          "vmsbc.vx detects sign-extended scalar borrow and equal-value borrow-in");
    check(!execute(m, carry_inst(0x13, 4, 20, 3, vs2, true)),
          "RV32 vmsbc.vx executes without borrow-in");
    check((m.regs().v.reg[20][0] & 3u) == 0b01,
          "vmsbc.vx vm=1 omits borrow-in on the equal-value lane");
}

CVMT_CASE(vector_carry_mask_destination_overlap_group_rules) {
    vm64 m{0x4000};
    configure(m, 1u); // e8,m2; each data source occupies two registers.
    m.regs().v.csr.vl = 2;
    constexpr unsigned source_a = 8, source_b = 16;

    for (const unsigned funct6 : {0x11u, 0x13u}) {
        const auto run_low_overlap = [&](unsigned destination) {
            put(m.regs().v.reg, source_a, 0, 8, 1);
            put(m.regs().v.reg, source_a, 1, 8, 3);
            put(m.regs().v.reg, source_b, 0, 8, funct6 == 0x11u ? 0xFFu : 0u);
            put(m.regs().v.reg, source_b, 1, 8, 4);
            const auto trap = execute(
                m, carry_inst(funct6, 0, destination, source_a, source_b, true));
            check(!trap, "carry-out mask may overlap the low register of a source group");
            if (!trap)
                check((m.regs().v.reg[destination][0] & 3u) == 1u,
                      "carry-out overlap preserves original source values across lanes");
        };
        run_low_overlap(source_b);
        run_low_overlap(source_a);
        check(illegal(execute(m, carry_inst(funct6, 0, source_b + 1,
                                             source_a, source_b, true))),
              "carry-out mask rejects overlap with the middle register of vs2");
        check(illegal(execute(m, carry_inst(funct6, 0, source_a + 1,
                                             source_a, source_b, true))),
              "carry-out mask rejects overlap with the middle register of vs1");
    }
}

CVMT_CASE(vector_carry_mask_vstart_v0_destination_and_tail) {
    vm64 m{0x4000};
    configure(m, 0); // e8,m1; vta=0, to verify mask tails are always agnostic.
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 2;
    m.regs().v.reg[0][0] = 0b0011; // Preserve prestart bits; no carry-in on lanes 2 or 3.
    put(m.regs().v.reg, 10, 2, 8, 2);
    put(m.regs().v.reg, 12, 2, 8, 1); // Lane 2 borrows.
    put(m.regs().v.reg, 10, 3, 8, 5);
    put(m.regs().v.reg, 12, 3, 8, 5); // Lane 3 does not borrow.

    check(!execute(m, carry_inst(0x13, 0, 0, 10, 12, false)),
          "vmsbc.vv resumes at vstart with vd=v0");
    check((m.regs().v.reg[0][0] & 0xFFFFu) == 0xFFF7u,
          "vmsbc preserves prestart mask bits, writes active bits, and sets tail bits agnostic");
    check(m.regs().v.csr.vstart == 0, "vmsbc clears vstart after resumed execution");
}
CVMT_CASE(vector_carry_chain_vmadc_vi_in_place_v0_carry_and_tail) {
    vm64_zvkt m{0x4000};
    configure(m, 0); // e8,m1; vta=0. Mask-result tail is still agnostic.
    m.regs().v.csr.vl = 4;
    m.regs().v.reg[0][0] = 0b1010; // Carry-in on lanes 1 and 3.
    put(m.regs().v.reg, 12, 0, 8, 0xFF);
    put(m.regs().v.reg, 12, 1, 8, 0xFE);
    put(m.regs().v.reg, 12, 2, 8, 0x00);
    put(m.regs().v.reg, 12, 3, 8, 0x01);

    check(!execute(m, carry_inst(0x11, 3, 0, 1, 12, false)),
          "vmadc.vi writes to v0 while consuming old v0 carry-in bits");
    check((m.regs().v.reg[0][0] & 0xFu) == 0b0011,
          "in-place vmadc.vi computes carry-out from the pre-instruction v0 snapshot");
    check((m.regs().v.reg[0][0] & 0xFFFFu) == 0xFFF3u,
          "in-place vmadc.vi sets mask-result tail bits to agnostic ones when vta=0");
}

CVMT_CASE(vector_carry_zvkt_vmadc_vi_vstart_preserves_prestart_and_uses_old_v0) {
    constexpr unsigned vd = 8, vs2 = 12;
    vm64_zvkt m{0x4000};
    configure(m, 0); // e8,m1; vta=0
    m.regs().v.csr.vl = 5;
    m.regs().v.csr.vstart = 2;
    m.regs().v.reg[0][0] = 0b10101; // Carry-in on lanes 0, 2, and 4.
    m.regs().v.reg[vd][0] = 0b00010; // Preserve destination lane 1 below vstart.
    put(m.regs().v.reg, vs2, 2, 8, 254);
    put(m.regs().v.reg, vs2, 3, 8, 254);
    put(m.regs().v.reg, vs2, 4, 8, 255);

    check(!execute(m, carry_inst(0x11, 3, vd, 1, vs2, false)),
          "Zvkt vmadc.vi resumes at vstart with v0 carry-in");
    check((m.regs().v.reg[vd][0] & 0x1Fu) == 0b10110,
          "vmadc.vi preserves prestart bits and computes resumed carry-outs from old v0");
    check((m.regs().v.reg[vd][0] & 0xFFFFu) == 0xFFF6u,
          "vmadc.vi makes mask tail bits agnostic through VLMAX under Zvkt");
    check(m.regs().v.csr.vstart == 0,
          "Zvkt vmadc.vi clears vstart after resumed execution");
}

CVMT_CASE(vector_carry_chain_v1_mask_boundaries_all_widths_and_forms_without_zvkt) {
    constexpr unsigned vd = 8, vs1 = 10, vs2 = 12;
    constexpr std::array<unsigned, 4> sew_bits{8, 16, 32, 64};
    constexpr std::array<unsigned, 4> vtype_sew{0, 1u << 3, 2u << 3, 3u << 3};
    vm64 m{0x4000};

    for (std::size_t width = 0; width < sew_bits.size(); ++width) {
        const unsigned sew = sew_bits[width];
        const auto all_ones = mask_for(sew);
        for (bool scalar_form : {false, true}) {
            configure(m, vtype_sew[width]); // eSEW,m1; vta=0
            m.regs().v.csr.vl = 4;
            m.regs().v.reg[0][0] = 0b1101; // carry/borrow-in on lanes 0, 2, and 3
            if (scalar_form) m.regs().x.st(3, 1);

            // vmadc: zero, all-ones, and exact-width overflow boundaries.
            const std::array<std::uint64_t, 4> add_vs2 = scalar_form
                ? std::array<std::uint64_t, 4>{0, all_ones, all_ones - 1, all_ones}
                : std::array<std::uint64_t, 4>{0, all_ones, all_ones, all_ones - 1};
            const std::array<std::uint64_t, 4> add_vs1 = scalar_form
                ? std::array<std::uint64_t, 4>{0, 0, 0, 0}
                : std::array<std::uint64_t, 4>{0, 1, all_ones, 1};
            for (std::uint64_t lane = 0; lane < 4; ++lane) {
                put(m.regs().v.reg, vs2, lane, sew, add_vs2[lane]);
                if (!scalar_form) put(m.regs().v.reg, vs1, lane, sew, add_vs1[lane]);
            }
            const unsigned operand = scalar_form ? 3 : vs1;
            check(!execute(m, carry_inst(0x11, scalar_form ? 4 : 0, vd, operand, vs2, false)),
                  "vmadc V 1.0 vv/vx with carry-in executes");
            check((m.regs().v.reg[vd][0] & 0xFu) == 0b1110,
                  "vmadc carry-in mask covers zero and all-ones boundaries");
            check(!execute(m, carry_inst(0x11, scalar_form ? 4 : 0, vd, operand, vs2, true)),
                  "vmadc V 1.0 vv/vx without carry-in executes");
            check((m.regs().v.reg[vd][0] & 0xFu) == (scalar_form ? 0b1010 : 0b0110),
                  "vmadc mask changes at carry-in boundaries");

            // vmsbc: zero-minus-zero, underflow by one, exact equality, and max value.
            m.regs().v.reg[0][0] = 0b1101;
            const std::array<std::uint64_t, 4> sub_vs2 = scalar_form
                ? std::array<std::uint64_t, 4>{0, 0, 1, all_ones}
                : std::array<std::uint64_t, 4>{0, 0, all_ones, all_ones};
            const std::array<std::uint64_t, 4> sub_vs1 = scalar_form
                ? std::array<std::uint64_t, 4>{0, 0, 0, 0}
                : std::array<std::uint64_t, 4>{0, 1, 1, all_ones};
            for (std::uint64_t lane = 0; lane < 4; ++lane) {
                put(m.regs().v.reg, vs2, lane, sew, sub_vs2[lane]);
                if (!scalar_form) put(m.regs().v.reg, vs1, lane, sew, sub_vs1[lane]);
            }
            check(!execute(m, carry_inst(0x13, scalar_form ? 4 : 0, vd, operand, vs2, false)),
                  "vmsbc V 1.0 vv/vx with borrow-in executes");
            check((m.regs().v.reg[vd][0] & 0xFu) == (scalar_form ? 0b0111 : 0b1011),
                  "vmsbc borrow-in mask covers zero and underflow boundaries");
            check(!execute(m, carry_inst(0x13, scalar_form ? 4 : 0, vd, operand, vs2, true)),
                  "vmsbc V 1.0 vv/vx without borrow-in executes");
            check((m.regs().v.reg[vd][0] & 0xFu) == (scalar_form ? 0b0011 : 0b0010),
                  "vmsbc mask changes at borrow-in boundaries");
        }
    }
}


CVMT_CASE(vector_carry_chain_v1_vmadc_vi_boundaries_all_widths_without_zvkt) {
    constexpr unsigned vd = 8, vs2 = 12;
    constexpr std::array<unsigned, 4> sew_bits{8, 16, 32, 64};
    constexpr std::array<unsigned, 4> vtype_sew{0, 1u << 3, 2u << 3, 3u << 3};
    vm64 m{0x4000};

    for (std::size_t width = 0; width < sew_bits.size(); ++width) {
        const unsigned sew = sew_bits[width];
        const std::uint64_t mask = mask_for(sew);
        configure(m, vtype_sew[width]); // eSEW,m1; vta=0
        m.regs().v.csr.vl = 4;
        m.regs().v.reg[0][0] = 0b0101; // carry-in on lanes 0 and 2
        const std::array<std::uint64_t, 4> source{{mask, mask, mask - 1u, mask - 1u}};
        for (unsigned lane = 0; lane < source.size(); ++lane)
            put(m.regs().v.reg, vs2, lane, sew, source[lane]);

        check(!execute(m, carry_inst(0x11, 3, vd, 1, vs2, false)),
              std::format("V 1.0 vmadc.vi with carry-in executes at SEW={}", sew));
        check((m.regs().v.reg[vd][0] & 0xFu) == 0b0111,
              "vmadc.vi includes v0 carry-in at the exact-width overflow boundary");

        check(!execute(m, carry_inst(0x11, 3, vd, 1, vs2, true)),
              std::format("V 1.0 vmadc.vi without carry-in executes at SEW={}", sew));
        check((m.regs().v.reg[vd][0] & 0xFu) == 0b0011,
              "vmadc.vi vm=1 omits carry-in at the exact-width boundary");
    }
}

CVMT_CASE(vector_carry_chain_v1_data_results_all_widths_and_forms_without_zvkt) {
    constexpr unsigned vd = 8, vs1 = 10, vs2 = 12;
    constexpr std::array<unsigned, 4> sew_bits{8, 16, 32, 64};
    constexpr std::array<unsigned, 4> vtype_sew{0, 1u << 3, 2u << 3, 3u << 3};
    vm64 m{0x4000};

    for (std::size_t width = 0; width < sew_bits.size(); ++width) {
        const unsigned sew = sew_bits[width];
        const std::uint64_t mask = mask_for(sew);
        configure(m, vtype_sew[width]); // eSEW,m1; vta=0
        m.regs().v.csr.vl = 4;
        m.regs().v.reg[0][0] = 0b0101;

        const std::array<std::uint64_t, 4> add_a{mask, mask - 1, 0, 2};
        const std::array<std::uint64_t, 4> add_b{0, 1, mask, 3};
        for (std::uint64_t lane = 0; lane < 4; ++lane) {
            put(m.regs().v.reg, vs1, lane, sew, add_a[lane]);
            put(m.regs().v.reg, vs2, lane, sew, add_b[lane]);
        }
        check(!execute(m, carry_inst(0x10, 0, vd, vs1, vs2, false)),
              "V 1.0 vadc.vv executes at each SEW");
        for (std::uint64_t lane = 0; lane < 4; ++lane) {
            const auto carry_in = (0b0101u >> lane) & 1u;
            check(get(m.regs().v.reg, vd, lane, sew) ==
                      ((add_a[lane] + add_b[lane] + carry_in) & mask),
                  "V 1.0 vadc.vv wraps and includes carry-in");
        }

        m.regs().x.st(3, 1);
        const std::array<std::uint64_t, 4> scalar_b{mask, 0, 5, 2};
        for (std::uint64_t lane = 0; lane < 4; ++lane)
            put(m.regs().v.reg, vs2, lane, sew, scalar_b[lane]);
        check(!execute(m, carry_inst(0x10, 4, vd, 3, vs2, false)),
              "V 1.0 vadc.vx executes at each SEW");
        for (std::uint64_t lane = 0; lane < 4; ++lane) {
            const auto carry_in = (0b0101u >> lane) & 1u;
            check(get(m.regs().v.reg, vd, lane, sew) ==
                      ((1 + scalar_b[lane] + carry_in) & mask),
                  "V 1.0 vadc.vx wraps and includes carry-in");
        }

        const std::array<std::uint64_t, 4> immediate_b{0, 1, mask, 2};
        for (std::uint64_t lane = 0; lane < 4; ++lane)
            put(m.regs().v.reg, vs2, lane, sew, immediate_b[lane]);
        check(!execute(m, carry_inst(0x10, 3, vd, 31, vs2, false)),
              "V 1.0 vadc.vi executes at each SEW");
        for (std::uint64_t lane = 0; lane < 4; ++lane) {
            const auto carry_in = (0b0101u >> lane) & 1u;
            check(get(m.regs().v.reg, vd, lane, sew) ==
                      ((mask + immediate_b[lane] + carry_in) & mask),
                  "V 1.0 vadc.vi sign-extends immediate and wraps");
        }

        const std::array<std::uint64_t, 4> sub_a{0, 1, mask, 2};
        const std::array<std::uint64_t, 4> sub_b{0, 0, 0, mask};
        for (std::uint64_t lane = 0; lane < 4; ++lane) {
            put(m.regs().v.reg, vs1, lane, sew, sub_a[lane]);
            put(m.regs().v.reg, vs2, lane, sew, sub_b[lane]);
        }
        check(!execute(m, carry_inst(0x12, 0, vd, vs1, vs2, false)),
              "V 1.0 vsbc.vv executes at each SEW");
        for (std::uint64_t lane = 0; lane < 4; ++lane) {
            const auto borrow_in = (0b0101u >> lane) & 1u;
            check(get(m.regs().v.reg, vd, lane, sew) ==
                      ((sub_b[lane] - sub_a[lane] - borrow_in) & mask),
                  "V 1.0 vsbc.vv wraps and includes borrow-in");
        }

        m.regs().x.st(3, 1);
        const std::array<std::uint64_t, 4> scalar_sub_b{0, 1, mask, 1};
        for (std::uint64_t lane = 0; lane < 4; ++lane)
            put(m.regs().v.reg, vs2, lane, sew, scalar_sub_b[lane]);
        check(!execute(m, carry_inst(0x12, 4, vd, 3, vs2, false)),
              "V 1.0 vsbc.vx executes at each SEW");
        for (std::uint64_t lane = 0; lane < 4; ++lane) {
            const auto borrow_in = (0b0101u >> lane) & 1u;
            check(get(m.regs().v.reg, vd, lane, sew) ==
                      ((scalar_sub_b[lane] - 1 - borrow_in) & mask),
                  "V 1.0 vsbc.vx wraps and includes borrow-in");
        }
    }
}


CVMT_CASE(vector_carry_data_destination_exact_source_overlap) {
    vm64 m{0x4000};
    configure(m, 0); // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.reg[0][0] = 0b101;
    put(m.regs().v.reg, 10, 0, 8, 0xFF); put(m.regs().v.reg, 12, 0, 8, 1);
    put(m.regs().v.reg, 10, 1, 8, 4);    put(m.regs().v.reg, 12, 1, 8, 7);
    put(m.regs().v.reg, 10, 2, 8, 2);    put(m.regs().v.reg, 12, 2, 8, 9);
    check(!execute(m, carry_inst(0x10, 0, 10, 10, 12, false)),
          "vadc.vv permits vd=vs1 exact overlap");
    check(get(m.regs().v.reg, 10, 0, 8) == 1 && get(m.regs().v.reg, 10, 1, 8) == 11 &&
          get(m.regs().v.reg, 10, 2, 8) == 12,
          "vadc.vv reads the complete overlapping source group before writeback");

    put(m.regs().v.reg, 10, 0, 8, 1); put(m.regs().v.reg, 12, 0, 8, 0);
    put(m.regs().v.reg, 10, 1, 8, 2); put(m.regs().v.reg, 12, 1, 8, 7);
    put(m.regs().v.reg, 10, 2, 8, 3); put(m.regs().v.reg, 12, 2, 8, 1);
    check(!execute(m, carry_inst(0x12, 0, 12, 10, 12, false)),
          "vsbc.vv permits vd=vs2 exact overlap");
    check(get(m.regs().v.reg, 12, 0, 8) == 0xFE && get(m.regs().v.reg, 12, 1, 8) == 5 &&
          get(m.regs().v.reg, 12, 2, 8) == 0xFD,
          "vsbc.vv reads the complete overlapping source group before writeback");
}


CVMT_CASE(vector_carry_zvkt_vmsbc_vx_vstart_preserves_prestart_and_uses_old_v0) {
    constexpr unsigned vd = 8, vs2 = 12;
    vm64_zvkt m{0x4000};
    configure(m, 0); // e8,m1; vta=0
    m.regs().v.csr.vl = 5;
    m.regs().v.csr.vstart = 2;
    m.regs().x.st(3, 5);
    m.regs().v.reg[0][0] = 0b00100; // Borrow-in only on lane 2.
    m.regs().v.reg[vd][0] = 0b00001; // Preserve lane 0; lane 1 is zero.
    put(m.regs().v.reg, vs2, 2, 8, 5); // Equal plus borrow-in => borrow.
    put(m.regs().v.reg, vs2, 3, 8, 4); // Less than scalar => borrow.
    put(m.regs().v.reg, vs2, 4, 8, 5); // Equal without borrow-in => no borrow.

    check(!execute(m, carry_inst(0x13, 4, vd, 3, vs2, false)),
          "Zvkt vmsbc.vx resumes at vstart using v0 borrow-in");
    check((m.regs().v.reg[vd][0] & 0x1Fu) == 0b01101,
          "vmsbc.vx preserves prestart bits and computes resumed borrow-outs");
    check((m.regs().v.reg[vd][0] & 0xFFFFu) == 0xFFEDu,
          "vmsbc.vx sets mask-result tail bits agnostic through VLMAX");
    check(m.regs().v.csr.vstart == 0,
          "Zvkt vmsbc.vx clears vstart after resumed execution");
}

CVMT_CASE(vector_carry_zvkt_mask_results_all_widths_and_forms) {
    constexpr unsigned vd = 8, vs1 = 10, vs2 = 12;
    constexpr std::array<unsigned, 4> sew_bits{8, 16, 32, 64};
    constexpr std::array<unsigned, 4> vtype_sew{0, 1u << 3, 2u << 3, 3u << 3};
    vm64_zvkt m{0x4000};

    for (std::size_t width = 0; width < sew_bits.size(); ++width) {
        const unsigned sew = sew_bits[width];
        const auto all_ones = mask_for(sew);
        configure(m, vtype_sew[width]); // eSEW,m1
        m.regs().v.csr.vl = 4;
        m.regs().v.reg[0][0] = 0b0101; // carry/borrow-in on lanes 0 and 2
        m.regs().x.st(3, 1);
        const std::array<std::uint64_t, 4> a{0, 1, all_ones, all_ones - 1};
        const std::array<std::uint64_t, 4> b{all_ones, all_ones, 0, 1};
        for (std::uint64_t lane = 0; lane < 4; ++lane) {
            put(m.regs().v.reg, vs1, lane, sew, a[lane]);
            put(m.regs().v.reg, vs2, lane, sew, b[lane]);
        }

        for (const auto [form, operand, funct3] :
             {std::array<unsigned, 3>{0, vs1, 0}, std::array<unsigned, 3>{1, 3, 4}}) {
            for (const bool vm : {false, true}) {
                check(!execute(m, carry_inst(0x11, funct3, vd, operand, vs2, vm)),
                      std::format("Zvkt vmadc form={} vm={} executes at SEW={}", form, vm, sew));
                for (std::uint64_t lane = 0; lane < 4; ++lane) {
                    const auto lhs = form == 0 ? a[lane] : std::uint64_t{1};
                    const auto carry_in = !vm && ((0b0101u >> lane) & 1u);
                    const bool expected = lhs > all_ones - b[lane] ||
                        (carry_in && lhs == all_ones - b[lane]);
                    check(((m.regs().v.reg[vd][0] >> lane) & 1u) == expected,
                          std::format("Zvkt vmadc form={} vm={} SEW={} lane={} boundary", form, vm, sew, lane));
                }
            }
        }

        // vmsbc.vv/vx: verify mask writeback for both carry-in modes, including
        // equality and underflow boundaries at every supported element width.
        for (std::uint64_t lane = 0; lane < 4; ++lane) {
            put(m.regs().v.reg, vs1, lane, sew, a[lane]);
            put(m.regs().v.reg, vs2, lane, sew, b[lane]);
        }
        for (const auto [form, operand, funct3] :
             {std::array<unsigned, 3>{0, vs1, 0}, std::array<unsigned, 3>{1, 3, 4}}) {
            for (const bool vm : {false, true}) {
                check(!execute(m, carry_inst(0x13, funct3, vd, operand, vs2, vm)),
                      std::format("Zvkt vmsbc form={} vm={} executes at SEW={}", form, vm, sew));
                for (std::uint64_t lane = 0; lane < 4; ++lane) {
                    const auto lhs = form == 0 ? a[lane] : std::uint64_t{1};
                    const auto borrow_in = !vm && ((0b0101u >> lane) & 1u);
                    const bool expected = b[lane] < lhs || (borrow_in && b[lane] == lhs);
                    check(((m.regs().v.reg[vd][0] >> lane) & 1u) == expected,
                          std::format("Zvkt vmsbc form={} vm={} SEW={} lane={} boundary", form, vm, sew, lane));
                }
            }
        }
    }
}



CVMT_CASE(vector_carry_vstart_equal_vl_preserves_data_and_mask_tails) {
    constexpr unsigned vd = 8, vs1 = 10, vs2 = 12;
    vm64 m{0x4000};
    configure(m, 1u << 6); // e8,m1; vta=1 makes accidental tail updates visible.
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 4;
    m.regs().v.reg[vd] = {0x0123456789ABCDEFull, 0xFEDCBA9876543210ull};
    const auto data_before = m.regs().v.reg[vd];
    put(m.regs().v.reg, vs1, 0, 8, 0xFF);
    put(m.regs().v.reg, vs2, 0, 8, 1);

    check(!execute(m, carry_inst(0x10, 0, vd, vs1, vs2, false)),
          "vadc executes when vstart equals vl");
    check(m.regs().v.reg[vd] == data_before,
          "vadc leaves body and agnostic tail elements untouched when vstart equals vl");
    check(m.regs().v.csr.vstart == 0,
          "vadc clears vstart when vstart equals vl");

    m.regs().v.csr.vstart = 4;
    m.regs().v.reg[vd] = {0xA55AA55A3CC3C33Cull, 0x5AA55AA5C33C3CC3ull};
    const auto mask_before = m.regs().v.reg[vd];
    check(!execute(m, carry_inst(0x11, 0, vd, vs1, vs2, false)),
          "vmadc executes when vstart equals vl");
    check(m.regs().v.reg[vd] == mask_before,
          "vmadc leaves body and agnostic mask tail elements untouched when vstart equals vl");
    check(m.regs().v.csr.vstart == 0,
          "vmadc clears vstart when vstart equals vl");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
