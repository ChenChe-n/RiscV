// Zfhmin: half-width moves, memory access, conversions, and compile-time gating.

#include <cstdint>
#include <cstdio>

#include "framework/framework.hpp"
#include "cvm2/cvm2.hpp"

namespace {
    namespace isa = cvm2::isa;
    using cvm2test::check;

    constexpr std::uint32_t r(std::uint8_t rd, std::uint8_t rm, std::uint8_t rs1,
                              std::uint8_t rs2, std::uint8_t funct7) {
        return cvm2::detail::decode::R::encode(0x53, rd, rm, rs1, rs2, funct7);
    }
    constexpr std::uint32_t load_h(std::uint8_t rd, std::uint8_t rs1, std::int16_t imm = 0) {
        return cvm2::detail::decode::I::encode(0x07, rd, 1, rs1, imm);
    }
    constexpr std::uint32_t store_h(std::uint8_t rs2, std::uint8_t rs1, std::int16_t imm = 0) {
        return cvm2::detail::decode::S::encode(0x27, 1, rs1, rs2, imm);
    }

    template <class... Ext>
    cvm2::trap_ptr run(cvm2::test_vm<Ext...>& m, std::uint32_t inst) {
        using cpu_t = typename cvm2::test_vm<Ext...>::cpu_t;
        return cvm2::detail::exec::execute(cpu_t::inst_map, m.regs(), m.mem(), m.io(), inst);
    }
} // namespace

CVMT_CASE(zfhmin_gating_and_table_state) {
    using f_only = cvm2::vcpu<isa::rv64i, isa::f>;
    using h_enabled = cvm2::vcpu<isa::rv64i, isa::f, isa::zfhmin>;
    static_assert(sizeof(typename f_only::regs_t) == sizeof(typename h_enabled::regs_t));
    check(sizeof(f_only::inst_map) < sizeof(h_enabled::inst_map),
          "Zfhmin adds handlers without adding register state");

    cvm2::test_vm<isa::rv64i, isa::f> without{0x4000};
    cvm2::test_vm<isa::rv64i, isa::f, isa::zfhmin> with{0x4000};
    const auto flh = load_h(10, 1);
    check(static_cast<bool>(run(without, flh)), "FLH is illegal without Zfhmin");
    with.regs().x.st(1, 0x200);
    with.mem().store<std::uint16_t>(0x200, 0x3C00u);
    check(!run(with, flh), "FLH executes when Zfhmin is enabled");
    check(with.regs().f.ld(10) == 0xFFFFFFFFFFFF3C00ull, "FLH NaN-boxes the half value");

    with.regs().pc = 0;
    with.regs().f.st(10, 0xFFFFFFFFFFFFBC00ull);
    check(!run(with, store_h(10, 1)), "FSH executes when Zfhmin is enabled");
    const auto stored = with.mem().template load<std::uint16_t>(0x200);
    check(!stored.err && stored.value == 0xBC00u, "FSH stores exactly the low 16 bits");
}

CVMT_CASE(zfhmin_moves_and_s_conversions) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::zfhmin> m{0x4000};
    m.regs().f.st(10, 0xFFFFFFFFFFFFBC00ull); // -1.0h
    check(!run(m, r(11, 0, 10, 0, 0x72)), "FMV.X.H executes");
    check(m.regs().x.ld(11) == 0xFFFFFFFFFFFFBC00ull, "FMV.X.H sign-extends the raw 16-bit value");

    m.regs().x.st(12, 0x123456789ABC3E00ull);
    m.regs().pc = 0;
    check(!run(m, r(13, 0, 12, 0, 0x7A)), "FMV.H.X executes");
    check(m.regs().f.ld(13) == 0xFFFFFFFFFFFF3E00ull,
          "FMV.H.X copies the low 16 bits and NaN-boxes them");

    m.regs().f.st(10, 0xFFFFFFFFFFFF3E00ull); // 1.5h
    m.regs().pc = 0;
    check(!run(m, r(14, 0, 10, 2, 0x20)), "FCVT.S.H executes");
    check(m.regs().f.ld(14) == 0xFFFFFFFF3FC00000ull, "FCVT.S.H converts 1.5 exactly");

    m.regs().f.st(10, 0xFFFFFFFF3FC00000ull); // 1.5s
    m.regs().pc = 0;
    check(!run(m, r(15, 0, 10, 0, 0x22)), "FCVT.H.S executes");
    check(m.regs().f.ld(15) == 0xFFFFFFFFFFFF3E00ull, "FCVT.H.S converts 1.5 exactly");

    m.regs().f.st(10, 0xFFFFFFFF3F801000ull); // exact halfway between 1.0h and next h
    m.regs().f.fcsr = 0;
    m.regs().pc = 0;
    check(!run(m, r(15, 0, 10, 0, 0x22)), "FCVT.H.S rounds a halfway value");
    check(m.regs().f.ld(15) == 0xFFFFFFFFFFFF3C00ull && (m.regs().f.fcsr & 1u),
          "FCVT.H.S applies RNE and raises NX");
    m.regs().pc = 0;
    check(static_cast<bool>(run(m, r(15, 5, 10, 0, 0x22))),
          "FCVT.H.S rejects a reserved rounding mode");
}

