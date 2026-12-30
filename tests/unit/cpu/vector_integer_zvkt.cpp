#include "vector_integer_common.hpp"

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
