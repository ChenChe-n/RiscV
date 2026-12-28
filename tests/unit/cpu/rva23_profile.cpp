// Compile-time and runtime integration smoke test for the RVA23U64 user profile.
#include <array>
#include <cstdint>
#include <cstdio>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {
    namespace isa = cvm2::isa;
    using profile_vm = cvm2::test_vm<
        isa::rv64i, isa::mode_u, isa::m, isa::a, isa::f, isa::d, isa::c, isa::v,
        isa::zicsr, isa::zicntr, isa::zihpm,
        isa::zba, isa::zbb, isa::zbs, isa::zihintpause, isa::zihintntl,
        isa::zicond, isa::zimop, isa::zcmop, isa::zcb, isa::zfa, isa::zfhmin,
        isa::zkt, isa::zawrs, isa::zicbom, isa::zicbop, isa::zicboz, isa::zic64b,
        isa::za64rs, isa::ziccif, isa::ziccrse, isa::ziccamoa, isa::zicclsm,
        isa::zvfhmin, isa::zvbb, isa::zvkt, isa::supm>;

    static_assert(isa::has<isa::mode_u, isa::rv64i, isa::mode_u, isa::m, isa::a,
        isa::f, isa::d, isa::c, isa::v, isa::zicsr, isa::zicntr, isa::zihpm,
        isa::zba, isa::zbb, isa::zbs, isa::zihintpause, isa::zihintntl, isa::zicond,
        isa::zimop, isa::zcmop, isa::zcb, isa::zfa, isa::zfhmin, isa::zkt,
        isa::zawrs, isa::zicbom, isa::zicbop, isa::zicboz, isa::zic64b, isa::za64rs,
        isa::ziccif, isa::ziccrse, isa::ziccamoa, isa::zicclsm, isa::zvfhmin,
        isa::zvbb, isa::zvkt, isa::supm>, "RVA23U64 test VM contains all mandatory tags");

    static_assert(!isa::has<isa::mode_s, isa::rv64i, isa::mode_u, isa::m, isa::a,
        isa::f, isa::d, isa::c, isa::v, isa::zicsr, isa::zicntr, isa::zihpm,
        isa::zba, isa::zbb, isa::zbs, isa::zihintpause, isa::zihintntl, isa::zicond,
        isa::zimop, isa::zcmop, isa::zcb, isa::zfa, isa::zfhmin, isa::zkt,
        isa::zawrs, isa::zicbom, isa::zicbop, isa::zicboz, isa::zic64b, isa::za64rs,
        isa::ziccif, isa::ziccrse, isa::ziccamoa, isa::zicclsm, isa::zvfhmin,
        isa::zvbb, isa::zvkt, isa::supm>, "RVA23U64 does not require supervisor mode");

    constexpr std::uint64_t machine_code = 0x1000;
    constexpr std::uint64_t user_code = 0x2000;
    constexpr std::uint32_t mret = 0x30200073u;
    constexpr std::uint32_t csrrs_x6_misa_x0 = (0x301u << 20) | (2u << 12) | (6u << 7) | 0x73u;
    constexpr std::uint32_t addi_x3_5 = 0x00500193u;
    constexpr std::uint32_t addi_x12_1 = 0x00100613u;
    constexpr std::uint32_t ld_x5_0_x4 = 0x00023283u;
    constexpr std::uint32_t czero(unsigned funct3, unsigned rd, unsigned rs1, unsigned rs2) {
        return (0x07u << 25) | ((rs2 & 31u) << 20) | ((rs1 & 31u) << 15) |
               ((funct3 & 7u) << 12) | ((rd & 31u) << 7) | 0x33u;
    }
    constexpr std::uint32_t csrrs_x7_mstatus_x0 = (0x300u << 20) | (2u << 12) | (7u << 7) | 0x73u;
    constexpr std::uint32_t sfence_vma_x0_x0 = 0x12000073u;
    constexpr std::uint32_t csrrs_x8_mstatus_x0 = (0x300u << 20) | (2u << 12) | (8u << 7) | 0x73u;
    constexpr std::uint32_t csrrw_x0_mstatus_x9 = (0x300u << 20) | (9u << 15) | (1u << 12) | 0x73u;
    constexpr std::uint32_t load_x(unsigned rd, unsigned rs1, unsigned funct3) {
        return ((rs1 & 31u) << 15) | ((funct3 & 7u) << 12) |
               ((rd & 31u) << 7) | 0x03u;
    }
    constexpr std::uint32_t store_x(unsigned rs2, unsigned rs1, unsigned funct3) {
        return ((rs2 & 31u) << 20) | ((rs1 & 31u) << 15) |
               ((funct3 & 7u) << 12) | 0x23u;
    }
    constexpr std::uint32_t amo(unsigned funct5, unsigned rd, unsigned rs1, unsigned rs2) {
        return ((funct5 & 0x1Fu) << 27) | ((rs2 & 31u) << 20) |
               ((rs1 & 31u) << 15) | (3u << 12) | ((rd & 31u) << 7) | 0x2Fu;
    }
    constexpr std::uint32_t m_op(unsigned funct3, unsigned rd, unsigned rs1,
                                 unsigned rs2, bool word = false) {
        return (1u << 25) | ((rs2 & 31u) << 20) | ((rs1 & 31u) << 15) |
               ((funct3 & 7u) << 12) | ((rd & 31u) << 7) | (word ? 0x3Bu : 0x33u);
    }
    constexpr std::uint32_t fp_r(unsigned rd, unsigned rm, unsigned rs1,
                                 unsigned rs2, unsigned funct7) {
        return (funct7 << 25) | ((rs2 & 31u) << 20) | ((rs1 & 31u) << 15) |
               ((rm & 7u) << 12) | ((rd & 31u) << 7) | 0x53u;
    }
    constexpr std::uint32_t csr(unsigned address, unsigned funct3, unsigned rd,
                                unsigned rs1) {
        return ((address & 0xFFFu) << 20) | ((rs1 & 31u) << 15) |
               ((funct3 & 7u) << 12) | ((rd & 31u) << 7) | 0x73u;
    }
    constexpr std::uint32_t vector_convert(unsigned subop, unsigned vd, unsigned vs2) {
        return (0x12u << 26) | (1u << 25) | ((vs2 & 31u) << 20) |
               ((subop & 31u) << 15) | (1u << 12) | ((vd & 31u) << 7) | 0x57u;
    }
}