CVMT_CASE(zfhmin_s_to_h_all_rounding_modes_and_accrued_flags) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::zfhmin> m{0x4000};
    constexpr std::uint8_t modes[] = {0, 1, 2, 3, 4}; // RNE, RTZ, RDN, RUP, RMM
    constexpr std::uint16_t positive_tie[] = {0x3C00, 0x3C00, 0x3C00, 0x3C01, 0x3C01};
    constexpr std::uint16_t negative_tie[] = {0xBC00, 0xBC00, 0xBC01, 0xBC00, 0xBC01};

    for (std::size_t i = 0; i < 5; ++i) {
        m.regs().f.st(10, 0xFFFF'FFFF'3F80'1000ull); // positive midpoint: 1 + 1/2048
        m.regs().f.fcsr = 0x08; // Preserve accrued DZ while conversion raises NX.
        m.regs().pc = 0;
        check(!run(m, r(15, modes[i], 10, 0, 0x22)), "FCVT.H.S accepts each legal rounding mode");
        check(m.regs().f.ld(15) == (0xFFFF'FFFF'FFFF'0000ull | positive_tie[i]) &&
                  (m.regs().f.fcsr & 0x1Fu) == 0x09,
              "positive FCVT.H.S midpoint follows rounding mode and accrues NX");

        m.regs().f.st(10, 0xFFFF'FFFF'BF80'1000ull); // negative midpoint: -(1 + 1/2048)
        m.regs().f.fcsr = 0x08;
        m.regs().pc = 0;
        check(!run(m, r(15, modes[i], 10, 0, 0x22)), "FCVT.H.S accepts each legal rounding mode for negative input");
        check(m.regs().f.ld(15) == (0xFFFF'FFFF'FFFF'0000ull | negative_tie[i]) &&
                  (m.regs().f.fcsr & 0x1Fu) == 0x09,
              "negative FCVT.H.S midpoint follows rounding mode and accrues NX");
    }
}

CVMT_CASE(zfhmin_s_to_h_underflow_rounding_and_flags) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::zfhmin> m{0x4000};

    // 2^-25 is exactly halfway between zero and the minimum H subnormal.
    m.regs().f.st(10, 0xFFFF'FFFF'3300'0000ull);
    m.regs().f.fcsr = 0x08; // Preserve accrued DZ while adding UF|NX.
    check(!run(m, r(15, 0, 10, 0, 0x22)), "FCVT.H.S accepts a tiny RNE tie");
    check(m.regs().f.ld(15) == 0xFFFF'FFFF'FFFF'0000ull &&
              (m.regs().f.fcsr & 0x1Fu) == 0x0B,
          "tiny RNE tie rounds to zero and accrues UF|NX");

    m.regs().f.fcsr = 0x08;
    m.regs().pc = 0;
    check(!run(m, r(15, 3, 10, 0, 0x22)), "FCVT.H.S accepts RUP for a tiny value");
    check(m.regs().f.ld(15) == 0xFFFF'FFFF'FFFF'0001ull &&
              (m.regs().f.fcsr & 0x1Fu) == 0x0B,
          "positive tiny RUP rounds to minimum H subnormal and accrues UF|NX");

    m.regs().f.st(10, 0xFFFF'FFFF'B300'0000ull);
    m.regs().f.fcsr = 0x08;
    m.regs().pc = 0;
    check(!run(m, r(15, 2, 10, 0, 0x22)), "FCVT.H.S accepts RDN for a negative tiny value");
    check(m.regs().f.ld(15) == 0xFFFF'FFFF'FFFF'8001ull &&
              (m.regs().f.fcsr & 0x1Fu) == 0x0B,
          "negative tiny RDN rounds to minimum negative H subnormal and accrues UF|NX");

    m.regs().f.st(10, 0xFFFF'FFFF'3380'0000ull); // Exactly 2^-24, minimum H subnormal.
    m.regs().f.fcsr = 0x08;
    m.regs().pc = 0;
    check(!run(m, r(15, 0, 10, 0, 0x22)), "FCVT.H.S accepts an exact minimum subnormal");
    check(m.regs().f.ld(15) == 0xFFFF'FFFF'FFFF'0001ull &&
              (m.regs().f.fcsr & 0x1Fu) == 0x08,
          "exact minimum H subnormal raises neither UF nor NX and preserves accrued DZ");
}

CVMT_CASE(zfhmin_h_s_malformed_source_box_uses_canonical_nan) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::zfhmin> m{0x4000};

    m.regs().f.st(10, 0x0000'0000'7F80'0001ull); // sNaN bits without valid S NaN-boxing.
    m.regs().f.fcsr = 0x08; // Accrued DZ must survive a quiet canonical-NaN conversion.
    check(!run(m, r(15, 0, 10, 0, 0x22)), "FCVT.H.S accepts a malformed S NaN-box");
    check(m.regs().f.ld(15) == 0xFFFF'FFFF'FFFF'7E00ull && m.regs().f.fcsr == 0x08,
          "malformed S source is canonical qNaN, boxed as H, without NV");

    m.regs().f.st(10, 0xFFFF'FFFF'7F80'0001ull); // Validly boxed signaling S NaN.
    m.regs().f.fcsr = 0x08;
    m.regs().pc = 0;
    check(!run(m, r(15, 0, 10, 0, 0x22)), "FCVT.H.S accepts a validly boxed signaling NaN");
    check(m.regs().f.ld(15) == 0xFFFF'FFFF'FFFF'7E00ull && m.regs().f.fcsr == 0x18,
          "valid S signaling NaN canonicalizes to boxed H and accrues NV");
}

CVMT_CASE(zfhmin_dynamic_rounding_mode_and_reserved_frm) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::zfhmin> m{0x4000};
    m.regs().f.st(10, 0xFFFF'FFFF'3F80'1000ull); // midpoint: 1 + 1/2048
    m.regs().f.fcsr = 0x68; // frm=RUP, accrued DZ.
    check(!run(m, r(15, 7, 10, 0, 0x22)), "FCVT.H.S uses frm when rm is dynamic");
    check(m.regs().f.ld(15) == 0xFFFF'FFFF'FFFF'3C01ull &&
              (m.regs().f.fcsr & 0x1Fu) == 0x09,
          "dynamic RUP rounds upward and preserves accrued DZ while adding NX");

    m.regs().f.fcsr = 0xA8; // Reserved frm=5 plus accrued DZ.
    m.regs().f.st(15, 0xFFFF'FFFF'FFFF'3555ull);
    m.regs().pc = 0;
    check(static_cast<bool>(run(m, r(15, 7, 10, 0, 0x22))),
          "FCVT.H.S traps when dynamic frm is reserved");
    check(m.regs().f.ld(15) == 0xFFFF'FFFF'FFFF'3555ull && m.regs().f.fcsr == 0xA8,
          "reserved dynamic frm leaves destination and accrued flags unchanged");
}

CVMT_CASE(zfhmin_d_conversions_and_boxing) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::zfhmin> m{0x4000};
    m.regs().f.st(10, 0xFFFFFFFFFFFF3E00ull); // 1.5h
    check(!run(m, r(11, 0, 10, 2, 0x21)), "FCVT.D.H executes when D is enabled");
    check(m.regs().f.ld(11) == 0x3FF8000000000000ull, "FCVT.D.H converts 1.5 exactly");
    m.regs().pc = 0;
    check(!run(m, r(12, 0, 11, 1, 0x22)), "FCVT.H.D executes when D is enabled");
    check(m.regs().f.ld(12) == 0xFFFFFFFFFFFF3E00ull, "FCVT.H.D converts 1.5 exactly");

    cvm2::test_vm<isa::rv64i, isa::f, isa::zfhmin> without_d{0x4000};
    check(static_cast<bool>(run(without_d, r(12, 0, 10, 2, 0x21))),
          "FCVT.D.H is illegal without D");
    check(static_cast<bool>(run(without_d, r(12, 0, 10, 1, 0x22))),
          "FCVT.H.D is illegal without D");

    m.regs().pc = 0;
    m.regs().f.st(10, 0x0000000000003C00ull); // invalid half NaN-box
    check(!run(m, r(11, 0, 10, 2, 0x21)), "invalidly boxed H converts as canonical NaN");
    check(m.regs().f.ld(11) == 0x7FF8000000000000ull,
          "invalid half boxing reads as canonical NaN");
}

CVMT_CASE(zfhmin_d_to_h_rounding_flags_and_nan_boxing) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::zfhmin> m{0x4000};
    constexpr std::uint8_t modes[] = {0, 1, 2, 3, 4}; // RNE, RTZ, RDN, RUP, RMM
    constexpr std::uint16_t positive_tie[] = {0x3C00, 0x3C00, 0x3C00, 0x3C01, 0x3C01};
    constexpr std::uint16_t negative_tie[] = {0xBC00, 0xBC00, 0xBC01, 0xBC00, 0xBC01};

    for (std::size_t i = 0; i < 5; ++i) {
        m.regs().f.st(10, 0x3FF0'0200'0000'0000ull); // 1 + 2^-11, halfway at H precision
        m.regs().f.fcsr = 0x08; // accrued DZ
        m.regs().pc = 0;
        check(!run(m, r(15, modes[i], 10, 1, 0x22)), "FCVT.H.D accepts each legal rounding mode");
        check(m.regs().f.ld(15) == (0xFFFF'FFFF'FFFF'0000ull | positive_tie[i]) &&
                  (m.regs().f.fcsr & 0x1Fu) == 0x09,
              "positive FCVT.H.D midpoint follows rounding mode, boxes result, and accrues NX");

        m.regs().f.st(10, 0xBFF0'0200'0000'0000ull); // -(1 + 2^-11)
        m.regs().f.fcsr = 0x08;
        m.regs().pc = 0;
        check(!run(m, r(15, modes[i], 10, 1, 0x22)),
              "FCVT.H.D accepts each legal rounding mode for negative input");
        check(m.regs().f.ld(15) == (0xFFFF'FFFF'FFFF'0000ull | negative_tie[i]) &&
                  (m.regs().f.fcsr & 0x1Fu) == 0x09,
              "negative FCVT.H.D midpoint follows rounding mode, boxes result, and accrues NX");
    }

    m.regs().f.st(10, 0x7FF8'0000'0000'1234ull); // quiet NaN
    m.regs().f.fcsr = 0x08;
    m.regs().pc = 0;
    check(!run(m, r(15, 0, 10, 1, 0x22)), "FCVT.H.D converts a quiet NaN");
    check(m.regs().f.ld(15) == 0xFFFF'FFFF'FFFF'7E00ull && m.regs().f.fcsr == 0x08,
          "FCVT.H.D canonicalizes quiet NaN, boxes it, and preserves accrued flags");

    m.regs().f.st(10, 0x7FF0'0000'0000'0001ull); // signaling NaN
    m.regs().f.fcsr = 0x08;
    m.regs().pc = 0;
    check(!run(m, r(15, 0, 10, 1, 0x22)), "FCVT.H.D converts a signaling NaN");
    check(m.regs().f.ld(15) == 0xFFFF'FFFF'FFFF'7E00ull && m.regs().f.fcsr == 0x18,
          "FCVT.H.D canonicalizes and boxes signaling NaN, accruing NV");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
