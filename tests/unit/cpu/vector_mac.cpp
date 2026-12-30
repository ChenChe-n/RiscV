#include <array>
#include <cstdint>
#include <variant>
#include <utility>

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
    constexpr std::uint32_t mac_inst(unsigned funct6, bool vx, unsigned vd,
                                     unsigned operand, unsigned vs2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) |
               ((operand & 31u) << 15) | ((vx ? 6u : 2u) << 12) |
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
    void put(auto& regs, unsigned base, std::uint64_t i, unsigned sew, std::uint64_t value) {
        const std::uint64_t bit = i * sew;
        const unsigned r = base + static_cast<unsigned>(bit / 128);
        const unsigned within = static_cast<unsigned>(bit % 128);
        const auto mask = mask_for(sew) << (within % 64);
        regs[r][within / 64] = (regs[r][within / 64] & ~mask) |
                               ((value << (within % 64)) & mask);
    }
    std::uint64_t get(const auto& regs, unsigned base, std::uint64_t i, unsigned sew) {
        const std::uint64_t bit = i * sew;
        const unsigned r = base + static_cast<unsigned>(bit / 128);
        const unsigned within = static_cast<unsigned>(bit % 128);
        return (regs[r][within / 64] >> (within % 64)) & mask_for(sew);
    }
    void configure(auto& m, unsigned vtype) {
        m.regs().x.st(1, static_cast<decltype(m.regs().x.ld(1))>(-1));
        check(!execute(m, vsetvli(2, 1, vtype)), "vsetvli configures MAC test");
    }
    bool illegal(auto&& trap) {
        return trap && std::holds_alternative<cvm2::illegal_instruction>(*trap);
    }
}

CVMT_CASE(vector_integer_mac_all_widths_and_forms) {
    constexpr std::array<unsigned, 4> fun6{0x2D, 0x2F, 0x29, 0x2B};
    for (unsigned sew_code = 0; sew_code < 4; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        vm64 m{0x4000};
        configure(m, sew_code << 3); // e8/e16/e32/e64, m1
        m.regs().v.csr.vl = 128 / sew;
        constexpr unsigned vd = 8, operand = 10, vs2 = 12;
        for (unsigned op = 0; op < 4; ++op) {
            for (unsigned form = 0; form < 2; ++form) {
                for (unsigned i = 0; i < 128 / sew; ++i) {
                    put(m.regs().v.reg, vd, i, sew, (i + 5) & mask_for(sew));
                    put(m.regs().v.reg, operand, i, sew, (i + 3) & mask_for(sew));
                    put(m.regs().v.reg, vs2, i, sew, (i + 7) & mask_for(sew));
                }
                m.regs().x.st(3, 3);
                const unsigned src1 = form ? 3 : operand;
                const auto trap = execute(m, mac_inst(fun6[op], form != 0, vd, src1, vs2));
                check(!trap, "all vmacc family widths/forms execute");
                for (unsigned i = 0; i < 128 / sew; ++i) {
                    const std::uint64_t a = op < 2 ? (i + 7) : (i + 5);
                    const std::uint64_t b = form ? 3 : (i + 3);
                    const std::uint64_t add = op < 2 ? (i + 5) : (i + 7);
                    const auto expected = (op == 0 ? add + a * b : op == 1 ? add - a * b :
                                           op == 2 ? a * b + add : add - a * b) & mask_for(sew);
                    check(get(m.regs().v.reg, vd, i, sew) == expected,
                          "MAC operation matches modulo-SEW result");
                }
            }
        }
    }
}

