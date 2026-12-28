// RVA23U64 Zfa S/D semantics and compile-time gating.
#include <cstdint>
#include <cstdio>
#include <variant>

#include "framework/framework.hpp"
#include "cvm2/cvm2.hpp"

namespace {
    namespace isa = cvm2::isa;
    using cvm2test::check;

    constexpr std::uint32_t r(std::uint8_t rd, std::uint8_t rm, std::uint8_t rs1,
                              std::uint8_t rs2, std::uint8_t funct7) {
        return cvm2::detail::decode::R::encode(0x53, rd, rm, rs1, rs2, funct7);
    }

    using f_only = cvm2::vcpu<isa::rv64i, isa::f>;
    using zfa_f = cvm2::vcpu<isa::rv64i, isa::f, isa::zfa>;
    using d_only = cvm2::vcpu<isa::rv64i, isa::f, isa::d>;
    using zfa_d = cvm2::vcpu<isa::rv64i, isa::f, isa::d, isa::zfa>;

    template <class... Ext>
    cvm2::trap_ptr run(cvm2::test_vm<Ext...>& m, std::uint32_t inst) {
        using cpu_t = typename cvm2::test_vm<Ext...>::cpu_t;
        return cvm2::detail::exec::execute(cpu_t::inst_map, m.regs(), m.mem(), m.io(), inst);
    }

    constexpr std::uint32_t fli_s_expected[32] = {
        0xBF800000u, 0x00800000u, 0x37800000u, 0x38000000u,
        0x3B800000u, 0x3C000000u, 0x3D800000u, 0x3E000000u,
        0x3E800000u, 0x3EA00000u, 0x3EC00000u, 0x3EE00000u,
        0x3F000000u, 0x3F200000u, 0x3F400000u, 0x3F600000u,
        0x3F800000u, 0x3FA00000u, 0x3FC00000u, 0x3FE00000u,
        0x40000000u, 0x40200000u, 0x40400000u, 0x40800000u,
        0x41000000u, 0x41800000u, 0x43000000u, 0x43800000u,
        0x47000000u, 0x47800000u, 0x7F800000u, 0x7FC00000u};
    constexpr std::uint64_t fli_d_expected[32] = {
        0xBFF0000000000000ull, 0x0010000000000000ull, 0x3EF0000000000000ull, 0x3F00000000000000ull,
        0x3F70000000000000ull, 0x3F80000000000000ull, 0x3FB0000000000000ull, 0x3FC0000000000000ull,
        0x3FD0000000000000ull, 0x3FD4000000000000ull, 0x3FD8000000000000ull, 0x3FDC000000000000ull,
        0x3FE0000000000000ull, 0x3FE4000000000000ull, 0x3FE8000000000000ull, 0x3FEC000000000000ull,
        0x3FF0000000000000ull, 0x3FF4000000000000ull, 0x3FF8000000000000ull, 0x3FFC000000000000ull,
        0x4000000000000000ull, 0x4004000000000000ull, 0x4008000000000000ull, 0x4010000000000000ull,
        0x4020000000000000ull, 0x4030000000000000ull, 0x4060000000000000ull, 0x4070000000000000ull,
        0x40E0000000000000ull, 0x40F0000000000000ull, 0x7FF0000000000000ull, 0x7FF8000000000000ull};
}

CVMT_CASE(zfa_s_d_gating) {
    static_assert(sizeof(typename f_only::regs_t) == sizeof(typename zfa_f::regs_t));
    static_assert(sizeof(typename d_only::regs_t) == sizeof(typename zfa_d::regs_t));
    cvm2::test_vm<isa::rv64i, isa::f> f{0x4000};
    cvm2::test_vm<isa::rv64i, isa::f, isa::d> d{0x4000};
    const auto fli_s = r(3, 0, 0, 1, 0x78);
    const auto fli_d = r(3, 0, 0, 1, 0x79);
    check(static_cast<bool>(run(f, fli_s)), "FLI.S remains illegal without Zfa");
    check(static_cast<bool>(run(d, fli_d)), "FLI.D remains illegal without Zfa");
    check(sizeof(f_only::inst_map) < sizeof(zfa_f::inst_map), "Zfa S handlers exist only when enabled");
    check(sizeof(d_only::inst_map) < sizeof(zfa_d::inst_map), "Zfa D handlers exist only when enabled");
    cvm2::test_vm<isa::rv64i, isa::f, isa::zfa> s_only{0x4000};
    const std::uint32_t d_only_zfa[] = {
        fli_d,
        r(3, 2, 1, 2, 0x15), // FMINM.D
        r(3, 3, 1, 2, 0x15), // FMAXM.D
        r(3, 4, 1, 2, 0x51), // FLEQ.D
        r(3, 5, 1, 2, 0x51), // FLTQ.D
        r(3, 0, 1, 4, 0x21), // FROUND.D
        r(3, 1, 1, 8, 0x61)  // FCVTMOD.W.D
    };
    for (const auto inst : d_only_zfa) {
        const auto trap = run(s_only, inst);
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
                  s_only.regs().pc == 0,
              "every D-form Zfa instruction remains illegal without D");
    }
}

