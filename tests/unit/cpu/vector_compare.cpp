#include "vector_compare_common.hpp"

CVMT_CASE(vector_compare_v1_width_signedness_forms_and_base_v_gating) {
    constexpr std::array<unsigned, 4> sew_bits{8, 16, 32, 64};
    constexpr std::array<unsigned, 4> sew_encoding{0, 1u << 3, 2u << 3, 3u << 3};
    vm64_v m{0x4000};

    for (std::size_t width = 0; width < sew_bits.size(); ++width) {
        const unsigned sew = sew_bits[width];
        const auto all_ones = element_mask(sew);
        const auto sign = std::uint64_t{1} << (sew - 1);
        const unsigned lanes = 4;
        const std::array<std::uint64_t, 4> left{sign, sign - 1, all_ones, 0};
        const std::array<std::uint64_t, 4> right{sign - 1, sign, 0, all_ones};
        configure(m, sew_encoding[width] | (1u << 6)); // eSEW,m1, vta=1
        m.regs().v.csr.vl = lanes;
        m.regs().v.csr.vstart = 0;
        m.regs().x.st(3, 0); // vx boundary scalar

        for (const auto& form : forms) {
            for (std::uint64_t lane = 0; lane < lanes; ++lane) {
                put(m.regs().v.reg, vs1, lane, sew, left[lane]);
                put(m.regs().v.reg, vs2, lane, sew, right[lane]);
            }
            m.regs().v.reg[0][0] = (std::uint64_t{1} << lanes) - 1u;
            const unsigned operand = form.vector ? vs1 : form.immediate ? 31u : 3u;
            const std::uint64_t scalar = form.immediate ? all_ones : 0;
            const auto inst = compare_inst(form.funct6, form.funct3, vd, operand, vs2, false);
            check(!execute(m, inst), "V 1.0 comparison form executes without Zvkt");

            std::uint64_t expected_mask = 0;
            for (std::uint64_t lane = 0; lane < lanes; ++lane) {
                const auto lhs = form.vector ? left[lane] : scalar;
                if (expected(form.op, lhs, right[lane], sew))
                    expected_mask |= std::uint64_t{1} << lane;
            }
            const auto actual_mask = m.regs().v.reg[vd][0] &
                                     ((std::uint64_t{1} << lanes) - 1);
            check(actual_mask == expected_mask,
                  std::format("V 1.0 compare result SEW={} funct6={:#x} funct3={} got={:#x} want={:#x}",
                              sew, form.funct6, form.funct3, actual_mask, expected_mask));
        }
    }

    vm64_plain no_v{0x4000};
    const auto no_v_trap = execute(no_v, compare_inst(0x18, 0, vd, vs1, vs2));
    check(no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "comparison instruction is gated on the V extension");
}

CVMT_CASE(vector_compare_v_only_vmslt_vx_scalar_at_sew) {
    constexpr std::array<unsigned, 2> sew_bits{8, 16};
    constexpr std::array<unsigned, 2> sew_encoding{0, 1u << 3};
    constexpr std::array<std::uint64_t, 2> expected_masks{0b101, 0b001};
    vm64_v m{0x4000};
    m.regs().x.st(1, ~std::uint64_t{0});
    m.regs().x.st(3, 0x7F);

    for (std::size_t width = 0; width < sew_bits.size(); ++width) {
        const unsigned sew = sew_bits[width];
        check(!execute(m, vsetvli(2, 1, sew_encoding[width])),
              "base-V vmslt.vx configures each SEW");
        m.regs().v.csr.vl = 3;
        m.regs().v.csr.vstart = 0;
        const std::array<std::uint64_t, 3> values{0x7E, 0x7F, 0x80};
        for (std::uint64_t lane = 0; lane < values.size(); ++lane)
            put(m.regs().v.reg, vs2, lane, sew, values[lane]);

        check(!execute(m, compare_inst(0x1B, 4, vd, 3, vs2)),
              "vmslt.vx executes with V and no Zvkt extension");
        const auto actual = m.regs().v.reg[vd][0] & 0x7u;
        check(actual == expected_masks[width],
              std::format("base-V vmslt.vx compares scalar at SEW={} got={:#x} want={:#x}",
                          sew, actual, expected_masks[width]));
    }
}