CVMT_CASE(vector_integer_mac_mask_vstart_tail_and_aliasing) {
    vm64 m{0x4000};
    configure(m, (1u << 7) | (1u << 6)); // e8,m1, vma/vta
    m.regs().v.csr.vl = 5;
    m.regs().v.csr.vstart = 2;
    m.regs().v.reg[0][0] = 0b10101;
    for (unsigned i = 0; i < 16; ++i) {
        put(m.regs().v.reg, 8, i, 8, 3);
        put(m.regs().v.reg, 10, i, 8, 4);
        put(m.regs().v.reg, 12, i, 8, 5);
    }
    check(!execute(m, mac_inst(0x2D, false, 8, 10, 12, false)), "masked vmacc.vv executes");
    check(get(m.regs().v.reg, 8, 0, 8) == 3 && get(m.regs().v.reg, 8, 1, 8) == 3,
          "prestart elements stay unchanged");
    check(get(m.regs().v.reg, 8, 2, 8) == 23 && get(m.regs().v.reg, 8, 3, 8) == 0xFF &&
          get(m.regs().v.reg, 8, 4, 8) == 23,
          "mask controls execution and vma agnostic value");
    check(get(m.regs().v.reg, 8, 5, 8) == 0xFF && m.regs().v.csr.vstart == 0,
          "vta tail and vstart reset are applied");

    // vd aliases both multiplicand source and accumulator for vmacc, legal for equal EEW/EMUL.
    configure(m, 2u << 3); // e32,m1
    m.regs().v.csr.vl = 4;
    for (unsigned i = 0; i < 4; ++i) {
        put(m.regs().v.reg, 8, i, 32, i + 2);
        put(m.regs().v.reg, 10, i, 32, i + 3);
    }
    check(!execute(m, mac_inst(0x2D, false, 8, 10, 8)), "vmacc permits vd=vs2 alias");
    for (unsigned i = 0; i < 4; ++i)
        check(get(m.regs().v.reg, 8, i, 32) == (i + 2) * (i + 3) + (i + 2),
              "aliased source uses original lane value");

    check(illegal(execute(m, mac_inst(0x2D, false, 0, 10, 8, false))),
          "masked MAC rejects destination overlap with v0");
}

CVMT_CASE(vector_integer_mac_mask_rejects_v0_data_sources) {
    vm64 m{0x4000};
    configure(m, 0); // e8,m1.
    m.regs().v.csr.vl = 2;
    m.regs().v.reg[0][0] = 0b11;
    m.regs().x.st(3, 7);
    for (unsigned lane = 0; lane < 16; ++lane) {
        put(m.regs().v.reg, 8, lane, 8, 0x30u + lane);
        put(m.regs().v.reg, 10, lane, 8, 3);
        put(m.regs().v.reg, 12, lane, 8, 5);
    }

    constexpr std::array<unsigned, 4> funct6{{0x2D, 0x2F, 0x29, 0x2B}};
    for (const unsigned op : funct6) {
        const auto before = m.regs().v.reg;
        check(illegal(execute(m, mac_inst(op, false, 8, 0, 12, false))) &&
                  m.regs().v.reg == before,
              "masked vv MAC rejects v0 as its first data source without writing vd");
        check(illegal(execute(m, mac_inst(op, false, 8, 10, 0, false))) &&
                  m.regs().v.reg == before,
              "masked vv MAC rejects v0 as its second data source without writing vd");
        check(illegal(execute(m, mac_inst(op, true, 8, 3, 0, false))) &&
                  m.regs().v.reg == before,
              "masked vx MAC rejects v0 as its vector data source without writing vd");
    }
}