CVMT_CASE(rva23u64_extension_bundle_builds_and_runs_vector_and_umode) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    cvm2test::check(c.upm.pmlen() == 0, "profile Supm defaults to PMLEN=0");
    cvm2test::check(c.upm.set_pmlen(7) && c.upm.pmlen() == 7,
                   "profile execution environment can select PMLEN=7");
    cvm2test::check(c.upm.set_pmlen(0) && c.upm.pmlen() == 0,
                   "profile execution environment can select PMLEN=0");
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);

    // The complete profile dispatch table must accept the vector configuration
    // encoding alongside every scalar extension handler.
    m.mem().template store<std::uint32_t>(machine_code, 0x0000F157u); // vsetvli x2, x1, e8,m1 (x1 resets to zero)
    c.pc = machine_code;
    const auto vector_trap = m.step();
    cvm2test::check(!vector_trap, "profile dispatch executes a V configuration instruction");
    cvm2test::check(c.v.csr.vtype == 0 && c.v.csr.vl == 0,
                   "profile vector state is present and configured");

    // Validate the profile's externally visible base-ISA and privilege bits.
    m.mem().template store<std::uint32_t>(machine_code + 4, csrrs_x6_misa_x0);
    c.pc = machine_code + 4;
    cvm2test::check(!m.step(), "profile dispatch reads misa through CSR instructions");
    constexpr std::uint64_t expected_misa = (2ull << 62) | (1ull << 21) | (1ull << 20) |
        (1ull << 12) | (1ull << 8) | (1ull << 5) | (1ull << 3) | (1ull << 2) |
        (1ull << 1) | (1ull << 0); // RV64, V, U, M, I, F, D, C, B, A; no S.
    cvm2test::check(c.x.ld(6) == expected_misa,
                   "profile misa reports RV64U base extensions and excludes S");

    // Exercise base f32/f64 vector conversions through instruction fetch and
    // the complete RVA23 profile dispatch table (including Zvfhmin).
    c.v.csr.vtype = 2u << 3; // SEW=32, LMUL=1
    c.v.csr.vl = 2;
    c.v.csr.vstart = 0;
    cvm2::detail::exec::vector::set_element(c.v, 16, 0, 32, 0x3FC00000u); // 1.5f
    cvm2::detail::exec::vector::set_element(c.v, 16, 1, 32, 0x7F800001u); // sNaN
    c.f.fcsr = 0;
    m.mem().template store<std::uint32_t>(machine_code + 4,
                                           vector_convert(0x0C, 8, 16));
    c.pc = machine_code + 4;
    cvm2test::check(!m.step(), "profile dispatch executes base vfwcvt.f.f.v");
    cvm2test::check(cvm2::detail::exec::vector::element(c.v, 8, 0, 64) ==
                       0x3FF8000000000000ull,
                   "profile widening returns exact binary64 1.5");
    cvm2test::check((c.f.fcsr & 0x1Fu) == 0x10u,
                   "profile widening raises NV for signaling NaN only");

    // The exact binary64 midpoint between 1.0f and its successor rounds to
    // 1.0f under RNE and must accrue NX.
    cvm2::detail::exec::vector::set_element(c.v, 16, 0, 64, 0x3FF0000010000000ull);
    c.f.fcsr = 0;
    m.mem().template store<std::uint32_t>(machine_code + 8,
                                           vector_convert(0x14, 8, 16));
    c.pc = machine_code + 8;
    cvm2test::check(!m.step(), "profile dispatch executes base vfncvt.f.f.w");
    cvm2test::check(cvm2::detail::exec::vector::element(c.v, 8, 0, 32) == 0x3F800000u,
                   "profile narrowing rounds the exact midpoint to binary32 1.0");
    cvm2test::check((c.f.fcsr & 0x1Fu) == 0x01u,
                   "profile narrowing raises NX for an inexact result");

    // Zvfhmin is mandatory in RVA23U64: exercise its SEW=16 conversion
    // paths through the same complete profile dispatch table.
    c.v.csr.vtype = 1u << 3; // SEW=16, LMUL=1
    c.v.csr.vl = 2;
    c.v.csr.vstart = 0;
    cvm2::detail::exec::vector::set_element(c.v, 16, 0, 16, 0x3C00u); // binary16 1.0
    cvm2::detail::exec::vector::set_element(c.v, 16, 1, 16, 0x4000u); // binary16 2.0
    c.f.fcsr = 0;
    m.mem().template store<std::uint32_t>(machine_code + 12,
                                           vector_convert(0x0C, 8, 16));
    c.pc = machine_code + 12;
    cvm2test::check(!m.step(), "profile dispatch executes Zvfhmin vfwcvt.f.f.v at SEW=16");
    cvm2test::check(cvm2::detail::exec::vector::element(c.v, 8, 0, 32) == 0x3F800000u &&
                       cvm2::detail::exec::vector::element(c.v, 8, 1, 32) == 0x40000000u,
                   "profile Zvfhmin widening converts binary16 1.0 and 2.0 exactly");

    cvm2::detail::exec::vector::set_element(c.v, 16, 0, 32, 0x3F800000u); // binary32 1.0
    cvm2::detail::exec::vector::set_element(c.v, 16, 1, 32, 0x3F801000u); // midpoint above 1.0
    c.f.fcsr = 0;
    m.mem().template store<std::uint32_t>(machine_code + 16,
                                           vector_convert(0x14, 8, 16));
    c.pc = machine_code + 16;
    cvm2test::check(!m.step(), "profile dispatch executes Zvfhmin vfncvt.f.f.w at SEW=16");
    cvm2test::check(cvm2::detail::exec::vector::element(c.v, 8, 0, 16) == 0x3C00u &&
                       cvm2::detail::exec::vector::element(c.v, 8, 1, 16) == 0x3C00u &&
                       (c.f.fcsr & 0x1Fu) == 0x01u,
                   "profile Zvfhmin narrowing uses RNE and raises NX at the exact midpoint");

    // Scalar Zfhmin is mandatory separately from vector Zvfhmin. Exercise
    // its half/single conversions through the complete profile dispatch table.
    c.f.st(10, 0xFFFFFFFF3FC00000ull); // binary32 1.5
    c.f.fcsr = 0;
    m.mem().template store<std::uint32_t>(machine_code + 20, fp_r(14, 0, 10, 0, 0x22));
    c.pc = machine_code + 20;
    cvm2test::check(!m.step(), "profile dispatch executes scalar FCVT.H.S from Zfhmin");
    cvm2test::check(c.f.ld(14) == 0xFFFFFFFFFFFF3E00ull && (c.f.fcsr & 0x1Fu) == 0,
                   "profile scalar Zfhmin converts binary32 1.5 exactly and NaN-boxes binary16");

    c.f.fcsr = 0;
    m.mem().template store<std::uint32_t>(machine_code + 24, fp_r(15, 0, 14, 2, 0x20));
    c.pc = machine_code + 24;
    cvm2test::check(!m.step(), "profile dispatch executes scalar FCVT.S.H from Zfhmin");
    cvm2test::check(c.f.ld(15) == 0xFFFFFFFF3FC00000ull && (c.f.fcsr & 0x1Fu) == 0,
                   "profile scalar Zfhmin widens binary16 1.5 exactly");

    // Check representative scalar Zfa and Zcb handlers through real instruction
    // fetch in M mode using the complete RVA23 profile dispatch table.
    m.mem().template store<std::uint32_t>(machine_code + 28, fp_r(16, 0, 18, 1, 0x78));
    c.pc = machine_code + 28;
    cvm2test::check(!m.step() && c.pc == machine_code + 32,
                   "profile M-mode executes Zfa FLI.S through instruction fetch");
    cvm2test::check(static_cast<std::uint32_t>(c.f.ld(16)) == 0x3FC00000u,
                   "profile Zfa FLI.S loads the exact 1.5 constant");

    constexpr std::uint16_t c_not_x10 = 0x9C75u | (2u << 7);
    c.x.st(10, 0x1234);
    m.mem().template store<std::uint16_t>(machine_code + 32, c_not_x10);
    c.pc = machine_code + 32;
    cvm2test::check(!m.step() && c.pc == machine_code + 34,
                   "profile M-mode executes Zcb C.NOT through compressed instruction fetch");
    cvm2test::check(c.x.ld(10) == ~std::uint64_t{0x1234},
                   "profile Zcb C.NOT complements the full RV64 register");

    // Exercise mandatory RAM/atomic platform extensions through the same
    // complete profile dispatch table.
    constexpr std::uint64_t misaligned_data = 0x3001;
    constexpr std::uint64_t aligned_atomic_data = 0x3100;
    c.x.st(4, misaligned_data);
    c.x.st(6, 0xA1B2C3D4E5F60718ull);
    m.mem().template store<std::uint64_t>(misaligned_data, 0x1122334455667788ull);
    m.mem().template store<std::uint32_t>(machine_code + 36, load_x(5, 4, 3)); // LD
    c.pc = machine_code + 36;
    cvm2test::check(!m.step() && c.x.ld(5) == 0x1122334455667788ull,
                   "profile Zicclsm executes a misaligned LD from ordinary RAM");
    m.mem().template store<std::uint32_t>(machine_code + 40, store_x(6, 4, 3)); // SD
    c.pc = machine_code + 40;
    cvm2test::check(!m.step() &&
                       m.mem().template load<std::uint64_t>(misaligned_data).value ==
                           0xA1B2C3D4E5F60718ull,
                   "profile Zicclsm executes a misaligned SD to ordinary RAM");

    c.x.st(4, aligned_atomic_data);
    c.x.st(6, 9);
    m.mem().template store<std::uint64_t>(aligned_atomic_data, 33);
    m.mem().template store<std::uint32_t>(machine_code + 44, amo(0, 5, 4, 6)); // AMOADD.D
    c.pc = machine_code + 44;
    cvm2test::check(!m.step() && c.x.ld(5) == 33 &&
                       m.mem().template load<std::uint64_t>(aligned_atomic_data).value == 42,
                   "profile Ziccamoa executes AMOADD.D as an atomic read-modify-write");

    m.mem().template store<std::uint32_t>(machine_code + 48, amo(2, 5, 4, 0)); // LR.D
    m.mem().template store<std::uint32_t>(machine_code + 52, amo(3, 7, 4, 6)); // SC.D
    c.pc = machine_code + 48;
    cvm2test::check(!m.step() && c.x.ld(5) == 42,
                   "profile Ziccrse LR.D reads the reservation-set value");
    cvm2test::check(!m.step() && c.x.ld(7) == 0 &&
                       m.mem().template load<std::uint64_t>(aligned_atomic_data).value == 9,
                   "profile Ziccrse makes uncontended SC.D progress");
    c.x.st(6, 77);
    m.mem().template store<std::uint32_t>(machine_code + 80, amo(2, 5, 4, 0)); // LR.D
    m.mem().template store<std::uint32_t>(machine_code + 84, store_x(6, 4, 3)); // SD invalidates LR
    m.mem().template store<std::uint32_t>(machine_code + 88, amo(3, 7, 4, 6)); // SC.D
    c.pc = machine_code + 80;
    cvm2test::check(!m.step() && c.x.ld(5) == 9,
                   "profile LR.D arms a reservation before an overlapping store");
    cvm2test::check(!m.step() &&
                       m.mem().template load<std::uint64_t>(aligned_atomic_data).value == 77,
                   "profile ordinary SD invalidates the active reservation");
    cvm2test::check(!m.step() && c.x.ld(7) == 1 &&
                       m.mem().template load<std::uint64_t>(aligned_atomic_data).value == 77,
                   "profile SC.D fails after an overlapping store invalidates LR.D");

    // Cache-block management and prefetch are also mandatory profile entries.
    c.x.st(4, 0x3000);
    constexpr std::array<std::uint32_t, 3> cbo_ops{
        0x0000200Fu, // CBO.INVAL
        0x0010200Fu, // CBO.CLEAN
        0x0020200Fu, // CBO.FLUSH
    };
    for (unsigned index = 0; index < cbo_ops.size(); ++index) {
        m.mem().template store<std::uint32_t>(machine_code + 56 + index * 4,
                                               cbo_ops[index] | (4u << 15));
        c.pc = machine_code + 56 + index * 4;
        cvm2test::check(!m.step(), "profile Zicbom cache-block operation dispatches in M mode");
    }
    constexpr std::array<std::uint32_t, 3> prefetch_ops{
        0x00006013u, // PREFETCH.I
        0x00106013u, // PREFETCH.R
        0x00306013u, // PREFETCH.W
    };
    for (unsigned index = 0; index < prefetch_ops.size(); ++index) {
        m.mem().template store<std::uint32_t>(machine_code + 68 + index * 4,
                                               prefetch_ops[index]);
        c.pc = machine_code + 68 + index * 4;
        cvm2test::check(!m.step(), "profile Zicbop prefetch hint dispatches in M mode");
    }
    // Enter U mode and execute a tagged-pointer load through the complete
    // RVA23U64 bundle. This integrates Supm with user privilege and dispatch.
    cvm2test::check(c.upm.set_pmlen(7), "profile selects mandatory PMLEN=7 before U mode");
    constexpr std::uint64_t user_data = 0x3000;
    constexpr std::uint64_t tagged_user_data = 0xFE00'0000'0000'3000ull;
    constexpr std::uint64_t user_data_value = 0xA55A'1234'FEDC'9876ull;
    c.x.st(4, tagged_user_data);
    c.x.st(11, 0x1234'5678'9ABC'DEF0ull);
    c.x.st(12, 0);
    m.mem().template store<std::uint64_t>(user_data, user_data_value);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    m.mem().template store<std::uint32_t>(machine_code + 0x100, csrrs_x8_mstatus_x0);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, (3ull << 13) | (3ull << 9));
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, ld_x5_0_x4);
    m.mem().template store<std::uint32_t>(user_code + 4, addi_x3_5);
    m.mem().template store<std::uint32_t>(user_code + 8, czero(5, 10, 11, 12));
    m.mem().template store<std::uint32_t>(user_code + 12, czero(7, 13, 11, 12));
    m.mem().template store<std::uint32_t>(user_code + 16, addi_x12_1);
    m.mem().template store<std::uint32_t>(user_code + 20, czero(5, 14, 11, 12));
    m.mem().template store<std::uint32_t>(user_code + 24, czero(7, 15, 11, 12));
    c.pc = machine_code;
    cvm2test::check(!m.step(), "machine-mode MRET executes in the profile VM");
    cvm2test::check(c.csr.level() == cvm2::mode_u, "profile VM transitions into U mode");
    cvm2test::check(!m.step(), "U-mode LD masks a tagged pointer through Supm");
    cvm2test::check(c.x.ld(5) == user_data_value && c.pc == user_code + 4,
                   "profile Supm load reads the low 57-bit address in U mode");
    cvm2test::check(!m.step(), "U mode executes a base integer instruction");
    cvm2test::check(c.x.ld(3) == 5, "profile user instruction updates its destination");
    cvm2test::check(!m.step() && c.pc == user_code + 12 && c.x.ld(10) == 0,
                   "U mode CZERO.EQZ clears its destination when condition is zero");
    cvm2test::check(!m.step() && c.pc == user_code + 16 &&
                       c.x.ld(13) == 0x1234'5678'9ABC'DEF0ull,
                   "U mode CZERO.NEZ preserves its source when condition is zero");
    cvm2test::check(!m.step() && c.pc == user_code + 20 && c.x.ld(12) == 1,
                   "U mode updates the Zicond condition register");
    cvm2test::check(!m.step() && c.pc == user_code + 24 &&
                       c.x.ld(14) == 0x1234'5678'9ABC'DEF0ull,
                   "U mode CZERO.EQZ preserves its source when condition is nonzero");
    cvm2test::check(!m.step() && c.pc == user_code + 28 && c.x.ld(15) == 0,
                   "U mode CZERO.NEZ clears its destination when condition is nonzero");

    m.mem().template store<std::uint32_t>(user_code + 28, csrrs_x7_mstatus_x0);
    c.pc = user_code + 28;
    m.step();
    std::uint64_t mcause = 0, mtval = 0;
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(c.csr.level() == cvm2::mode_m, "profile CSR access trap enters machine mode");
    cvm2test::check(static_cast<std::uint64_t>(c.pc) == machine_code + 0x100,
                   "profile CSR access trap redirects to mtvec");
    cvm2test::check(mcause == 2, "profile CSR access trap reports illegal-instruction cause");
    cvm2test::check(mtval == csrrs_x7_mstatus_x0, "profile CSR access trap reports exact instruction in mtval");

    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code + 32);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, (3ull << 13) | (3ull << 9));
    c.pc = machine_code;
    cvm2test::check(!m.step(), "profile MRET re-enters U mode after the CSR access trap");
    m.mem().template store<std::uint32_t>(user_code + 32, sfence_vma_x0_x0);
    m.step();
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(c.csr.level() == cvm2::mode_m, "profile SFENCE.VMA trap enters machine mode");
    cvm2test::check(static_cast<std::uint64_t>(c.pc) == machine_code + 0x100,
                   "profile SFENCE.VMA trap redirects to mtvec");
    cvm2test::check(!m.step(), "profile M mode executes mstatus CSR read in the trap handler");
    const std::uint64_t profile_mstatus = c.x.ld(8);
    cvm2test::check(((profile_mstatus >> 32) & 3u) == 2u,
                   "complete RVA23U64 profile reports RV64 UXL");
    cvm2test::check(((profile_mstatus >> 13) & 3u) == 3u &&
                       ((profile_mstatus >> 9) & 3u) == 3u,
                   "complete RVA23U64 profile exposes implemented FS and VS state");
    c.x.st(9, (1ull << 32) | (3ull << 13) | (3ull << 9)); // Keep FS/VS dirty; attempt UXL=RV32.
    m.mem().template store<std::uint32_t>(machine_code + 0x104, csrrw_x0_mstatus_x9);
    c.pc = machine_code + 0x104;
    cvm2test::check(!m.step(), "profile accepts the mstatus CSR write instruction");
    m.mem().template store<std::uint32_t>(machine_code + 0x108, csrrs_x8_mstatus_x0);
    c.pc = machine_code + 0x108;
    cvm2test::check(!m.step(), "profile reads mstatus after the UXL write attempt");
    cvm2test::check(((c.x.ld(8) >> 32) & 3u) == 2u,
                   "profile keeps UXL fixed at RV64 after a CSR write attempt");
    c.x.st(9, 0); // Put implemented FS and VS into Off; SD is read-only and derived.
    m.mem().template store<std::uint32_t>(machine_code + 0x10C, csrrw_x0_mstatus_x9);
    c.pc = machine_code + 0x10C;
    cvm2test::check(!m.step(), "profile accepts mstatus writes targeting FS, VS, and SD");
    m.mem().template store<std::uint32_t>(machine_code + 0x110, csrrs_x8_mstatus_x0);
    c.pc = machine_code + 0x110;
    cvm2test::check(!m.step(), "profile reads status after FS, VS, and SD clear attempts");
    const std::uint64_t status_after_clear = c.x.ld(8);
    cvm2test::check(((status_after_clear >> 13) & 3u) == 0 &&
                       ((status_after_clear >> 9) & 3u) == 0 &&
                       ((status_after_clear >> 63) & 1u) == 0,
                   "profile allows FS/VS Off and clears SD when no state is dirty");
    cvm2test::check(mcause == 2 && mtval == sfence_vma_x0_x0,
                   "profile rejects absent SFENCE.VMA with precise illegal-instruction trap");
}

CVMT_CASE(rva23u64_u_mode_executes_vrsub_vi) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    constexpr std::uint32_t vrsub_vi = (0x03u << 26) | (6u << 20) | (3u << 15) |
                                       (3u << 12) | (1u << 25) | (5u << 7) | 0x57u;

    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 3ull << 9); // Enable VS.
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, vrsub_vi);
    c.v.csr.vtype = 0; // e8,m1
    c.v.csr.vl = 2;
    c.v.csr.vstart = 0;
    cvm2::detail::exec::vector::set_element(c.v, 6, 0, 8, 1);
    cvm2::detail::exec::vector::set_element(c.v, 6, 1, 8, 7);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code,
                   "RVA23 profile enters U mode before vrsub.vi");
    const auto vrsub_trap = m.step();
    cvm2test::check(!vrsub_trap, "RVA23 profile executes vrsub.vi without a trap");
    cvm2test::check(c.csr.level() == cvm2::mode_u, "vrsub.vi leaves the profile in U mode");
    cvm2test::check(c.pc == user_code + 4, "vrsub.vi advances the user PC");
    cvm2test::check(cvm2::detail::exec::vector::element(c.v, 5, 0, 8) == 2 &&
                       cvm2::detail::exec::vector::element(c.v, 5, 1, 8) == 0xFC,
                   "U-mode vrsub.vi computes immediate minus each vector element");
}
CVMT_CASE(rva23u64_m_division_zero_and_overflow_edges) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);

    const auto execute = [&](unsigned funct3, bool word, std::uint64_t dividend,
                             std::uint64_t divisor, std::uint64_t expected) {
        c.x.st(4, dividend);
        c.x.st(5, divisor);
        m.mem().template store<std::uint32_t>(machine_code,
                                               m_op(funct3, 6, 4, 5, word));
        c.pc = machine_code;
        const auto trap = m.step();
        cvm2test::check(!trap && c.x.ld(6) == expected,
                       "profile M division returns the specified zero/overflow result");
    };

    execute(5, false, 0x1234u, 0, ~std::uint64_t{0}); // DIVU by zero.
    execute(7, false, 0x1234u, 0, 0x1234u); // REMU by zero.
    execute(4, false, 0x8000'0000'0000'0000ull, ~std::uint64_t{0},
            0x8000'0000'0000'0000ull); // DIV overflow: minimum / -1.
    execute(6, false, 0x8000'0000'0000'0000ull, ~std::uint64_t{0}, 0); // REM overflow.
    execute(4, true, 0x8000'0000ull, 0xFFFF'FFFFu,
            0xFFFF'FFFF'8000'0000ull); // DIVW overflow and sign extension.
    execute(6, true, 0x8000'0000ull, 0xFFFF'FFFFu, 0); // REMW overflow.
    execute(5, true, 0x8000'0000ull, 0, ~std::uint64_t{0}); // DIVUW by zero.
    execute(7, true, 0x8000'0000ull, 0,
            0xFFFF'FFFF'8000'0000ull); // REMUW sign-extends its 32-bit result.
}

CVMT_CASE(rva23u64_u_mode_executes_scalar_double_precision) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    c.f.st(10, 0x3FF8000000000000ull); // 1.5
    c.f.st(11, 0x4002000000000000ull); // 2.25
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 3ull << 13); // Enable FS.
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, fp_r(12, 0, 10, 11, 0x01)); // FADD.D

    c.pc = machine_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code,
                   "profile enters U mode before scalar floating-point dispatch");
    const auto fadd_trap = m.step();
    cvm2test::check(!fadd_trap, "U-mode FADD.D is legal in the profile");
    cvm2test::check(static_cast<std::uint64_t>(c.pc) == user_code + 4,
                   "U mode executes FADD.D through the complete profile dispatch table");
    cvm2test::check(c.f.ld(12) == 0x400E000000000000ull && (c.f.fcsr & 0x1Fu) == 0,
                   "U-mode FADD.D produces exact 3.75 without raising exception flags");
}