CVMT_CASE(zfa_fli_reserved_fields_trap_without_state_changes) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::zfa> m{0x4000};
    constexpr std::uint64_t destination_before = 0x0123456789ABCDEFull;
    constexpr std::uint32_t flags_before = (3u << 5) | 0x09u;
    const std::array<std::uint32_t, 4> reserved{
        r(3, 0, 17, 2, 0x78), // FLI.S requires rs2=1.
        r(3, 1, 17, 1, 0x78), // FLI.S requires funct3=0.
        r(3, 0, 17, 2, 0x79), // FLI.D requires rs2=1.
        r(3, 1, 17, 1, 0x79)  // FLI.D requires funct3=0.
    };

    for (const auto inst : reserved) {
        m.regs().f.st(3, destination_before);
        m.regs().f.fcsr = flags_before;
        m.regs().pc = 0;
        const auto trap = run(m, inst);
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              "FLI.S/D reject reserved rs2 and funct3 encodings");
        check(m.regs().pc == 0 && m.regs().f.ld(3) == destination_before &&
                  m.regs().f.fcsr == flags_before,
              "reserved FLI encoding preserves PC, destination, and floating-point flags");
    }
}
CVMT_CASE(zfa_fli_s_d_tables) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::zfa> s{0x4000};
    cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::zfa> d{0x4000};
    for (std::uint8_t i = 0; i < 32; ++i) {
        check(!run(s, r(3, 0, i, 1, 0x78)), "FLI.S executes for each immediate");
        check(s.regs().f.ld(3) == (0xFFFF'FFFF'0000'0000ull | fli_s_expected[i]), "FLI.S exact constant bits and NaN boxing");
        s.regs().pc = 0;
        check(!run(d, r(3, 0, i, 1, 0x79)), "FLI.D executes for each immediate");
        check(d.regs().f.ld(3) == fli_d_expected[i], "FLI.D exact constant bits");
        d.regs().pc = 0;
    }
}

CVMT_CASE(zfa_d_minmax_and_quiet_compare) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::zfa> m{0x4000};
    constexpr std::uint64_t qnan = 0x7FF8000000000001ull;
    constexpr std::uint64_t snan = 0x7FF0000000000001ull;
    m.regs().f.st(10, qnan);
    m.regs().f.st(11, 0x3FF0000000000000ull);
    m.regs().f.fcsr = 0;
    check(!run(m, r(12, 2, 10, 11, 0x15)), "FMINM.D executes");
    check(m.regs().f.ld(12) == 0x7FF8000000000000ull, "FMINM.D returns canonical NaN");
    check((m.regs().f.fcsr & 0x1Fu) == 0, "quiet NaN FMINM.D does not raise NV");
    m.regs().pc = 0;
    check(!run(m, r(12, 3, 10, 11, 0x15)), "FMAXM.D executes");
    check(m.regs().f.ld(12) == 0x7FF8000000000000ull, "FMAXM.D returns canonical NaN");

    m.regs().f.st(10, snan);
    m.regs().f.fcsr = 0;
    m.regs().pc = 0;
    check(!run(m, r(12, 2, 10, 11, 0x15)), "FMINM.D executes for sNaN");
    check(m.regs().f.ld(12) == 0x7FF8000000000000ull &&
              (m.regs().f.fcsr & 0x1Fu) == 0x10,
          "FMINM.D canonicalizes sNaN and raises NV");
    m.regs().f.fcsr = 0;
    m.regs().pc = 0;
    check(!run(m, r(12, 3, 10, 11, 0x15)), "FMAXM.D executes for sNaN");
    check(m.regs().f.ld(12) == 0x7FF8000000000000ull &&
              (m.regs().f.fcsr & 0x1Fu) == 0x10,
          "FMAXM.D canonicalizes sNaN and raises NV");

    m.regs().f.st(10, 0x8000000000000000ull);
    m.regs().f.st(11, 0x0000000000000000ull);
    m.regs().pc = 0;
    check(!run(m, r(12, 2, 10, 11, 0x15)), "FMINM.D handles signed zero");
    check(m.regs().f.ld(12) == 0x8000000000000000ull, "FMINM.D selects negative zero");
    m.regs().pc = 0;
    check(!run(m, r(12, 3, 10, 11, 0x15)), "FMAXM.D handles signed zero");
    check(m.regs().f.ld(12) == 0, "FMAXM.D selects positive zero");
    m.regs().f.st(10, 0x0000000000000000ull);
    m.regs().f.st(11, 0x8000000000000000ull);
    m.regs().f.fcsr = 0;
    m.regs().pc = 0;
    check(!run(m, r(12, 2, 10, 11, 0x15)), "FMINM.D handles reversed signed zero");
    check(m.regs().f.ld(12) == 0x8000000000000000ull && m.regs().pc == 4 &&
              (m.regs().f.fcsr & 0x1Fu) == 0,
          "FMINM.D selects rs2 negative zero without flags");
    m.regs().pc = 0;
    check(!run(m, r(12, 3, 11, 10, 0x15)), "FMAXM.D handles reversed signed zero");
    check(m.regs().f.ld(12) == 0 && m.regs().pc == 4 && (m.regs().f.fcsr & 0x1Fu) == 0,
          "FMAXM.D selects rs2 positive zero without flags");
    m.regs().f.st(10, snan);
    m.regs().f.fcsr = 0;
    m.regs().pc = 0;
    check(!run(m, r(13, 4, 10, 11, 0x51)), "FLEQ.D executes for sNaN");
    check(m.regs().x.ld(13) == 0 && (m.regs().f.fcsr & 0x1Fu) == 0x10,
          "FLEQ.D returns false and raises NV for sNaN");
}