CVMT_CASE(vector_integer_mac_vd_source_alias_rv32_and_static_gating) {
    vm64 m{0x4000};
    configure(m, 1u << 3); // e16,m1
    m.regs().v.csr.vl = 4;
    for (unsigned i = 0; i < 4; ++i) {
        put(m.regs().v.reg, 8, i, 16, i + 2); // vd is multiplicand
        put(m.regs().v.reg, 10, i, 16, i + 3);
        put(m.regs().v.reg, 12, i, 16, i + 7); // addend
    }
    check(!execute(m, mac_inst(0x29, false, 8, 10, 12)), "vmadd.vv executes with vd source");
    for (unsigned i = 0; i < 4; ++i)
        check(get(m.regs().v.reg, 8, i, 16) == (i + 2) * (i + 3) + (i + 7),
              "vmadd uses old vd multiplicand and vs2 addend");

    vm32 m32{0x4000};
    configure(m32, 3u << 3); // e64,m1, scalar sign-extends from XLEN then truncates to SEW
    m32.regs().v.csr.vl = 1;
    m32.regs().x.st(3, 0xFFFFFFFFu);
    put(m32.regs().v.reg, 8, 0, 64, 2);
    put(m32.regs().v.reg, 12, 0, 64, 9);
    check(!execute(m32, mac_inst(0x29, true, 8, 3, 12)), "RV32 vmadd.vx e64 executes");
    check(get(m32.regs().v.reg, 8, 0, 64) == 7,
          "RV32 scalar is sign-extended before e64 arithmetic");

    m32.regs().x.st(3, 0x7FFFFFFFu);
    put(m32.regs().v.reg, 8, 0, 64, 2);
    put(m32.regs().v.reg, 12, 0, 64, 9);
    check(!execute(m32, mac_inst(0x29, true, 8, 3, 12)),
          "RV32 positive scalar boundary executes in e64 vmadd.vx");
    check(get(m32.regs().v.reg, 8, 0, 64) == 0x0000000100000007ull,
          "RV32 positive scalar is zero-extended into e64 vmadd.vx");

    m32.regs().x.st(3, 0x80000000u);
    put(m32.regs().v.reg, 8, 0, 64, 2);
    put(m32.regs().v.reg, 12, 0, 64, 9);
    check(!execute(m32, mac_inst(0x29, true, 8, 3, 12)),
          "RV32 negative scalar boundary executes in e64 vmadd.vx");
    check(get(m32.regs().v.reg, 8, 0, 64) == 0xFFFFFFFF00000009ull,
          "RV32 minimum scalar is sign-extended into e64 vmadd.vx");

    vm_plain plain{0x4000};
    check(illegal(execute(plain, mac_inst(0x2D, false, 8, 10, 12))),
          "integer MAC instructions stay unavailable when V is disabled");
}