CVMT_CASE(rva23u64_u_mode_zfhmin_uses_user_frm_and_fflags) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    c.x.st(9, 2); // RDN
    c.f.st(10, 0xFFFFFFFF3F801000ull); // 1 + 2^-11, inexact as binary16
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 3ull << 13); // FS enabled
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, csr(0x002, 1, 0, 9)); // CSRRW x0,frm,x9
    m.mem().template store<std::uint32_t>(user_code + 4, fp_r(14, 7, 10, 0, 0x22)); // FCVT.H.S dyn
    m.mem().template store<std::uint32_t>(user_code + 8, csr(0x001, 2, 11, 0)); // CSRRS x11,fflags,x0
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile enters U mode before Zfhmin and floating-point CSR checks");
    cvm2test::check(!m.step() && c.pc == user_code + 4,
                   "U mode can write the user-accessible frm CSR");
    cvm2test::check(!m.step() && c.pc == user_code + 8 &&
                       c.f.ld(14) == 0xFFFFFFFFFFFF3C00ull,
                   "U-mode Zfhmin FCVT.H.S uses dynamic RDN and NaN-boxes 1.0");
    cvm2test::check(!m.step() && c.pc == user_code + 12 && c.x.ld(11) == 1,
                   "U mode can read fflags and observes accrued NX from FCVT.H.S");
}

CVMT_CASE(rva23u64_u_mode_ecall_traps_in_profile_configuration) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, 0x00000073u); // ECALL
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile MRET enters U mode before ECALL");
    cvm2test::check(!m.step(), "profile U-mode ECALL traps architecturally");
    std::uint64_t mcause = 0, mepc = 0, mtval = ~std::uint64_t{0};
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(c.csr.level() == cvm2::mode_m && mcause == 8,
                   "profile U-mode ECALL enters M mode with cause 8");
    cvm2test::check(mepc == user_code && mtval == 0 && c.pc == machine_code + 0x100,
                   "profile ECALL records precise trap CSRs and redirects to mtvec");
}

CVMT_CASE(rva23u64_u_mode_interrupt_enters_machine_mode) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    constexpr std::uint64_t meip = cvm2::detail::reg::irq_bits::meip;
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mie, meip);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, (1ull << 3) | (1ull << 7));
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, addi_x3_5);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code,
                   "profile enters U mode before the machine interrupt check");
    c.csr.set_pending(meip, true);
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       c.pc == machine_code + 0x100 && c.x.ld(3) == 5,
                   "enabled machine external interrupt is delivered after the U instruction retires");
    std::uint64_t mcause = 0, mepc = 0, mtval = ~std::uint64_t{0}, mstatus = 0;
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    c.csr.read(cvm2::detail::reg::csr_addr::mstatus, mstatus);
    cvm2test::check(mcause == ((1ull << 63) | 11) && mepc == user_code + 4 && mtval == 0,
                   "U-mode interrupt records the machine-external cause and precise boundary PC");
    cvm2test::check(((mstatus >> 11) & 3u) == 0,
                   std::format("interrupt entry records U in MPP (mstatus={:#x})", mstatus));
    cvm2test::check((mstatus & (1ull << 7)) != 0,
                   std::format("interrupt entry saves MIE in MPIE (mstatus={:#x})", mstatus));
    cvm2test::check((mstatus & (1ull << 3)) == 0,
                   std::format("interrupt entry clears MIE (mstatus={:#x})", mstatus));

    // In U mode, M-mode interrupts are globally enabled regardless of mstatus.MIE.
    profile_vm mie_off{0x4000};
    auto& u = mie_off.regs();
    mie_off.mem().pmp().set_addr(0, 0x4000 >> 2);
    mie_off.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                      cvm2::detail::memory::pmp_file::w |
                                      cvm2::detail::memory::pmp_file::x |
                                      cvm2::detail::memory::pmp_file::a_tor);
    u.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    u.csr.write(cvm2::detail::reg::csr_addr::mie, meip);
    u.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    u.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0); // MRET leaves MIE=0 in U mode.
    mie_off.mem().template store<std::uint32_t>(machine_code, mret);
    mie_off.mem().template store<std::uint32_t>(user_code, addi_x3_5);
    u.pc = machine_code;
    cvm2test::check(!mie_off.step() && u.csr.level() == cvm2::mode_u &&
                       (u.csr.mstatus() & (1ull << 3)) == 0,
                   "profile enters U mode with MIE clear");
    u.csr.set_pending(meip, true);
    cvm2test::check(!mie_off.step() && u.csr.level() == cvm2::mode_m &&
                       u.pc == machine_code + 0x100 && u.x.ld(3) == 5,
                   "U-mode receives an enabled M interrupt while MIE is clear");
}

CVMT_CASE(rva23u64_absent_supervisor_interrupt_bits_are_warl_zero) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    constexpr std::uint64_t ssip = cvm2::detail::reg::irq_bits::ssip;
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mie, ssip);
    c.csr.write(cvm2::detail::reg::csr_addr::mip, ssip);
    std::uint64_t mie = ~std::uint64_t{0}, mip = ~std::uint64_t{0};
    c.csr.read(cvm2::detail::reg::csr_addr::mie, mie);
    c.csr.read(cvm2::detail::reg::csr_addr::mip, mip);
    cvm2test::check((mie & ssip) == 0 && (mip & ssip) == 0,
                   "M-mode SSIE and SSIP read as zero when S mode is absent");
    c.csr.set_pending(ssip, true); // An external S-interrupt source is absent too.
    c.csr.read(cvm2::detail::reg::csr_addr::mip, mip);
    cvm2test::check((mip & ssip) == 0,
                   "an absent supervisor interrupt source cannot set mip.SSIP");

    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, addi_x3_5);
    c.pc = machine_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile enters U mode with supervisor interrupts absent");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code + 4 &&
                       c.x.ld(3) == 5,
                   "absent SSIP cannot be delivered as an M-mode interrupt");
}

CVMT_CASE(rva23u64_u_mode_vector_fp_traps_when_fs_is_off) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    constexpr std::uint64_t entry = user_code + 0x80;
    constexpr auto vsetvli_e32m1 = (2u << 23) | (1u << 15) | (7u << 12) |
                                   (2u << 7) | 0x57u;
    constexpr auto vfadd_vv = (1u << 25) | (10u << 20) | (9u << 15) |
                              (1u << 12) | (8u << 7) | 0x57u;
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    c.x.st(1, 1);
    c.f.fcsr = 0x08u; // Existing sticky DZ must survive the denied vector FP instruction.
    cvm2::detail::exec::vector::set_element(c.v, 8, 0, 32, 0x40400000u);
    cvm2::detail::exec::vector::set_element(c.v, 9, 0, 32, 0x3F800000u);
    cvm2::detail::exec::vector::set_element(c.v, 10, 0, 32, 0x40000000u);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, entry);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 3ull << 9); // VS=Dirty, FS=Off, MPP=U.
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(entry, vsetvli_e32m1);
    m.mem().template store<std::uint32_t>(entry + 4, vfadd_vv);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == entry,
                   "profile enters U mode with VS enabled and FS Off");
    cvm2test::check(!m.step() && c.pc == entry + 4 && c.v.csr.vl == 1,
                   "U mode configures vector state before the vector FP access");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m && c.pc == machine_code + 0x100,
                   "U-mode vector FP traps to M mode while FS is Off");

    std::uint64_t mcause = 0, mepc = 0, mtval = 0;
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(mcause == 2 && mepc == entry + 4 && mtval == vfadd_vv,
                   "FS-Off U-mode vector FP trap records the exact instruction and retry PC");
    cvm2test::check(cvm2::detail::exec::vector::element(c.v, 8, 0, 32) == 0x40400000u &&
                       c.f.fcsr == 0x08u,
                   "denied U-mode vector FP leaves destination and sticky fflags unchanged");
}

CVMT_CASE(rva23u64_u_mode_fs_off_traps_fp_and_fcsr_access) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    constexpr std::uint32_t fadd_d = fp_r(12, 0, 10, 11, 0x01); // FADD.D f12,f10,f11
    constexpr std::uint32_t read_fflags = (0x001u << 20) | (2u << 12) | (5u << 7) | 0x73u;
    constexpr std::uint32_t write_fcsr = csr(0x003u, 1u, 0u, 9u);
    c.f.st(10, 0x3FF8000000000000ull);
    c.f.st(11, 0x4002000000000000ull);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 3ull << 9); // VS Dirty, FS Off.
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, fadd_d);
    m.mem().template store<std::uint32_t>(user_code + 4, read_fflags);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile enters U mode with scalar floating state Off");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       c.pc == machine_code + 0x100,
                   "U-mode FADD.D traps while FS is Off");
    std::uint64_t mcause = 0, mepc = 0, mtval = 0;
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(mcause == 2 && mepc == user_code && mtval == fadd_d,
                   "FS-Off floating instruction records a precise illegal-instruction trap");

    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code + 4);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 3ull << 9); // Keep FS Off.
    c.pc = machine_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile re-enters U mode with FS Off for the fcsr check");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       c.pc == machine_code + 0x100,
                   "U-mode fflags access traps while FS is Off");
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(mcause == 2 && mepc == user_code + 4 && mtval == read_fflags,
                   "FS-Off fflags read records its exact illegal-instruction trap");

    c.x.st(9, 0xFF);
    m.mem().template store<std::uint32_t>(user_code + 8, write_fcsr);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code + 8);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 3ull << 9); // Keep FS Off.
    c.pc = machine_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile re-enters U mode with FS Off for fcsr write");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       c.pc == machine_code + 0x100,
                   "U-mode fcsr write traps while FS is Off");
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(mcause == 2 && mepc == user_code + 8 && mtval == write_fcsr,
                   "FS-Off fcsr write records its exact illegal-instruction trap");
}

CVMT_CASE(rva23u64_u_mode_mret_traps_as_illegal_instruction) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, mret);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code,
                   "profile enters U mode before testing MRET privilege");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       c.pc == machine_code + 0x100,
                   "U-mode MRET traps to the machine handler");
    std::uint64_t mcause = 0, mepc = 0, mtval = 0;
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(mcause == 2 && mepc == user_code && mtval == mret,
                   "U-mode MRET records a precise illegal-instruction trap");
}

CVMT_CASE(rva23u64_u_mode_zicbop_hints_ignore_inaccessible_addresses) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    constexpr auto prefetch = [](unsigned kind, unsigned rs1) {
        return ((kind & 0x1Fu) << 20) | ((rs1 & 31u) << 15) | (6u << 12) | 0x13u;
    };
    constexpr std::array<std::uint32_t, 3> kinds{0, 1, 3};
    c.x.st(3, 0x8000); // Outside RAM: a real access would fault.
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    for (unsigned index = 0; index < kinds.size(); ++index)
        m.mem().template store<std::uint32_t>(user_code + index * 4,
                                               prefetch(kinds[index], 3));
    m.mem().template store<std::uint32_t>(user_code + 12, addi_x3_5);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile enters U mode before Zicbop hints");
    for (unsigned index = 0; index < kinds.size(); ++index) {
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u &&
                           c.pc == user_code + (index + 1) * 4,
                       "U-mode PREFETCH.I/R/W ignores an inaccessible address and retires");
    }
    cvm2test::check(!m.step() && c.pc == user_code + 16 && c.x.ld(3) == 5,
                   "ordinary U-mode execution continues after profile Zicbop hints");
}

CVMT_CASE(rva23u64_u_mode_zawrs_preserves_lr_reservation) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    constexpr std::uint64_t data = 0x3000;
    c.x.st(4, data);
    m.mem().template store<std::uint64_t>(data, 0x1122334455667788ull);
    m.mem().template store<std::uint32_t>(machine_code, amo(2, 5, 4, 0)); // LR.D
    m.mem().template store<std::uint32_t>(machine_code + 4, mret);
    m.mem().template store<std::uint32_t>(user_code,
                                           cvm2::detail::exec::zawrs::wrs_nto_encoding);
    m.mem().template store<std::uint32_t>(user_code + 4,
                                           cvm2::detail::exec::zawrs::wrs_sto_encoding);
    m.mem().template store<std::uint32_t>(user_code + 8, addi_x12_1);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0); // TW=0, MRET targets U mode.
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.x.ld(5) == 0x1122334455667788ull &&
                       m.mem().resv().valid(),
                   "profile M-mode LR.D arms a reservation before the U-mode transition");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code,
                   "profile MRET enters U mode with the LR reservation active");
    const auto reserved_block = m.mem().resv().block();
    for (const auto inst : {cvm2::detail::exec::zawrs::wrs_nto_encoding,
                            cvm2::detail::exec::zawrs::wrs_sto_encoding}) {
        const auto pc = c.pc;
        m.mem().template store<std::uint32_t>(pc, inst);
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == pc + 4 &&
                           m.mem().resv().valid() && m.mem().resv().block() == reserved_block,
                       "profile U-mode WRS completes and preserves the active LR reservation");
    }
    cvm2test::check(!m.step() && c.pc == user_code + 12 && c.x.ld(12) == 1 &&
                       c.csr.level() == cvm2::mode_u,
                   "ordinary U-mode execution continues after both profile WRS forms");
}

CVMT_CASE(rva23u64_u_mode_executes_mandatory_atomic_memory_operations) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    constexpr std::uint64_t data = 0x3000;
    constexpr std::uint64_t initial = 0x1122334455667788ull;
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    c.x.st(4, data);
    c.x.st(7, 5);
    c.x.st(9, 0xAABBCCDDEEFF0011ull);
    m.mem().template store<std::uint64_t>(data, initial);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, amo(2, 5, 4, 0)); // LR.D
    m.mem().template store<std::uint32_t>(user_code + 4, amo(3, 8, 4, 9)); // SC.D
    m.mem().template store<std::uint32_t>(user_code + 8, amo(0, 6, 4, 7)); // AMOADD.D
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code,
                   "mandatory RVA23 profile enters U mode before atomic instructions");
    cvm2test::check(!m.step() && c.x.ld(5) == initial && m.mem().resv().valid(),
                   "U-mode LR.D reads memory and establishes a reservation");
    cvm2test::check(!m.step() && c.x.ld(8) == 0 && !m.mem().resv().valid() &&
                       m.mem().template load<std::uint64_t>(data).value == 0xAABBCCDDEEFF0011ull,
                   "U-mode SC.D succeeds and commits the reserved write");
    cvm2test::check(!m.step() && c.x.ld(6) == 0xAABBCCDDEEFF0011ull &&
                       m.mem().template load<std::uint64_t>(data).value == 0xAABBCCDDEEFF0016ull,
                   "U-mode AMOADD.D returns the old value and commits the sum");
}