CVMT_CASE(zfa_s_minmax_and_quiet_compare) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::zfa> m{0x4000};
    constexpr std::uint32_t qnan = 0x7FC00001u;
    constexpr std::uint32_t snan = 0x7F800001u;
    m.regs().f.st(10, 0xFFFF'FFFF'0000'0000ull | qnan);
    m.regs().f.st(11, 0xFFFF'FFFF'3F80'0000ull);
    m.regs().f.fcsr = 0;
    check(!run(m, r(12, 2, 10, 11, 0x14)), "FMINM.S executes");
    check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x7FC00000u,
          "FMINM.S returns canonical NaN");
    check((m.regs().f.fcsr & 0x1Fu) == 0, "quiet NaN FMINM.S does not raise NV");

    m.regs().f.st(10, 0xFFFF'FFFF'0000'0000ull | snan);
    m.regs().f.fcsr = 0;
    m.regs().pc = 0;
    check(!run(m, r(12, 2, 10, 11, 0x14)), "FMINM.S executes for sNaN");
    check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x7FC00000u &&
              (m.regs().f.fcsr & 0x1Fu) == 0x10,
          "FMINM.S canonicalizes sNaN and raises NV");
    m.regs().f.fcsr = 0;
    m.regs().pc = 0;
    check(!run(m, r(12, 3, 10, 11, 0x14)), "FMAXM.S executes for sNaN");
    check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x7FC00000u &&
              (m.regs().f.fcsr & 0x1Fu) == 0x10,
          "FMAXM.S canonicalizes sNaN and raises NV");

    m.regs().pc = 0;
    m.regs().f.st(10, 0xFFFF'FFFF'8000'0000ull);
    m.regs().f.st(11, 0xFFFF'FFFF'0000'0000ull);
    check(!run(m, r(12, 2, 10, 11, 0x14)), "FMINM.S handles signed zero");
    check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x80000000u,
          "FMINM.S selects negative zero");
    m.regs().f.st(10, 0xFFFF'FFFF'0000'0000ull);
    m.regs().f.st(11, 0xFFFF'FFFF'8000'0000ull);
    m.regs().f.fcsr = 0;
    m.regs().pc = 0;
    check(!run(m, r(12, 2, 10, 11, 0x14)), "FMINM.S handles reversed signed zero");
    check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x80000000u && m.regs().pc == 4 &&
              (m.regs().f.fcsr & 0x1Fu) == 0,
          "FMINM.S selects rs2 negative zero without flags");
    m.regs().pc = 0;
    check(!run(m, r(12, 3, 11, 10, 0x14)), "FMAXM.S handles reversed signed zero");
    check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0 && m.regs().pc == 4 &&
              (m.regs().f.fcsr & 0x1Fu) == 0,
          "FMAXM.S selects rs2 positive zero without flags");
    m.regs().pc = 0;
    m.regs().f.st(10, 0xFFFF'FFFF'0000'0000ull | snan);
    m.regs().f.fcsr = 0;
    check(!run(m, r(13, 5, 10, 11, 0x50)), "FLTQ.S executes for sNaN");
    check(m.regs().x.ld(13) == 0 && (m.regs().f.fcsr & 0x1Fu) == 0x10,
          "FLTQ.S returns false and raises NV for sNaN");
}
CVMT_CASE(zfa_fround_s_d) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::zfa> m{0x4000};
    m.regs().f.st(10, 0xFFFF'FFFF'3FC0'0000ull); // 1.5f
    m.regs().f.st(11, 0x3FF8000000000000ull);    // 1.5
    check(!run(m, r(12, 0, 10, 4, 0x20)), "FROUND.S executes");
    check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x40000000u, "FROUND.S RNE result");
    check((m.regs().f.fcsr & 0x1Fu) == 0, "FROUND.S suppresses NX");
    m.regs().pc = 0;
    check(!run(m, r(12, 0, 10, 5, 0x20)), "FROUNDNX.S executes");
    check((m.regs().f.fcsr & 0x1Fu) == 1, "FROUNDNX.S reports NX");
    m.regs().pc = 0;
    m.regs().f.fcsr = 0;
    check(!run(m, r(12, 0, 11, 4, 0x21)), "FROUND.D executes");
    check(m.regs().f.ld(12) == 0x4000000000000000ull, "FROUND.D RNE result");
    check((m.regs().f.fcsr & 0x1Fu) == 0, "FROUND.D suppresses NX");
    m.regs().pc = 0;
    check(!run(m, r(12, 0, 11, 5, 0x21)), "FROUNDNX.D executes");
    check((m.regs().f.fcsr & 0x1Fu) == 1, "FROUNDNX.D reports NX");
    m.regs().pc = 0;
    check(static_cast<bool>(run(m, r(12, 5, 11, 5, 0x21))), "reserved FROUND.D rm is illegal");
}