CVMT_CASE(vector_widening_mac_signedness_restart_and_reserved_encodings) {
    const auto check_mixed_signedness = [](auto& m) {
        configure(m, 0); // e8,m1; widening destination uses an aligned m2 group.
        m.regs().v.csr.vl = 1;
        m.regs().x.st(3, static_cast<decltype(m.regs().x.ld(3))>(-2));

        // vwmaccsu.vx = signed scalar * unsigned vs2.
        put(m.regs().v.reg, 8, 0, 16, 5);
        put(m.regs().v.reg, 12, 0, 8, 0x80);
        check(!execute(m, mac_inst(0x3F, true, 8, 3, 12)),
              "vwmaccsu.vx executes with negative signed scalar");
        check(get(m.regs().v.reg, 8, 0, 16) == 0xFF05,
              "vwmaccsu.vx signs scalar and zero-extends vector source");

        // vwmaccus.vx = unsigned scalar * signed vs2.
        m.regs().x.st(3, 0xFE);
        put(m.regs().v.reg, 8, 0, 16, 5);
        put(m.regs().v.reg, 12, 0, 8, 0x80);
        check(!execute(m, mac_inst(0x3E, true, 8, 3, 12)),
              "vwmaccus.vx executes with high-bit unsigned scalar");
        check(get(m.regs().v.reg, 8, 0, 16) == 33029,
              "vwmaccus.vx zero-extends scalar and signs vector source");

        // vwmaccsu.vv = signed vs1 * unsigned vs2.
        put(m.regs().v.reg, 8, 0, 16, 5);
        put(m.regs().v.reg, 10, 0, 8, 0xFE);
        put(m.regs().v.reg, 12, 0, 8, 0x80);
        check(!execute(m, mac_inst(0x3F, false, 8, 10, 12)),
              "vwmaccsu.vv executes with mixed-sign vector operands");
        check(get(m.regs().v.reg, 8, 0, 16) == 0xFF05,
              "vwmaccsu.vv signs vs1 and zero-extends vs2");
    };

    vm64 m{0x4000};
    vm64_zvkt m_zvkt{0x4000};
    check_mixed_signedness(m);
    check_mixed_signedness(m_zvkt);

    configure(m, (1u << 7) | (1u << 6)); // e8,m1, vma/vta
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0][0] = 0b1010;
    m.regs().x.st(3, 2);
    for (unsigned i = 0; i < 8; ++i) {
        put(m.regs().v.reg, 8, i, 16, 10);
        put(m.regs().v.reg, 12, i, 8, 3);
    }
    check(!execute(m, mac_inst(0x3C, true, 8, 3, 12, false)),
          "masked widening MAC executes from nonzero vstart");
    check(get(m.regs().v.reg, 8, 0, 16) == 10 &&
              get(m.regs().v.reg, 8, 1, 16) == 16 &&
              get(m.regs().v.reg, 8, 2, 16) == 0xFFFF &&
              get(m.regs().v.reg, 8, 3, 16) == 16 &&
              get(m.regs().v.reg, 8, 4, 16) == 0xFFFF &&
              m.regs().v.csr.vstart == 0,
          "widening MAC applies prestart, mask, tail, and vstart reset");

    check(illegal(execute(m, mac_inst(0x3E, false, 8, 10, 12))),
          "reserved vwmaccus.vv encoding traps");
    check(illegal(execute(m, mac_inst(0x3C, false, 8, 10, 9))),
          "widening destination overlap with narrow source traps");
    check(illegal(execute(m, mac_inst(0x3C, false, 9, 10, 12))),
          "widening MAC rejects a misaligned wide destination group");
    configure(m, 3u << 3); // e64, where widening MAC is reserved.
    check(illegal(execute(m, mac_inst(0x3C, true, 8, 3, 12))),
          "widening MAC rejects SEW 64");

    vm_plain plain{0x4000};
    check(illegal(execute(plain, mac_inst(0x3C, true, 8, 3, 12))),
          "widening MAC instructions stay unavailable when V is disabled");
}