CVMT_CASE(rva23u64_zicclsm_does_not_relax_user_atomic_alignment) {
    constexpr std::uint64_t misaligned = 0x3001;
    for (const auto& [funct5, cause] : {std::pair{2u, 4ull}, std::pair{3u, 6ull},
                                       std::pair{0u, 6ull}}) {
        profile_vm m{0x4000};
        auto& c = m.regs();
        m.mem().pmp().set_addr(0, 0x4000 >> 2);
        m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                    cvm2::detail::memory::pmp_file::w |
                                    cvm2::detail::memory::pmp_file::x |
                                    cvm2::detail::memory::pmp_file::a_tor);
        c.x.st(4, misaligned);
        c.x.st(7, 1);
        c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
        c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
        c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
        m.mem().template store<std::uint32_t>(machine_code, mret);
        m.mem().template store<std::uint32_t>(user_code, amo(funct5, 5, 4, funct5 == 2u ? 0u : 7u));
        c.pc = machine_code;

        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                       "profile enters U mode before an unaligned atomic access");
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                           c.pc == machine_code + 0x100,
                       "Zicclsm leaves misaligned LR/SC/AMO illegal at execution and traps to M mode");
        std::uint64_t mcause = 0, mepc = 0, mtval = 0;
        c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
        c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
        c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
        cvm2test::check(mcause == cause && mepc == user_code && mtval == misaligned,
                       "unaligned atomic trap reports the precise cause, PC, and address");
    }
}
CVMT_CASE(rva23u64_u_mode_wfi_obeys_tw) {
    constexpr std::uint32_t wfi = 0x10500073u;
    constexpr std::uint64_t tw = 1ull << 21;
    {
        profile_vm m{0x4000};
        auto& c = m.regs();
        m.mem().pmp().set_addr(0, 0x4000 >> 2);
        m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                    cvm2::detail::memory::pmp_file::w |
                                    cvm2::detail::memory::pmp_file::x |
                                    cvm2::detail::memory::pmp_file::a_tor);
        c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
        c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0); // TW=0.
        m.mem().template store<std::uint32_t>(machine_code, mret);
        m.mem().template store<std::uint32_t>(user_code, wfi);
        m.mem().template store<std::uint32_t>(user_code + 4, addi_x12_1);
        c.pc = machine_code;
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                       "profile enters U mode with TW clear");
        cvm2test::check(!m.step() && m.waiting() && c.pc == user_code,
                       "U-mode WFI waits when TW is clear");
        m.wake();
        cvm2test::check(!m.step() && !m.waiting() && c.pc == user_code + 4,
                       "host wake retires U-mode WFI and resumes at the next instruction");
        cvm2test::check(!m.step() && c.x.ld(12) == 1,
                       "U-mode execution continues after WFI wake");
    }
    {
        profile_vm m{0x4000};
        auto& c = m.regs();
        m.mem().pmp().set_addr(0, 0x4000 >> 2);
        m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                    cvm2::detail::memory::pmp_file::w |
                                    cvm2::detail::memory::pmp_file::x |
                                    cvm2::detail::memory::pmp_file::a_tor);
        c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
        c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
        c.csr.write(cvm2::detail::reg::csr_addr::mstatus, tw);
        m.mem().template store<std::uint32_t>(machine_code, mret);
        m.mem().template store<std::uint32_t>(user_code, wfi);
        c.pc = machine_code;
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                       "profile enters U mode with TW set");
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                           c.pc == machine_code + 0x100,
                       "U-mode WFI traps when TW is set");
        std::uint64_t mcause = 0, mepc = 0, mtval = 0;
        c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
        c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
        c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
        cvm2test::check(mcause == 2 && mepc == user_code && mtval == wfi,
                       "TW-denied U-mode WFI records a precise illegal-instruction trap");
    }
}

CVMT_CASE(rva23u64_m_mode_wfi_ignores_tw) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    constexpr std::uint32_t wfi = 0x10500073u;
    constexpr std::uint64_t tw = 1ull << 21;
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, tw);
    m.mem().template store<std::uint32_t>(machine_code, wfi);
    m.mem().template store<std::uint32_t>(machine_code + 4, addi_x12_1);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       m.waiting() && c.pc == machine_code,
                   "M-mode WFI waits with TW set without trapping");
    m.wake();
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       !m.waiting() && c.pc == machine_code + 4,
                   "M-mode WFI retires after wake while TW remains set");
    cvm2test::check(!m.step() && c.x.ld(12) == 1,
                   "M-mode resumes at the instruction following WFI");
}

CVMT_CASE(rva23u64_profile_fetches_unaligned_32bit_instruction) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    constexpr std::uint64_t pc = machine_code + 2;
    constexpr std::uint32_t addi_x1_1 = 0x00100093u;
    m.mem().template store<std::uint16_t>(pc, static_cast<std::uint16_t>(addi_x1_1));
    m.mem().template store<std::uint16_t>(pc + 2,
                                           static_cast<std::uint16_t>(addi_x1_1 >> 16));
    c.pc = pc;
    cvm2test::check(!m.step() && c.pc == pc + 4 && c.x.ld(1) == 1,
                   "profile executes a 32-bit instruction fetched from PC mod 4 = 2");
}

CVMT_CASE(rva23u64_profile_dispatches_hint_and_mop_extensions) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    constexpr std::uint64_t pc = machine_code;

    // PAUSE and the four standard NTL encodings are hints in the full profile.
    constexpr std::array<std::uint32_t, 5> word_hints{
        0x0100000Fu, // PAUSE
        0x00200033u, 0x00300033u, 0x00400033u, 0x00500033u // NTL.P1/PALL/S1/ALL
    };
    c.x.st(2, 0x1234);
    for (const auto inst : word_hints) {
        m.mem().template store<std::uint32_t>(pc, inst);
        c.pc = pc;
        cvm2test::check(!m.step() && c.pc == pc + 4 && c.x.ld(2) == 0x1234,
                       "profile dispatches PAUSE and standard NTL hints without architectural changes");
    }

    constexpr std::array<std::uint16_t, 4> compressed_ntl{0x900Au, 0x900Eu, 0x9012u, 0x9016u};
    for (const auto inst : compressed_ntl) {
        m.mem().template store<std::uint16_t>(pc, inst);
        c.pc = pc;
        cvm2test::check(!m.step() && c.pc == pc + 2 && c.x.ld(2) == 0x1234,
                       "profile dispatches compressed C.NTL hints");
    }

    // Both WRS forms may complete immediately and must preserve an LR reservation.
    for (const auto inst : {cvm2::detail::exec::zawrs::wrs_nto_encoding,
                            cvm2::detail::exec::zawrs::wrs_sto_encoding}) {
        c.pc = pc;
        m.mem().resv().arm(0x2348);
        const auto block = m.mem().resv().block();
        m.mem().template store<std::uint32_t>(pc, inst);
        cvm2test::check(!m.step() && c.pc == pc + 4 && m.mem().resv().valid() &&
                           m.mem().resv().block() == block,
                       "profile dispatches WRS while preserving the active reservation");
    }

    c.x.st(5, 0xDEADBEEF);
    c.x.st(6, 0x1234);
    c.x.st(7, 0x5678);
    const auto mop_r = cvm2::detail::exec::zimop::mop_r_match(31) | (6u << 15) | (5u << 7);
    const auto mop_rr = cvm2::detail::exec::zimop::mop_rr_match(7) | (7u << 20) |
                        (6u << 15) | (5u << 7);
    for (const auto inst : {mop_r, mop_rr}) {
        m.mem().template store<std::uint32_t>(pc, inst);
        c.pc = pc;
        c.x.st(5, 0xDEADBEEF);
        cvm2test::check(!m.step() && c.pc == pc + 4 && c.x.ld(5) == 0 &&
                           c.x.ld(6) == 0x1234 && c.x.ld(7) == 0x5678,
                       "profile dispatches MOP forms and writes only rd to zero");
    }

    constexpr std::array<std::uint16_t, 8> cmop{
        0x6081u, 0x6181u, 0x6281u, 0x6381u,
        0x6481u, 0x6581u, 0x6681u, 0x6781u
    };
    c.x.st(1, 0xA1A2A3A4A5A6A7A8ull);
    for (const auto inst : cmop) {
        m.mem().template store<std::uint16_t>(pc, inst);
        c.pc = pc;
        cvm2test::check(!m.step() && c.pc == pc + 2 &&
                           c.x.ld(1) == 0xA1A2A3A4A5A6A7A8ull,
                       "profile dispatches C.MOP hints without changing integer state");
    }
}

CVMT_CASE(rva23u64_u_mode_executes_zcmop_hint) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.x.st(1, 0xA1A2A3A4A5A6A7A8ull);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint16_t>(user_code, 0x6081u); // C.MOP.N
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile enters U mode for the Zcmop privilege check");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code + 2 &&
                       c.x.ld(1) == 0xA1A2A3A4A5A6A7A8ull,
                   "U-mode C.MOP.N retires as a hint without changing integer state");
}

CVMT_CASE(rva23u64_u_mode_executes_vector_instructions_and_accesses_vector_csrs) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    constexpr std::uint64_t entry = user_code + 0x80;
    constexpr auto vsetvli_x2_x1_e8m1 = (1u << 15) | (7u << 12) | (2u << 7) | 0x57u;
    constexpr auto vadd_vv_x8_x9_x10 = (1u << 25) | (9u << 20) | (10u << 15) |
                                       (8u << 7) | 0x57u;
    constexpr auto vbrev_v_x8_x9 = (0x12u << 26) | (1u << 25) | (9u << 20) |
                                    (10u << 15) | (2u << 12) | (8u << 7) | 0x57u;
    constexpr auto csrrs_x5_vl = (0xC20u << 20) | (2u << 12) | (5u << 7) | 0x73u;
    constexpr auto csrrs_x6_vtype = (0xC21u << 20) | (2u << 12) | (6u << 7) | 0x73u;
    constexpr auto csrrs_x7_vlenb = (0xC22u << 20) | (2u << 12) | (7u << 7) | 0x73u;
    constexpr auto csrrw_x0_vstart_x11 = (0x008u << 20) | (11u << 15) | (1u << 12) | 0x73u;
    constexpr auto csrrs_x12_vstart = (0x008u << 20) | (2u << 12) | (12u << 7) | 0x73u;
    constexpr auto csrrw_x0_vcsr_x13 = (0x00Fu << 20) | (13u << 15) | (1u << 12) | 0x73u;
    constexpr auto csrrs_x14_vxrm = (0x00Au << 20) | (2u << 12) | (14u << 7) | 0x73u;
    constexpr auto csrrs_x15_vxsat = (0x009u << 20) | (2u << 12) | (15u << 7) | 0x73u;
    constexpr auto csrrw_x0_vl_x13 = (0xC20u << 20) | (13u << 15) | (1u << 12) | 0x73u;
    constexpr auto csrrw_x0_vtype_x13 = (0xC21u << 20) | (13u << 15) | (1u << 12) | 0x73u;
    constexpr auto csrrw_x0_vlenb_x13 = (0xC22u << 20) | (13u << 15) | (1u << 12) | 0x73u;

    c.x.st(1, 2);
    c.x.st(11, 1);
    cvm2::detail::exec::vector::set_element(c.v, 9, 0, 8, 7);
    cvm2::detail::exec::vector::set_element(c.v, 9, 1, 8, 19);
    cvm2::detail::exec::vector::set_element(c.v, 10, 0, 8, 5);
    cvm2::detail::exec::vector::set_element(c.v, 10, 1, 8, 23);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, entry);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 3ull << 9); // Enable VS.
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(entry, vsetvli_x2_x1_e8m1);
    m.mem().template store<std::uint32_t>(entry + 4, vadd_vv_x8_x9_x10);
    m.mem().template store<std::uint32_t>(entry + 8, vbrev_v_x8_x9);
    m.mem().template store<std::uint32_t>(entry + 12, csrrs_x5_vl);
    m.mem().template store<std::uint32_t>(entry + 16, csrrs_x6_vtype);
    m.mem().template store<std::uint32_t>(entry + 20, csrrs_x7_vlenb);
    m.mem().template store<std::uint32_t>(entry + 24, csrrw_x0_vstart_x11);
    m.mem().template store<std::uint32_t>(entry + 28, csrrs_x12_vstart);

    c.pc = machine_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile enters U mode before vector permission checks");
    cvm2test::check(!m.step() && c.pc == entry + 4 && c.v.csr.vl == 2,
                   "U mode executes vsetvli and configures vector state");
    cvm2test::check(!m.step() && c.pc == entry + 8 &&
                       cvm2::detail::exec::vector::element(c.v, 8, 0, 8) == 12 &&
                       cvm2::detail::exec::vector::element(c.v, 8, 1, 8) == 42,
                   "U mode executes vector arithmetic with the configured vector state");
    cvm2test::check(!m.step() && c.pc == entry + 12 &&
                       cvm2::detail::exec::vector::element(c.v, 8, 0, 8) == 0xE0 &&
                       cvm2::detail::exec::vector::element(c.v, 8, 1, 8) == 0xC8,
                   "U mode executes Zvbb vbrev.v through the mandatory profile dispatch");
    cvm2test::check(!m.step() && c.pc == entry + 16 && c.x.ld(5) == 2,
                   "U mode reads the read-only vl vector CSR");
    cvm2test::check(!m.step() && c.pc == entry + 20 && c.x.ld(6) == 0,
                   "U mode reads the read-only vtype vector CSR");
    cvm2test::check(!m.step() && c.pc == entry + 24 && c.x.ld(7) == 16,
                   "U mode reads the read-only vlenb vector CSR");
    cvm2test::check(!m.step() && c.pc == entry + 28 && c.v.csr.vstart == 1,
                   "U mode writes the user-accessible vstart vector CSR");
    cvm2test::check(!m.step() && c.pc == entry + 32 && c.x.ld(12) == 1,
                   "U mode reads back vstart after writing it");

    c.x.st(13, 5); // vxrm=2, vxsat=1 through the packed vcsr alias.
    m.mem().template store<std::uint32_t>(entry + 32, csrrw_x0_vcsr_x13);
    m.mem().template store<std::uint32_t>(entry + 36, csrrs_x14_vxrm);
    m.mem().template store<std::uint32_t>(entry + 40, csrrs_x15_vxsat);
    c.pc = entry + 32;
    cvm2test::check(!m.step() && c.v.csr.vxrm == 2 && c.v.csr.vxsat == 1,
                   "U mode writes the packed vcsr alias");
    cvm2test::check(!m.step() && c.x.ld(14) == 2,
                   "U mode reads vxrm through the vector CSR interface");
    cvm2test::check(!m.step() && c.x.ld(15) == 1,
                   "U mode reads vxsat through the vector CSR interface");

    const std::array<std::uint32_t, 3> readonly_writes{
        csrrw_x0_vl_x13, csrrw_x0_vtype_x13, csrrw_x0_vlenb_x13
    };
    const std::array<std::uint16_t, 3> readonly_csrs{0xC20u, 0xC21u, 0xC22u};
    for (unsigned index = 0; index < readonly_writes.size(); ++index) {
        const std::uint64_t fault_pc = entry + 44 + index * 4;
        m.mem().template store<std::uint32_t>(fault_pc, readonly_writes[index]);
        if (index != 0) {
            c.csr.write(cvm2::detail::reg::csr_addr::mepc, fault_pc);
            c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 3ull << 9); // Enable VS.
            c.pc = machine_code;
            cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                           "MRET resumes U mode for a read-only vector CSR write check");
        } else {
            c.pc = fault_pc; // The previous vcsr access left the hart in U mode.
        }
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m,
                       std::format("U-mode write to read-only vector CSR {:#x} traps", readonly_csrs[index]));
        std::uint64_t mcause = 0, mtval = 0, mepc = 0;
        c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
        c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
        c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
        cvm2test::check(mcause == 2 && mtval == readonly_writes[index] && mepc == fault_pc,
                       std::format("read-only vector CSR {:#x} reports precise illegal-instruction state",
                                   readonly_csrs[index]));
    }
}