CVMT_CASE(vector_compare_vmsltu_vv_mask_vstart_vl_and_tail_e16) {
    constexpr unsigned sew = 16;
    vm64_v m{0x4000};
    configure(m, (1u << 3) | (1u << 6) | (1u << 7)); // e16,m1, vta=1, vma=1
    m.regs().v.csr.vl = 5;
    m.regs().v.csr.vstart = 2;
    m.regs().v.reg[0][0] = 0b10101; // lanes 0, 2, and 4 active
    for (std::uint64_t lane = 0; lane < 5; ++lane) {
        put(m.regs().v.reg, vs1, lane, sew, lane == 2 ? 5 : 8);
        put(m.regs().v.reg, vs2, lane, sew, lane == 2 ? 4 : 8);
    }
    m.regs().v.reg[vd] = {0xA5A5'5A5A'1122'3345ull, 0x1357'9BDF'2468'ACE0ull};
    const auto original = m.regs().v.reg[vd];

    check(!execute(m, compare_inst(0x1A, 0, vd, vs1, vs2, false)),
          "masked e16 vmsltu.vv resumes from vstart");
    check((m.regs().v.reg[vd][0] & 0xFFu) == 0xEDu,
          "vmsltu.vv preserves prestart bits, writes active results, and applies vma/vta agnostic bits");
    check((m.regs().v.reg[vd][0] >> 8) == (original[0] >> 8) &&
              m.regs().v.reg[vd][1] == original[1],
          "vmsltu.vv leaves mask bits above VLMAX unchanged");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "vmsltu.vv clears vstart and retires after masked tail handling");
}

CVMT_CASE(vector_compare_reserved_encodings_are_illegal) {
    vm64_v m{0x4000};
    configure(m, 0);
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[vd] = {0xA55A'0123'FEDC'BA98ull, 0x1357'9BDF'2468'ACE0ull};
    const auto destination_before = m.regs().v.reg[vd];
    constexpr std::array<std::uint32_t, 3> reserved{
        compare_inst(0x1A, 3, vd, 1, vs2), // vmsltu.vi is not defined.
        compare_inst(0x1B, 3, vd, 1, vs2), // vmslt.vi is not defined.
        compare_inst(0x1E, 0, vd, vs1, vs2)}; // vmsgtu.vv is not defined.

    for (const auto inst : reserved) {
        const auto trap = execute(m, inst);
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              "reserved vector compare encoding traps as illegal");
        check(m.regs().pc == code && m.regs().v.csr.vstart == 1 &&
                  m.regs().v.reg[vd] == destination_before,
              "reserved compare encoding preserves PC, vstart, and destination");
    }
}

CVMT_CASE(vector_compare_lmul_group_overlap_boundary) {
    constexpr unsigned sew = 8;
    constexpr unsigned lmul_m2 = 1u; // LMUL=2, SEW=8.
    constexpr unsigned rhs = 12; // Aligned two-register source group: v12-v13.

    vm64_v invalid{0x4000};
    configure(invalid, lmul_m2);
    invalid.regs().v.csr.vl = 2;
    invalid.regs().v.csr.vstart = 1;
    constexpr unsigned interior_destination = rhs + 1;
    invalid.regs().v.reg[interior_destination] = {0xA55A'0123'FEDC'BA98ull,
                                                    0x1357'9BDF'2468'ACE0ull};
    const auto destination_before = invalid.regs().v.reg[interior_destination];
    const auto overlap = execute(invalid,
                                 compare_inst(0x18, 4, interior_destination, 3, rhs));
    check(overlap && std::holds_alternative<cvm2::illegal_instruction>(*overlap),
          "mask destination cannot overlap the interior register of an LMUL=2 source group");
    check(invalid.regs().pc == code && invalid.regs().v.csr.vstart == 1 &&
              invalid.regs().v.reg[interior_destination] == destination_before,
          "illegal LMUL overlap preserves PC, vstart, and destination");

    vm64_v lowest{0x4000};
    configure(lowest, lmul_m2);
    lowest.regs().v.csr.vl = 2;
    lowest.regs().x.st(3, 2);
    put(lowest.regs().v.reg, rhs, 0, sew, 2);
    put(lowest.regs().v.reg, rhs, 1, sew, 1);
    check(!execute(lowest, compare_inst(0x18, 4, rhs, 3, rhs)),
          "mask destination may overlap the lowest register of an LMUL=2 source group");
    check((lowest.regs().v.reg[rhs][0] & 0x3u) == 0x1u,
          "lowest-register overlap compares source lanes before writing mask results");
}
