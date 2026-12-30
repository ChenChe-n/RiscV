#include "vector_carry_common.hpp"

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