CVMT_CASE(rva23u64_u_mode_executes_softfloat_vector_arithmetic) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    constexpr std::uint64_t entry = user_code + 0x80;
    constexpr auto vsetvli_e32m1 = (2u << 23) | (1u << 15) | (7u << 12) | (2u << 7) | 0x57u;
    constexpr auto vfadd_vv = (1u << 25) | (9u << 20) | (10u << 15) |
                              (1u << 12) | (8u << 7) | 0x57u;
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    c.x.st(1, 2);
    cvm2::detail::exec::vector::set_element(c.v, 9, 0, 32, 0x3F800000u);
    cvm2::detail::exec::vector::set_element(c.v, 9, 1, 32, 0x40000000u);
    cvm2::detail::exec::vector::set_element(c.v, 10, 0, 32, 0x40400000u);
    cvm2::detail::exec::vector::set_element(c.v, 10, 1, 32, 0x40800000u);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, entry);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, (3ull << 9) | (3ull << 13)); // VS=Dirty, FS=Dirty.
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(entry, vsetvli_e32m1);
    m.mem().template store<std::uint32_t>(entry + 4, vfadd_vv);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile enters U mode with vector and floating state enabled");
    cvm2test::check(!m.step() && c.v.csr.vl == 2,
                   "U mode configures the mandatory vector FP SEW and VL");
    cvm2test::check(!m.step() && c.pc == entry + 8 &&
                       cvm2::detail::exec::vector::element(c.v, 8, 0, 32) == 0x40800000u &&
                       cvm2::detail::exec::vector::element(c.v, 8, 1, 32) == 0x40C00000u &&
                       (c.f.fcsr & 0x1Fu) == 0,
                   "U-mode vector f32 addition uses SoftFloat and commits exact results");
}

CVMT_CASE(rva23u64_u_mode_vector_fp_uses_frm_and_reports_fflags) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    constexpr std::uint64_t entry = user_code + 0x80;
    constexpr auto vsetvli_e32m1 = (2u << 23) | (1u << 15) | (7u << 12) | (2u << 7) | 0x57u;
    constexpr auto vfadd_vv = (1u << 25) | (10u << 20) | (9u << 15) |
                              (1u << 12) | (8u << 7) | 0x57u;
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    c.x.st(1, 1);
    c.x.st(9, 2); // RDN.
    cvm2::detail::exec::vector::set_element(c.v, 9, 0, 32, 0x3F800000u); // 1.0
    cvm2::detail::exec::vector::set_element(c.v, 10, 0, 32, 0x33800000u); // 2^-24
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, entry);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, (3ull << 9) | (3ull << 13)); // VS and FS enabled.
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(entry, csr(0x002, 1, 0, 9)); // CSRRW x0,frm,x9
    m.mem().template store<std::uint32_t>(entry + 4, vsetvli_e32m1);
    m.mem().template store<std::uint32_t>(entry + 8, vfadd_vv);
    m.mem().template store<std::uint32_t>(entry + 12, csr(0x001, 2, 11, 0)); // CSRRS x11,fflags,x0
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == entry,
                   "profile enters U mode with vector and floating state enabled");
    cvm2test::check(!m.step() && c.pc == entry + 4 && (c.f.fcsr & 0x60u) == 0x40u,
                   "U mode writes RDN to frm before vector floating-point execution");
    cvm2test::check(!m.step() && c.pc == entry + 8 && c.v.csr.vl == 1,
                   "U mode configures one e32 vector element for the rounding boundary");
    cvm2test::check(!m.step() && c.pc == entry + 12 &&
                       cvm2::detail::exec::vector::element(c.v, 8, 0, 32) == 0x3F800000u &&
                       (c.f.fcsr & 0x1Fu) == 1,
                   "U-mode vector FADD honors frm=RDN and accrues NX at the binary32 midpoint");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == entry + 16 &&
                       c.x.ld(11) == 1,
                   "U mode reads the vector operation's accrued NX through fflags");
}
CVMT_CASE(rva23u64_u_mode_executes_widening_reduction) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    constexpr std::uint64_t entry = user_code + 0x100;
    constexpr auto vsetvli_x2_x1_e8m1 = (1u << 15) | (7u << 12) | (2u << 7) | 0x57u;
    constexpr auto vwredsumu_v8_v10_v9 = (0x30u << 26) | (1u << 25) | (10u << 20) |
                                         (9u << 15) | (8u << 7) | 0x57u;
    c.x.st(1, 2);
    cvm2::detail::exec::vector::set_element(c.v, 9, 0, 16, 10);
    cvm2::detail::exec::vector::set_element(c.v, 10, 0, 8, 1);
    cvm2::detail::exec::vector::set_element(c.v, 10, 1, 8, 2);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, entry);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 3ull << 9); // Enable VS.
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(entry, vsetvli_x2_x1_e8m1);
    m.mem().template store<std::uint32_t>(entry + 4, vwredsumu_v8_v10_v9);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "RVA23U64 profile enters U mode before widening reduction");
    cvm2test::check(!m.step() && c.pc == entry + 4 && c.v.csr.vl == 2,
                   "RVA23U64 profile configures vector state in U mode");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == entry + 8 &&
                       cvm2::detail::exec::vector::element(c.v, 8, 0, 16) == 13,
                   "RVA23U64 profile dispatches vwredsumu.vs in U mode");
}

CVMT_CASE(rva23u64_vs_off_traps_vector_instruction_and_csr_access) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    constexpr auto vadd_vv_x8_x9_x10 = (1u << 25) | (9u << 20) | (10u << 15) |
                                       (8u << 7) | 0x57u;
    constexpr auto csrrs_x5_vlenb = (0xC22u << 20) | (2u << 12) | (5u << 7) | 0x73u;
    constexpr auto vfadd_vv_v8_v9_v10 = (1u << 25) | (10u << 20) | (9u << 15) |
                                        (1u << 12) | (8u << 7) | 0x57u;
    c.v.csr.vtype = 2u << 3; // e32,m1.
    c.v.csr.vl = 2;
    cvm2::detail::exec::vector::set_element(c.v, 9, 0, 32, 0x11u);
    cvm2::detail::exec::vector::set_element(c.v, 9, 1, 32, 0x22u);
    cvm2::detail::exec::vector::set_element(c.v, 10, 0, 32, 0x31u);
    cvm2::detail::exec::vector::set_element(c.v, 10, 1, 32, 0x42u);
    const auto vector_state_before = c.v.reg;
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 3ull << 13); // FS Dirty, VS Off.
    m.mem().template store<std::uint32_t>(user_code, vadd_vv_x8_x9_x10);
    m.mem().template store<std::uint32_t>(user_code + 4, csrrs_x5_vlenb);
    m.mem().template store<std::uint32_t>(user_code + 8, vadd_vv_x8_x9_x10);
    m.mem().template store<std::uint32_t>(user_code + 12, vfadd_vv_v8_v9_v10);

    c.pc = user_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       c.pc == machine_code + 0x100,
                   "vector arithmetic traps while VS is Off");
    std::uint64_t mcause = 0, mepc = 0, mtval = 0;
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(mcause == 2 && mepc == user_code && mtval == vadd_vv_x8_x9_x10,
                   "VS-Off vector instruction records a precise illegal-instruction trap");
    cvm2test::check(c.v.reg == vector_state_before,
                   "VS-Off vector trap preserves the preexisting vector register payload");

    c.pc = user_code + 4;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       c.pc == machine_code + 0x100,
                   "vector CSR access traps while VS is Off");
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(mcause == 2 && mepc == user_code + 4 && mtval == csrrs_x5_vlenb,
                   "VS-Off vector CSR access records a precise illegal-instruction trap");

    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 3ull << 9); // VS Dirty, FS Off.
    c.pc = user_code + 8;
    cvm2test::check(!m.step() && c.pc == user_code + 12 &&
                       cvm2::detail::exec::vector::element(c.v, 8, 0, 32) == 0x42u &&
                       cvm2::detail::exec::vector::element(c.v, 8, 1, 32) == 0x64u,
                   "reenabling VS retains vector operands for a later integer vector operation");

    c.pc = user_code + 12;
    cvm2test::check(!m.step() && c.pc == machine_code + 0x100,
                   "vector floating arithmetic traps while FS is Off");
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(mcause == 2 && mepc == user_code + 12 && mtval == vfadd_vv_v8_v9_v10,
                   "FS-Off vector floating instruction records a precise illegal-instruction trap");
}

CVMT_CASE(rva23u64_u_mode_counters_follow_mcounteren_without_s_mode) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mcounteren, 0);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);

    constexpr auto read_cycle = (0xC00u << 20) | (2u << 12) | (5u << 7) | 0x73u;
    constexpr auto read_time = (0xC01u << 20) | (2u << 12) | (6u << 7) | 0x73u;
    constexpr auto read_instret = (0xC02u << 20) | (2u << 12) | (7u << 7) | 0x73u;
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, read_cycle);
    m.mem().template store<std::uint32_t>(user_code + 4, read_time);
    m.mem().template store<std::uint32_t>(user_code + 8, read_instret);

    c.pc = machine_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile enters U mode before counter permission checks");
    m.step();
    std::uint64_t mcause = 0, mtval = 0;
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(c.csr.level() == cvm2::mode_m && mcause == 2 && mtval == read_cycle,
                   "mcounteren.CY=0 traps U-mode cycle reads with the exact instruction");

    c.csr.write(cvm2::detail::reg::csr_addr::mcounteren, 0b111);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    c.pc = machine_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "MRET resumes U mode after enabling counter access");
    cvm2test::check(!m.step() && c.pc == user_code + 4,
                   "mcounteren.CY=1 permits U-mode cycle reads without S-mode");
    cvm2test::check(!m.step() && c.pc == user_code + 8,
                   "mcounteren.TM=1 permits U-mode time reads without S-mode");
    cvm2test::check(!m.step() && c.pc == user_code + 12,
                   "mcounteren.IR=1 permits U-mode instret reads without S-mode");

    const auto read_hpm = [](unsigned index) {
        return ((0xC00u + index) << 20) | (2u << 12) | (5u << 7) | 0x73u;
    };
    for (unsigned index = 3; index <= 31; ++index)
        m.mem().template store<std::uint32_t>(user_code + 12 + (index - 3) * 4,
                                               read_hpm(index));
    m.step();
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(c.csr.level() == cvm2::mode_m && mcause == 2 &&
                       mtval == read_hpm(3),
                   "mcounteren.HPM3=0 traps U-mode access to the first HPM counter");

    c.csr.write(cvm2::detail::reg::csr_addr::mcounteren, 0xFFFF'FFFFu);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    c.pc = machine_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "MRET resumes U mode after enabling all counter permissions");
    for (unsigned index = 3; index <= 31; ++index) {
        cvm2test::check(!m.step() && c.x.ld(5) == 0,
                       std::format("Zihpm counter {} is U-readable and hardwired to zero", index));
    }

    std::uint64_t mepc = 0;
    constexpr auto read_mcycle = (0xB00u << 20) | (2u << 12) | (5u << 7) | 0x73u;
    constexpr auto write_minstret = (0xB02u << 20) | (1u << 12) | 0x73u;
    constexpr auto read_mcountinhibit = (0x320u << 20) | (2u << 12) | (5u << 7) | 0x73u;
    constexpr auto write_mcountinhibit = (0x320u << 20) | (1u << 12) | 0x73u;
    const auto check_machine_csr_trap = [&](std::uint32_t inst, std::uint64_t site,
                                            const char* message) {
        m.mem().template store<std::uint32_t>(user_code, inst);
        if (c.csr.level() == cvm2::mode_m) {
            c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
            c.pc = machine_code;
            cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                           "MRET enters U mode for machine counter CSR denial");
        } else {
            c.pc = user_code;
        }
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m,
                       "U-mode machine counter CSR access traps to M mode");
        c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
        c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
        c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
        cvm2test::check(mcause == 2 && mepc == site && mtval == inst, message);
    };
    check_machine_csr_trap(read_mcycle, user_code,
                           "U-mode mcycle read traps precisely regardless of mcounteren");
    check_machine_csr_trap(write_minstret, user_code,
                           "U-mode minstret write traps precisely regardless of mcounteren");
    check_machine_csr_trap(read_mcountinhibit, user_code,
                           "U-mode mcountinhibit read traps precisely");
    check_machine_csr_trap(write_mcountinhibit, user_code,
                           "U-mode mcountinhibit write traps precisely");
}