CVMT_CASE(zfa_rounding_mode_matrix_and_dynamic_frm) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::zfa> m{0x4000};
    // Halfway values distinguish all five architectural rounding modes.
    m.regs().f.st(10, 0xFFFF'FFFF'4020'0000ull); // +2.5f
    m.regs().f.st(11, 0xC004000000000000ull);    // -2.5
    constexpr std::uint32_t positive[5] = {
        0x40000000u, 0x40000000u, 0x40000000u, 0x40400000u, 0x40400000u};
    constexpr std::uint64_t negative[5] = {
        0xC000000000000000ull, 0xC000000000000000ull, 0xC008000000000000ull,
        0xC000000000000000ull, 0xC008000000000000ull};
    for (std::uint8_t rm = 0; rm < 5; ++rm) {
        m.regs().f.fcsr = 0;
        m.regs().pc = 0;
        check(!run(m, r(12, rm, 10, 4, 0x20)), "FROUND.S accepts each rounding mode");
        check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == positive[rm],
              "FROUND.S halfway result follows rounding mode");
        check((m.regs().f.fcsr & 0x1Fu) == 0, "FROUND.S suppresses NX in every mode");

        m.regs().pc = 0;
        check(!run(m, r(12, rm, 11, 4, 0x21)), "FROUND.D accepts each rounding mode");
        check(m.regs().f.ld(12) == negative[rm],
              "FROUND.D negative halfway result follows rounding mode");
        check((m.regs().f.fcsr & 0x1Fu) == 0, "FROUND.D suppresses NX in every mode");
    }

    // FROUND (exact=0) copies signed zero and infinity unchanged without flags.
    m.regs().f.fcsr = (1u << 5) | 0x08u;
    m.regs().f.st(10, 0xFFFF'FFFF'8000'0000ull); // -0.0f
    m.regs().f.st(11, 0xFFF0000000000000ull);    // -infinity
    m.regs().pc = 0;
    check(!run(m, r(12, 0, 10, 4, 0x20)) &&
              m.regs().f.ld(12) == 0xFFFF'FFFF'8000'0000ull && m.regs().pc == 4 &&
              m.regs().f.fcsr == ((1u << 5) | 0x08u),
          "FROUND.S copies negative zero and preserves accrued status");
    m.regs().pc = 0;
    check(!run(m, r(12, 4, 11, 4, 0x21)) &&
              m.regs().f.ld(12) == 0xFFF0000000000000ull && m.regs().pc == 4 &&
              m.regs().f.fcsr == ((1u << 5) | 0x08u),
          "FROUND.D copies negative infinity and preserves accrued status");
    // rm=111 takes frm from fcsr[7:5]; RUP rounds +2.25 upward to +3.
    m.regs().f.st(10, 0xFFFF'FFFF'4010'0000ull);
    m.regs().f.fcsr = 3u << 5;
    m.regs().pc = 0;
    check(!run(m, r(12, 7, 10, 4, 0x20)), "FROUND.S accepts dynamic rounding mode");
    check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x40400000u,
          "FROUND.S uses frm from fcsr");

    // Dynamic FROUNDNX.D must accumulate NX without disturbing accrued flags or frm.
    m.regs().f.st(11, 0x4002000000000000ull); // +2.25
    m.regs().f.fcsr = (3u << 5) | 0x08u; // RUP with DZ already accrued
    m.regs().pc = 0;
    check(!run(m, r(12, 7, 11, 5, 0x21)), "FROUNDNX.D accepts dynamic rounding mode");
    check(m.regs().f.ld(12) == 0x4008000000000000ull,
          "FROUNDNX.D uses dynamic RUP from frm");
    check(m.regs().f.fcsr == ((3u << 5) | 0x09u),
          "FROUNDNX.D accumulates NX and preserves accrued flags and frm");

    m.regs().f.st(12, 0x123456789ABCDEF0ull);
    m.regs().f.fcsr = (5u << 5) | 0x08u; // reserved frm with DZ already accrued
    m.regs().pc = 0;
    check(static_cast<bool>(run(m, r(12, 7, 10, 4, 0x20))),
          "FROUND.S rejects reserved dynamic frm");
    check(m.regs().pc == 0 && m.regs().f.ld(12) == 0x123456789ABCDEF0ull &&
              m.regs().f.fcsr == ((5u << 5) | 0x08u),
          "reserved dynamic frm traps without changing result, fflags, or frm");
}