CVMT_CASE(vector_widening_mac_unsigned_accumulator_wraps_at_wide_sew) {
    vm64 m{0x4000};
    configure(m, 2u << 3); // e32,m1; vwmaccu destination is e64,m2.
    m.regs().v.csr.vl = 1;
    m.regs().x.st(3, 1);
    put(m.regs().v.reg, 8, 0, 64, ~std::uint64_t{0});
    put(m.regs().v.reg, 12, 0, 32, 1);

    check(!execute(m, mac_inst(0x3C, true, 8, 3, 12)),
          "vwmaccu.vx executes at the wide accumulator overflow boundary");
    check(get(m.regs().v.reg, 8, 0, 64) == 0,
          "vwmaccu accumulator addition wraps modulo the 64-bit destination width");
}
CVMT_CASE(vector_widening_mac_same_narrow_sources_alias) {
    vm64 m{0x4000};
    configure(m, 0); // e8,m1; destination is e16,m2.
    m.regs().v.csr.vl = 2;
    put(m.regs().v.reg, 8, 0, 16, 10);
    put(m.regs().v.reg, 8, 1, 16, 100);
    put(m.regs().v.reg, 12, 0, 8, 3);
    put(m.regs().v.reg, 12, 1, 8, 5);

    check(!execute(m, mac_inst(0x3C, false, 8, 12, 12)),
          "vwmaccu.vv permits its same-EEW multiplicand sources to alias");
    check(get(m.regs().v.reg, 8, 0, 16) == 19 &&
              get(m.regs().v.reg, 8, 1, 16) == 125,
          "aliased narrow multiplicands are both read before wide accumulator writes");
}
CVMT_CASE(vector_integer_zvkt_mac_all_widths_and_forms) {
    vm64_zvkt m{0x4000};
    constexpr unsigned vd = 8, rhs_reg = 10, vs2 = 12;
    constexpr std::array<unsigned, 4> mac_ops{{0x2D, 0x2F, 0x29, 0x2B}};

    for (unsigned sew_code = 0; sew_code < 4; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t mask = mask_for(sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        configure(m, sew_code << 3);
        m.regs().v.csr.vl = 2;
        m.regs().x.st(3, 2);
        for (unsigned op = 0; op < mac_ops.size(); ++op) {
            for (unsigned form = 0; form < 2; ++form) {
                put(m.regs().v.reg, vd, 0, sew, op < 2 ? 3u : sign);
                put(m.regs().v.reg, vd, 1, sew, op < 2 ? 3u : mask);
                put(m.regs().v.reg, vs2, 0, sew, op < 2 ? sign : 3u);
                put(m.regs().v.reg, vs2, 1, sew, op < 2 ? mask : 3u);
                put(m.regs().v.reg, rhs_reg, 0, sew, 2);
                put(m.regs().v.reg, rhs_reg, 1, sew, 2);
                check(!execute(m, mac_inst(mac_ops[op], form != 0, vd,
                                           form == 0 ? rhs_reg : 3u, vs2)),
                      "Zvkt integer MAC executes each SEW and vv/vx form");
                const std::uint64_t lane1 = (op == 0 || op == 2) ? 1u : 5u;
                check(get(m.regs().v.reg, vd, 0, sew) == 3u &&
                          get(m.regs().v.reg, vd, 1, sew) == lane1,
                      "Zvkt integer MAC preserves modulo-SEW product and accumulator results");
            }
        }
    }

    for (unsigned sew_code = 0; sew_code < 3; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const unsigned wide_sew = sew * 2u;
        const std::uint64_t mask = mask_for(sew);
        const std::uint64_t wide_mask = mask_for(wide_sew);
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        configure(m, sew_code << 3);
        m.regs().v.csr.vl = 2;
        m.regs().x.st(3, 2);
        constexpr std::array<std::pair<unsigned, bool>, 4> wide_ops{{
            {0x3C, false}, {0x3D, true}, {0x3F, false}, {0x3E, true}}};
        for (const auto& [funct6, signed_vs2] : wide_ops) {
            const unsigned first_form = funct6 == 0x3Eu ? 1u : 0u;
            for (unsigned form = first_form; form < 2; ++form) {
                put(m.regs().v.reg, vd, 0, wide_sew, 3);
                put(m.regs().v.reg, vd, 1, wide_sew, 3);
                put(m.regs().v.reg, vs2, 0, sew, sign);
                put(m.regs().v.reg, vs2, 1, sew, mask);
                put(m.regs().v.reg, rhs_reg, 0, sew, 2);
                put(m.regs().v.reg, rhs_reg, 1, sew, 2);
                check(!execute(m, mac_inst(funct6, form != 0, vd,
                                           form == 0 ? rhs_reg : 3u, vs2)),
                      "Zvkt widening MAC executes each signedness and form");
                const std::uint64_t expected0 = signed_vs2
                    ? wide_mask - (std::uint64_t{1} << sew) + 4u
                    : (std::uint64_t{1} << sew) + 3u;
                const std::uint64_t expected1 = signed_vs2
                    ? 1u : (std::uint64_t{1} << (sew + 1u)) + 1u;
                check(get(m.regs().v.reg, vd, 0, wide_sew) == expected0 &&
                          get(m.regs().v.reg, vd, 1, wide_sew) == expected1,
                      "Zvkt widening MAC preserves full signed and unsigned products");
            }
        }
    }
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