CVMT_CASE(rva23u64_u_mode_mcounteren_denies_each_base_counter_independently) {
    constexpr std::array<const char*, 3> names{"cycle", "time", "instret"};
    for (unsigned index = 0; index < names.size(); ++index) {
        profile_vm m{0x4000};
        auto& c = m.regs();
        m.mem().pmp().set_addr(0, 0x4000 >> 2);
        m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                    cvm2::detail::memory::pmp_file::w |
                                    cvm2::detail::memory::pmp_file::x |
                                    cvm2::detail::memory::pmp_file::a_tor);

        const auto instruction = csr(0xC00u + index, 2, 5, 0); // CSRRS rd, counter, x0
        c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
        c.csr.write(cvm2::detail::reg::csr_addr::mcounteren, 0b111u & ~(1u << index));
        c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
        c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
        m.mem().template store<std::uint32_t>(machine_code, mret);
        m.mem().template store<std::uint32_t>(user_code, instruction);
        c.pc = machine_code;
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code,
                       "MRET enters U mode for an independent base-counter denial case");

        constexpr std::uint64_t instret_before = 0x1234'5678'9ABC'DEF0ull;
        c.ctr.instret = instret_before;
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                           c.pc == machine_code + 0x100,
                       std::format("mcounteren denial traps U-mode {} read", names[index]));
        std::uint64_t mcause = 0, mepc = 0, mtval = 0;
        c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
        c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
        c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
        cvm2test::check(mcause == 2 && mepc == user_code && mtval == instruction,
                       std::format("{} denial records precise illegal-instruction trap state", names[index]));
        cvm2test::check(c.ctr.instret == instret_before,
                       std::format("trapped U-mode {} read does not retire", names[index]));
    }
}

CVMT_CASE(rva23u64_no_s_profile_omits_machine_delegation_csrs) {
    constexpr std::array<std::uint16_t, 2> addresses{
        cvm2::detail::reg::csr_addr::medeleg,
        cvm2::detail::reg::csr_addr::mideleg};
    constexpr std::array<const char*, 2> names{"medeleg", "mideleg"};

    for (std::size_t index = 0; index < addresses.size(); ++index) {
        profile_vm m{0x4000};
        auto& c = m.regs();
        const auto instruction = csr(addresses[index], 2, 5, 0); // CSRRS x5, csr, x0
        c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
        c.x.st(5, 0xA55A'1234'FEDC'9876ull);
        m.mem().template store<std::uint32_t>(machine_code, instruction);
        c.pc = machine_code;

        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                           c.pc == machine_code + 0x100,
                       std::format("M-mode read of absent {} traps to mtvec", names[index]));
        std::uint64_t mcause = 0, mepc = 0, mtval = 0;
        c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
        c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
        c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
        cvm2test::check(mcause == 2 && mepc == machine_code && mtval == instruction,
                       std::format("absent {} read reports precise illegal-instruction state", names[index]));
        cvm2test::check(c.x.ld(5) == 0xA55A'1234'FEDC'9876ull,
                       std::format("absent {} read preserves rd on trap", names[index]));

        const auto write_instruction = csr(addresses[index], 1, 0, 0); // CSRRW x0, csr, x0
        m.mem().template store<std::uint32_t>(machine_code, write_instruction);
        c.pc = machine_code;
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                           c.pc == machine_code + 0x100,
                       std::format("M-mode write to absent {} traps to mtvec", names[index]));
        c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
        c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
        c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
        cvm2test::check(mcause == 2 && mepc == machine_code && mtval == write_instruction,
                       std::format("absent {} write reports precise illegal-instruction state", names[index]));
    }
}

CVMT_CASE(rva23u64_u_mode_hpm_denial_does_not_retire_and_retries_after_enable) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);

    constexpr std::uint32_t read_hpm3_x5 = (0xC03u << 20) | (2u << 12) | (5u << 7) | 0x73u;
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mcounteren, 0);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, read_hpm3_x5);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code,
                   "profile enters U mode before the HPM permission and retirement check");
    const auto instret_before_denied_read = c.ctr.instret;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       c.pc == machine_code + 0x100,
                   "mcounteren.HPM3 denial traps the U-mode HPM read to M mode");
    std::uint64_t mcause = 0, mepc = 0, mtval = 0;
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(mcause == 2 && mepc == user_code && mtval == read_hpm3_x5,
                   "denied HPM3 access records the exact illegal instruction and retry PC");
    cvm2test::check(c.ctr.instret == instret_before_denied_read,
                   "trapped U-mode HPM3 read does not increment instret");

    c.csr.write(cvm2::detail::reg::csr_addr::mcounteren, 1u << 3);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    c.pc = machine_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code &&
                       c.ctr.instret == instret_before_denied_read + 1,
                   "MRET retries the denied HPM3 instruction after enabling its U-mode access");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u &&
                       c.pc == user_code + 4 && c.x.ld(5) == 0 &&
                       c.ctr.instret == instret_before_denied_read + 2,
                   "enabled U-mode HPM3 read returns zero and retires exactly once");
}

CVMT_CASE(rva23u64_u_mode_user_counter_reads_return_exact_values) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);

    constexpr auto read_cycle = (0xC00u << 20) | (2u << 12) | (5u << 7) | 0x73u;
    constexpr auto read_time = (0xC01u << 20) | (2u << 12) | (6u << 7) | 0x73u;
    constexpr auto read_instret = (0xC02u << 20) | (2u << 12) | (7u << 7) | 0x73u;
    constexpr std::uint64_t expected_cycle = 0x1234'5678'9ABC'DEF0ull;
    constexpr std::uint64_t expected_time = 0x0FED'CBA9'8765'4321ull;
    constexpr std::uint64_t expected_instret = 0x7654'3210'FEDC'BA98ull;

    c.csr.write(cvm2::detail::reg::csr_addr::mcounteren, 0b111);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, read_cycle);
    m.mem().template store<std::uint32_t>(user_code + 4, read_time);
    m.mem().template store<std::uint32_t>(user_code + 8, read_instret);
    c.ctr.time_frozen = true;
    c.ctr.time_base = expected_time;
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile enters U mode with CY, TM, and IR enabled");
    c.ctr.cycle = expected_cycle - 1;
    cvm2test::check(!m.step() && c.x.ld(5) == expected_cycle,
                   "U-mode cycle reads the cycle counter after this instruction's cycle tick");
    cvm2test::check(!m.step() && c.x.ld(6) == expected_time,
                   "U-mode time reads the exact frozen platform time base");
    c.ctr.instret = expected_instret;
    cvm2test::check(!m.step() && c.x.ld(7) == expected_instret &&
                       c.ctr.instret == expected_instret + 1,
                   "U-mode instret reads the pre-retirement value and then retires once");
}

CVMT_CASE(rva23u64_u_mode_instret_read_precedes_post_retirement_interrupt) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);

    constexpr std::uint64_t meip = cvm2::detail::reg::irq_bits::meip;
    constexpr std::uint64_t before_read = 0x1234'5678'9ABC'DEF0ull;
    constexpr auto read_instret = (0xC02u << 20) | (2u << 12) | (7u << 7) | 0x73u;
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mie, meip);
    c.csr.write(cvm2::detail::reg::csr_addr::mcounteren, 1u << 2);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 1ull << 7);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, read_instret);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile enters U mode before the counter and interrupt boundary check");
    c.ctr.instret = before_read;
    c.csr.set_pending(meip, true);
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       c.pc == machine_code + 0x100,
                   "U-mode instret read retires before the pending interrupt is delivered");
    std::uint64_t mcause = 0, mepc = 0;
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    cvm2test::check(c.x.ld(7) == before_read && c.ctr.instret == before_read + 1,
                   "instret CSR result is sampled before this instruction's single retirement increment");
    cvm2test::check(mcause == ((1ull << 63) | 11) && mepc == user_code + 4,
                   "post-retirement interrupt resumes after the instret CSR instruction");
}
CVMT_CASE(zicntr_machine_counters_are_writable_and_share_read_only_views) {
    using ctr64_vm = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::zicntr>;
    ctr64_vm m{0x4000};
    auto& c = m.regs();
    constexpr auto csrrw = [](std::uint16_t addr, unsigned rd, unsigned rs1) {
        return (static_cast<std::uint32_t>(addr) << 20) | ((rs1 & 31u) << 15) |
               (1u << 12) | ((rd & 31u) << 7) | 0x73u;
    };
    constexpr auto csrrs = [](std::uint16_t addr, unsigned rd) {
        return (static_cast<std::uint32_t>(addr) << 20) | (2u << 12) |
               ((rd & 31u) << 7) | 0x73u;
    };
    const auto execute = [&](std::uint32_t inst) {
        m.mem().template store<std::uint32_t>(machine_code, inst);
        c.pc = machine_code;
        return m.step();
    };

    constexpr std::uint64_t cycle_value = 0x1234'5678'9ABC'DEF0ull;
    constexpr std::uint64_t retired_value = 0x0FED'CBA9'8765'4321ull;
    c.x.st(8, cycle_value);
    cvm2test::check(!execute(csrrw(0xB00, 0, 8)), "M-mode can write mcycle");
    cvm2test::check(c.ctr.cycle == cycle_value, "mcycle write replaces the underlying cycle count");
    cvm2test::check(!execute(csrrs(0xC00, 5)) && c.x.ld(5) == cycle_value + 1,
                   "cycle is the read-only view of the same mcycle counter");

    c.x.st(8, retired_value);
    cvm2test::check(!execute(csrrw(0xB02, 0, 8)), "M-mode can write minstret");
    cvm2test::check(c.ctr.instret == retired_value,
                   "minstret write takes effect after its own retirement increment");
    cvm2test::check(!execute(csrrs(0xC02, 5)) && c.x.ld(5) == retired_value,
                   "instret is the read-only view of the same minstret counter");

    c.x.st(9, 1u << 2);
    cvm2test::check(!execute(csrrw(0x320, 0, 9)), "IR inhibit can be enabled");
    c.x.st(8, 0x2468u);
    cvm2test::check(!execute(csrrw(0xB02, 0, 8)) && c.ctr.instret == 0x2468u,
                   "minstret writes remain exact while IR inhibits retirement counting");
    c.x.st(9, 0);
    cvm2test::check(!execute(csrrw(0x320, 0, 9)), "IR inhibit can be cleared");

    using ctr32_vm = cvm2::test_vm<isa::rv32i, isa::zicsr, isa::zicntr>;
    ctr32_vm r32{0x4000};
    auto& r = r32.regs();
    const auto execute32 = [&](std::uint16_t addr, std::uint32_t value) {
        r.x.st(8, value);
        r32.mem().template store<std::uint32_t>(machine_code, csrrw(addr, 0, 8));
        r.pc = machine_code;
        return r32.step();
    };
    r.ctr.cycle = 0x1111'2222'3333'4444ull;
    cvm2test::check(!execute32(0xB00, 0xAABB'CCDDu) &&
                       r.ctr.cycle == 0x1111'2222'AABB'CCDDull,
                   "RV32 mcycle writes preserve the unaddressed high half");
    cvm2test::check(!execute32(0xB80, 0x5566'7788u) &&
                       r.ctr.cycle == 0x5566'7788'AABB'CCDEull,
                   "RV32 mcycleh writes replace the high half");
    const auto read32 = [&](std::uint16_t addr) {
        r32.mem().template store<std::uint32_t>(machine_code, csrrs(addr, 5));
        r.pc = machine_code;
        return r32.step();
    };
    cvm2test::check(!read32(0xB80) && r.x.ld(5) == 0x5566'7788u,
                   "RV32 mcycleh reads the high half");
    r.ctr.instret = 0x0102'0304'0506'0708ull;
    cvm2test::check(!execute32(0xB02, 0xA0B0'C0D0u) &&
                       r.ctr.instret == 0x0102'0304'A0B0'C0D0ull,
                   "RV32 minstret writes preserve the unaddressed high half");
    cvm2test::check(!execute32(0xB82, 0x1020'3040u) &&
                       r.ctr.instret == 0x1020'3040'A0B0'C0D0ull,
                   "RV32 minstreth writes replace the high half");
    cvm2test::check(!read32(0xB82) && r.x.ld(5) == 0x1020'3040u,
                   "RV32 minstreth reads the high half");
}

CVMT_CASE(rva23u64_zihpm_minimum_machine_csrs_are_zero) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    c.x.st(8, ~std::uint64_t{0});
    const auto read_csr = [&](std::uint16_t addr) {
        return (static_cast<std::uint32_t>(addr) << 20) | (2u << 12) | (5u << 7) | 0x73u;
    };
    const auto write_csr = [](std::uint16_t addr, unsigned rs1) {
        return (static_cast<std::uint32_t>(addr) << 20) | ((rs1 & 31u) << 15) |
               (1u << 12) | 0x73u; // csrrw x0, csr, rs1
    };
    const auto execute = [&](std::uint32_t inst) {
        m.mem().template store<std::uint32_t>(machine_code, inst);
        c.pc = machine_code;
        return m.step();
    };

    for (unsigned index = 3; index <= 31; ++index) {
        const auto counter = static_cast<std::uint16_t>(0xB00u + index);
        const auto event = static_cast<std::uint16_t>(0x320u + index);
        cvm2test::check(!execute(read_csr(counter)) && c.x.ld(5) == 0,
                       std::format("mhpmcounter{} is implemented as zero", index));
        cvm2test::check(!execute(write_csr(counter, 8)),
                       std::format("mhpmcounter{} ignores writes", index));
        cvm2test::check(!execute(read_csr(counter)) && c.x.ld(5) == 0,
                       std::format("mhpmcounter{} remains zero after a write", index));
        cvm2test::check(!execute(read_csr(event)) && c.x.ld(5) == 0,
                       std::format("mhpmevent{} is implemented as zero", index));
        cvm2test::check(!execute(write_csr(event, 8)),
                       std::format("mhpmevent{} ignores writes", index));
        cvm2test::check(!execute(read_csr(event)) && c.x.ld(5) == 0,
                       std::format("mhpmevent{} remains zero after a write", index));
    }

    using no_hpm_vm = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::zicntr>;
    no_hpm_vm no_hpm{0x4000};
    no_hpm.mem().template store<std::uint32_t>(machine_code, read_csr(0xB03));
    no_hpm.regs().pc = machine_code;
    const auto disabled = no_hpm.step();
    cvm2test::check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
                   "HPM CSRs remain absent when Zihpm is disabled");
}

CVMT_CASE(rva23u64_without_s_mode_cbo_zero_obeys_menvcfg) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    constexpr std::uint32_t cbo_zero_x4 = 0x0040200Fu | (4u << 15);
    constexpr std::uint64_t block = 0x3000;
    for (std::uint64_t offset = 0; offset < 64; ++offset)
        m.mem().template store<std::uint8_t>(block + offset, 0xA5u);

    cvm2test::check(c.csr.write(cvm2::detail::reg::csr_addr::menvcfg, 0),
                   "profile clears menvcfg.CBZE before the U-mode denial check");
    cvm2test::check(c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100),
                   "profile sets the CBO.ZERO trap vector");
    cvm2test::check(c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code),
                   "profile sets U-mode entry for the CBO.ZERO check");
    c.x.st(4, block);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, cbo_zero_x4);
    c.pc = machine_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile enters U mode before testing CBO.ZERO permission");
    m.step();

    std::uint64_t mcause = 0, mtval = 0;
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(c.csr.level() == cvm2::mode_m && mcause == 2 && mtval == cbo_zero_x4,
                   "CBO.ZERO remains illegal in U mode when S mode is not implemented");
    bool block_unchanged = true;
    for (std::uint64_t offset = 0; offset < 64; ++offset)
        block_unchanged &= m.mem().template load<std::uint8_t>(block + offset).value == 0xA5u;
    cvm2test::check(block_unchanged,
                   "trapped U-mode CBO.ZERO leaves the cache block unchanged");

    // The same complete profile must dispatch the mandatory operation in M mode.
    for (std::uint64_t offset = 0; offset < 64; ++offset)
        m.mem().template store<std::uint8_t>(block + offset, 0xA5u);
    m.mem().template store<std::uint32_t>(machine_code + 0x100, cbo_zero_x4);
    c.x.st(4, block);
    cvm2test::check(!m.step() && c.pc == machine_code + 0x104,
                   "profile M mode executes CBO.ZERO through the complete dispatch table");
    bool block_zeroed = true;
    for (std::uint64_t offset = 0; offset < 64; ++offset)
        block_zeroed &= m.mem().template load<std::uint8_t>(block + offset).value == 0;
    cvm2test::check(block_zeroed,
                   "profile M-mode CBO.ZERO clears the configured 64-byte cache block");
}

