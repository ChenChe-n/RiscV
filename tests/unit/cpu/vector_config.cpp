// Focused RVV vsetvli / vsetivli / vsetvl configuration tests.
// Compile: g++ -std=c++23 -Wall -Wextra -Werror -I include tests/unit/vector_config.cpp -o vector_config.exe

#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <variant>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    namespace isa = cvm2::isa;

    using vm64 = cvm2::test_vm<isa::rv64i, isa::v>;
    using vm32 = cvm2::test_vm<isa::rv32i, isa::v>;
    using vm_no_v = cvm2::test_vm<isa::rv64i>;

    constexpr std::uint64_t code = 0x1000;

    constexpr std::uint32_t vsetvli(unsigned rd, unsigned rs1, unsigned vtype) {
        return ((vtype & 0x7FFu) << 20) | ((rs1 & 31u) << 15) | (7u << 12) |
               ((rd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t vsetivli(unsigned rd, unsigned avl, unsigned vtype) {
        return (3u << 30) | ((vtype & 0x3FFu) << 20) | ((avl & 31u) << 15) |
               (7u << 12) | ((rd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t vsetvl(unsigned rd, unsigned rs1, unsigned rs2) {
        return (0x40u << 25) | ((rs2 & 31u) << 20) | ((rs1 & 31u) << 15) |
               (7u << 12) | ((rd & 31u) << 7) | 0x57u;
    }

    template <class VM>
    auto execute(VM& m, std::uint32_t inst) {
        m.mem().template store<std::uint32_t>(code, inst);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        return m.step();
    }
}

CVMT_CASE(vsetvli_avl_and_rd_rules) {
    vm64 m{0x4000};
    m.regs().x.st(1, 15);
    check(!execute(m, vsetvli(5, 1, 0)), "vsetvli executes with AVL=VLMAX-1");
    check(m.regs().v.csr.vl == 15 && m.regs().x.ld(5) == 15,
          "AVL below VLMAX is preserved");

    m.regs().x.st(1, 16);
    m.regs().v.csr.vstart = 9;
    check(!execute(m, vsetvli(5, 1, 0)), "vsetvli executes");
    check(m.regs().v.csr.vl == 16 && m.regs().x.ld(5) == 16,
          "AVL equal to VLMAX produces VLMAX and writes rd");
    check(m.regs().v.csr.vstart == 0, "vsetvli resets vstart");

    // vtypei[10] is reserved and must reach vsetvli, which sets vill.
    check(!execute(m, vsetvli(5, 1, 0x400)),
          "vsetvli dispatches when reserved vtypei bit 10 is set");
    check(m.regs().v.csr.vtype == (std::uint64_t{1} << 63) &&
              m.regs().v.csr.vl == 0 && m.regs().x.ld(5) == 0,
          "reserved vtypei bit 10 sets vill and clears vl");

    m.regs().x.st(1, 17);
    check(!execute(m, vsetvli(5, 1, 0)), "vsetvli accepts AVL just above VLMAX");
    check(m.regs().v.csr.vl == 16 && m.regs().x.ld(5) == 16,
          "AVL above VLMAX is capped at VLMAX");

    m.regs().x.st(1, 0);
    check(!execute(m, vsetvli(5, 1, 0)), "vsetvli accepts zero AVL");
    check(m.regs().v.csr.vl == 0 && m.regs().x.ld(5) == 0, "zero AVL gives zero vl");

    m.regs().x.st(1, 0xFFFF'FFFF'FFFF'FFFFull);
    check(!execute(m, vsetvli(5, 1, 0)), "vsetvli accepts maximal unsigned AVL");
    check(m.regs().v.csr.vl == 16, "maximal AVL caps at VLMAX");

    m.regs().v.csr.vstart = 4;
    check(!execute(m, vsetvli(0, 1, 0)), "vsetvli with rd=x0 executes");
    check(m.regs().v.csr.vl == 16 && m.regs().x.ld(0) == 0,
          "rd=x0 suppresses the integer-register write");
    check(m.regs().v.csr.vstart == 0, "rd=x0 form still resets vstart");

    // rs1=x0, rd!=x0 means an effectively unbounded AVL.
    check(!execute(m, vsetvli(6, 0, 0x18)), "vsetvli rs1=x0 form executes");
    check(m.regs().v.csr.vl == 2 && m.regs().x.ld(6) == 2,
          "rs1=x0 and rd!=x0 selects VLMAX for e64,m1");

    // rs1=rd=x0 is valid when the new vtype keeps the same VLMAX.
    check(!execute(m, vsetvli(6, 0, 0)), "vsetvli restores e8,m1 VLMAX");
    m.regs().v.csr.vl = 7;
    check(!execute(m, vsetvli(0, 0, (1u << 3) | 1u)),
          "vsetvli rs1=rd=x0 changes type without changing VLMAX");
    check(m.regs().v.csr.vtype == ((1u << 3) | 1u) && m.regs().v.csr.vl == 7,
          "rs1=rd=x0 reuses old vl when VLMAX is unchanged");
}

CVMT_CASE(vsetvli_rd_rs1_x0_rejects_vlmax_changes) {
    vm64 m{0x4000};
    m.regs().x.st(1, 16);
    check(!execute(m, vsetvli(5, 1, 0)), "vsetvli establishes old vl at VLMAX");
    check(m.regs().v.csr.vl == 16, "initial vsetvli sets vl to 16");

    // rd=rs1=x0 is reserved when changing the SEW/LMUL ratio changes VLMAX.
    const auto old_type = m.regs().v.csr.vtype;
    const auto old_vl = m.regs().v.csr.vl;
    m.regs().v.csr.vstart = 6;
    const auto shrink = execute(m, vsetvli(0, 0, 7)); // e8,mf2 => VLMAX=8
    check(shrink && std::holds_alternative<cvm2::illegal_instruction>(*shrink),
          "vsetvli rd=x0,rs1=x0 traps when VLMAX would shrink");
    check(m.regs().v.csr.vtype == old_type && m.regs().v.csr.vl == old_vl &&
              m.regs().v.csr.vstart == 6,
          "reserved vsetvli leaves vector CSRs unchanged");

    const auto grow = execute(m, vsetvli(0, 0, 1u)); // e8,m2 => VLMAX=32
    check(grow && std::holds_alternative<cvm2::illegal_instruction>(*grow),
          "vsetvli rd=x0,rs1=x0 traps when VLMAX would grow");
    check(m.regs().v.csr.vtype == old_type && m.regs().v.csr.vl == old_vl &&
              m.regs().v.csr.vstart == 6,
          "reserved VLMAX growth leaves vector CSRs unchanged");

    // vsetvl has the same reserved rd/rs1 combination.
    m.regs().x.st(2, 7); // e8,mf2 => changed VLMAX
    const auto vsetvl_shrink = execute(m, vsetvl(0, 0, 2));
    check(vsetvl_shrink && std::holds_alternative<cvm2::illegal_instruction>(*vsetvl_shrink),
          "vsetvl rd=x0,rs1=x0 traps when VLMAX would shrink");
    check(m.regs().v.csr.vtype == old_type && m.regs().v.csr.vl == old_vl &&
              m.regs().v.csr.vstart == 6,
          "reserved vsetvl leaves vector CSRs unchanged");
}

CVMT_CASE(vset_x0_x0_is_reserved_when_old_vtype_is_vill) {
    vm64 m{0x4000};
    m.regs().x.st(1, 8);
    check(!execute(m, vsetvli(5, 1, 1u << 8)), "vsetvli establishes vill for reserved-form check");
    check(m.regs().v.csr.vtype == (std::uint64_t{1} << 63), "invalid type sets vill");
    m.regs().v.csr.vstart = 4;
    m.regs().x.st(2, 0); // Valid e8,m1 requested type.
    const auto by_vsetvli = execute(m, vsetvli(0, 0, 0));
    check(by_vsetvli && std::holds_alternative<cvm2::illegal_instruction>(*by_vsetvli),
          "vsetvli rd=x0,rs1=x0 traps when old vtype has vill");
    check(m.regs().v.csr.vtype == (std::uint64_t{1} << 63) &&
              m.regs().v.csr.vl == 0 && m.regs().v.csr.vstart == 4,
          "reserved vsetvli preserves vill state and vstart");

    const auto by_vsetvl = execute(m, vsetvl(0, 0, 2));
    check(by_vsetvl && std::holds_alternative<cvm2::illegal_instruction>(*by_vsetvl),
          "vsetvl rd=x0,rs1=x0 traps when old vtype has vill");
    check(m.regs().v.csr.vtype == (std::uint64_t{1} << 63) &&
              m.regs().v.csr.vl == 0 && m.regs().v.csr.vstart == 4,
          "reserved vsetvl preserves vill state and vstart");
}

CVMT_CASE(vsetivli_and_vlmax) {
    vm64 m{0x4000};
    m.regs().v.csr.vstart = 3;
    check(!execute(m, vsetivli(4, 0, 0)), "vsetivli with immediate zero executes");
    check(m.regs().v.csr.vl == 0 && m.regs().x.ld(4) == 0,
          "vsetivli immediate zero is AVL zero");
    check(m.regs().v.csr.vstart == 0, "vsetivli resets vstart");

    check(!execute(m, vsetivli(4, 15, 0)), "vsetivli executes with AVL=VLMAX-1");
    check(m.regs().v.csr.vl == 15 && m.regs().x.ld(4) == 15,
          "vsetivli preserves AVL below VLMAX");
    check(!execute(m, vsetivli(4, 16, 0)), "vsetivli executes with AVL=VLMAX");
    check(m.regs().v.csr.vl == 16 && m.regs().x.ld(4) == 16,
          "vsetivli preserves AVL equal to VLMAX");
    check(!execute(m, vsetivli(4, 17, 0)), "vsetivli executes with AVL=VLMAX+1");
    check(m.regs().v.csr.vl == 16 && m.regs().x.ld(4) == 16,
          "vsetivli caps AVL just above VLMAX");
    check(!execute(m, vsetivli(4, 31, 0)), "vsetivli max immediate executes");
    check(m.regs().v.csr.vl == 16 && m.regs().x.ld(4) == 16,
          "e8,m1 VLMAX is 16 and AVL is capped");
    check(!execute(m, vsetivli(4, 31, 0x18)), "vsetivli e64,m1 executes");
    check(m.regs().v.csr.vl == 2, "e64,m1 VLMAX is 2");
    check(!execute(m, vsetivli(4, 31, 5)), "vsetivli e8,mf8 executes");
    check(m.regs().v.csr.vl == 2, "e8,mf8 VLMAX is 2");
}

CVMT_CASE(vset_instruction_avl_upper_boundaries_and_immediate_vill) {
    vm64 m{0x4000};
    constexpr std::uint64_t vlmax = 16; // VLEN=128, e8,m1

    // For VLMAX < AVL < 2*VLMAX, implementations may choose any vl in
    // [ceil(AVL/2), VLMAX]. At and above 2*VLMAX, vl must equal VLMAX.
    // Check all register-AVL encodings at the transition and both immediate
    // endpoints that fit the 5-bit vsetivli AVL field.
    for (const auto avl : {17u, 31u, 32u}) {
        m.regs().x.st(1, avl);
        check(!execute(m, vsetvli(5, 1, 0)), "vsetvli executes at AVL upper boundary");
        const auto vsetvli_vl = m.regs().v.csr.vl;
        const auto minimum = avl < 2 * vlmax ? (avl + 1) / 2 : vlmax;
        check(vsetvli_vl >= minimum && vsetvli_vl <= vlmax,
              "vsetvli vl obeys the AVL/VLMAX constraints");
        if (avl >= 2 * vlmax)
            check(vsetvli_vl == vlmax, "vsetvli sets VLMAX when AVL is at least twice VLMAX");

        m.regs().x.st(2, avl);
        m.regs().x.st(3, 0); // e8,m1
        check(!execute(m, vsetvl(5, 2, 3)), "vsetvl executes at AVL upper boundary");
        const auto vsetvl_vl = m.regs().v.csr.vl;
        check(vsetvl_vl >= minimum && vsetvl_vl <= vlmax,
              "vsetvl vl obeys the AVL/VLMAX constraints");
        if (avl >= 2 * vlmax)
            check(vsetvl_vl == vlmax, "vsetvl sets VLMAX when AVL is at least twice VLMAX");
    }

    for (const auto avl : {17u, 31u}) {
        check(!execute(m, vsetivli(5, avl, 0)), "vsetivli executes at immediate AVL boundary");
        const auto minimum = (avl + 1) / 2;
        check(m.regs().v.csr.vl >= minimum && m.regs().v.csr.vl <= vlmax,
              "vsetivli vl obeys the AVL/VLMAX constraints");
    }

    m.regs().x.st(5, 0x1234);
    check(!execute(m, vsetivli(0, 7, 0)), "vsetivli accepts rd=x0");
    check(m.regs().v.csr.vl == 7 && m.regs().x.ld(5) == 0x1234,
          "vsetivli rd=x0 updates vl without writing an integer register");

    for (unsigned reserved = 8; reserved <= 9; ++reserved) {
        m.regs().v.csr.vstart = 9;
        check(!execute(m, vsetivli(5, 7, 1u << reserved)),
              "vsetivli reserved vtypei bit completes with vill");
        check(m.regs().v.csr.vtype == (std::uint64_t{1} << 63) &&
                  m.regs().v.csr.vl == 0 && m.regs().x.ld(5) == 0 &&
                  m.regs().v.csr.vstart == 0,
              "vsetivli reserved vtypei bit sets vill, clears vl, and resets vstart");
    }
}

CVMT_CASE(vl_zero_preserves_each_policy_pair_and_resets_vstart) {
    vm64 m{0x4000};
    constexpr unsigned policy_mask = (1u << 6) | (1u << 7);

    // vta and vma are independent even when AVL is zero. Exercise all four
    // policy pairs while also checking that vsetivli clears a stale vstart.
    for (unsigned policy = 0; policy < 4; ++policy) {
        const unsigned vtype = policy << 6; // e8,m1 plus vta/vma
        m.regs().v.csr.vstart = 11;
        check(!execute(m, vsetivli(4, 0, vtype)),
              "zero-AVL vsetivli accepts every vta/vma policy pair");
        check(m.regs().v.csr.vtype == (vtype & policy_mask),
              "zero-AVL vsetivli preserves independent vta/vma bits");
        check(m.regs().v.csr.vl == 0 && m.regs().x.ld(4) == 0,
              "every policy pair keeps zero AVL at zero vl");
        check(m.regs().v.csr.vstart == 0,
              "zero-AVL vsetivli resets stale vstart for every policy pair");
    }
}

CVMT_CASE(vtype_lmul_sew_legality_and_vlmax) {
    vm64 m{0x4000};
    m.regs().v.csr.vstart = 5;

    // VLEN=128, ELEN=64. Entries are VLMAX for LMUL encodings
    // m1,m2,m4,m8,reserved,mf8,mf4,mf2; zero marks a vtype unsupported here.
    constexpr std::uint64_t expected_vlmax[4][8] = {
        {16, 32, 64, 128, 0, 2, 4, 8},
        {8, 16, 32, 64, 0, 0, 2, 4},
        {4, 8, 16, 32, 0, 0, 0, 2},
        {2, 4, 8, 16, 0, 0, 0, 0},
    };

    for (unsigned sew_code = 0; sew_code < 4; ++sew_code) {
        for (unsigned lmul_code = 0; lmul_code < 8; ++lmul_code) {
            const auto want_vlmax = expected_vlmax[sew_code][lmul_code];
            const unsigned vtype = (sew_code << 3) | lmul_code | (3u << 6);
            check(!execute(m, vsetvli(5, 0, vtype)), "vsetvli checks every SEW/LMUL combination");
            const auto want_type = want_vlmax == 0
                ? (std::uint64_t{1} << 63) : static_cast<std::uint64_t>(vtype);
            check(m.regs().v.csr.vtype == want_type,
                  "vtype legality and vta/vma bits match the SEW/LMUL matrix");
            check(m.regs().v.csr.vl == want_vlmax && m.regs().x.ld(5) == want_vlmax,
                  "rs1=x0 selects VLMAX or zero for every SEW/LMUL combination");
            check(m.regs().v.csr.vstart == 0, "vsetvli matrix case resets vstart");
        }
    }

    // vtype[9:8] are reserved in both XLEN modes; the bit-10 case is
    // already checked in vsetvli_avl_and_rd_rules.
    for (unsigned reserved = 8; reserved <= 9; ++reserved) {
        check(!execute(m, vsetvli(5, 1, 1u << reserved)),
              "vsetvli reserved vtype bit completes with vill");
        check(m.regs().v.csr.vtype == (std::uint64_t{1} << 63) &&
                  m.regs().v.csr.vl == 0 && m.regs().x.ld(5) == 0,
              "vsetvli reserved vtype bits set vill and clear vl");
    }
}

CVMT_CASE(vsetvl_and_invalid_vtype) {
    vm64 m{0x4000};
    m.regs().x.st(1, 15);
    m.regs().x.st(2, 0); // e8,m1 => VLMAX=16
    check(!execute(m, vsetvl(3, 1, 2)), "vsetvl executes with AVL=VLMAX-1");
    check(m.regs().v.csr.vl == 15 && m.regs().x.ld(3) == 15,
          "vsetvl preserves AVL below VLMAX");
    m.regs().x.st(1, 16);
    check(!execute(m, vsetvl(3, 1, 2)), "vsetvl executes with AVL=VLMAX");
    check(m.regs().v.csr.vl == 16 && m.regs().x.ld(3) == 16,
          "vsetvl preserves AVL equal to VLMAX");
    m.regs().x.st(1, 17);
    check(!execute(m, vsetvl(3, 1, 2)), "vsetvl executes with AVL=VLMAX+1");
    check(m.regs().v.csr.vl == 16 && m.regs().x.ld(3) == 16,
          "vsetvl caps AVL just above VLMAX");
    m.regs().x.st(1, 12);
    m.regs().x.st(2, 0x18); // e64,m1 => VLMAX=2
    m.regs().v.csr.vstart = 1;
    check(!execute(m, vsetvl(3, 1, 2)), "vsetvl executes");
    check(m.regs().v.csr.vl == 2 && m.regs().x.ld(3) == 2,
          "vsetvl reads vtype from rs2 and caps AVL");
    check(m.regs().v.csr.vstart == 0, "vsetvl resets vstart");

    // Every bit in vtype[63:8], including non-sign reserved bits and vill,
    // must be checked by vsetvl even when the low vtype fields are supported.
    for (unsigned bit = 8; bit < 64; ++bit) {
        m.regs().x.st(2, 0x58u | (std::uint64_t{1} << bit)); // e64,m1,ta + reserved bit
        m.regs().v.csr.vstart = 8;
        check(!execute(m, vsetvl(3, 1, 2)), "vsetvl checks every RV64 vtype bit above bit 7");
        check(m.regs().v.csr.vtype == (std::uint64_t{1} << 63) &&
                  m.regs().v.csr.vl == 0 && m.regs().x.ld(3) == 0 &&
                  m.regs().v.csr.vstart == 0,
              "unsupported full-width vsetvl vtype sets vill and clears state");
    }

    m.regs().x.st(2, 0x1F); // e64,mf2 is below the supported SEW/LMUL ratio
    check(!execute(m, vsetvl(3, 1, 2)), "unsupported SEW/LMUL sets vill");
    check(m.regs().v.csr.vtype == (std::uint64_t{1} << 63), "illegal ratio sets vill");

    m.regs().x.st(2, 0x18);
    m.regs().x.st(3, 0x1234);
    check(!execute(m, vsetvl(0, 1, 2)), "vsetvl rd=x0 executes");
    check(m.regs().x.ld(3) == 0x1234, "vsetvl rd=x0 preserves its old integer value");
}

CVMT_CASE(vsetvl_rs1_x0_selects_vlmax_and_resets_vstart) {
    vm64 m{0x4000};
    m.regs().x.st(2, 0); // e8,m1 => VLMAX=16.
    m.regs().x.st(5, 0x1234);
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 7;

    check(!execute(m, vsetvl(5, 0, 2)), "vsetvl rs1=x0 and rd!=x0 executes");
    check(m.regs().v.csr.vl == 16 && m.regs().x.ld(5) == 16,
          "vsetvl rs1=x0 selects unbounded AVL and writes VLMAX");
    check(m.regs().v.csr.vstart == 0,
          "vsetvl rs1=x0 resets stale vstart");
}

CVMT_CASE(vsetvl_rd_rs1_x0_keeps_vl_when_vlmax_is_unchanged) {
    vm64 m{0x4000};
    m.regs().x.st(1, 9);
    m.regs().x.st(2, 0); // e8,m1 => VLMAX=16
    check(!execute(m, vsetvl(3, 1, 2)), "vsetvl establishes a non-maximal current vl");
    check(m.regs().v.csr.vl == 9, "initial vsetvl sets vl to 9");

    m.regs().x.st(2, (1u << 3) | 1u); // e16,m2 => VLMAX=16
    m.regs().v.csr.vstart = 6;
    m.regs().x.st(3, 0x1234);
    check(!execute(m, vsetvl(0, 0, 2)),
          "vsetvl rd=x0,rs1=x0 accepts a new vtype with unchanged VLMAX");
    check(m.regs().v.csr.vtype == ((1u << 3) | 1u) && m.regs().v.csr.vl == 9,
          "vsetvl uses current vl as AVL and retains it when VLMAX is unchanged");
    check(m.regs().x.ld(3) == 0x1234 && m.regs().v.csr.vstart == 0,
          "vsetvl rd=x0 suppresses GPR writeback and clears vstart");
}

CVMT_CASE(vsetvl_rd_rs1_x0_keeps_vl_at_vlmax_and_updates_policy) {
    vm64 m{0x4000};
    m.regs().x.st(1, 16);
    m.regs().x.st(2, 0); // e8,m1 => VLMAX=16
    check(!execute(m, vsetvl(3, 1, 2)), "vsetvl establishes vl at VLMAX");
    check(m.regs().v.csr.vl == 16, "initial vl equals VLMAX");

    constexpr unsigned new_vtype = (1u << 3) | 1u | (1u << 6) | (1u << 7);
    m.regs().x.st(2, new_vtype); // e16,m2, ta,ma => VLMAX=16
    check(!execute(m, vsetvl(0, 0, 2)),
          "vsetvl rd=x0,rs1=x0 accepts same VLMAX at the upper vl boundary");
    check(m.regs().v.csr.vtype == new_vtype && m.regs().v.csr.vl == 16,
          "rd=x0,rs1=x0 retains vl=VLMAX and applies new vtype policy bits");
}

CVMT_CASE(rv32_and_v_gating) {
    vm32 m{0x4000};
    m.regs().x.st(1, 9);
    m.regs().v.csr.vstart = 0x1'0000'0001ull;
    check(!execute(m, vsetvli(4, 1, 0)), "RV32 vsetvli executes");
    check(m.regs().v.csr.vl == 9 && m.regs().x.ld(4) == 9,
          "RV32 computes and writes vl at XLEN width");
    check(m.regs().v.csr.vstart == 0, "RV32 vset instruction resets vstart");

    m.regs().x.st(1, 1);
    m.regs().x.st(2, 0x8000'0000ull);
    check(!execute(m, vsetvl(4, 1, 2)), "RV32 vsetvl rejects vtype XLEN sign bit");
    check(m.regs().v.csr.vtype == 0x8000'0000ull && m.regs().v.csr.vl == 0,
          "RV32 vsetvl XLEN sign bit sets vill and clears vl");
    check(!execute(m, vsetvli(4, 1, 0x100)), "RV32 unsupported vtype sets vill");
    check(m.regs().v.csr.vtype == 0x8000'0000ull,
          "RV32 vill is bit 31 only");
    check(m.regs().v.csr.vl == 0 && m.regs().x.ld(4) == 0,
          "RV32 vill path clears vl and writes zero");

    vm_no_v plain{0x4000};
    const auto trap = execute(plain, vsetvli(1, 0, 0));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "vset instruction is absent when V is disabled");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