CVMT_CASE(zfa_froundnx_static_modes_flags_and_reserved_rm) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::zfa> m{0x4000};
    constexpr std::uint32_t positive_s[5] = {
        0x40000000u, 0x40000000u, 0x40000000u, 0x40400000u, 0x40400000u};
    constexpr std::uint64_t negative_d[5] = {
        0xC000000000000000ull, 0xC000000000000000ull, 0xC008000000000000ull,
        0xC000000000000000ull, 0xC008000000000000ull};

    // Exercise each statically encoded rm for NX forms in both precisions.
    // Existing DZ and frm must survive while NX is accrued by the inexact tie.
    for (std::uint8_t rm = 0; rm < 5; ++rm) {
        m.regs().f.st(10, 0xFFFF'FFFF'4020'0000ull); // +2.5f
        m.regs().f.st(11, 0xC004000000000000ull);    // -2.5
        m.regs().f.fcsr = (3u << 5) | 0x08u;
        m.regs().pc = 0;
        check(!run(m, r(12, rm, 10, 5, 0x20)), "FROUNDNX.S accepts each static rounding mode");
        check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == positive_s[rm] &&
                  m.regs().pc == 4 && m.regs().f.fcsr == ((3u << 5) | 0x09u),
              "FROUNDNX.S result and accrued flags follow static rm while preserving frm and DZ");

        m.regs().f.fcsr = (3u << 5) | 0x08u;
        m.regs().pc = 0;
        check(!run(m, r(12, rm, 11, 5, 0x21)), "FROUNDNX.D accepts each static rounding mode");
        check(m.regs().f.ld(12) == negative_d[rm] && m.regs().pc == 4 &&
                  m.regs().f.fcsr == ((3u << 5) | 0x09u),
              "FROUNDNX.D result and accrued flags follow static rm while preserving frm and DZ");
    }

    // Exact integer inputs do not accrue NX even for FROUNDNX.
    m.regs().f.st(10, 0xFFFF'FFFF'4000'0000ull); // +2.0f
    m.regs().f.st(11, 0x4000000000000000ull);    // +2.0
    m.regs().f.fcsr = (2u << 5) | 0x08u;
    m.regs().pc = 0;
    check(!run(m, r(12, 0, 10, 5, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x40000000u &&
              m.regs().pc == 4 && m.regs().f.fcsr == ((2u << 5) | 0x08u),
          "exact FROUNDNX.S preserves accrued flags and frm without raising NX");
    m.regs().pc = 0;
    check(!run(m, r(12, 4, 11, 5, 0x21)) &&
              m.regs().f.ld(12) == 0x4000000000000000ull &&
              m.regs().pc == 4 && m.regs().f.fcsr == ((2u << 5) | 0x08u),
          "exact FROUNDNX.D preserves accrued flags and frm without raising NX");

    // rm=101 and 110 are reserved for both precisions and both round forms.
    for (const std::uint8_t rm : {std::uint8_t{5}, std::uint8_t{6}}) {
        for (const std::uint8_t rs2 : {std::uint8_t{4}, std::uint8_t{5}}) {
            m.regs().f.st(12, 0x0123456789ABCDEFull);
            m.regs().f.fcsr = (3u << 5) | 0x08u;
            m.regs().pc = 0;
            const auto bad_s = run(m, r(12, rm, 10, rs2, 0x20));
            check(bad_s && std::holds_alternative<cvm2::illegal_instruction>(*bad_s) &&
                      m.regs().pc == 0 && m.regs().f.ld(12) == 0x0123456789ABCDEFull &&
                      m.regs().f.fcsr == ((3u << 5) | 0x08u),
                  "FROUND.S/NX.S reserved static rm traps without changing architectural state");

            m.regs().f.st(12, 0x0123456789ABCDEFull);
            m.regs().f.fcsr = (3u << 5) | 0x08u;
            m.regs().pc = 0;
            const auto bad_d = run(m, r(12, rm, 11, rs2, 0x21));
            check(bad_d && std::holds_alternative<cvm2::illegal_instruction>(*bad_d) &&
                      m.regs().pc == 0 && m.regs().f.ld(12) == 0x0123456789ABCDEFull &&
                      m.regs().f.fcsr == ((3u << 5) | 0x08u),
                  "FROUND.D/NX.D reserved static rm traps without changing architectural state");
        }
    }
}
CVMT_CASE(zfa_fround_nan_canonicalization) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::zfa> m{0x4000};
    constexpr std::uint32_t qnan_s = 0xFFC12345u;
    constexpr std::uint32_t snan_s = 0xFF812345u;
    constexpr std::uint64_t qnan_d = 0xFFF8000000001234ull;
    constexpr std::uint64_t snan_d = 0xFFF0000000001234ull;

    auto check_s = [&](std::uint32_t input, std::uint8_t rs2, std::uint32_t expected_flags) {
        m.regs().f.st(10, 0xFFFF'FFFF'0000'0000ull | input);
        m.regs().f.fcsr = 0;
        m.regs().pc = 0;
        check(!run(m, r(12, 0, 10, rs2, 0x20)), "FROUND.S NaN executes");
        check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x7FC00000u,
              "FROUND.S NaN result is canonical");
        check((m.regs().f.fcsr & 0x1Fu) == expected_flags,
              "FROUND.S NaN exception flags follow signaling status");
    };
    auto check_d = [&](std::uint64_t input, std::uint8_t rs2, std::uint32_t expected_flags) {
        m.regs().f.st(10, input);
        m.regs().f.fcsr = 0;
        m.regs().pc = 0;
        check(!run(m, r(12, 0, 10, rs2, 0x21)), "FROUND.D NaN executes");
        check(m.regs().f.ld(12) == 0x7FF8000000000000ull,
              "FROUND.D NaN result is canonical");
        check((m.regs().f.fcsr & 0x1Fu) == expected_flags,
              "FROUND.D NaN exception flags follow signaling status");
    };

    check_s(qnan_s, 4, 0);
    check_s(snan_s, 4, 0x10);
    check_s(qnan_s, 5, 0);
    check_s(snan_s, 5, 0x10);
    check_d(qnan_d, 4, 0);
    check_d(snan_d, 4, 0x10);
    check_d(qnan_d, 5, 0);
    check_d(snan_d, 5, 0x10);
}
CVMT_CASE(zfa_minmax_and_quiet_compare_ordering) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::zfa> m{0x4000};
    m.regs().f.st(10, 0xFFFF'FFFF'3F80'0000ull); // +1.0f
    m.regs().f.st(11, 0xFFFF'FFFF'4000'0000ull); // +2.0f
    check(!run(m, r(12, 2, 11, 10, 0x14)), "FMINM.S executes for finite operands");
    check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x3F800000u,
          "FMINM.S selects the smaller finite operand");
    m.regs().pc = 0;
    check(!run(m, r(12, 3, 10, 11, 0x14)), "FMAXM.S executes for finite operands");
    check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x40000000u,
          "FMAXM.S selects the larger finite operand");
    m.regs().f.st(11, 0xFFFF'FFFF'7FC0'0042ull); // qNaN as rs2
    m.regs().f.fcsr = 0;
    m.regs().pc = 0;
    check(!run(m, r(12, 2, 10, 11, 0x14)), "FMINM.S executes for qNaN in rs2");
    check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x7FC00000u &&
              (m.regs().f.fcsr & 0x1Fu) == 0,
          "FMINM.S canonicalizes rs2 qNaN without raising NV");
    m.regs().f.st(10, 0x3FF0000000000000ull); // +1.0
    m.regs().f.st(11, 0x4000000000000000ull); // +2.0
    m.regs().pc = 0;
    check(!run(m, r(12, 2, 11, 10, 0x15)), "FMINM.D executes for finite operands");
    check(m.regs().f.ld(12) == 0x3FF0000000000000ull,
          "FMINM.D selects the smaller finite operand");
    m.regs().pc = 0;
    check(!run(m, r(12, 3, 10, 11, 0x15)), "FMAXM.D executes for finite operands");
    check(m.regs().f.ld(12) == 0x4000000000000000ull,
          "FMAXM.D selects the larger finite operand");
    m.regs().f.st(10, 0x3FF0000000000000ull);
    m.regs().f.st(11, 0x7FF8000000000042ull); // qNaN as rs2
    m.regs().f.fcsr = 0;
    m.regs().pc = 0;
    check(!run(m, r(12, 3, 10, 11, 0x15)), "FMAXM.D executes for qNaN in rs2");
    check(m.regs().f.ld(12) == 0x7FF8000000000000ull &&
              (m.regs().f.fcsr & 0x1Fu) == 0,
          "FMAXM.D canonicalizes rs2 qNaN without raising NV");

    m.regs().f.st(10, 0xFFFF'FFFF'3F80'0000ull); // +1.0f
    m.regs().f.st(11, 0xFFFF'FFFF'4000'0000ull); // +2.0f
    check(!run(m, r(12, 5, 10, 11, 0x50)), "FLTQ.S executes for ordered operands");
    check(m.regs().x.ld(12) == 1, "FLTQ.S reports strict less-than");
    m.regs().pc = 0;
    check(!run(m, r(12, 4, 11, 10, 0x50)), "FLEQ.S executes for reversed operands");
    check(m.regs().x.ld(12) == 0, "FLEQ.S reports false when left operand is greater");

    m.regs().f.st(10, 0x3FF0000000000000ull); // +1.0
    m.regs().f.st(11, 0x3FF0000000000000ull);
    m.regs().f.fcsr = 0;
    m.regs().pc = 0;
    check(!run(m, r(12, 4, 10, 11, 0x51)), "FLEQ.D executes for equal operands");
    check(m.regs().x.ld(12) == 1, "FLEQ.D includes equality");

    m.regs().f.st(10, 0x7FF8000000000042ull); // qNaN
    m.regs().f.st(11, 0x3FF0000000000000ull);
    m.regs().f.fcsr = 0;
    m.regs().pc = 0;
    check(!run(m, r(12, 5, 10, 11, 0x51)), "FLTQ.D executes for qNaN");
    check(m.regs().x.ld(12) == 0 && (m.regs().f.fcsr & 0x1Fu) == 0,
          "FLTQ.D returns false for qNaN without raising NV");
}

CVMT_CASE(zfa_fcvtmod_w_d) {
    cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::zfa> m{0x4000};
    auto run_mod = [&](std::uint64_t input) {
        m.regs().f.st(10, input);
        m.regs().f.fcsr = 0;
        m.regs().pc = 0;
        return run(m, r(12, 1, 10, 8, 0x61));
    };
    check(!run_mod(0x3FF8000000000000ull), "FCVTMOD.W.D executes"); // 1.5
    check(m.regs().x.ld(12) == 1 && (m.regs().f.fcsr & 0x1Fu) == 1, "1.5 truncates to 1 with NX");
    check(!run_mod(0xC1E0000000000000ull), "FCVTMOD accepts negative modulo input"); // -2^31
    check(m.regs().x.ld(12) == 0xFFFFFFFF80000000ull && (m.regs().f.fcsr & 0x1Fu) == 0,
          "-2^31 is valid and sign extended");
    check(!run_mod(0x41DFFFFFFFE00000ull), "FCVTMOD accepts positive in-range fractional boundary"); // 2^31 - 0.5
    check(m.regs().x.ld(12) == 0x7FFFFFFFull && (m.regs().f.fcsr & 0x1Fu) == 1,
          "positive boundary truncates into range and raises NX");
    check(!run_mod(0xC1E0000000100000ull), "FCVTMOD accepts negative in-range fractional boundary"); // -2^31 - 0.5
    check(m.regs().x.ld(12) == 0xFFFFFFFF80000000ull && (m.regs().f.fcsr & 0x1Fu) == 1,
          "negative boundary truncates into range and raises NX");
    check(!run_mod(0x41E0000000000000ull), "FCVTMOD detects positive signed overflow"); // +2^31
    check(m.regs().x.ld(12) == 0xFFFFFFFF80000000ull && (m.regs().f.fcsr & 0x1Fu) == 0x10,
          "positive signed overflow returns low modulo bits and raises NV");
    check(!run_mod(0xC1E0000000200000ull), "FCVTMOD detects negative signed overflow"); // -2^31 - 1
    check(m.regs().x.ld(12) == 0x7FFFFFFFull && (m.regs().f.fcsr & 0x1Fu) == 0x10,
          "negative signed overflow returns low modulo bits and raises NV");
    check(!run_mod(0x41F0000000000000ull), "FCVTMOD wraps finite out-of-range values"); // 2^32
    check(m.regs().x.ld(12) == 0 && (m.regs().f.fcsr & 0x1Fu) == 0x10, "2^32 wraps to zero and raises NV");
    check(!run_mod(0xFFF0000000000000ull), "FCVTMOD handles negative infinity");
    check(m.regs().x.ld(12) == 0 && (m.regs().f.fcsr & 0x1Fu) == 0x10, "infinity returns zero and raises NV");
    check(!run_mod(0x7FF8000000000000ull), "FCVTMOD handles NaN");
    check(m.regs().x.ld(12) == 0 && (m.regs().f.fcsr & 0x1Fu) == 0x10, "NaN returns zero and raises NV");
    check(!run_mod(0x8000000000000000ull), "FCVTMOD preserves negative zero conversion");
    check(m.regs().x.ld(12) == 0 && (m.regs().f.fcsr & 0x1Fu) == 0,
          "negative zero converts exactly without NX");
    check(!run_mod(0x0000000000000001ull), "FCVTMOD handles the least positive subnormal");
    check(m.regs().x.ld(12) == 0 && (m.regs().f.fcsr & 0x1Fu) == 1,
          "least positive subnormal truncates to zero and raises NX");
    check(!run_mod(0x8000000000000001ull), "FCVTMOD handles the least negative subnormal");
    check(m.regs().x.ld(12) == 0 && (m.regs().f.fcsr & 0x1Fu) == 1,
          "least negative subnormal truncates to zero and raises NX");
    m.regs().pc = 0;
    check(static_cast<bool>(run(m, r(12, 0, 10, 8, 0x61))), "FCVTMOD rejects non-RTZ rm");
    m.regs().pc = 0;
    check(static_cast<bool>(run(m, r(12, 1, 10, 7, 0x61))), "FCVTMOD rejects rs2 other than 8");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