CVMT_CASE(rva23u64_u_mode_cbo_permissions_follow_menvcfg_without_s_mode) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    constexpr std::uint64_t block = 0x3000;
    for (std::uint64_t offset = 0; offset < 64; ++offset)
        m.mem().template store<std::uint8_t>(block + offset, 0xA5u);
    cvm2test::check(c.csr.write(cvm2::detail::reg::csr_addr::menvcfg, 0),
                   "M mode initially disables all lower-privilege CBO operations");
    c.x.st(5, block);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    constexpr std::array<std::uint32_t, 4> cbo_ops{
        0x0000200Fu, // CBO.INVAL
        0x0010200Fu, // CBO.CLEAN
        0x0020200Fu, // CBO.FLUSH
        0x0040200Fu, // CBO.ZERO
    };
    for (unsigned index = 0; index < cbo_ops.size(); ++index)
        m.mem().template store<std::uint32_t>(user_code + index * 4,
                                               cbo_ops[index] | (5u << 15));

    for (unsigned index = 0; index < cbo_ops.size(); ++index) {
        const std::uint64_t op_pc = user_code + index * 4;
        c.csr.write(cvm2::detail::reg::csr_addr::mepc, op_pc);
        c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
        c.pc = machine_code;
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                       "profile enters U mode for each disabled CBO permission check");
        m.step();
        std::uint64_t mcause = 0, mtval = 0, mepc = 0;
        c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
        c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
        c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
        cvm2test::check(c.csr.level() == cvm2::mode_m &&
                           static_cast<std::uint64_t>(c.pc) == machine_code + 0x100 &&
                           mcause == 2 && mtval == (cbo_ops[index] | (5u << 15)) &&
                           mepc == op_pc,
                       "U-mode CBO traps precisely while its menvcfg permission is disabled");
    }
    bool block_unchanged = true;
    for (std::uint64_t offset = 0; offset < 64; ++offset)
        block_unchanged &= m.mem().template load<std::uint8_t>(block + offset).value == 0xA5u;
    cvm2test::check(block_unchanged,
                   "denied U-mode CBO operations leave the cache block unchanged");

    cvm2test::check(c.csr.write(cvm2::detail::reg::csr_addr::menvcfg,
                               (3ull << 4) | (1ull << 6) | (1ull << 7)),
                   "M mode enables its CBO permissions for U mode");
    c.x.st(5, block + 0x21); // CBO.ZERO accepts any address within the cache block.
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    c.pc = machine_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile re-enters U mode after M enables CBO permissions");
    for (unsigned index = 0; index < cbo_ops.size(); ++index) {
        const std::uint64_t op_pc = user_code + index * 4;
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == op_pc + 4,
                       "menvcfg-enabled U-mode CBO executes without S-mode");
    }
    bool block_zeroed = true;
    for (std::uint64_t offset = 0; offset < 64; ++offset)
        block_zeroed &= m.mem().template load<std::uint8_t>(block + offset).value == 0;
    cvm2test::check(block_zeroed,
                   "U-mode CBO.ZERO with an unaligned address clears the complete configured cache block");

    // The environment grants CBO.ZERO, but PMP denies writes to the block.
    // A failed whole-block permission check must trap precisely and write nothing.
    m.mem().template store<std::uint32_t>(user_code, 0x00000073u); // ECALL returns to M.
    c.pc = user_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m,
                   "U-mode ECALL returns to M before reconfiguring PMP");
    for (std::uint64_t offset = 0; offset < 64; ++offset)
        m.mem().template store<std::uint8_t>(block + offset, 0xA5u);
    m.mem().pmp().set_addr(0, 0x2800 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    m.mem().pmp().set_addr(1, 0x4000 >> 2);
    m.mem().pmp().set_cfg(1, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    c.x.st(5, block + 0x21);
    const std::uint64_t denied_op_pc = user_code + 12;
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, denied_op_pc);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    c.pc = machine_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "PMP-denied CBO.ZERO test enters U mode while environment permission stays enabled");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       c.pc == machine_code + 0x100,
                   "PMP denial of an authorized U-mode CBO.ZERO is delivered to M mode");
    std::uint64_t mcause = 0, mepc = 0, mtval = 0;
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(mcause == 7 && mepc == denied_op_pc && mtval == block + 0x21,
                   "PMP-denied CBO.ZERO reports precise store access fault and operand address");
    bool denied_block_unchanged = true;
    for (std::uint64_t offset = 0; offset < 64; ++offset)
        denied_block_unchanged &= m.mem().template load<std::uint8_t>(block + offset).value == 0xA5u;
    cvm2test::check(denied_block_unchanged,
                   "PMP-denied CBO.ZERO leaves every byte of the cache block unchanged");
}

CVMT_CASE(rva23u64_u_mode_cbo_clean_flush_pmp_write_denial_fault_state) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    constexpr std::uint64_t block = 0x3000;
    constexpr std::uint64_t operand = block + 0x21;
    constexpr std::array<std::uint32_t, 2> cbo_ops{
        0x0010200Fu | (5u << 15), // CBO.CLEAN x5
        0x0020200Fu | (5u << 15), // CBO.FLUSH x5
    };
    m.mem().pmp().set_addr(0, 0x2800 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    m.mem().pmp().set_addr(1, 0x4000 >> 2);
    m.mem().pmp().set_cfg(1, cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    cvm2test::check(c.csr.write(cvm2::detail::reg::csr_addr::menvcfg, 1ull << 6),
                   "profile enables U-mode CBO.CLEAN and CBO.FLUSH while PMP denies reads and writes to the block");
    c.x.st(5, operand);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    for (unsigned index = 0; index < cbo_ops.size(); ++index)
        m.mem().template store<std::uint32_t>(user_code + index * 4, cbo_ops[index]);

    for (unsigned index = 0; index < cbo_ops.size(); ++index) {
        const std::uint64_t op_pc = user_code + index * 4;
        c.csr.write(cvm2::detail::reg::csr_addr::mepc, op_pc);
        c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
        c.pc = machine_code;
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == op_pc,
                       "MRET enters U mode at the PMP-denied CBO instruction");
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                           c.pc == machine_code + 0x100,
                       "PMP-denied authorized U-mode CBO.CLEAN/FLUSH traps to M mode");
        std::uint64_t mcause = 0, mepc = 0, mtval = 0;
        c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
        c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
        c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
        cvm2test::check(mcause == 7 && mepc == op_pc && mtval == operand,
                       "CBO.CLEAN/FLUSH PMP denial reports store access fault and exact operand address");
    }
}
CVMT_CASE(rva23u64_mprv_data_access_and_mret_clear) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    constexpr std::uint64_t tagged_data = 0xFE00'0000'0000'3000ull;
    constexpr std::uint64_t expected = 0xA55A'1234'FEDC'9876ull;
    cvm2test::check(c.upm.set_pmlen(7), "profile selects PMLEN=7 for MPRV data access");
    c.x.st(4, tagged_data);
    m.mem().template store<std::uint64_t>(0x3000, expected);
    m.mem().template store<std::uint32_t>(machine_code,
        load_x(5, 4, 3)); // LD x5, 0(x4), fetched in M while data uses U.
    m.mem().template store<std::uint32_t>(machine_code + 4, mret);
    m.mem().template store<std::uint32_t>(user_code, 0x00000073u); // ECALL
    m.mem().template store<std::uint32_t>(machine_code + 0x100, csr(0x300, 2, 6, 0));
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    cvm2test::check(c.csr.write(cvm2::detail::reg::csr_addr::mstatus,
                               cvm2::detail::reg::status_bits::mprv),
                   "profile enables MPRV with MPP=U");
    cvm2test::check(c.csr.mprv() && c.csr.data_level() == cvm2::mode_u,
                   "profile MPRV selects U for data access while current mode is M");
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m,
                   "MPRV LD executes in M mode using U-mode data permissions");
    cvm2test::check(c.x.ld(5) == expected,
                   "MPRV masks the tagged data pointer to the U-mode address");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code &&
                       !c.csr.mprv(),
                   "MRET returns to U mode and clears MPRV");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       c.pc == machine_code + 0x100,
                   "U-mode ECALL enters the M-mode handler after MRET");
    cvm2test::check(!m.step() && c.x.ld(6) == c.csr.mstatus(),
                   "M-mode handler reads status after the profile privilege transition");
    cvm2test::check((c.x.ld(6) & (1ull << 17)) == 0 &&
                       ((c.x.ld(6) >> 11) & 3u) == 0,
                   "trap after MRET observes MPRV clear and MPP recording U mode");
}

CVMT_CASE(rva23u64_mprv_supm_misaligned_load_store) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);

    constexpr std::uint64_t tagged_data = 0xFE00'0000'0000'3001ull;
    constexpr std::uint64_t initial = 0x1122334455667788ull;
    constexpr std::uint64_t replacement = 0xA1B2C3D4E5F60718ull;
    cvm2test::check(c.upm.set_pmlen(7), "profile selects PMLEN=7 for tagged misaligned access");
    c.x.st(4, tagged_data);
    c.x.st(6, replacement);
    m.mem().template store<std::uint64_t>(0x3001, initial);
    m.mem().template store<std::uint32_t>(machine_code, load_x(5, 4, 3));
    m.mem().template store<std::uint32_t>(machine_code + 4, store_x(6, 4, 3));
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus,
                cvm2::detail::reg::status_bits::mprv);
    c.pc = machine_code;

    cvm2test::check(c.csr.mprv() && c.csr.data_level() == cvm2::mode_u,
                   "MPRV selects U-mode permissions for misaligned tagged data access");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m && c.x.ld(5) == initial,
                   "profile LD masks the tagged pointer before a misaligned U-mode read");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       m.mem().template load<std::uint64_t>(0x3001).value == replacement,
                   "profile SD masks the tagged pointer before a misaligned U-mode write");
}

CVMT_CASE(rva23u64_supm_does_not_mask_instruction_fetch) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    constexpr std::uint64_t tagged_pc = 0xFE00'0000'0000'2000ull;
    cvm2test::check(c.upm.set_pmlen(7), "profile enables Supm pointer masking for fetch-boundary check");
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, addi_x3_5);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, tagged_pc);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == tagged_pc,
                   "MRET retains the tagged U-mode instruction address");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       c.pc == machine_code + 0x100,
                   "Supm does not mask a tagged U-mode instruction fetch to low RAM");
    std::uint64_t mcause = 0, mepc = 0, mtval = 0;
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(mcause == 1 && mepc == tagged_pc && mtval == tagged_pc,
                   "tagged instruction fetch reports a precise instruction access fault");
    cvm2test::check(c.x.ld(3) == 0,
                   "tagged instruction fetch does not execute the untagged low-address instruction");
}

CVMT_CASE(rva23u64_u_mode_cbo_clean_flush_follow_cbcfe) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    constexpr std::uint64_t block = 0x3000;
    constexpr std::array<std::uint32_t, 2> cbo_ops{
        0x0010200Fu | (5u << 15), // CBO.CLEAN x5
        0x0020200Fu | (5u << 15), // CBO.FLUSH x5
    };
    for (unsigned index = 0; index < cbo_ops.size(); ++index)
        m.mem().template store<std::uint32_t>(user_code + index * 4, cbo_ops[index]);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    c.x.st(5, block);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);

    cvm2test::check(c.csr.write(cvm2::detail::reg::csr_addr::menvcfg, 1ull << 4),
                   "CBIE=01 alone enables CBO.INVAL but keeps CBO.CLEAN/FLUSH disabled");
    for (unsigned index = 0; index < cbo_ops.size(); ++index) {
        const std::uint64_t op_pc = user_code + index * 4;
        c.csr.write(cvm2::detail::reg::csr_addr::mepc, op_pc);
        c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
        c.pc = machine_code;
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                       "profile enters U mode with CBCFE disabled");
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                           c.pc == machine_code + 0x100,
                       "U-mode CBO.CLEAN/FLUSH traps when CBCFE is disabled");
        std::uint64_t mcause = 0, mepc = 0, mtval = 0;
        c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
        c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
        c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
        cvm2test::check(mcause == 2 && mepc == op_pc && mtval == cbo_ops[index],
                       "CBCFE-disabled CBO trap reports the exact instruction and PC");
    }

    cvm2test::check(c.csr.write(cvm2::detail::reg::csr_addr::menvcfg,
                               (1ull << 4) | (1ull << 6)),
                   "M mode enables CBCFE independently while CBIE remains 01");
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    c.pc = machine_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "profile enters U mode after enabling CBCFE");
    for (unsigned index = 0; index < cbo_ops.size(); ++index) {
        const std::uint64_t op_pc = user_code + index * 4;
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == op_pc + 4,
                       "U-mode CBO.CLEAN/FLUSH retires when CBCFE is enabled");
    }
}

