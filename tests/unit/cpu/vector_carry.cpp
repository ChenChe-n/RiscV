#include "vector_carry_common.hpp"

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