CVMT_CASE(rva23u64_u_mode_cbo_inval_cbie_warl) {
    constexpr std::uint32_t cbo_inval_x5 = 0x0000200Fu | (5u << 15);
    constexpr std::uint64_t block = 0x3000;
    {
        profile_vm m{0x4000};
        auto& c = m.regs();
        m.mem().pmp().set_addr(0, 0x4000 >> 2);
        m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                    cvm2::detail::memory::pmp_file::w |
                                    cvm2::detail::memory::pmp_file::x |
                                    cvm2::detail::memory::pmp_file::a_tor);
        cvm2test::check(c.csr.write(cvm2::detail::reg::csr_addr::menvcfg, 1ull << 4),
                       "profile enables U-mode CBO.INVAL through CBIE=01");
        c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
        c.x.st(5, block);
        m.mem().template store<std::uint32_t>(machine_code, mret);
        m.mem().template store<std::uint32_t>(user_code, cbo_inval_x5);
        c.pc = machine_code;
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                       "profile enters U mode for CBIE=01 validation");
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code + 4,
                       "CBIE=01 maps U-mode CBO.INVAL to an executable flush hint");
    }
    {
        profile_vm m{0x4000};
        auto& c = m.regs();
        m.mem().pmp().set_addr(0, 0x4000 >> 2);
        m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                    cvm2::detail::memory::pmp_file::w |
                                    cvm2::detail::memory::pmp_file::x |
                                    cvm2::detail::memory::pmp_file::a_tor);
        cvm2test::check(c.csr.write(cvm2::detail::reg::csr_addr::menvcfg, 2ull << 4),
                       "profile accepts the reserved CBIE write for WARL normalization");
        std::uint64_t menvcfg = ~std::uint64_t{0};
        cvm2test::check(c.csr.read(cvm2::detail::reg::csr_addr::menvcfg, menvcfg) &&
                           (menvcfg & (3ull << 4)) == 0,
                       "reserved CBIE=10 reads back as disabled CBIE=00");
        c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
        c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
        m.mem().template store<std::uint32_t>(machine_code, mret);
        m.mem().template store<std::uint32_t>(user_code, cbo_inval_x5);
        c.pc = machine_code;
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                       "profile enters U mode after reserved CBIE normalization");
        cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                           c.pc == machine_code + 0x100,
                       "disabled CBO.INVAL traps in U mode after CBIE WARL normalization");
        std::uint64_t mcause = 0, mepc = 0, mtval = 0;
        c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
        c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
        c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
        cvm2test::check(mcause == 2 && mepc == user_code && mtval == cbo_inval_x5,
                       "disabled CBO.INVAL reports a precise illegal-instruction trap");
    }
}

CVMT_CASE(rva23u64_u_mode_cbo_inval_pmp_denial_fault_and_retry) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    constexpr std::uint64_t block = 0x3000;
    constexpr std::uint64_t operand = block + 0x21;
    constexpr std::uint32_t cbo_inval_x5 = 0x0000200Fu | (5u << 15);
    constexpr std::uint32_t addi_x3_5 = 0x00500193u;
    for (std::uint64_t offset = 0; offset < 64; ++offset)
        m.mem().template store<std::uint8_t>(block + offset, 0xA5u);

    // Keep MRET, U-mode code, and the trap vector executable; deny R/W only
    // for the cache block containing the CBO.INVAL operand.
    m.mem().pmp().set_addr(0, 0x2800 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    m.mem().pmp().set_addr(1, 0x4000 >> 2);
    m.mem().pmp().set_cfg(1, cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    cvm2test::check(c.csr.write(cvm2::detail::reg::csr_addr::menvcfg, 1ull << 4),
                   "profile enables CBO.INVAL through CBIE=01 for PMP fault coverage");
    c.x.st(5, operand);
    c.csr.write(cvm2::detail::reg::csr_addr::mtvec, machine_code + 0x100);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, cbo_inval_x5);
    m.mem().template store<std::uint32_t>(user_code + 4, addi_x3_5);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code,
                   "MRET enters U mode at the enabled CBO.INVAL instruction");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_m &&
                       c.pc == machine_code + 0x100,
                   "PMP-denied U-mode CBO.INVAL traps to the M-mode handler");
    std::uint64_t mcause = 0, mepc = 0, mtval = 0;
    c.csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    c.csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    c.csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    cvm2test::check(mcause == 7 && mepc == user_code && mtval == operand,
                   "PMP-denied CBO.INVAL reports store access fault and exact operand address");
    bool unchanged_after_fault = true;
    for (std::uint64_t offset = 0; offset < 64; ++offset)
        unchanged_after_fault &= m.mem().template load<std::uint8_t>(block + offset).value == 0xA5u;
    cvm2test::check(unchanged_after_fault,
                   "faulting CBO.INVAL leaves the complete cache block unchanged");

    m.mem().pmp().set_cfg(1, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    c.pc = machine_code;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code,
                   "MRET retries CBO.INVAL after PMP grants read access to its block");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code + 4,
                   "permitted U-mode CBO.INVAL retires and advances PC exactly once");
    bool unchanged_after_retry = true;
    for (std::uint64_t offset = 0; offset < 64; ++offset)
        unchanged_after_retry &= m.mem().template load<std::uint8_t>(block + offset).value == 0xA5u;
    cvm2test::check(unchanged_after_retry,
                   "successful CBO.INVAL hint also preserves cache-block data");
    cvm2test::check(!m.step() && c.x.ld(3) == 5 && c.pc == user_code + 8,
                   "U-mode execution continues after the retired CBO.INVAL hint");
}
CVMT_CASE(rva23u64_u_mode_zicclsm_misaligned_ld_sd) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);

    constexpr std::uint64_t data = 0x3001;
    constexpr std::uint64_t initial = 0x1122334455667788ull;
    constexpr std::uint64_t replacement = 0xA1B2C3D4E5F60718ull;
    c.x.st(4, data);
    c.x.st(6, replacement);
    m.mem().template store<std::uint64_t>(data, initial);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, load_x(5, 4, 3)); // LD x5, 0(x4)
    m.mem().template store<std::uint32_t>(user_code + 4, store_x(6, 4, 3)); // SD x6, 0(x4)
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0); // MRET to U mode
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code,
                   "profile enters U mode with PMP allowing ordinary RAM");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u &&
                       c.pc == user_code + 4 && c.x.ld(5) == initial,
                   "U-mode Zicclsm completes a misaligned LD from PMP-allowed RAM");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code + 8 &&
                       m.mem().template load<std::uint64_t>(data).value == replacement,
                   "U-mode Zicclsm completes a misaligned SD to PMP-allowed RAM");
}

CVMT_CASE(rva23u64_u_mode_supm_zicclsm_tagged_misaligned_ld_sd) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);

    constexpr std::uint64_t data = 0x3001;
    constexpr std::uint64_t tagged_data = 0xFE00'0000'0000'3001ull;
    constexpr std::uint64_t initial = 0x1122334455667788ull;
    constexpr std::uint64_t replacement = 0xA1B2C3D4E5F60718ull;
    cvm2test::check(c.upm.set_pmlen(7),
                   "profile enables Supm for U-mode misaligned Zicclsm accesses");
    c.x.st(4, tagged_data);
    c.x.st(6, replacement);
    m.mem().template store<std::uint64_t>(data, initial);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, load_x(5, 4, 3)); // LD x5, 0(x4)
    m.mem().template store<std::uint32_t>(user_code + 4, store_x(6, 4, 3)); // SD x6, 0(x4)
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code,
                   "profile enters U mode with a tagged misaligned data pointer");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u &&
                       c.pc == user_code + 4 && c.x.ld(5) == initial,
                   "U-mode Zicclsm LD masks Supm tags before reading misaligned RAM");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code + 8 &&
                       m.mem().template load<std::uint64_t>(data).value == replacement,
                   "U-mode Zicclsm SD masks Supm tags before writing misaligned RAM");
}

CVMT_CASE(rva23u64_u_mode_supm_masks_cbo_zero_pointer) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);

    constexpr std::uint64_t block = 0x3000;
    constexpr std::uint64_t tagged_block = 0xFE00'0000'0000'3000ull;
    constexpr std::uint32_t cbo_zero_x5 = 0x0040200Fu | (5u << 15);
    for (std::uint64_t offset = 0; offset < 64; ++offset)
        m.mem().template store<std::uint8_t>(block + offset, 0xA5u);

    cvm2test::check(c.upm.set_pmlen(7), "profile enables Supm pointer masking for CBO.ZERO");
    cvm2test::check(c.csr.write(cvm2::detail::reg::csr_addr::menvcfg, 1ull << 7),
                   "profile grants U-mode CBO.ZERO permission");
    c.x.st(5, tagged_block);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, cbo_zero_x5);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code,
                   "profile enters U mode with tagged CBO.ZERO operand");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code + 4,
                   "Supm-masked U-mode CBO.ZERO retires against the low address");
    bool block_zeroed = true;
    for (std::uint64_t offset = 0; offset < 64; ++offset)
        block_zeroed &= m.mem().template load<std::uint8_t>(block + offset).value == 0;
    cvm2test::check(block_zeroed,
                   "Supm-masked CBO.ZERO clears the complete low-address cache block");
}

CVMT_CASE(rva23u64_u_mode_supm_masks_vector_load_store_pointers) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);

    constexpr std::uint64_t source = 0x2800;
    constexpr std::uint64_t destination = 0x2900;
    constexpr std::uint64_t tagged_source = 0xFE00'0000'0000'2800ull;
    constexpr std::uint64_t tagged_destination = 0xFE00'0000'0000'2900ull;
    constexpr auto vsetvli_x2_x1_e8m1 = (1u << 15) | (7u << 12) | (2u << 7) | 0x57u;
    constexpr auto vle8_v8_x4 = (1u << 25) | (4u << 15) | (8u << 7) | 0x07u;
    constexpr auto vse8_v8_x5 = (1u << 25) | (5u << 15) | (8u << 7) | 0x27u;

    m.mem().template store<std::uint8_t>(source, 0xA5);
    m.mem().template store<std::uint8_t>(source + 1, 0x5A);
    m.mem().template store<std::uint8_t>(destination, 0xCC);
    m.mem().template store<std::uint8_t>(destination + 1, 0xCC);
    c.x.st(1, 2);
    c.x.st(4, tagged_source);
    c.x.st(5, tagged_destination);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 3ull << 9); // Enable VS.
    cvm2test::check(c.upm.set_pmlen(7),
                   "profile enables Supm pointer masking before U-mode vector memory access");
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, vsetvli_x2_x1_e8m1);
    m.mem().template store<std::uint32_t>(user_code + 4, vle8_v8_x4);
    m.mem().template store<std::uint32_t>(user_code + 8, vse8_v8_x5);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u,
                   "complete profile enters U mode with VS enabled and tagged vector pointers");
    cvm2test::check(!m.step() && c.v.csr.vl == 2,
                   "U mode configures the vector length for the tagged memory transfer");
    cvm2test::check(!m.step() && c.pc == user_code + 8 &&
                       cvm2::detail::exec::vector::element(c.v, 8, 0, 8) == 0xA5 &&
                       cvm2::detail::exec::vector::element(c.v, 8, 1, 8) == 0x5A,
                   "U-mode VLE8 applies Supm to its tagged scalar base pointer");
    cvm2test::check(!m.step() && c.pc == user_code + 12 &&
                       m.mem().template load<std::uint8_t>(destination).value == 0xA5 &&
                       m.mem().template load<std::uint8_t>(destination + 1).value == 0x5A,
                   "U-mode VSE8 applies Supm to its tagged scalar base pointer");
}

CVMT_CASE(rva23u64_u_mode_zba_sh1add_executes_and_retires) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);

    constexpr std::uint32_t sh1add_x12_x10_x11 =
        (0x10u << 25) | (11u << 20) | (10u << 15) | (2u << 12) | (12u << 7) | 0x33u;
    c.x.st(10, 3);
    c.x.st(11, 4);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 0);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, sh1add_x12_x10_x11);
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code,
                   "profile MRET enters U mode before the Zba runtime smoke");
    cvm2test::check(!m.step() && c.pc == user_code + 4 && c.x.ld(12) == 10,
                   "U-mode Zba SH1ADD computes (3 << 1) + 4 and retires normally");
}

CVMT_CASE(rva23u64_u_mode_executes_scalar_extensions_in_one_path) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);

    constexpr std::uint32_t cpopw_x12_x10 =
        (0x30u << 25) | (0x602u << 20) | (10u << 15) | (1u << 12) | (12u << 7) | 0x1Bu;
    constexpr std::uint32_t bseti_x13_x10_5 =
        (0x285u << 20) | (10u << 15) | (1u << 12) | (13u << 7) | 0x13u;
    constexpr std::uint16_t c_not_x13 = 0x9C75u | (13u << 7);
    c.x.st(10, 0x15);
    c.x.st(11, 0);
    c.csr.write(cvm2::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm2::detail::reg::csr_addr::mstatus, 3ull << 13); // Enable FS.
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, cpopw_x12_x10);
    m.mem().template store<std::uint32_t>(user_code + 4, bseti_x13_x10_5);
    m.mem().template store<std::uint32_t>(user_code + 8, czero(5, 14, 10, 11));
    m.mem().template store<std::uint16_t>(user_code + 12, c_not_x13);
    m.mem().template store<std::uint32_t>(user_code + 14, fp_r(16, 0, 17, 1, 0x78)); // FLI.S f16, selector 17 (1.25)
    c.pc = machine_code;

    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code,
                   "profile MRET enters U mode with FS enabled for scalar extension coverage");
    const std::uint64_t retired_before_extensions = c.ctr.instret;
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code + 4 &&
                       c.x.ld(12) == 3 &&
                       c.ctr.instret == retired_before_extensions + 1,
                   "U-mode Zbb CPOPW computes and retires on the shared instruction path");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code + 8 &&
                       c.x.ld(13) == 0x35 &&
                       c.ctr.instret == retired_before_extensions + 2,
                   "U-mode Zbs BSETI computes and retires on the shared instruction path");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code + 12 &&
                       c.x.ld(14) == 0 &&
                       c.ctr.instret == retired_before_extensions + 3,
                   "U-mode Zicond CZERO.EQZ computes and retires on the shared instruction path");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code + 14 &&
                       c.x.ld(13) == ~std::uint64_t{0x35} &&
                       c.ctr.instret == retired_before_extensions + 4,
                   "U-mode 16-bit Zcb C.NOT computes and retires with compressed fetch enabled");
    cvm2test::check(!m.step() && c.csr.level() == cvm2::mode_u && c.pc == user_code + 18 &&
                       c.f.ld(16) == 0xFFFFFFFF3FA00000ull &&
                       c.ctr.instret == retired_before_extensions + 5,
                   "U-mode Zfa FLI.S loads selector 17 (1.25) and retires after the compressed instruction");
}
int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
