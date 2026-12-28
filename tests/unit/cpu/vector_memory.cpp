// Focused RVV unit-stride 8-bit, 16-bit, 32-bit, and 64-bit load/store tests.
// Compile: g++ -std=c++23 -Wall -Wextra -Werror -I include tests/unit/vector_memory.cpp -o vector_memory.exe

#include <cstdint>
#include <cstdio>
#include <variant>
#include <string>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    namespace isa = cvm2::isa;
    using vm64 = cvm2::test_vm<isa::rv64i, isa::v>;
    using vm64_no_v = cvm2::test_vm<isa::rv64i>;
    using vm64_zicclsm = cvm2::test_vm<isa::rv64i, isa::zicclsm, isa::v>;
    using vm64_supm = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u, isa::v, isa::supm>;
    constexpr std::uint64_t code = 0x1000;

    constexpr std::uint32_t vsetvli(unsigned rd, unsigned rs1, unsigned vtype) {
        return ((vtype & 0x7FFu) << 20) | ((rs1 & 31u) << 15) | (7u << 12) |
               ((rd & 31u) << 7) | 0x57u;
    }
    constexpr std::uint32_t whole_register(unsigned eew, unsigned nregs, bool store,
                                           unsigned vd_vs3, unsigned rs1, bool vm = true,
                                           unsigned lumop = 8) {
        const unsigned width = eew == 8 ? 0u : eew == 16 ? 5u : eew == 32 ? 6u : 7u;
        return (static_cast<std::uint32_t>(nregs - 1u) << 29) |
               (static_cast<std::uint32_t>(vm) << 25) |
               ((lumop & 0x1Fu) << 20) | (width << 12) |
               ((rs1 & 31u) << 15) | ((vd_vs3 & 31u) << 7) |
               (store ? 0x27u : 0x07u);
    }
    constexpr std::uint32_t vlm(unsigned vd, unsigned rs1) {
        return (1u << 25) | (0x0Bu << 20) | ((rs1 & 31u) << 15) |
               ((vd & 31u) << 7) | 0x07u;
    }
    constexpr std::uint32_t vsm(unsigned vs3, unsigned rs1) {
        return (1u << 25) | (0x0Bu << 20) | ((rs1 & 31u) << 15) |
               ((vs3 & 31u) << 7) | 0x27u;
    }
    constexpr std::uint32_t vle8(unsigned vd, unsigned rs1, bool vm = true) {
        return (static_cast<std::uint32_t>(vm) << 25) | ((rs1 & 31u) << 15) |
               ((vd & 31u) << 7) | 0x07u;
    }
    constexpr std::uint32_t vse8(unsigned vs3, unsigned rs1, bool vm = true) {
        return (static_cast<std::uint32_t>(vm) << 25) | ((rs1 & 31u) << 15) |
               ((vs3 & 31u) << 7) | 0x27u;
    }
    constexpr std::uint32_t vle16(unsigned vd, unsigned rs1, bool vm = true) {
        return (static_cast<std::uint32_t>(vm) << 25) | (5u << 12) |
               ((rs1 & 31u) << 15) | ((vd & 31u) << 7) | 0x07u;
    }
    constexpr std::uint32_t vse16(unsigned vs3, unsigned rs1, bool vm = true) {
        return (static_cast<std::uint32_t>(vm) << 25) | (5u << 12) |
               ((rs1 & 31u) << 15) | ((vs3 & 31u) << 7) | 0x27u;
    }
    constexpr std::uint32_t vle32(unsigned vd, unsigned rs1, bool vm = true) {
        return (static_cast<std::uint32_t>(vm) << 25) | (6u << 12) |
               ((rs1 & 31u) << 15) | ((vd & 31u) << 7) | 0x07u;
    }
    constexpr std::uint32_t vse32(unsigned vs3, unsigned rs1, bool vm = true) {
        return (static_cast<std::uint32_t>(vm) << 25) | (6u << 12) |
               ((rs1 & 31u) << 15) | ((vs3 & 31u) << 7) | 0x27u;
    }
    constexpr std::uint32_t vle64(unsigned vd, unsigned rs1, bool vm = true) {
        return (static_cast<std::uint32_t>(vm) << 25) | (7u << 12) |
               ((rs1 & 31u) << 15) | ((vd & 31u) << 7) | 0x07u;
    }
    constexpr std::uint32_t vleff(unsigned eew, unsigned vd, unsigned rs1, bool vm = true) {
        const unsigned width = eew == 8 ? 0u : eew == 16 ? 5u : eew == 32 ? 6u : 7u;
        return (static_cast<std::uint32_t>(vm) << 25) | (0x10u << 20) | (width << 12) |
               ((rs1 & 31u) << 15) | ((vd & 31u) << 7) | 0x07u;
    }
    constexpr std::uint32_t vse64(unsigned vs3, unsigned rs1, bool vm = true) {
        return (static_cast<std::uint32_t>(vm) << 25) | (7u << 12) |
               ((rs1 & 31u) << 15) | ((vs3 & 31u) << 7) | 0x27u;
    }
    constexpr std::uint32_t strided(unsigned eew, bool store, unsigned vd_vs3,
                                    unsigned rs1, unsigned rs2, bool vm = true) {
        const unsigned width = eew == 8 ? 0u : eew == 16 ? 5u : eew == 32 ? 6u : 7u;
        return (static_cast<std::uint32_t>(vm) << 25) | (2u << 26) | (width << 12) |
               ((rs2 & 31u) << 20) | ((rs1 & 31u) << 15) |
               ((vd_vs3 & 31u) << 7) | (store ? 0x27u : 0x07u);
    }

    constexpr std::uint32_t segment_ff(unsigned eew, unsigned nf, unsigned vd,
                                       unsigned rs1, bool vm = true) {
        const unsigned width = eew == 8 ? 0u : eew == 16 ? 5u : eew == 32 ? 6u : 7u;
        return (static_cast<std::uint32_t>(nf - 1u) << 29) |
               (static_cast<std::uint32_t>(vm) << 25) | (0x10u << 20) | (width << 12) |
               ((rs1 & 31u) << 15) | ((vd & 31u) << 7) | 0x07u;
    }
    constexpr std::uint32_t segment(unsigned eew, unsigned nf, bool store,
                                    unsigned vd_vs3, unsigned rs1, bool vm = true) {
        const unsigned width = eew == 8 ? 0u : eew == 16 ? 5u : eew == 32 ? 6u : 7u;
        return (static_cast<std::uint32_t>(nf - 1u) << 29) |
               (static_cast<std::uint32_t>(vm) << 25) | (width << 12) |
               ((rs1 & 31u) << 15) | ((vd_vs3 & 31u) << 7) |
               (store ? 0x27u : 0x07u);
    }
    constexpr std::uint32_t strided_segment(unsigned eew, unsigned nf, bool store,
                                            unsigned vd_vs3, unsigned rs1, unsigned rs2,
                                            bool vm = true) {
        const unsigned width = eew == 8 ? 0u : eew == 16 ? 5u : eew == 32 ? 6u : 7u;
        return (static_cast<std::uint32_t>(nf - 1u) << 29) |
               (static_cast<std::uint32_t>(vm) << 25) | (2u << 26) | (width << 12) |
               ((rs2 & 31u) << 20) | ((rs1 & 31u) << 15) | ((vd_vs3 & 31u) << 7) |
               (store ? 0x27u : 0x07u);
    }
    constexpr std::uint32_t indexed(unsigned eew, bool store, unsigned vd_vs3,
                                    unsigned rs1, unsigned index_reg, bool vm = true) {
        const unsigned width = eew == 8 ? 0u : eew == 16 ? 5u : eew == 32 ? 6u : 7u;
        return (static_cast<std::uint32_t>(vm) << 25) | (1u << 26) | (width << 12) |
               ((index_reg & 31u) << 20) | ((rs1 & 31u) << 15) |
               ((vd_vs3 & 31u) << 7) | (store ? 0x27u : 0x07u);
    }
    constexpr std::uint32_t ordered_indexed(unsigned index_eew, bool store, unsigned vd_vs3,
                                            unsigned rs1, unsigned index_reg, bool vm = true) {
        const unsigned width = index_eew == 8 ? 0u : index_eew == 16 ? 5u :
                               index_eew == 32 ? 6u : 7u;
        return (static_cast<std::uint32_t>(vm) << 25) | (3u << 26) | (width << 12) |
               ((index_reg & 31u) << 20) | ((rs1 & 31u) << 15) |
               ((vd_vs3 & 31u) << 7) | (store ? 0x27u : 0x07u);
    }
    constexpr std::uint32_t indexed_segment(unsigned index_eew, unsigned nf, bool store,
                                            bool ordered, unsigned vd_vs3, unsigned rs1,
                                            unsigned index_reg, bool vm = true) {
        const unsigned width = index_eew == 8 ? 0u : index_eew == 16 ? 5u :
                               index_eew == 32 ? 6u : 7u;
        const unsigned mop = ordered ? 3u : 1u;
        return (static_cast<std::uint32_t>(nf - 1u) << 29) |
               (static_cast<std::uint32_t>(vm) << 25) | (mop << 26) | (width << 12) |
               ((index_reg & 31u) << 20) | ((rs1 & 31u) << 15) |
               ((vd_vs3 & 31u) << 7) | (store ? 0x27u : 0x07u);
    }
    template <class VM>
    auto execute(VM& m, std::uint32_t inst) {
        m.mem().template store<std::uint32_t>(code, inst);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        return m.step();
    }
    constexpr std::uint8_t get_byte(const auto& regs, unsigned base, unsigned i) {
        const unsigned r = base + (i / 16);
        const unsigned bit = (i % 16) * 8;
        return static_cast<std::uint8_t>(regs[r][bit / 64] >> (bit % 64));
    }
    void set_byte(auto& regs, unsigned base, unsigned i, std::uint8_t value) {
        const unsigned r = base + (i / 16);
        const unsigned bit = (i % 16) * 8;
        const unsigned lane = bit / 64;
        const unsigned shift = bit % 64;
        regs[r][lane] = (regs[r][lane] & ~(std::uint64_t{0xFF} << shift)) |
                        (static_cast<std::uint64_t>(value) << shift);
    }
    void set_vector_element(auto& regs, unsigned base, unsigned i, unsigned eew,
                            std::uint64_t value) {
        for (unsigned b = 0; b < eew / 8; ++b)
            set_byte(regs, base, i * (eew / 8) + b,
                     static_cast<std::uint8_t>(value >> (b * 8)));
    }
    std::uint64_t get_vector_element(const auto& regs, unsigned base, unsigned i, unsigned eew) {
        std::uint64_t value = 0;
        for (unsigned b = 0; b < eew / 8; ++b)
            value |= static_cast<std::uint64_t>(get_byte(regs, base, i * (eew / 8) + b)) << (b * 8);
        return value;
    }
    template <class VM>
    void configure(VM& m, unsigned vtype, std::uint64_t vl) {
        m.regs().x.st(1, vl);
        check(!execute(m, vsetvli(2, 1, vtype)), "vsetvli sets the test vector type");
        m.regs().v.csr.vl = vl;
    }
}


CVMT_CASE(vector_whole_register_load_store_all_counts_and_widths) {
    vm64 m{0x4000};
    for (const unsigned eew : {8u, 16u, 32u, 64u}) {
        const unsigned bytes = eew / 8u;
        for (const unsigned nregs : {1u, 2u, 4u, 8u}) {
            const unsigned base_reg = 8;
            const unsigned elements_per_reg = cvm2::detail::reg::vector_vlen_bits / eew;
            const unsigned elements = nregs * elements_per_reg;
            configure(m, 1u << 31, 0); // Whole-register memory ignores vill and vl.
            m.regs().v.csr.vstart = 0;
            m.regs().x.st(3, 0x2200);
            for (unsigned i = 0; i < elements; ++i) {
                const std::uint64_t value = 0x1020304050607080ull + i * 0x0101010101010101ull;
                set_vector_element(m.regs().v.reg, base_reg + i / elements_per_reg,
                                   i % elements_per_reg, eew, value);
            }
            check(!execute(m, whole_register(eew, nregs, true, base_reg, 3)),
                  "whole-register store accepts every legal count and EEW");
            for (unsigned i = 0; i < elements; ++i) {
                const auto stored = eew == 8 ? m.mem().template load<std::uint8_t>(0x2200 + i * bytes).value :
                    eew == 16 ? m.mem().template load<std::uint16_t>(0x2200 + i * bytes).value :
                    eew == 32 ? m.mem().template load<std::uint32_t>(0x2200 + i * bytes).value :
                                m.mem().template load<std::uint64_t>(0x2200 + i * bytes).value;
                const auto expected = eew == 8 ? (0x80u + i) & 0xFFu :
                    eew == 16 ? (0x7080u + i * 0x0101u) & 0xFFFFu :
                    eew == 32 ? (0x50607080u + i * 0x01010101u) & 0xFFFFFFFFu :
                                0x1020304050607080ull + i * 0x0101010101010101ull;
                check(stored == expected,
                      "whole-register store writes consecutive register-group bytes");
            }
            for (unsigned r = base_reg; r < base_reg + nregs; ++r)
                for (unsigned lane = 0; lane < elements_per_reg; ++lane)
                    set_vector_element(m.regs().v.reg, r, lane, eew, 0);
            check(!execute(m, whole_register(eew, nregs, false, base_reg, 3)),
                  "whole-register load accepts every legal count and EEW");
            for (unsigned i = 0; i < elements; ++i) {
                const auto expected = eew == 8 ? (0x80u + i) & 0xFFu :
                    eew == 16 ? (0x7080u + i * 0x0101u) & 0xFFFFu :
                    eew == 32 ? (0x50607080u + i * 0x01010101u) & 0xFFFFFFFFu :
                                0x1020304050607080ull + i * 0x0101010101010101ull;
                check(get_vector_element(m.regs().v.reg, base_reg + i / elements_per_reg,
                                         i % elements_per_reg, eew) == expected,
                      "whole-register load fills consecutive register-group elements");
            }
        }
    }
}

CVMT_CASE(vector_whole_register_alignment_encoding_and_fault_restart) {
    vm64 m{0x4000};
    configure(m, 1u << 31, 0);
    m.regs().x.st(3, 0x2200);
    auto trap = execute(m, whole_register(32, 2, false, 1, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "whole-register load rejects a register group misaligned to its count");
    trap = execute(m, whole_register(32, 3, false, 8, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "whole-register load rejects a non-power-of-two register count");
    trap = execute(m, whole_register(32, 1, false, 8, 3, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "whole-register load requires vm=1");
    trap = execute(m, whole_register(32, 1, false, 8, 3, true, 9));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "whole-register load rejects reserved lumop");
    // EVL=4 for one 128-bit register at EEW=32. vstart >= EVL is reserved
    // by the current spec; this checks the implementation's existing no-op behavior.
    m.regs().v.csr.vstart = 4;
    m.regs().x.st(3, 0x4000); // Invalid address proves the body is skipped.
    set_vector_element(m.regs().v.reg, 8, 0, 32, 0xCAFEBABEu);
    check(!execute(m, whole_register(32, 1, false, 8, 3)),
          "whole-register load with vstart at EVL completes as a no-op");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 32) == 0xCAFEBABEu,
          "whole-register no-op resets vstart without touching the register group");
    m.regs().v.csr.vstart = 4;
    m.regs().x.st(3, 0x4000); // A store must not attempt this invalid address.
    set_vector_element(m.regs().v.reg, 8, 0, 32, 0xDEADBEEFu);
    check(!execute(m, whole_register(32, 1, true, 8, 3)),
          "whole-register store with vstart at EVL completes as a no-op");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "whole-register store no-op resets vstart without a memory fault");

    // EVL-1 is the final element that can transfer for this encoding.
    m.regs().v.csr.vstart = 3;
    m.regs().x.st(3, 0x2200);
    set_vector_element(m.regs().v.reg, 8, 0, 32, 0xCAFEBABEu);
    m.mem().template store<std::uint32_t>(0x220C, 0x13579BDFu);
    check(!execute(m, whole_register(32, 1, false, 8, 3)),
          "whole-register load resumes at the last legal element");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 32) == 0xCAFEBABEu &&
              get_vector_element(m.regs().v.reg, 8, 3, 32) == 0x13579BDFu,
          "whole-register restart preserves prestart elements and loads the final element");

    m.regs().v.csr.vstart = 3;
    m.regs().x.st(3, 0x2200);
    set_vector_element(m.regs().v.reg, 8, 3, 32, 0x2468ACE0u);
    check(!execute(m, whole_register(32, 1, true, 8, 3)),
          "whole-register store resumes at the last legal element");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              m.mem().template load<std::uint32_t>(0x220C).value == 0x2468ACE0u,
          "whole-register restart stores the final element and retires");

    m.regs().x.st(3, 0x3FF8);
    m.mem().template store<std::uint32_t>(0x3FF8, 0x11223344u);
    m.mem().template store<std::uint32_t>(0x3FFC, 0x55667788u);
    set_vector_element(m.regs().v.reg, 8, 0, 32, 0xA0A0A0A0u);
    set_vector_element(m.regs().v.reg, 8, 1, 32, 0xB0B0B0B0u);
    trap = execute(m, whole_register(32, 1, false, 8, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "whole-register load records the failing element for restart");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0x55667788u,
          "whole-register load preserves completed elements before a fault");
    m.regs().x.st(3, 0x2500);
    m.mem().template store<std::uint32_t>(0x2508, 0xAABBCCDDu);
    m.mem().template store<std::uint32_t>(0x250C, 0xEEFF0011u);
    check(!execute(m, whole_register(32, 1, false, 8, 3)),
          "whole-register load restarts at vstart after memory repair");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0x55667788u &&
              get_vector_element(m.regs().v.reg, 8, 2, 32) == 0xAABBCCDDu &&
              get_vector_element(m.regs().v.reg, 8, 3, 32) == 0xEEFF0011u,
          "whole-register restart preserves earlier data and completes the remaining elements");

    m.regs().x.st(3, 0x3FF8);
    for (unsigned lane = 0; lane < 4; ++lane)
        set_vector_element(m.regs().v.reg, 8, lane, 32, 0xA0A0A000u + lane);
    trap = execute(m, whole_register(32, 1, true, 8, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "whole-register store records the failing element for restart");
    check(m.mem().template load<std::uint32_t>(0x3FF8).value == 0xA0A0A000u &&
              m.mem().template load<std::uint32_t>(0x3FFC).value == 0xA0A0A001u,
          "whole-register store commits completed elements before a fault");
    m.regs().x.st(3, 0x2500);
    check(!execute(m, whole_register(32, 1, true, 8, 3)),
          "whole-register store restarts at saved vstart after memory repair");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              m.mem().template load<std::uint32_t>(0x2508).value == 0xA0A0A002u &&
              m.mem().template load<std::uint32_t>(0x250C).value == 0xA0A0A003u,
          "whole-register store restart writes only remaining elements and retires");
}

CVMT_CASE(vector_fault_only_first_widths_success_mask_and_tail) {
    vm64 m{0x4000};
    for (const unsigned eew : {8u, 16u, 32u, 64u}) {
        const unsigned sew_code = eew == 8 ? 0u : eew == 16 ? 1u : eew == 32 ? 2u : 3u;
        configure(m, sew_code << 3, 3);
        m.regs().x.st(3, 0x2200);
        for (unsigned i = 0; i < 3; ++i) {
            const std::uint64_t value = 0x1020304050607080ull + i;
            if (eew == 8) m.mem().template store<std::uint8_t>(0x2200 + i, value);
            else if (eew == 16) m.mem().template store<std::uint16_t>(0x2200 + 2 * i, value);
            else if (eew == 32) m.mem().template store<std::uint32_t>(0x2200 + 4 * i, value);
            else m.mem().template store<std::uint64_t>(0x2200 + 8 * i, value);
        }
        check(!execute(m, vleff(eew, 8, 3)), "fault-only-first load succeeds for every EEW");
        check(m.regs().v.csr.vl == 3 && m.regs().v.csr.vstart == 0,
              "successful fault-only-first load preserves vl and clears vstart");
        check(get_vector_element(m.regs().v.reg, 8, 2, eew) ==
                  ((0x1020304050607080ull + 2) & (eew == 64 ? ~std::uint64_t{0} : ((std::uint64_t{1} << eew) - 1))),
              "fault-only-first load writes each selected-width element");
    }

    configure(m, (1u << 6) | (1u << 7), 4); // e8,m1, vta/vma agnostic
    m.regs().x.st(3, 0x3FFE);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x41);
    m.regs().v.reg[0] = {0b0001, 0}; // lanes 1-3 masked, lane 4 is the first inaccessible address
    for (unsigned i = 0; i < 16; ++i) set_byte(m.regs().v.reg, 8, i, 0xCC);
    check(!execute(m, vleff(8, 8, 3, false)),
          "masked-off inaccessible lanes do not access memory or fault");
    check(m.regs().v.csr.vl == 4 && get_byte(m.regs().v.reg, 8, 1) == 0xFF,
          "successful masked load applies vma and retains original vl");
    check(get_byte(m.regs().v.reg, 8, 4) == 0xFF,
          "vta marks the original tail agnostic after successful load");
}

CVMT_CASE(vector_fault_only_first_element_zero_fault_preserves_vl) {
    vm64 m{0x4000};
    configure(m, 1u << 6, 3); // e8,m1, vta=1, original vl=3.
    m.regs().x.st(3, 0x4000); // Element zero is outside RAM.
    set_byte(m.regs().v.reg, 8, 0, 0xA5);

    const auto trap = execute(m, vleff(8, 8, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "fault-only-first load traps when architectural element zero faults");
    check(m.regs().v.csr.vl == 3 && m.regs().v.csr.vstart == 0 && m.regs().pc == code,
          "element-zero fault preserves vl and vstart and leaves the instruction unretired");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA5,
          "element-zero fault leaves the destination element unchanged");
}

CVMT_CASE(vector_fault_only_first_vstart_at_or_past_vl_skips_access) {
    vm64 m{0x4000};
    configure(m, 1u << 6, 2u); // e8,m1, vta=1; no body elements at vstart=vl.
    m.regs().x.st(3, 0x5000); // Any attempted load must fault.
    m.regs().v.csr.vstart = 2;
    for (unsigned lane = 0; lane < 16; ++lane)
        set_byte(m.regs().v.reg, 8, lane, 0x40u + lane);

    check(!execute(m, vleff(8, 8, 3)),
          "fault-only-first load with vstart equal to vl skips memory access");
    bool unchanged = true;
    for (unsigned lane = 0; lane < 16; ++lane)
        unchanged = unchanged && get_byte(m.regs().v.reg, 8, lane) == 0x40u + lane;
    check(unchanged && m.regs().v.csr.vstart == 0 && m.regs().v.csr.vl == 2 &&
          m.regs().pc == code + 4,
          "empty fault-only-first load preserves the whole destination and retires");
}

CVMT_CASE(vector_fault_only_first_vstart_greater_than_vl_is_noop) {
    vm64 m{0x4000};
    configure(m, 1u << 6, 2u); // e8,m1, vta=1; vstart=3 remains below VLMAX=16.
    m.regs().x.st(3, 0x5000); // Invalid base: any attempted access must fault.
    for (unsigned lane = 0; lane < 16; ++lane)
        set_byte(m.regs().v.reg, 8, lane, 0x40u + lane);
    m.regs().v.csr.vstart = 3;

    check(!execute(m, vleff(8, 8, 3)),
          "scalar fault-only-first load with vstart greater than vl performs no access");
    bool unchanged = true;
    for (unsigned lane = 0; lane < 16; ++lane)
        unchanged = unchanged && get_byte(m.regs().v.reg, 8, lane) == 0x40u + lane;
    check(unchanged, "fault-only-first no-op preserves destination data, including tail");
    check(m.regs().v.csr.vstart == 0 && m.regs().v.csr.vl == 2 && m.regs().pc == code + 4,
          "fault-only-first no-op clears vstart, preserves vl, and advances PC");
}

CVMT_CASE(vector_fault_only_first_fault_suppression_vstart_and_gating) {
    vm64 m{0x4000};
    configure(m, 1u << 6, 4); // e8,m1, vta=1
    m.regs().x.st(3, 0x3FFE);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x11);
    m.regs().v.reg[0] = {0b0101, 0}; // lane 1 inactive; lane 2 faults
    set_byte(m.regs().v.reg, 8, 0, 0xAA);
    set_byte(m.regs().v.reg, 8, 1, 0xBB);
    auto trap = execute(m, vleff(8, 8, 3, false));
    check(!trap, "fault after element index zero is suppressed");
    check(m.regs().v.csr.vl == 2 && m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "suppressed fault trims vl to fault index, clears vstart, and retires");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x11 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xBB,
          "completed element commits while masked destination remains undisturbed");
    check(get_byte(m.regs().v.reg, 8, 2) == 0xFF &&
              get_byte(m.regs().v.reg, 8, 3) == 0xFF,
          "after vl trims to fault index, vta applies from the new vl");

    configure(m, 0, 3);
    m.regs().x.st(3, 0x3FFF);
    m.regs().v.reg[0] = {0b110, 0}; // first active lane is index 1 and faults
    trap = execute(m, vleff(8, 9, 3, false));
    check(!trap && m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0,
          "fault on the first active lane is suppressed when its element index is nonzero");

    configure(m, 0, 2);
    m.regs().x.st(3, 0x3FFF);
    m.regs().v.csr.vstart = 1;
    trap = execute(m, vleff(8, 10, 3));
    check(!trap && m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0 &&
              m.regs().pc == code + 4,
          "fault at a nonzero restarted element is suppressed and retires");

    configure(m, 0, 1);
    m.regs().x.st(3, 0x4000);
    set_byte(m.regs().v.reg, 11, 0, 0xA5);
    trap = execute(m, vleff(8, 11, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code,
          "fault at architectural element zero traps and leaves instruction unretired");
    m.regs().x.st(3, 0x2400);
    m.mem().template store<std::uint8_t>(0x2400, 0x5A);
    check(!execute(m, vleff(8, 11, 3)) && get_byte(m.regs().v.reg, 11, 0) == 0x5A,
          "element-zero fault can be restarted after repairing the mapping");

    configure(m, 0, 1);
    m.regs().v.csr.vtype = std::uint64_t{1} << 63;
    trap = execute(m, vleff(8, 8, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "fault-only-first rejects vill vtype");
    configure(m, 0, 1);
    trap = execute(m, vleff(64, 9, 3)); // e8,m1 gives EMUL=8; vd=9 is misaligned
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "fault-only-first validates EEW-derived EMUL alignment");

    vm64_no_v no_v{0x4000};
    no_v.mem().template store<std::uint32_t>(code, vleff(8, 8, 3));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "fault-only-first encoding is illegal when V is disabled");
}

CVMT_CASE(vector_fault_only_first_masked_vstart_fault_trims_vl_precisely) {
    vm64 m{0x4000};
    configure(m, 1u << 7, 4); // e8,m1; vma=1, vta=0.
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b1101u, 0}; // lane 1 masked; lanes 2 and 3 active.
    m.regs().x.st(3, 0x3FFE); // lane 2 faults at 0x4000.
    for (unsigned lane = 0; lane < 4; ++lane)
        set_byte(m.regs().v.reg, 8, lane, static_cast<std::uint8_t>(0xA0u + lane));

    check(!execute(m, vleff(8, 8, 3, false)),
          "fault after nonzero vstart is suppressed even when vstart lane is masked");
    check(m.regs().v.csr.vl == 2 && m.regs().v.csr.vstart == 0 &&
              m.regs().pc == code + 4,
          "suppressed fault trims vl to the active fault index and retires");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA0 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xFF,
          "prestart lane is preserved and masked vstart lane follows vma");
    check(get_byte(m.regs().v.reg, 8, 2) == 0xA2 &&
              get_byte(m.regs().v.reg, 8, 3) == 0xA3,
          "faulting body lane and tail remain undisturbed with vta clear");
}

CVMT_CASE(vlm_vsm_packed_mask_bytes_and_tail_agnostic) {
    vm64 m{0x4000};
    configure(m, 0, 17); // e8,m1; packed-mask length is ceil(17/8)=3 bytes.
    m.regs().x.st(3, 0x2200);
    m.mem().template store<std::uint8_t>(0x2200, 0x81);
    m.mem().template store<std::uint8_t>(0x2201, 0x42);
    m.mem().template store<std::uint8_t>(0x2202, 0xA5);
    for (unsigned i = 0; i < 16; ++i)
        set_byte(m.regs().v.reg, 0, i, 0x11);

    check(!execute(m, vlm(0, 3)), "vlm loads packed bytes into v0");
    check(get_byte(m.regs().v.reg, 0, 0) == 0x81 &&
              get_byte(m.regs().v.reg, 0, 1) == 0x42 &&
              get_byte(m.regs().v.reg, 0, 2) == 0xA5,
          "vlm copies ceil(vl/8) bytes in increasing address order");
    check(get_byte(m.regs().v.reg, 0, 3) == 0xFF &&
              get_byte(m.regs().v.reg, 0, 15) == 0xFF,
          "vlm tail bytes are agnostic even when vta is clear");

    set_byte(m.regs().v.reg, 0, 0, 0xD3);
    set_byte(m.regs().v.reg, 0, 1, 0x6C);
    set_byte(m.regs().v.reg, 0, 2, 0xF0);
    check(!execute(m, vsm(0, 3)), "vsm stores packed bytes from v0");
    check(m.mem().template load<std::uint8_t>(0x2200).value == 0xD3 &&
              m.mem().template load<std::uint8_t>(0x2201).value == 0x6C &&
              m.mem().template load<std::uint8_t>(0x2202).value == 0xF0,
          "vsm preserves packed mask byte order and contents");
}

CVMT_CASE(vlm_vsm_non_byte_aligned_vl_stops_at_packed_length) {
    vm64 m{0x4000};
    configure(m, 0, 9); // e8,m1, vta=0; ceil(vl/8) is two bytes.
    m.regs().x.st(3, 0x3FFE); // Exactly two bytes remain in RAM.
    m.mem().template store<std::uint8_t>(0x3FFE, 0x96);
    m.mem().template store<std::uint8_t>(0x3FFF, 0xA5);
    for (unsigned i = 0; i < 16; ++i)
        set_byte(m.regs().v.reg, 9, i, 0x11);

    check(!execute(m, vlm(9, 3)), "vlm with vl=9 reads exactly two packed bytes");
    check(get_byte(m.regs().v.reg, 9, 0) == 0x96 &&
              get_byte(m.regs().v.reg, 9, 1) == 0xA5,
          "vlm preserves all bits of the final partially used packed byte");
    check(get_byte(m.regs().v.reg, 9, 2) == 0xFF &&
              get_byte(m.regs().v.reg, 9, 15) == 0xFF,
          "vlm makes bytes after ceil(vl/8) agnostic even when vta is clear");

    set_byte(m.regs().v.reg, 9, 0, 0x35);
    set_byte(m.regs().v.reg, 9, 1, 0x6A);
    check(!execute(m, vsm(9, 3)), "vsm with vl=9 writes exactly two packed bytes");
    check(m.mem().template load<std::uint8_t>(0x3FFE).value == 0x35 &&
              m.mem().template load<std::uint8_t>(0x3FFF).value == 0x6A,
          "vsm stores the complete final partially used packed byte");
}

CVMT_CASE(vlm_vsm_vstart_fault_restart_and_disabled_gate) {
    vm64 m{0x4000};
    configure(m, 0, 24); // three packed bytes
    m.regs().x.st(3, 0x3FFF);
    m.mem().template store<std::uint8_t>(0x3FFF, 0x19);
    m.regs().v.csr.vstart = 1;
    set_byte(m.regs().v.reg, 9, 0, 0xAA);
    auto trap = execute(m, vlm(9, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "vlm reports a fault at the first unavailable packed byte");
    check(m.regs().v.csr.vstart == 1 && m.regs().pc == code &&
              get_byte(m.regs().v.reg, 9, 0) == 0xAA,
          "vlm fault records byte-index vstart and preserves earlier state");
    m.regs().x.st(3, 0x2400);
    m.mem().template store<std::uint8_t>(0x2401, 0x27);
    m.mem().template store<std::uint8_t>(0x2402, 0x38);
    check(!execute(m, vlm(9, 3)), "vlm restarts from the faulting byte");
    check(get_byte(m.regs().v.reg, 9, 0) == 0xAA &&
              get_byte(m.regs().v.reg, 9, 1) == 0x27 &&
              get_byte(m.regs().v.reg, 9, 2) == 0x38 &&
              m.regs().v.csr.vstart == 0,
          "vlm restart preserves prestart bytes and completes remaining bytes");

    configure(m, 0, 16);
    m.regs().x.st(3, 0x3FFF);
    set_byte(m.regs().v.reg, 10, 0, 0x51);
    set_byte(m.regs().v.reg, 10, 1, 0x62);
    trap = execute(m, vsm(10, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "vsm fault records the failing byte and leaves PC unchanged");
    m.regs().x.st(3, 0x2500);
    check(!execute(m, vsm(10, 3)), "vsm resumes at its faulting byte");
    check(m.mem().template load<std::uint8_t>(0x3FFF).value == 0x51 &&
              m.mem().template load<std::uint8_t>(0x2501).value == 0x62 &&
              m.regs().v.csr.vstart == 0,
          "vsm restart preserves the completed byte and stores from saved vstart");

    configure(m, 0, 0);
    m.regs().x.st(3, 0x3FFF);
    set_byte(m.regs().v.reg, 11, 0, 0xA7);
    check(!execute(m, vlm(11, 3)), "vlm with vl=0 performs no access");
    check(get_byte(m.regs().v.reg, 11, 0) == 0xA7,
          "vlm with vl=0 leaves destination and tail unchanged");

    configure(m, 0, 8);
    m.regs().v.csr.vstart = 1; // vstart equals ceil(vl/8)
    set_byte(m.regs().v.reg, 11, 0, 0xB8);
    set_byte(m.regs().v.reg, 11, 1, 0xC9);
    check(!execute(m, vlm(11, 3)), "vlm with vstart at byte length performs no access");
    check(get_byte(m.regs().v.reg, 11, 0) == 0xB8 &&
              get_byte(m.regs().v.reg, 11, 1) == 0xC9,
          "vlm with vstart at byte length leaves destination and tail unchanged");

    configure(m, 0, 1);
    m.regs().v.csr.vtype = std::uint64_t{1} << 63; // vill for RV64
    set_byte(m.regs().v.reg, 12, 0, 0x5A);
    trap = execute(m, vlm(12, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
              get_byte(m.regs().v.reg, 12, 0) == 0x5A,
          "vlm is illegal with vill and leaves its destination unchanged");
    trap = execute(m, vsm(12, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "vsm is illegal with vill");

    vm64_no_v no_v{0x4000};
    no_v.mem().template store<std::uint32_t>(code, vlm(1, 3));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "vlm is illegal when V is disabled");
    no_v.mem().template store<std::uint32_t>(code, vsm(1, 3));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "vsm is illegal when V is disabled");
}

CVMT_CASE(vle8_vse8_round_trip_and_element_groups) {
    vm64 m{0x4000};
    configure(m, 0, 6); // e8,m1
    m.regs().x.st(3, 0x2000);
    for (unsigned i = 0; i < 6; ++i)
        m.mem().template store<std::uint8_t>(0x2000 + i, static_cast<std::uint8_t>(0x30 + i));
    for (unsigned i = 0; i < 16; ++i)
        set_byte(m.regs().v.reg, 4, i, 0xA5);
    check(!execute(m, vle8(4, 3)), "vle8.v loads active bytes");
    for (unsigned i = 0; i < 6; ++i)
        check(get_byte(m.regs().v.reg, 4, i) == 0x30 + i, "vle8.v maps each byte into vd");

    m.regs().x.st(3, 0x2100);
    check(!execute(m, vse8(4, 3)), "vse8.v stores bytes from vs3");
    for (unsigned i = 0; i < 6; ++i)
        check(m.mem().template load<std::uint8_t>(0x2100 + i).value == 0x30 + i,
              "vse8.v writes the matching byte to memory");

    // e16,m2 yields EMUL=1; bytes still map as consecutive 8-bit slices.
    configure(m, (1u << 3) | 2u, 4);
    m.regs().x.st(3, 0x2200);
    for (unsigned i = 0; i < 4; ++i)
        m.mem().template store<std::uint8_t>(0x2200 + i, static_cast<std::uint8_t>(0x80 + i));
    check(!execute(m, vle8(8, 3)), "vle8.v accepts a legal e16,m2 type with EMUL=1");
    for (unsigned i = 0; i < 4; ++i)
        check(get_byte(m.regs().v.reg, 8, i) == 0x80 + i,
              "e16,m2 byte elements use consecutive byte slices");

    // e8,mf8 yields EMUL=1/8 and must not impose integer-group alignment.
    configure(m, 5, 2);
    m.regs().x.st(3, 0x2300);
    m.mem().template store<std::uint8_t>(0x2300, 0xE1);
    m.mem().template store<std::uint8_t>(0x2301, 0xE2);
    check(!execute(m, vle8(7, 3)), "fractional EMUL byte load accepts any register index");
    check(get_byte(m.regs().v.reg, 7, 0) == 0xE1 && get_byte(m.regs().v.reg, 7, 1) == 0xE2,
          "fractional EMUL bytes are placed in the selected physical register");
}

CVMT_CASE(vle8_mask_vstart_and_tail_policy) {
    vm64 m{0x4000};
    configure(m, (1u << 7) | (1u << 6), 4); // e8,m1, vma=1, vta=1
    m.regs().x.st(3, 0x3FFD);
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0101, 0}; // element 1 and 3 inactive
    for (unsigned i = 0; i < 16; ++i)
        set_byte(m.regs().v.reg, 5, i, 0x5A);
    m.mem().template store<std::uint8_t>(0x3FFF, 0x61);
    check(!execute(m, vle8(5, 3, false)), "masked load skips inactive addresses beyond RAM");
    check(get_byte(m.regs().v.reg, 5, 0) == 0x5A,
          "prestart elements remain unchanged");
    check(get_byte(m.regs().v.reg, 5, 1) == 0xFF,
          "inactive elements follow vma agnostic policy");
    check(get_byte(m.regs().v.reg, 5, 2) == 0x61,
          "active element is loaded after an inactive element");
    check(get_byte(m.regs().v.reg, 5, 3) == 0xFF,
          "masked-off active element follows vma agnostic policy");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "successful masked load clears vstart and advances PC");

    configure(m, (1u << 6) | 5u, 1); // e8,mf8, vta=1: tail reaches byte 16
    m.regs().x.st(3, 0x2400);
    m.mem().template store<std::uint8_t>(0x2400, 0x19);
    for (unsigned i = 0; i < 16; ++i)
        set_byte(m.regs().v.reg, 6, i, 0x55);
    check(!execute(m, vle8(6, 3)), "fractional EMUL load applies tail policy");
    check(get_byte(m.regs().v.reg, 6, 0) == 0x19, "fractional EMUL loaded element is retained");
    for (unsigned i = 1; i < 16; ++i)
        check(get_byte(m.regs().v.reg, 6, i) == 0xFF,
              "fractional EMUL tail agnosticism covers the physical register tail");
}

CVMT_CASE(vector_unit_stride_address_wraps_at_xlen_during_restart) {
    vm64 m{0x4000};
    configure(m, 0, 2); // e8,m1; lane 1 wraps from UINT64_MAX to address 0.
    m.regs().x.st(3, ~std::uint64_t{0});
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[8][0] = 0x00A0;
    m.mem().template store<std::uint8_t>(0, 0x5A);
    check(!execute(m, vle8(8, 3)),
          "unit-stride load resumes at a lane whose XLEN address addition wraps");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA0 &&
              get_byte(m.regs().v.reg, 8, 1) == 0x5A &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "wrapped unit-stride load preserves prestart data and retires");

    m.regs().x.st(3, ~std::uint64_t{0});
    m.regs().v.csr.vstart = 1;
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xC7);
    check(!execute(m, vse8(8, 3)),
          "unit-stride store resumes at a lane whose XLEN address addition wraps");
    check(m.mem().template load<std::uint8_t>(0).value == 0xC7 &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "wrapped unit-stride store writes address zero and retires");
}

CVMT_CASE(vector_indexed_address_wraps_at_xlen_during_restart) {
    vm64 m{0x4000};
    configure(m, 0, 2); // e8,m1; lane 1's one-byte offset wraps UINT64_MAX to address zero.
    m.regs().x.st(3, ~std::uint64_t{0});
    set_vector_element(m.regs().v.reg, 16, 1, 8, 1);
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[8][0] = 0x00A0;
    m.mem().template store<std::uint8_t>(0, 0x5A);
    check(!execute(m, indexed(8, false, 8, 3, 16)),
          "indexed load resumes at a lane whose XLEN address addition wraps");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA0 &&
              get_byte(m.regs().v.reg, 8, 1) == 0x5A &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "wrapped indexed load preserves prestart data and retires");

    m.regs().x.st(3, ~std::uint64_t{0});
    m.regs().v.csr.vstart = 1;
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xC7);
    check(!execute(m, indexed(8, true, 8, 3, 16)),
          "indexed store resumes at a lane whose XLEN address addition wraps");
    check(m.mem().template load<std::uint8_t>(0).value == 0xC7 &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "wrapped indexed store writes address zero and retires");
}

CVMT_CASE(unit_stride_vstart_at_or_past_vl_suppresses_all_access_and_writes) {
    vm64 m{0x4000};
    configure(m, (1u << 6), 3); // e8,m1, vta=1
    m.regs().x.st(3, 0x5000); // outside RAM: any attempted access must fault

    for (const std::uint64_t start : {3u, 4u}) {
        m.regs().v.csr.vstart = start;
        for (unsigned i = 0; i < 16; ++i)
            set_byte(m.regs().v.reg, 5, i, static_cast<std::uint8_t>(0x40 + i));
        check(!execute(m, vle8(5, 3)), "vle8 with vstart at or beyond vl performs no memory access");
        bool unchanged = m.regs().pc == code + 4 && m.regs().v.csr.vstart == 0;
        for (unsigned i = 0; i < 16; ++i)
            unchanged = unchanged && get_byte(m.regs().v.reg, 5, i) == 0x40 + i;
        check(unchanged,
              "vle8 clears vstart and preserves every destination byte, including agnostic tail");

        m.regs().v.csr.vstart = start;
        for (unsigned i = 0; i < 16; ++i)
            set_byte(m.regs().v.reg, 6, i, static_cast<std::uint8_t>(0x80 + i));
        check(!execute(m, vse8(6, 3)), "vse8 with vstart at or beyond vl performs no memory access");
        check(m.regs().pc == code + 4 && m.regs().v.csr.vstart == 0,
              "vse8 with no body elements clears vstart and retires normally");
    }
}

CVMT_CASE(vector_memory_partial_fault_restart_and_store_mask) {
    vm64 m{0x4000};
    configure(m, 0, 4);
    m.regs().x.st(3, 0x3FFE);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x11);
    m.mem().template store<std::uint8_t>(0x3FFF, 0x22);
    m.regs().v.csr.vstart = 0;
    auto trap = execute(m, vle8(8, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "load returns the original memory fault at the first invalid active element");
    check(m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "partial load records the failing element and leaves PC unchanged");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x11 && get_byte(m.regs().v.reg, 8, 1) == 0x22,
          "partial load preserves elements completed before the fault");

    // Repair the effective base and restart at the saved element index.
    m.regs().x.st(3, 0x2500);
    m.mem().template store<std::uint8_t>(0x2502, 0x33);
    m.mem().template store<std::uint8_t>(0x2503, 0x44);
    check(!execute(m, vle8(8, 3)), "restarted load resumes at vstart");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x11 && get_byte(m.regs().v.reg, 8, 1) == 0x22 &&
              get_byte(m.regs().v.reg, 8, 2) == 0x33 && get_byte(m.regs().v.reg, 8, 3) == 0x44,
          "restart retains earlier elements and loads the remaining elements");

    configure(m, 0, 2);
    m.regs().x.st(3, 0x3FFF);
    m.regs().v.reg[0] = {0b01, 0}; // element 1 masked off
    set_byte(m.regs().v.reg, 9, 0, 0xA1);
    set_byte(m.regs().v.reg, 9, 1, 0xB2);
    check(!execute(m, vse8(9, 3, false)), "masked store skips invalid inactive address");
    check(m.mem().template load<std::uint8_t>(0x3FFF).value == 0xA1,
          "active store writes its source byte");
}

CVMT_CASE(vector_unit_stride_store_nonzero_vstart_fault_restart) {
    vm64 m{0x4000};
    configure(m, 0, 4);
    m.regs().x.st(3, 0x3FFE);
    m.regs().v.csr.vstart = 1;
    for (unsigned lane = 0; lane < 4; ++lane)
        set_byte(m.regs().v.reg, 8, lane, static_cast<std::uint8_t>(0xA0 + lane));
    m.mem().template store<std::uint8_t>(0x3FFE, 0x51);
    m.mem().template store<std::uint8_t>(0x3FFF, 0x52);

    auto trap = execute(m, vse8(8, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "unit-stride store faults when active lane 2 reaches the end of RAM");
    check(m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "unit-stride store fault records lane 2 and leaves the instruction unretired");
    check(m.mem().template load<std::uint8_t>(0x3FFE).value == 0x51 &&
              m.mem().template load<std::uint8_t>(0x3FFF).value == 0xA1,
          "unit-stride store skips prestart lane 0 and commits lane 1 before the fault");

    m.regs().x.st(3, 0x2400);
    m.mem().template store<std::uint8_t>(0x2400, 0x61);
    m.mem().template store<std::uint8_t>(0x2401, 0x62);
    check(!execute(m, vse8(8, 3)), "unit-stride store restarts at the saved faulting lane");
    check(m.mem().template load<std::uint8_t>(0x2400).value == 0x61 &&
              m.mem().template load<std::uint8_t>(0x2401).value == 0x62 &&
              m.mem().template load<std::uint8_t>(0x2402).value == 0xA2 &&
              m.mem().template load<std::uint8_t>(0x2403).value == 0xA3,
          "unit-stride store restart preserves prestart memory and writes lanes 2 and 3");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "successful unit-stride store restart clears vstart and retires");
}

CVMT_CASE(vector_byte_load_rejects_nonordinary_encodings_and_bad_emul) {
    vm64 m{0x4000};
    configure(m, 0, 1);
    m.regs().x.st(3, 0x2000);
    // lumop=0x10 is vle8ff.v; the other fixed fields remain unit-stride.
    auto trap = execute(m, vle8(4, 3) | (0x10u << 20));
    check(!trap, "fault-only-first encoding routes to the dedicated handler");

    configure(m, (3u << 3), 1); // e64,m1 gives the minimum legal byte EMUL=1/8.
    trap = execute(m, vle8(4, 3));
    check(!trap, "minimum legal byte EMUL=1/8 is accepted");

    configure(m, 2u, 1); // e8,m2 -> byte EMUL=2
    trap = execute(m, vle8(3, 3)); // integer EMUL=2 requires even vd.
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "integer EMUL group alignment is checked before memory access");

    configure(m, 0, 1);
    trap = execute(m, vle8(0, 3, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked vector load with vd=v0 is rejected");
}


CVMT_CASE(vle16_vse16_round_trip_and_emul) {
    vm64 m{0x4000};
    configure(m, 0, 3); // e8,m1 => EEW=16 gives EMUL=2.
    m.regs().x.st(3, 0x2000);
    m.mem().template store<std::uint8_t>(0x2000, 0x34);
    m.mem().template store<std::uint8_t>(0x2001, 0x12);
    m.mem().template store<std::uint8_t>(0x2002, 0xCD);
    m.mem().template store<std::uint8_t>(0x2003, 0xAB);
    check(!execute(m, vle16(8, 3)), "vle16.v accepts EMUL=2 when LMUL=1");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x34 && get_byte(m.regs().v.reg, 8, 1) == 0x12 &&
              get_byte(m.regs().v.reg, 8, 2) == 0xCD && get_byte(m.regs().v.reg, 8, 3) == 0xAB,
          "vle16.v maps loaded halfwords into little-endian vector bytes across the EMUL group");

    m.regs().x.st(3, 0x2100);
    check(!execute(m, vse16(8, 3)), "vse16.v stores 16-bit elements");
    check(m.mem().template load<std::uint8_t>(0x2100).value == 0x34 &&
              m.mem().template load<std::uint8_t>(0x2101).value == 0x12 &&
              m.mem().template load<std::uint8_t>(0x2102).value == 0xCD &&
              m.mem().template load<std::uint8_t>(0x2103).value == 0xAB,
          "vse16.v writes each element in little-endian byte order at a two-byte stride");

    // e32,mf2 gives EMUL=1/4; tail reaches max(VLMAX=2, VLEN/16=8).
    configure(m, (2u << 3) | 7u | (1u << 6), 1);
    m.regs().x.st(3, 0x2200);
    m.mem().template store<std::uint16_t>(0x2200, 0xBEEF);
    for (unsigned i = 0; i < 8; ++i) {
        set_byte(m.regs().v.reg, 6, i * 2, 0x55);
        set_byte(m.regs().v.reg, 6, i * 2 + 1, 0x55);
    }
    check(!execute(m, vle16(6, 3)), "vle16.v accepts legal fractional EMUL");
    check(get_byte(m.regs().v.reg, 6, 0) == 0xEF && get_byte(m.regs().v.reg, 6, 1) == 0xBE,
          "fractional EMUL load writes its active element");
    for (unsigned i = 1; i < 8; ++i)
        check(get_byte(m.regs().v.reg, 6, i * 2) == 0xFF &&
                  get_byte(m.regs().v.reg, 6, i * 2 + 1) == 0xFF,
              "fractional EMUL tail policy covers the physical register tail");
}

CVMT_CASE(vle16_mask_and_partial_fault_restart) {
    vm64 m{0x4000};
    configure(m, 0, 3); // e8,m1 => EMUL=2
    m.regs().x.st(3, 0x3FFC);
    m.mem().template store<std::uint16_t>(0x3FFC, 0x1234);
    m.mem().template store<std::uint16_t>(0x3FFE, 0x5678);
    auto trap = execute(m, vle16(8, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "vle16.v returns the fault on the first inaccessible halfword");
    check(m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "halfword load fault records element vstart and leaves PC unchanged");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x34 && get_byte(m.regs().v.reg, 8, 1) == 0x12 &&
              get_byte(m.regs().v.reg, 8, 2) == 0x78 && get_byte(m.regs().v.reg, 8, 3) == 0x56,
          "halfword load retains completed elements before the fault");

    m.regs().x.st(3, 0x2300);
    m.mem().template store<std::uint16_t>(0x2304, 0x9ABC);
    check(!execute(m, vle16(8, 3)), "vle16.v restarts at the saved element index");
    check(get_byte(m.regs().v.reg, 8, 4) == 0xBC && get_byte(m.regs().v.reg, 8, 5) == 0x9A,
          "restarted halfword load writes the element at vstart");

    configure(m, 0, 2);
    m.regs().x.st(3, 0x3FFE);
    m.regs().v.reg[0] = {0b01, 0}; // element 1 is masked off
    check(!execute(m, vle16(8, 3, false)), "masked vle16.v skips inaccessible inactive element");
}

CVMT_CASE(vle32_vse32_and_vle64_vse64_round_trip_and_emul) {
    vm64 m{0x4000};
    m.regs().x.st(3, 0x2000);

    // e8,m1 gives EMUL=4 for EEW=32; each word occupies four adjacent bytes.
    configure(m, 0, 2);
    m.mem().template store<std::uint32_t>(0x2000, 0x89ABCDEFu);
    m.mem().template store<std::uint32_t>(0x2004, 0x01234567u);
    check(!execute(m, vle32(8, 3)), "vle32.v loads words with EMUL=4 for e8,m1");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xEF &&
              get_byte(m.regs().v.reg, 8, 1) == 0xCD &&
              get_byte(m.regs().v.reg, 8, 2) == 0xAB &&
              get_byte(m.regs().v.reg, 8, 3) == 0x89 &&
              get_byte(m.regs().v.reg, 8, 4) == 0x67 &&
              get_byte(m.regs().v.reg, 8, 5) == 0x45 &&
              get_byte(m.regs().v.reg, 8, 6) == 0x23 &&
              get_byte(m.regs().v.reg, 8, 7) == 0x01,
          "vle32.v maps little-endian elements across the EMUL register group");
    m.regs().x.st(3, 0x2100);
    check(!execute(m, vse32(8, 3)), "vse32.v stores 32-bit elements");
    check(m.mem().template load<std::uint32_t>(0x2100).value == 0x89ABCDEFu &&
              m.mem().template load<std::uint32_t>(0x2104).value == 0x01234567u,
          "vse32.v round-trips words at four-byte strides");

    // e64,m1 gives EMUL=1 for EEW=64.
    configure(m, 3u << 3, 2);
    m.regs().x.st(3, 0x2200);
    m.mem().template store<std::uint64_t>(0x2200, 0xFEDCBA9876543210ull);
    m.mem().template store<std::uint64_t>(0x2208, 0x0123456789ABCDEFull);
    check(!execute(m, vle64(12, 3)), "vle64.v loads doublewords with EMUL=1 for e64,m1");
    for (unsigned i = 0; i < 8; ++i) {
        check(get_byte(m.regs().v.reg, 12, i) == ((0xFEDCBA9876543210ull >> (i * 8)) & 0xFF),
              "vle64.v maps the first little-endian element");
        check(get_byte(m.regs().v.reg, 12, 8 + i) == ((0x0123456789ABCDEFull >> (i * 8)) & 0xFF),
              "vle64.v maps the second little-endian element");
    }
    m.regs().x.st(3, 0x2300);
    check(!execute(m, vse64(12, 3)), "vse64.v stores 64-bit elements");
    check(m.mem().template load<std::uint64_t>(0x2300).value == 0xFEDCBA9876543210ull &&
              m.mem().template load<std::uint64_t>(0x2308).value == 0x0123456789ABCDEFull,
          "vse64.v round-trips doublewords at eight-byte strides");

    // e32,m1 changes EEW=32 to EMUL=1.
    configure(m, 2u << 3, 1);
    m.regs().x.st(3, 0x2400);
    m.mem().template store<std::uint32_t>(0x2400, 0xA1B2C3D4u);
    check(!execute(m, vle32(5, 3)), "vle32.v handles EMUL=1 when SEW matches EEW");
    check(get_byte(m.regs().v.reg, 5, 0) == 0xD4 &&
              get_byte(m.regs().v.reg, 5, 1) == 0xC3 &&
              get_byte(m.regs().v.reg, 5, 2) == 0xB2 &&
              get_byte(m.regs().v.reg, 5, 3) == 0xA1,
          "SEW=EEW maps one word into one physical register");
}


CVMT_CASE(zicclsm_vector_unaligned_halfword_access) {
    vm64_zicclsm m{0x4000};
    configure(m, 1u << 3, 2); // e16,m1
    m.regs().x.st(3, 0x2001); // deliberately unaligned
    m.mem().template store<std::uint8_t>(0x2001, 0x34);
    m.mem().template store<std::uint8_t>(0x2002, 0x12);
    m.mem().template store<std::uint8_t>(0x2003, 0xCD);
    m.mem().template store<std::uint8_t>(0x2004, 0xAB);
    check(!execute(m, vle16(8, 3)), "Zicclsm vector load accepts unaligned unit-stride halfwords");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x34 && get_byte(m.regs().v.reg, 8, 1) == 0x12 &&
              get_byte(m.regs().v.reg, 8, 2) == 0xCD && get_byte(m.regs().v.reg, 8, 3) == 0xAB,
          "unaligned vector halfwords are loaded with the expected little-endian bytes");

    m.regs().x.st(3, 0x2101);
    check(!execute(m, vse16(8, 3)), "Zicclsm vector store accepts unaligned halfwords");
    check(m.mem().template load<std::uint8_t>(0x2101).value == 0x34 &&
              m.mem().template load<std::uint8_t>(0x2102).value == 0x12 &&
              m.mem().template load<std::uint8_t>(0x2103).value == 0xCD &&
              m.mem().template load<std::uint8_t>(0x2104).value == 0xAB,
          "unaligned vector halfwords are stored at the expected byte addresses");

    configure(m, 2u << 3, 1); // e32,m1
    m.regs().x.st(3, 0x2201);
    m.mem().template store<std::uint32_t>(0x2201, 0x12345678u);
    check(!execute(m, vle32(8, 3)), "Zicclsm vector word load accepts an unaligned base");
    m.regs().x.st(3, 0x2301);
    check(!execute(m, vse32(8, 3)), "Zicclsm vector word store accepts an unaligned base");
    check(m.mem().template load<std::uint32_t>(0x2301).value == 0x12345678u,
          "unaligned vector word store preserves its value");

    configure(m, 3u << 3, 1); // e64,m1
    m.regs().x.st(3, 0x2401);
    m.mem().template store<std::uint64_t>(0x2401, 0x0123456789ABCDEFull);
    check(!execute(m, vle64(8, 3)), "Zicclsm vector doubleword load accepts an unaligned base");
    m.regs().x.st(3, 0x2501);
    check(!execute(m, vse64(8, 3)), "Zicclsm vector doubleword store accepts an unaligned base");
    check(m.mem().template load<std::uint64_t>(0x2501).value == 0x0123456789ABCDEFull,
          "unaligned vector doubleword store preserves its value");
}

CVMT_CASE(zicclsm_vector_unaligned_strided_halfword_access) {
    vm64_zicclsm m{0x4000};
    configure(m, 1u << 3, 2); // e16,m1; two strided halfword lanes.
    m.regs().x.st(3, 0x2601); // Both element addresses remain unaligned.
    m.regs().x.st(4, 4);
    m.mem().template store<std::uint8_t>(0x2601, 0x34);
    m.mem().template store<std::uint8_t>(0x2602, 0x12);
    m.mem().template store<std::uint8_t>(0x2605, 0xCD);
    m.mem().template store<std::uint8_t>(0x2606, 0xAB);
    check(!execute(m, strided(16, false, 8, 3, 4)),
          "Zicclsm strided load accepts unaligned halfword element addresses");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1234 &&
              get_vector_element(m.regs().v.reg, 8, 1, 16) == 0xABCD,
          "strided halfword load returns little-endian values from both unaligned addresses");

    set_vector_element(m.regs().v.reg, 8, 0, 16, 0x5678);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0x9ABC);
    check(!execute(m, strided(16, true, 8, 3, 4)),
          "Zicclsm strided store accepts unaligned halfword element addresses");
    check(m.mem().template load<std::uint8_t>(0x2601).value == 0x78 &&
              m.mem().template load<std::uint8_t>(0x2602).value == 0x56 &&
              m.mem().template load<std::uint8_t>(0x2605).value == 0xBC &&
              m.mem().template load<std::uint8_t>(0x2606).value == 0x9A,
          "strided halfword store writes little-endian bytes at both unaligned addresses");
}
CVMT_CASE(supm_vector_unit_stride_masks_tagged_pointer) {
    vm64_supm m{0x4000};
    m.regs().upm.set_pmlen(7);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mstatus,
                       cvm2::detail::reg::status_bits::mprv | cvm2::detail::reg::status_bits::vs);
    m.regs().x.st(3, 0xFE00'0000'0000'2000ull);
    m.regs().v.csr.vtype = 0;
    m.regs().v.csr.vl = 2;
    m.mem().template store<std::uint8_t>(0x2000, 0xA6);
    m.mem().template store<std::uint8_t>(0x2001, 0x5C);
    check(!execute(m, vle8(4, 3)), "Supm vector load masks an MPRV-selected U pointer");
    check(get_byte(m.regs().v.reg, 4, 0) == 0xA6 && get_byte(m.regs().v.reg, 4, 1) == 0x5C,
          "tagged vector load reaches bytes at the masked address");

    m.regs().x.st(3, 0xFE00'0000'0000'2100ull);
    check(!execute(m, vse8(4, 3)), "Supm vector store masks the same tagged pointer");
    check(m.mem().template load<std::uint8_t>(0x2100).value == 0xA6 &&
              m.mem().template load<std::uint8_t>(0x2101).value == 0x5C,
          "tagged vector store writes through the masked address");
}

CVMT_CASE(supm_vector_indexed_segment_masks_each_tagged_field_address) {
    vm64_supm m{0x4000};
    m.regs().upm.set_pmlen(7);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mstatus,
                       cvm2::detail::reg::status_bits::mprv | cvm2::detail::reg::status_bits::vs);
    configure(m, 0, 2); // e8,m1; two fields and two indexed segments.
    m.regs().x.st(3, 0xFE00'0000'0000'2000ull);
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 8);
    m.mem().template store<std::uint8_t>(0x2000, 0x31);
    m.mem().template store<std::uint8_t>(0x2001, 0x32);
    m.mem().template store<std::uint8_t>(0x2008, 0x41);
    m.mem().template store<std::uint8_t>(0x2009, 0x42);
    check(!execute(m, indexed_segment(8, 2, false, false, 8, 3, 16)),
          "Supm indexed segment load masks each tagged field address");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x31 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x32 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0x41 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0x42,
          "tagged indexed segment load resolves all fields through their masked addresses");
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0x51);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0x52);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0x61);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0x62);
    check(!execute(m, indexed_segment(8, 2, true, true, 8, 3, 16)),
          "Supm ordered indexed segment store masks each tagged field address");
    check(m.mem().template load<std::uint8_t>(0x2000).value == 0x51 &&
              m.mem().template load<std::uint8_t>(0x2001).value == 0x52 &&
              m.mem().template load<std::uint8_t>(0x2008).value == 0x61 &&
              m.mem().template load<std::uint8_t>(0x2009).value == 0x62,
          "tagged indexed segment store writes fields through their masked addresses");
}

CVMT_CASE(vector_unordered_indexed_load_store_all_widths) {
    vm64 m{0x4000};
    m.regs().x.st(3, 0x2200);
    for (const unsigned eew : {8u, 16u, 32u, 64u}) {
        const unsigned sew_code = eew == 8 ? 0u : eew == 16 ? 1u : eew == 32 ? 2u : 3u;
        configure(m, sew_code << 3, 3);
        m.regs().x.st(3, 0x2200);
        for (unsigned i = 0; i < 3; ++i) {
            set_vector_element(m.regs().v.reg, 16, i, 8, i * 8);
            if (eew == 8) m.mem().template store<std::uint8_t>(0x2200 + i * 8, 0x31 + i);
            else if (eew == 16) m.mem().template store<std::uint16_t>(0x2200 + i * 8, 0x1230 + i);
            else if (eew == 32) m.mem().template store<std::uint32_t>(0x2200 + i * 8, 0x12345670u + i);
            else m.mem().template store<std::uint64_t>(0x2200 + i * 8, 0x123456789ABCDEF0ull + i);
        }
        check(!execute(m, indexed(8, false, 8, 3, 16)), "vluxei load uses selected index/data EEW");
        const std::uint64_t expected = eew == 8 ? 0x33 : eew == 16 ? 0x1232 :
            eew == 32 ? 0x12345672u : 0x123456789ABCDEF2ull;
        check(get_vector_element(m.regs().v.reg, 8, 2, eew) == expected,
              "vluxei writes the indexed data lane");
        m.regs().x.st(3, 0x2300);
        check(!execute(m, indexed(8, true, 8, 3, 16)), "vsuxei store uses selected index/data EEW");
        std::uint64_t stored = 0;
        if (eew == 8) stored = m.mem().template load<std::uint8_t>(0x2310).value;
        else if (eew == 16) stored = m.mem().template load<std::uint16_t>(0x2310).value;
        else if (eew == 32) stored = m.mem().template load<std::uint32_t>(0x2310).value;
        else stored = m.mem().template load<std::uint64_t>(0x2310).value;
        check(stored == expected, "vsuxei writes the expected indexed value");
    }

    // Index EEW and data EEW are independent; index EMUL is fractional here.
    configure(m, 2u << 3, 2); // e32,m1, data EEW=32, index EEW=8
    m.regs().x.st(3, 0x2400);
    set_vector_element(m.regs().v.reg, 16, 0, 8, 4);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 12);
    m.mem().template store<std::uint32_t>(0x2404, 0xAABBCCDDu);
    m.mem().template store<std::uint32_t>(0x240C, 0x10203040u);
    check(!execute(m, indexed(8, false, 8, 3, 16)), "vluxei accepts distinct index and data EEW");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0xAABBCCDDu &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0x10203040u,
          "index offsets are zero extended and data lanes use data EEW");
}

CVMT_CASE(vector_unordered_indexed_all_index_ee_and_data_sew_combinations) {
    vm64 m{0x4000};
    m.regs().x.st(3, 0x2200);
    for (const unsigned index_eew : {8u, 16u, 32u, 64u}) {
        for (const unsigned data_sew : {8u, 16u, 32u, 64u}) {
            const unsigned sew_code = data_sew == 8 ? 0u : data_sew == 16 ? 1u :
                                      data_sew == 32 ? 2u : 3u;
            configure(m, sew_code << 3, 1); // LMUL=1; every index EEW gives legal EMUL.
            const std::uint64_t expected = data_sew == 8 ? 0xA5u :
                data_sew == 16 ? 0xBEEF : data_sew == 32 ? 0x89ABCDEFu :
                0x0123456789ABCDEFull;
            set_vector_element(m.regs().v.reg, 16, 0, index_eew, 0);
            if (data_sew == 8) m.mem().template store<std::uint8_t>(0x2200, expected);
            else if (data_sew == 16) m.mem().template store<std::uint16_t>(0x2200, expected);
            else if (data_sew == 32) m.mem().template store<std::uint32_t>(0x2200, expected);
            else m.mem().template store<std::uint64_t>(0x2200, expected);

            check(!execute(m, indexed(index_eew, false, 8, 3, 16)),
                  "vluxei width selects index EEW independently of data SEW");
            check(get_vector_element(m.regs().v.reg, 8, 0, data_sew) == expected,
                  "indexed load transfers the configured data SEW");
            m.regs().x.st(3, 0x2300);
            check(!execute(m, indexed(index_eew, true, 8, 3, 16)),
                  "vsuxei width selects index EEW independently of data SEW");
            std::uint64_t stored = 0;
            if (data_sew == 8) stored = m.mem().template load<std::uint8_t>(0x2300).value;
            else if (data_sew == 16) stored = m.mem().template load<std::uint16_t>(0x2300).value;
            else if (data_sew == 32) stored = m.mem().template load<std::uint32_t>(0x2300).value;
            else stored = m.mem().template load<std::uint64_t>(0x2300).value;
            check(stored == expected, "indexed store uses data SEW and the indexed address");
            m.regs().x.st(3, 0x2200);
        }
    }

    // Exercise fractional index EMUL with a wide index element.
    configure(m, (2u << 3) | 7u, 1); // e32,mf2; EI16 gives EMUL=1/4.
    set_vector_element(m.regs().v.reg, 16, 0, 16, 0);
    m.mem().template store<std::uint32_t>(0x2200, 0xFEDCBA98u);
    check(!execute(m, indexed(16, false, 8, 3, 16)),
          "EI16 accepts fractional EMUL=1/4");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0xFEDCBA98u,
          "fractional EI16 reads a 16-bit index element");

    configure(m, 2u, 1); // e8,m2; EI64 gives EMUL=16, which is reserved.
    auto trap = execute(m, indexed(64, false, 8, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed load rejects EMUL greater than eight");
    trap = execute(m, indexed(64, true, 8, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed store rejects EMUL greater than eight");

    configure(m, 3u << 3, 1); // e64,m1; EI8 gives EMUL=1/8.
    m.regs().x.st(3, 0x2400);
    for (unsigned i = 0; i < 128; ++i) {
        set_vector_element(m.regs().v.reg, 16, i, 8, i);
        m.mem().template store<std::uint8_t>(0x2400 + i, 255u - i);
    }
    m.regs().v.csr.vtype = 3u; // switch to e8,m8 for VLMAX=128
    m.regs().v.csr.vl = 128;
    // The EI8 snapshot has fixed capacity for the architectural VLMAX boundary.
    check(!execute(m, indexed(8, false, 8, 3, 16)),
          "EI8 indexed load handles VLMAX=128 without a heap snapshot");
    check(get_vector_element(m.regs().v.reg, 8, 127, 8) == 128,
          "EI8 indexed load snapshots the final VLMAX index");
}

CVMT_CASE(vector_unordered_indexed_wide_masks_and_fault_restart) {
    vm64 m{0x4000};
    for (const unsigned index_eew : {16u, 32u, 64u}) {
        configure(m, (2u << 3) | (1u << 7), 3); // e32,m1 with vma=1
        m.regs().x.st(3, 0x3FFC);
        set_vector_element(m.regs().v.reg, 16, 0, index_eew, 0);
        set_vector_element(m.regs().v.reg, 16, 1, index_eew, 0x80);
        set_vector_element(m.regs().v.reg, 16, 2, index_eew, 8);
        m.regs().v.reg[0] = {0b0101, 0}; // lane 1 is masked; lane 2 faults.
        m.mem().template store<std::uint32_t>(0x3FFC, 0x11223344u);
        m.regs().v.csr.vstart = 1;
        auto trap = execute(m, indexed(index_eew, false, 8, 3, 16, false));
        check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
              "wide-index masked load reaches the first active fault");
        check(m.regs().v.csr.vstart == 2 && m.regs().pc == code,
              "wide-index fault saves the element vstart and faulting PC");
        check(get_vector_element(m.regs().v.reg, 8, 1, 32) == 0xFFFFFFFFu,
              "wide-index masked lane follows vma");

        m.regs().x.st(3, 0x2500);
        m.mem().template store<std::uint32_t>(0x2508, 0xA1B2C3D4u);
        check(!execute(m, indexed(index_eew, false, 8, 3, 16, false)),
              "wide-index load restarts from the recorded vstart");
        check(get_vector_element(m.regs().v.reg, 8, 2, 32) == 0xA1B2C3D4u &&
                  m.regs().v.csr.vstart == 0,
              "wide-index restart completes the faulting lane and clears vstart");
    }
}

CVMT_CASE(vector_unordered_indexed_mask_fault_restart_and_overlap) {
    vm64 m{0x4000};
    configure(m, (1u << 7) | (1u << 6), 4); // e8,m1, vma=1, vta=1
    m.regs().x.st(3, 0x3FFE);
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 0x80);
    set_vector_element(m.regs().v.reg, 16, 2, 8, 2);
    set_vector_element(m.regs().v.reg, 16, 3, 8, 0x80);
    m.regs().v.reg[0] = {0b0101, 0};
    m.mem().template store<std::uint8_t>(0x3FFE, 0x41);
    m.regs().v.csr.vstart = 1;
    auto trap = execute(m, indexed(8, false, 8, 3, 16, false));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap), "indexed load faults on active lane");
    check(m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "indexed fault records lane and preserves faulting PC");
    check(get_byte(m.regs().v.reg, 8, 1) == 0xFF,
          "masked indexed lane follows vma during restart path");
    m.regs().x.st(3, 0x2500);
    set_vector_element(m.regs().v.reg, 16, 2, 8, 2);
    m.mem().template store<std::uint8_t>(0x2502, 0x52);
    check(!execute(m, indexed(8, false, 8, 3, 16, false)), "indexed load resumes at vstart");
    check(get_byte(m.regs().v.reg, 8, 2) == 0x52 && m.regs().v.csr.vstart == 0,
          "indexed restart completes and clears vstart");

    // With e32,m1, an e8 index has EMUL=mf4. Its overlap with a
    // wider destination is reserved because the index EMUL is below one.
    configure(m, 2u << 3, 2);
    m.regs().x.st(3, 0x2600);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 4);
    const auto fractional_overlap_before = m.regs().v.reg;
    const auto fractional_overlap = execute(m, indexed(8, false, 8, 3, 8));
    check(fractional_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*fractional_overlap) &&
              m.regs().v.reg == fractional_overlap_before,
          "indexed load rejects e32,m1 vd/index overlap with fractional index EMUL");

    // At e32,m4, the e8 index EMUL is m1. A low-end overlap is
    // illegal because a wider destination may overlap only the high end.
    configure(m, (2u << 3) | 2u, 16);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0);
    const auto low_overlap_before = m.regs().v.reg;
    const auto low_overlap = execute(m, indexed(8, false, 8, 3, 8));
    check(low_overlap && std::holds_alternative<cvm2::illegal_instruction>(*low_overlap) &&
              m.regs().v.reg == low_overlap_before,
          "indexed load rejects low-end overlap when the destination EEW is wider");

    // A high-end overlap is legal and the indices must be snapshotted before writes.
    configure(m, (2u << 3) | 2u, 16);
    m.regs().x.st(3, 0x2700);
    for (unsigned lane = 0; lane < 16; ++lane) {
        set_vector_element(m.regs().v.reg, 11, lane, 8, lane * 4u);
        m.mem().template store<std::uint32_t>(0x2700 + lane * 4u,
                                               0xA100'0000u + lane);
    }
    check(!execute(m, indexed(8, false, 8, 3, 11)),
          "indexed load accepts legal high-end e32,m4 overlap with e8 indices");
    bool high_overlap_loaded = true;
    for (unsigned lane = 0; lane < 16; ++lane)
        high_overlap_loaded &= get_vector_element(m.regs().v.reg, 8, lane, 32) ==
                               0xA100'0000u + lane;
    check(high_overlap_loaded,
          "legal high-end overlap uses the original snapshotted indices after writes");

    // If index EEW is wider, the destination may overlap only the low end
    // of the source index group.
    configure(m, 0, 16); // e8,m1; EI16 has EMUL=m2.
    const auto high_index_overlap_before = m.regs().v.reg;
    const auto high_index_overlap = execute(m, indexed(16, false, 9, 3, 8));
    check(high_index_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*high_index_overlap) &&
              m.regs().v.reg == high_index_overlap_before,
          "indexed load rejects high-end overlap when the destination EEW is narrower");

    m.regs().x.st(3, 0x2800);
    for (unsigned lane = 0; lane < 16; ++lane) {
        set_vector_element(m.regs().v.reg, 8, lane, 16, lane);
        m.mem().template store<std::uint8_t>(0x2800 + lane, 0xB0u + lane);
    }
    check(!execute(m, indexed(16, false, 8, 3, 8)),
          "indexed load accepts low-end overlap when the destination EEW is narrower");
    bool low_overlap_loaded = true;
    for (unsigned lane = 0; lane < 16; ++lane)
        low_overlap_loaded &= get_byte(m.regs().v.reg, 8, lane) == 0xB0u + lane;
    check(low_overlap_loaded,
          "legal low-end overlap reads the original wider index group before writes");
}


CVMT_CASE(vector_indexed_high_end_overlap_fault_restart_preserves_future_indices) {
    vm64 m{0x4000};
    configure(m, (3u << 3) | 3u, 16); // e64,m8, EI16 index EMUL=m2.

    for (const bool ordered : {false, true}) {
        configure(m, (3u << 3) | 3u, 16);
        m.regs().x.st(3, 0x3F90); // Lane 14 targets the first byte past memory.
        for (unsigned lane = 0; lane < 16; ++lane)
            set_vector_element(m.regs().v.reg, 14, lane, 16, lane * 8u);
        for (unsigned lane = 0; lane < 14; ++lane)
            m.mem().template store<std::uint64_t>(0x3F90 + lane * 8u,
                                                   0xA000'0000'0000'0000ull + lane);
        const auto inst = ordered ? ordered_indexed(16, false, 8, 3, 14)
                                  : indexed(16, false, 8, 3, 14);

        auto trap = execute(m, inst);
        check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
                  m.regs().v.csr.vstart == 14 && m.regs().pc == code,
              "legal high-end overlap records the faulting lane and preserves restart PC");
        check(get_vector_element(m.regs().v.reg, 14, 0, 16) != 0,
              "completed destination lanes overwrite already-consumed index slots");

        m.regs().x.st(3, 0x2000);
        m.mem().template store<std::uint64_t>(0x2070, 0xB000'0000'0000'000Eull);
        m.mem().template store<std::uint64_t>(0x2078, 0xB000'0000'0000'000Full);
        check(!execute(m, inst), "indexed load restarts with a legal high-end overlap");
        check(get_vector_element(m.regs().v.reg, 8, 14, 64) == 0xB000'0000'0000'000Eull &&
                  get_vector_element(m.regs().v.reg, 8, 15, 64) == 0xB000'0000'0000'000Full &&
                  m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
              "restart uses preserved future EI16 indices and retires both remaining lanes");
    }
}

CVMT_CASE(vector_ordered_indexed_width_mask_vstart_overlap_and_gating) {
    vm64 m{0x4000};
    m.regs().x.st(3, 0x2200);
    for (const unsigned index_eew : {8u, 16u, 32u, 64u}) {
        for (const unsigned data_sew : {8u, 16u, 32u, 64u}) {
            const unsigned sew_code = data_sew == 8 ? 0u : data_sew == 16 ? 1u :
                                      data_sew == 32 ? 2u : 3u;
            configure(m, sew_code << 3, 1);
            const std::uint64_t value = data_sew == 8 ? 0xA5u :
                data_sew == 16 ? 0xBEEFu : data_sew == 32 ? 0x89ABCDEFu :
                0x0123456789ABCDEFull;
            set_vector_element(m.regs().v.reg, 16, 0, index_eew, 4);
            if (data_sew == 8) m.mem().template store<std::uint8_t>(0x2204, value);
            else if (data_sew == 16) m.mem().template store<std::uint16_t>(0x2204, value);
            else if (data_sew == 32) m.mem().template store<std::uint32_t>(0x2204, value);
            else m.mem().template store<std::uint64_t>(0x2204, value);
            check(!execute(m, ordered_indexed(index_eew, false, 8, 3, 16)),
                  "vloxei selects index EEW independently of data SEW");
            check(get_vector_element(m.regs().v.reg, 8, 0, data_sew) == value,
                  "ordered indexed load transfers the selected data SEW");

            m.regs().x.st(3, 0x2300);
            check(!execute(m, ordered_indexed(index_eew, true, 8, 3, 16)),
                  "vsoxei selects index EEW independently of data SEW");
            std::uint64_t stored = 0;
            if (data_sew == 8) stored = m.mem().template load<std::uint8_t>(0x2304).value;
            else if (data_sew == 16) stored = m.mem().template load<std::uint16_t>(0x2304).value;
            else if (data_sew == 32) stored = m.mem().template load<std::uint32_t>(0x2304).value;
            else stored = m.mem().template load<std::uint64_t>(0x2304).value;
            check(stored == value, "ordered indexed store writes the selected data SEW");
            m.regs().x.st(3, 0x2200);
        }
    }

    // Repeated destinations expose the required lane order: lane 1's write wins.
    configure(m, 0, 2);
    m.regs().x.st(3, 0x2400);
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 0);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0x31);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0x42);
    check(!execute(m, ordered_indexed(8, true, 8, 3, 16)),
          "ordered indexed store accepts repeated element addresses");
    check(m.mem().template load<std::uint8_t>(0x2400).value == 0x42,
          "ordered indexed stores access duplicate addresses in lane order");

    configure(m, (1u << 6) | (1u << 7), 4); // e8,m1, vta/vma
    m.regs().x.st(3, 0x3FFE);
    m.regs().v.reg[0] = {0b0101, 0}; // lane 1 masked, lane 2 active, lane 3 masked
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 0x2000);
    set_vector_element(m.regs().v.reg, 16, 2, 8, 2);
    set_vector_element(m.regs().v.reg, 16, 3, 8, 0x3000);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA0);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xA1);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x51);
    m.regs().v.csr.vstart = 1;
    auto trap = execute(m, ordered_indexed(8, false, 8, 3, 16, false));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "ordered indexed load skips masked lane and records the active faulting lane");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA0 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xFF,
          "ordered indexed load preserves prestart and applies vma to the masked lane");
    m.regs().x.st(3, 0x2500);
    m.mem().template store<std::uint8_t>(0x2502, 0x62);
    check(!execute(m, ordered_indexed(8, false, 8, 3, 16, false)),
          "ordered indexed load restarts at vstart");
    check(get_byte(m.regs().v.reg, 8, 2) == 0x62 &&
              get_byte(m.regs().v.reg, 8, 3) == 0xFF && m.regs().v.csr.vstart == 0,
          "ordered indexed restart completes active lane and preserves mask policy");

    // Ordered indexed loads follow the same cross-EEW overlap rule.
    // EI16 has EMUL=m2 at e64,m8. A legal load may overlap the
    // destination's high two registers; moving that group down is illegal.
    configure(m, (3u << 3) | 3u, 16); // e64,m8; vl=16; EI16 EMUL=m2.
    m.regs().x.st(3, 0x2800);
    for (unsigned lane = 0; lane < 16; ++lane) {
        set_vector_element(m.regs().v.reg, 14, lane, 16, lane * 8u);
        m.mem().template store<std::uint64_t>(0x2800 + lane * 8u,
                                               0xC000'0000'0000'0000ull + lane);
    }
    check(!execute(m, ordered_indexed(16, false, 8, 3, 14)),
          "ordered indexed load accepts legal multi-register high-end overlap");
    bool ordered_high_overlap_loaded = true;
    for (unsigned lane = 0; lane < 16; ++lane)
        ordered_high_overlap_loaded &= get_vector_element(m.regs().v.reg, 8, lane, 64) ==
                                       0xC000'0000'0000'0000ull + lane;
    check(ordered_high_overlap_loaded,
          "ordered high-end overlap uses snapshotted indices after destination writes");

    configure(m, (3u << 3) | 3u, 1); // e64,m8; EI16 EMUL=m2.
    const auto ordered_low_overlap_before = m.regs().v.reg;
    trap = execute(m, ordered_indexed(16, false, 8, 3, 12));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
              m.regs().v.reg == ordered_low_overlap_before,
          "ordered indexed load rejects a multi-register low-end overlap");

    configure(m, 2u << 3, 2); // e32,m1; EI8 has fractional EMUL=mf4.
    m.regs().x.st(3, 0x2600);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 8);
    const auto ordered_overlap_before = m.regs().v.reg;
    trap = execute(m, ordered_indexed(8, false, 8, 3, 8));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
              m.regs().v.reg == ordered_overlap_before,
          "ordered indexed load rejects overlap with fractional-EMUL indices");

    configure(m, 2u, 1); // e8,m2; EI64 has reserved EMUL=16.
    trap = execute(m, ordered_indexed(64, false, 8, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "ordered indexed load rejects index EMUL greater than eight");
    configure(m, 0, 1);
    trap = execute(m, ordered_indexed(8, false, 0, 3, 16, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked ordered indexed load rejects vd=v0");
    trap = execute(m, ordered_indexed(8, false, 8, 3, 16) | (1u << 28));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "ordered indexed encoding rejects reserved mew");

    vm64_no_v no_v{0x4000};
    no_v.mem().template store<std::uint32_t>(code, ordered_indexed(8, false, 8, 3, 16));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "ordered indexed encoding is illegal when V is disabled");
}


CVMT_CASE(vector_ordered_indexed_load_ei32_high_end_overlap) {
    vm64 m{0x4000};
    configure(m, (3u << 3) | 3u, 16); // e64,m8; EI32 has EMUL=m4.
    m.regs().x.st(3, 0x2800);
    for (unsigned lane = 0; lane < 16; ++lane) {
        set_vector_element(m.regs().v.reg, 12, lane, 32, lane * 8u);
        m.mem().template store<std::uint64_t>(0x2800 + lane * 8u,
                                               0xD000'0000'0000'0000ull + lane);
    }
    check(!execute(m, ordered_indexed(32, false, 8, 3, 12)),
          "ordered indexed load accepts EI32 m4 overlap at the destination high end");
    bool loaded = true;
    for (unsigned lane = 0; lane < 16; ++lane)
        loaded &= get_vector_element(m.regs().v.reg, 8, lane, 64) ==
                  0xD000'0000'0000'0000ull + lane;
    check(loaded, "ordered EI32 high-end overlap loads using the original index group");

    // v8-v11 is aligned and overlaps the destination, but ends before vd's
    // high end (v15), so the encoding is illegal and must not write any lane.
    const auto before = m.regs().v.reg;
    const auto trap = execute(m, ordered_indexed(32, false, 8, 3, 8));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
              m.regs().v.reg == before,
          "ordered indexed load rejects non-high-end overlap without partial write");
}


CVMT_CASE(vector_indexed_segment_ordered_unordered_load_store_layout) {
    vm64 m{0x4000};
    for (const bool ordered : {false, true}) {
        configure(m, 0, 2); // e8,m1; EI8; two segments and two fields.
        m.regs().x.st(3, 0x2200);
        set_vector_element(m.regs().v.reg, 16, 0, 8, 4);
        set_vector_element(m.regs().v.reg, 16, 1, 8, 12);
        m.mem().template store<std::uint8_t>(0x2204, 0x11);
        m.mem().template store<std::uint8_t>(0x2205, 0x21);
        m.mem().template store<std::uint8_t>(0x220C, 0x12);
        m.mem().template store<std::uint8_t>(0x220D, 0x22);

        check(!execute(m, indexed_segment(8, 2, false, ordered, 8, 3, 16)),
              "ordered and unordered indexed segment loads execute");
        check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x11 &&
                  get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x21 &&
                  get_vector_element(m.regs().v.reg, 8, 1, 8) == 0x12 &&
                  get_vector_element(m.regs().v.reg, 9, 1, 8) == 0x22,
              "indexed segment load maps adjacent fields into consecutive vector registers");

        set_vector_element(m.regs().v.reg, 8, 0, 8, 0x31);
        set_vector_element(m.regs().v.reg, 9, 0, 8, 0x41);
        set_vector_element(m.regs().v.reg, 8, 1, 8, 0x32);
        set_vector_element(m.regs().v.reg, 9, 1, 8, 0x42);
        check(!execute(m, indexed_segment(8, 2, true, ordered, 8, 3, 16)),
              "ordered and unordered indexed segment stores execute");
        check(m.mem().template load<std::uint8_t>(0x2204).value == 0x31 &&
                  m.mem().template load<std::uint8_t>(0x2205).value == 0x41 &&
                  m.mem().template load<std::uint8_t>(0x220C).value == 0x32 &&
                  m.mem().template load<std::uint8_t>(0x220D).value == 0x42,
              "indexed segment store lays out each field after the indexed segment address");
    }
}

CVMT_CASE(vector_ordered_indexed_segment_store_duplicate_addresses_follow_lane_order) {
    vm64 m{0x4000};
    configure(m, (1u << 6) | (1u << 7), 3); // e8,m1; vta/vma; vl=3.
    m.regs().x.st(3, 0x2400);
    for (unsigned lane = 0; lane < 3; ++lane) {
        set_vector_element(m.regs().v.reg, 16, lane, 8, 0);
        set_vector_element(m.regs().v.reg, 8, lane, 8, 0x30u + lane);
        set_vector_element(m.regs().v.reg, 9, lane, 8, 0x60u + lane);
    }
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 masked.
    m.mem().template store<std::uint8_t>(0x2400, 0xA0);
    m.mem().template store<std::uint8_t>(0x2401, 0xA1);

    check(!execute(m, indexed_segment(8, 2, true, true, 8, 3, 16, false)),
          "ordered indexed segment store accepts repeated segment addresses with masking");
    check(m.mem().template load<std::uint8_t>(0x2400).value == 0x31 &&
              m.mem().template load<std::uint8_t>(0x2401).value == 0x61,
          "ordered indexed segment store lets the later active segment overwrite each field address");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "ordered indexed segment store retires and clears vstart");
}

CVMT_CASE(vector_indexed_segment_index_eew_independent_of_data_sew) {
    vm64 m{0x4000};
    m.regs().x.st(3, 0x2300);
    for (const unsigned index_eew : {8u, 16u, 32u, 64u}) {
        configure(m, 2u << 3, 2); // e32,m1; data EMUL=1 for NF=2.
        set_vector_element(m.regs().v.reg, 16, 0, index_eew, 4);
        set_vector_element(m.regs().v.reg, 16, 1, index_eew, 12);
        m.mem().template store<std::uint32_t>(0x2304, 0xAABBCC00u | index_eew);
        m.mem().template store<std::uint32_t>(0x2308, 0x10203000u | index_eew);
        m.mem().template store<std::uint32_t>(0x230C, 0x55667700u | index_eew);
        m.mem().template store<std::uint32_t>(0x2310, 0x8899AA00u | index_eew);

        check(!execute(m, indexed_segment(index_eew, 2, false, false, 8, 3, 16)),
              "indexed segment load takes index EEW from the encoding and data width from SEW");
        check(get_vector_element(m.regs().v.reg, 8, 0, 32) == (0xAABBCC00u | index_eew) &&
                  get_vector_element(m.regs().v.reg, 9, 0, 32) == (0x10203000u | index_eew) &&
                  get_vector_element(m.regs().v.reg, 8, 1, 32) == (0x55667700u | index_eew) &&
                  get_vector_element(m.regs().v.reg, 9, 1, 32) == (0x8899AA00u | index_eew),
              "all index EEWs address two-field segments while fields use e32 data elements");
    }
}

CVMT_CASE(vector_indexed_segment_mask_vstart_fault_restart_and_validation) {
    vm64 m{0x4000};
    configure(m, (1u << 6) | (1u << 7), 3); // e8,m1; vta/vma; vl=3.
    m.regs().x.st(3, 0x3FF8);
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 0x80);
    set_vector_element(m.regs().v.reg, 16, 2, 8, 8); // segment begins out of range.
    m.regs().v.reg[0] = {0b101, 0}; // lane 1 masked; lanes 0 and 2 active.
    for (unsigned field = 0; field < 2; ++field) {
        for (unsigned lane = 0; lane < 3; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 8, 0xA0 + field * 0x10 + lane);
    }
    m.mem().template store<std::uint8_t>(0x3FF8, 0x51);
    m.mem().template store<std::uint8_t>(0x3FF9, 0x61);
    m.regs().v.csr.vstart = 1;
    auto trap = execute(m, indexed_segment(8, 2, false, false, 8, 3, 16, false));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "indexed segment load skips masked lanes and records the faulting segment index");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0xA0 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0xB0 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0xFF &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0xFF,
          "vstart preserves earlier fields while vma marks every masked segment field");

    m.regs().x.st(3, 0x2500);
    set_vector_element(m.regs().v.reg, 16, 2, 8, 8);
    m.mem().template store<std::uint8_t>(0x2508, 0x72);
    m.mem().template store<std::uint8_t>(0x2509, 0x73);
    check(!execute(m, indexed_segment(8, 2, false, false, 8, 3, 16, false)),
          "indexed segment load restarts at the faulting segment after address repair");
    check(get_vector_element(m.regs().v.reg, 8, 2, 8) == 0x72 &&
              get_vector_element(m.regs().v.reg, 9, 2, 8) == 0x73 &&
              m.regs().v.csr.vstart == 0,
          "restart loads every field of the segment and clears vstart");

    configure(m, (1u << 6) | (1u << 7), 3); // e8,m1; vta/vma; vl=3.
    m.regs().x.st(3, 0x3FF7);
    set_vector_element(m.regs().v.reg, 16, 0, 64, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 64, 8);
    set_vector_element(m.regs().v.reg, 16, 2, 64, ~std::uint64_t{0});
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0/1 active; lane 2 masked.
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 0; lane < 3; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                               0xA0u + field * 0x10u + lane);
    m.mem().template store<std::uint8_t>(0x3FF7, 0x51);
    m.mem().template store<std::uint8_t>(0x3FF8, 0x61);
    m.mem().template store<std::uint8_t>(0x3FFF, 0x71); // lane 1 field 0.
    const auto ei64_segment = indexed_segment(64, 2, false, false, 8, 3, 16, false);
    trap = execute(m, ei64_segment);
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "EI64 indexed segment records vstart when its second field faults");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x51 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x61 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0x71 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0xB1 &&
              get_vector_element(m.regs().v.reg, 8, 2, 8) == 0xA2 &&
              get_vector_element(m.regs().v.reg, 9, 2, 8) == 0xB2,
          "EI64 segment fault preserves committed fields and untouched later lane");

    m.regs().x.st(3, 0x3FF0);
    m.mem().template store<std::uint8_t>(0x3FF8, 0x72);
    m.mem().template store<std::uint8_t>(0x3FF9, 0x73);
    check(!execute(m, ei64_segment),
          "EI64 indexed segment restarts after repairing the second-field address");
    check(get_vector_element(m.regs().v.reg, 8, 1, 8) == 0x72 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0x73 &&
              get_vector_element(m.regs().v.reg, 8, 2, 8) == 0xFF &&
              get_vector_element(m.regs().v.reg, 9, 2, 8) == 0xFF &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "EI64 restart reloads both fields, skips masked address, and retires");
    configure(m, 2u, 1); // e8,m2; NF=5 makes NF*data EMUL exceed eight.
    trap = execute(m, indexed_segment(8, 5, false, false, 8, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment rejects NF times data EMUL above eight");
    configure(m, 1u, 1); // e8,m1; group crosses v31.
    trap = execute(m, indexed_segment(8, 2, true, true, 31, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment rejects field groups extending beyond v31");
    configure(m, 2u, 1); // e8,m2; each field group requires m2 alignment.
    trap = execute(m, indexed_segment(8, 2, false, false, 9, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment rejects misaligned data field groups");

    vm64_no_v no_v{0x4000};
    no_v.mem().template store<std::uint32_t>(code,
        indexed_segment(8, 2, false, false, 8, 3, 16));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment encoding is illegal when V is disabled");
}



int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}


CVMT_CASE(vector_indexed_segment_ei64_max_emul_masked_vstart_fault_restart) {
    vm64 m{0x4000};
    configure(m, (1u << 6) | (1u << 7), 4); // e8,m1; vta/vma; vl=4.
    m.regs().x.st(3, 0x3FF0);
    // EI64 has index EMUL=8 here. Lane 1 completes, lane 2 is masked and
    // points out of range, and lane 3 faults on its second field at 0x4000.
    set_vector_element(m.regs().v.reg, 16, 0, 64, 0x1000);
    set_vector_element(m.regs().v.reg, 16, 1, 64, 0);
    set_vector_element(m.regs().v.reg, 16, 2, 64, 0x2000);
    set_vector_element(m.regs().v.reg, 16, 3, 64, 0xF);
    m.regs().v.reg[0] = {0b1010, 0}; // lane 1 and lane 3 active.
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 0; lane < 4; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                               0xA0u + field * 0x10u + lane);
    m.mem().template store<std::uint8_t>(0x3FF0, 0x51);
    m.mem().template store<std::uint8_t>(0x3FF1, 0x61);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x71);
    m.mem().template store<std::uint8_t>(0x3FFF, 0x72);
    m.regs().v.csr.vstart = 1;

    const auto inst = indexed_segment(64, 2, false, false, 8, 3, 16, false);
    auto trap = execute(m, inst);
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 3 && m.regs().pc == code,
          "EI64 EMUL=8 indexed segment records the active faulting lane after nonzero vstart");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0xA0 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0xB0 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0x51 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0x61 &&
              get_vector_element(m.regs().v.reg, 8, 2, 8) == 0xFF &&
              get_vector_element(m.regs().v.reg, 9, 2, 8) == 0xFF &&
              get_vector_element(m.regs().v.reg, 8, 3, 8) == 0x72 &&
              get_vector_element(m.regs().v.reg, 9, 3, 8) == 0xB3,
          "indexed segment fault preserves prestart, applies vma, and retains completed fields");

    m.regs().x.st(3, 0x2500);
    m.mem().template store<std::uint8_t>(0x250F, 0x72);
    m.mem().template store<std::uint8_t>(0x2510, 0x73);
    check(!execute(m, inst),
          "EI64 EMUL=8 indexed segment restarts from the saved lane after repair");
    check(get_vector_element(m.regs().v.reg, 8, 3, 8) == 0x72 &&
              get_vector_element(m.regs().v.reg, 9, 3, 8) == 0x73 &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "indexed segment restart replays both faulting fields and retires");
}

CVMT_CASE(vector_indexed_segment_overlap_obeys_restart_and_eew_rules) {
    vm64 m{0x4000};
    configure(m, 0, 1); // e8,m1; two e8 fields.
    m.regs().x.st(3, 0x2200);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0);
    auto trap = execute(m, indexed_segment(8, 2, false, false, 8, 3, 8));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment load rejects destination overlap with its index group");

    configure(m, 1u, 1); // e8,m2; EI16 index EMUL=m4, NF=2 data occupies v10-v13.
    m.regs().x.st(3, 0x2200);
    set_vector_element(m.regs().v.reg, 16, 0, 16, 4); // Disjoint index group v16-v19.
    m.mem().template store<std::uint8_t>(0x2204, 0x61);
    m.mem().template store<std::uint8_t>(0x2205, 0x72);
    check(!execute(m, indexed_segment(16, 2, false, false, 10, 3, 16)),
          "indexed segment load accepts disjoint EI16 m4 and NF=2 data groups");
    check(get_vector_element(m.regs().v.reg, 10, 0, 8) == 0x61 &&
              get_vector_element(m.regs().v.reg, 12, 0, 8) == 0x72,
          "legal indexed segment load writes both separated data fields");

    configure(m, 1u, 2); // e8,m2; EI16 v8-v11 partially overlaps data v10-v13.
    for (unsigned reg = 10; reg < 14; ++reg)
        for (unsigned lane = 0; lane < 16; ++lane)
            set_vector_element(m.regs().v.reg, reg, lane, 8, 0xA0u + reg + lane);
    m.regs().v.csr.vstart = 1;
    const auto overlap_before = m.regs().v.reg;
    trap = execute(m, indexed_segment(16, 2, false, false, 10, 3, 8));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
              m.regs().v.reg == overlap_before && m.regs().v.csr.vstart == 1 &&
              m.regs().pc == code,
          "indexed segment load rejects partial overlap without changing data or restart state");

    configure(m, 0, 1); // Restore e8,m1 for the indexed-store cases below.
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0); // same register is index and field 0.
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0x5A);
    check(!execute(m, indexed_segment(8, 2, true, false, 8, 3, 8)),
          "indexed segment store permits overlapping operands with the same EEW");
    check(m.mem().template load<std::uint8_t>(0x2200).value == 0 &&
              m.mem().template load<std::uint8_t>(0x2201).value == 0x5A,
          "same-EEW indexed segment store uses the shared index and data register");

    configure(m, 1u << 3, 1); // e16,m1; EI8 index group overlaps e16 data group.
    trap = execute(m, indexed_segment(8, 2, true, false, 8, 3, 8));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment store rejects overlap when the shared register has different EEWs");
}

CVMT_CASE(vector_strided_load_store_all_widths_and_signed_stride) {
    vm64 m{0x4000};
    m.regs().x.st(3, 0x2100);
    m.regs().x.st(4, 8);
    for (const unsigned eew : {8u, 16u, 32u, 64u}) {
        const unsigned sew = eew == 8 ? 0u : eew == 16 ? 1u : eew == 32 ? 2u : 3u;
        configure(m, sew << 3, 3);
        m.regs().x.st(3, 0x2100);
        const unsigned bytes = eew / 8;
        for (unsigned i = 0; i < 3; ++i) {
            const std::uint64_t value = 0x1020304050607080ull + i * 0x0101010101010101ull;
            if (eew == 8) m.mem().template store<std::uint8_t>(0x2100 + i * 8, value);
            else if (eew == 16) m.mem().template store<std::uint16_t>(0x2100 + i * 8, value);
            else if (eew == 32) m.mem().template store<std::uint32_t>(0x2100 + i * 8, value);
            else m.mem().template store<std::uint64_t>(0x2100 + i * 8, value);
        }
        check(!execute(m, strided(eew, false, 8, 3, 4)), "vlse loads with the selected EEW and byte stride");
        for (unsigned i = 0; i < 3; ++i) {
            const std::uint64_t value = 0x1020304050607080ull + i * 0x0101010101010101ull;
            std::uint64_t actual = 0;
            for (unsigned b = 0; b < bytes; ++b)
                actual |= static_cast<std::uint64_t>(get_byte(m.regs().v.reg, 8, i * bytes + b)) << (8 * b);
            check(actual == (value & (bytes == 8 ? ~std::uint64_t{0} : ((std::uint64_t{1} << (bytes * 8)) - 1))),
                  "vlse places elements in the correct vector byte lanes");
        }
        m.regs().x.st(3, 0x2200);
        check(!execute(m, strided(eew, true, 8, 3, 4)), "vsse stores with the selected EEW and byte stride");
        for (unsigned i = 0; i < 3; ++i) {
            std::uint64_t actual = 0;
            if (eew == 8) actual = m.mem().template load<std::uint8_t>(0x2200 + i * 8).value;
            else if (eew == 16) actual = m.mem().template load<std::uint16_t>(0x2200 + i * 8).value;
            else if (eew == 32) actual = m.mem().template load<std::uint32_t>(0x2200 + i * 8).value;
            else actual = m.mem().template load<std::uint64_t>(0x2200 + i * 8).value;
            const std::uint64_t value = 0x1020304050607080ull + i * 0x0101010101010101ull;
            check(actual == (value & (bytes == 8 ? ~std::uint64_t{0} : ((std::uint64_t{1} << (bytes * 8)) - 1))),
                  "vsse stores the expected element at each byte stride");
        }
    }

    configure(m, 0, 3);
    m.regs().x.st(3, 0x2302);
    m.regs().x.st(4, static_cast<std::uint64_t>(-1));
    m.mem().template store<std::uint8_t>(0x2302, 0xA2);
    m.mem().template store<std::uint8_t>(0x2301, 0xA1);
    m.mem().template store<std::uint8_t>(0x2300, 0xA0);
    check(!execute(m, strided(8, false, 9, 3, 4)), "vlse accepts a negative signed stride");
    check(get_byte(m.regs().v.reg, 9, 0) == 0xA2 && get_byte(m.regs().v.reg, 9, 1) == 0xA1 &&
              get_byte(m.regs().v.reg, 9, 2) == 0xA0,
          "negative stride addresses descend by one byte");
}

CVMT_CASE(vector_strided_mask_vstart_fault_and_restart) {
    vm64 m{0x4000};
    configure(m, 0, 4);
    m.regs().x.st(3, 0x3FFA);
    m.regs().x.st(4, 2);
    m.regs().v.reg[0] = {0b0101, 0}; // i=1 and i=3 inactive
    m.mem().template store<std::uint8_t>(0x3FFC, 0x31);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x33);
    m.regs().v.csr.vstart = 1;
    auto trap = execute(m, strided(8, false, 10, 3, 4, false));
    check(!trap, "masked strided load skips invalid inactive addresses and resumes from vstart");
    check(get_byte(m.regs().v.reg, 10, 0) == 0 && get_byte(m.regs().v.reg, 10, 2) == 0x33,
          "strided load preserves prestart and writes the active restarted element");

    configure(m, 0, 3);
    m.regs().x.st(3, 0x3FFE);
    m.regs().x.st(4, 2);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x41);
    trap = execute(m, strided(8, false, 11, 3, 4));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "strided load returns the original fault at the first failing element");
    check(m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "strided load records the failing element and leaves PC unchanged");
    m.regs().x.st(3, 0x2400);
    m.mem().template store<std::uint8_t>(0x2402, 0x42);
    m.mem().template store<std::uint8_t>(0x2404, 0x43);
    check(!execute(m, strided(8, false, 11, 3, 4)), "strided load restarts at the saved element");
    check(get_byte(m.regs().v.reg, 11, 1) == 0x42 && get_byte(m.regs().v.reg, 11, 2) == 0x43,
          "restarted strided load uses the element's scaled signed offset");
}


CVMT_CASE(supm_vector_strided_masks_each_tagged_element_address) {
    vm64_supm m{0x4000};
    m.regs().upm.set_pmlen(7);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mstatus,
                       cvm2::detail::reg::status_bits::mprv | cvm2::detail::reg::status_bits::vs);
    configure(m, 0, 3);
    m.regs().x.st(3, 0xFE00'0000'0000'2000ull);
    m.regs().x.st(4, 2);
    m.regs().v.reg[0] = {0b0101, 0};
    m.mem().template store<std::uint8_t>(0x2000, 0xA1);
    m.mem().template store<std::uint8_t>(0x2002, 0xA3);
    m.mem().template store<std::uint8_t>(0x2004, 0xA5);
    m.regs().v.reg[4][0] = 0xCCBBCC;
    check(!execute(m, strided(8, false, 4, 3, 4, false)),
          "Supm strided load masks each tagged element address");
    check(get_byte(m.regs().v.reg, 4, 0) == 0xA1 &&
              get_byte(m.regs().v.reg, 4, 1) == 0xBB &&
              get_byte(m.regs().v.reg, 4, 2) == 0xA5,
          "Supm strided load honors mask and preserves the inactive lane");

    m.regs().x.st(3, 0xFE00'0000'0000'2100ull);
    m.regs().v.reg[4][0] = 0x00332211;
    m.mem().template store<std::uint8_t>(0x2100, 0);
    m.mem().template store<std::uint8_t>(0x2102, 0xEE);
    m.mem().template store<std::uint8_t>(0x2104, 0);
    check(!execute(m, strided(8, true, 4, 3, 4, false)),
          "Supm strided store masks each tagged element address");
    check(m.mem().template load<std::uint8_t>(0x2100).value == 0x11 &&
              m.mem().template load<std::uint8_t>(0x2102).value == 0xEE &&
              m.mem().template load<std::uint8_t>(0x2104).value == 0x33,
          "Supm strided store honors mask and leaves inactive memory unchanged");
}

CVMT_CASE(supm_vector_indexed_ei8_ei16_masks_tagged_element_addresses) {
    vm64_supm m{0x4000};
    m.regs().upm.set_pmlen(7);
    constexpr std::uint64_t mstatus_mprv = (1ull << 17) | (3ull << 9); // Keep VS enabled in vector cases.
    constexpr std::uint64_t mstatus_mpp_u = 0ull << 11;
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mstatus,
                       mstatus_mprv | mstatus_mpp_u);

    for (const unsigned index_eew : {8u, 16u}) {
        configure(m, 0, 3); // e8,m1; EI8/EI16 index groups are legal.
        // Adding active offsets 0x40 and 0x50 wraps bit 57. Masking the
        // resulting element addresses reaches physical 0x10 and 0x20.
        constexpr std::uint64_t tagged_base = 0xFFFF'FFFF'FFFF'FFD0ull;
        m.regs().x.st(3, tagged_base);
        set_vector_element(m.regs().v.reg, 16, 0, index_eew, 0x40);
        set_vector_element(m.regs().v.reg, 16, 1, index_eew, 0x50);
        set_vector_element(m.regs().v.reg, 16, 2, index_eew, 0x10);
        m.regs().v.reg[0] = {0b011, 0}; // lane 2 is masked; its VA is outside RAM.
        m.regs().v.reg[8][0] = 0x00CCBBAA;
        m.mem().template store<std::uint8_t>(0x10, 0xA1);
        m.mem().template store<std::uint8_t>(0x20, 0xB2);

        check(!execute(m, indexed(index_eew, false, 8, 3, 16, false)),
              "Supm EI8/EI16 indexed load masks each tagged element address");
        check(get_byte(m.regs().v.reg, 8, 0) == 0xA1 &&
                  get_byte(m.regs().v.reg, 8, 1) == 0xB2 &&
                  get_byte(m.regs().v.reg, 8, 2) == 0xCC,
              "tagged indexed load reads wrapped physical lanes and preserves the masked lane");

        m.regs().v.reg[8][0] = 0x00332211;
        check(!execute(m, indexed(index_eew, true, 8, 3, 16, false)),
              "Supm EI8/EI16 indexed store masks each tagged element address");
        check(m.mem().template load<std::uint8_t>(0x10).value == 0x11 &&
                  m.mem().template load<std::uint8_t>(0x20).value == 0x22,
              "tagged indexed store writes to the masked physical locations");
    }
}
CVMT_CASE(vector_strided_segment_load_store_signed_stride_and_fields) {
    vm64 m{0x4000};
    for (const unsigned eew : {8u, 16u, 32u, 64u}) {
        const unsigned sew_code = eew == 8 ? 0u : eew == 16 ? 1u : eew == 32 ? 2u : 3u;
        const unsigned bytes = eew / 8u;
        const unsigned vl = eew == 64 ? 2u : 3u;
        configure(m, sew_code << 3, vl);
        for (const unsigned nf : {2u, 3u, 4u, 5u, 6u, 7u, 8u}) {
            m.regs().x.st(3, 0x2300);
            const unsigned stride = nf * bytes + 8u;
            m.regs().x.st(4, stride);
            for (unsigned i = 0; i < vl; ++i)
                for (unsigned f = 0; f < nf; ++f) {
                    const auto value = std::uint64_t{0x20u * f + i + 1u};
                    set_vector_element(m.regs().v.reg, 8 + f, i, eew, value);
                    for (unsigned b = 0; b < bytes; ++b)
                        m.mem().template store<std::uint8_t>(0x2300 + i * stride + f * bytes + b,
                            static_cast<std::uint8_t>(value >> (b * 8u)));
                }
            check(!execute(m, strided_segment(eew, nf, false, 8, 3, 4)),
                  "strided segment load handles each EEW and NF");
            for (unsigned i = 0; i < vl; ++i)
                for (unsigned f = 0; f < nf; ++f) {
                    check(get_vector_element(m.regs().v.reg, 8 + f, i, eew) == 0x20u * f + i + 1u,
                          "strided segment loads each interleaved field");
                }
            check(!execute(m, strided_segment(eew, nf, true, 8, 3, 4)),
                  "strided segment store handles each EEW and NF");
            for (unsigned i = 0; i < vl; ++i)
                for (unsigned f = 0; f < nf; ++f) {
                    std::uint64_t actual = 0;
                    for (unsigned b = 0; b < bytes; ++b)
                        actual |= static_cast<std::uint64_t>(m.mem().template load<std::uint8_t>(
                            0x2300 + i * stride + f * bytes + b).value) << (b * 8u);
                    check(actual == 0x20u * f + i + 1u,
                          "strided segment store writes each field at its scaled offset");
                }
        }
    }

    constexpr unsigned negative_vl = 3;
    configure(m, 0, negative_vl);
    m.regs().x.st(3, 0x2404);
    m.regs().x.st(4, static_cast<std::uint64_t>(-4));
    for (unsigned i = 0; i < negative_vl; ++i) {
        m.mem().template store<std::uint8_t>(0x2404 - i * 4, 0x40 + i);
        m.mem().template store<std::uint8_t>(0x2405 - i * 4, 0x50 + i);
    }
    check(!execute(m, strided_segment(8, 2, false, 8, 3, 4)),
          "negative strided segment load wraps signed stride at XLEN");
    check(get_byte(m.regs().v.reg, 8, 2) == 0x42 && get_byte(m.regs().v.reg, 9, 2) == 0x52,
          "negative stride addresses all fields relative to each segment");
}

CVMT_CASE(vector_strided_segment_xlen_wrap) {
    vm64 m{0x4000};
    configure(m, 0, 2);
    m.regs().v.reg[0] = {0b10, 0};
    m.regs().x.st(3, static_cast<std::uint64_t>(-8));
    m.regs().x.st(4, 8);
    m.mem().template store<std::uint8_t>(0, 0x71);
    m.mem().template store<std::uint8_t>(1, 0x72);
    check(!execute(m, strided_segment(8, 2, false, 8, 3, 4, false)),
          "XLEN wrapped segment address is accessed after the masked first segment");
    check(get_byte(m.regs().v.reg, 8, 1) == 0x71 && get_byte(m.regs().v.reg, 9, 1) == 0x72,
          "segment base plus stride wraps at XLEN before adding field offset");
}

CVMT_CASE(supm_vector_strided_segment_masks_each_tagged_field_address) {
    vm64_supm m{0x4000};
    m.regs().upm.set_pmlen(7);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mstatus,
                       cvm2::detail::reg::status_bits::mprv | cvm2::detail::reg::status_bits::vs);
    configure(m, 0, 2);
    m.regs().x.st(3, 0xFE00'0000'0000'2000ull);
    m.regs().x.st(4, 8);
    m.mem().template store<std::uint8_t>(0x2000, 0x31);
    m.mem().template store<std::uint8_t>(0x2001, 0x32);
    m.mem().template store<std::uint8_t>(0x2008, 0x41);
    m.mem().template store<std::uint8_t>(0x2009, 0x42);
    check(!execute(m, strided_segment(8, 2, false, 8, 3, 4)),
          "Supm strided segment load masks every tagged field address");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x31 && get_byte(m.regs().v.reg, 9, 0) == 0x32 &&
              get_byte(m.regs().v.reg, 8, 1) == 0x41 && get_byte(m.regs().v.reg, 9, 1) == 0x42,
          "tagged segment fields resolve to their masked addresses");
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0x51);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0x52);
    check(!execute(m, strided_segment(8, 2, true, 8, 3, 4)),
          "Supm strided segment store masks every tagged field address");
    check(m.mem().template load<std::uint8_t>(0x2000).value == 0x51 &&
              m.mem().template load<std::uint8_t>(0x2001).value == 0x52,
          "tagged segment store writes each field at its masked address");
}
CVMT_CASE(vector_strided_segment_mask_vstart_fault_and_validation) {
    vm64 m{0x4000};
    configure(m, (1u << 3) | (1u << 6) | (1u << 7), 2);
    m.regs().x.st(3, 0x3FFC);
    m.regs().x.st(4, 4);
    m.regs().v.reg[0] = {0b01, 0};
    m.mem().template store<std::uint16_t>(0x3FFC, 0xABCD);
    check(!execute(m, strided_segment(16, 2, false, 8, 3, 4, false)),
          "masked segment skips all out-of-range field accesses");
    check(get_vector_element(m.regs().v.reg, 8, 1, 16) == 0xFFFF &&
              get_vector_element(m.regs().v.reg, 9, 1, 16) == 0xFFFF,
          "masked out-of-range segment applies vma without faulting");
    configure(m, (1u << 3) | (1u << 6) | (1u << 7), 3);
    m.regs().x.st(3, 0x2500);
    m.regs().x.st(4, 8);
    m.regs().v.reg[0] = {0b101, 0};
    for (unsigned f = 0; f < 2; ++f)
        for (unsigned i = 0; i < 4; ++i)
            set_vector_element(m.regs().v.reg, 8 + f, i, 16, 0x1111 + i);
    m.mem().template store<std::uint16_t>(0x2500, 0xA001);
    m.mem().template store<std::uint16_t>(0x2502, 0xA002);
    m.mem().template store<std::uint16_t>(0x2508, 0xA003);
    m.mem().template store<std::uint16_t>(0x250A, 0xA004);
    check(!execute(m, strided_segment(16, 2, false, 8, 3, 4, false)),
          "mask skips every field of an inactive segment");
    check(get_vector_element(m.regs().v.reg, 8, 1, 16) == 0xFFFF &&
              get_vector_element(m.regs().v.reg, 9, 1, 16) == 0xFFFF,
          "vma applies to each field in a masked segment");
    check(get_vector_element(m.regs().v.reg, 8, 3, 16) == 0xFFFF &&
              get_vector_element(m.regs().v.reg, 9, 3, 16) == 0xFFFF,
          "vta applies to all segment field tails");

    configure(m, 1u << 3, 3);
    m.regs().x.st(3, 0x3FFC);
    m.regs().x.st(4, 4);
    m.regs().v.csr.vstart = 0;
    m.mem().template store<std::uint8_t>(0x3FFC, 0x61);
    m.mem().template store<std::uint8_t>(0x3FFD, 0x62);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xAA);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xBB);
    auto trap = execute(m, strided_segment(8, 2, false, 8, 3, 4));
    check(trap && m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "field fault records segment index and preserves instruction PC");
    check(get_byte(m.regs().v.reg, 8, 1) == 0xAA && get_byte(m.regs().v.reg, 9, 1) == 0xBB,
          "faulting segment does not commit partial load fields");
    m.regs().x.st(3, 0x3FF0);
    m.regs().x.st(4, 2);
    m.mem().template store<std::uint8_t>(0x3FF2, 0x71);
    m.mem().template store<std::uint8_t>(0x3FF3, 0x72);
    m.mem().template store<std::uint8_t>(0x3FF4, 0x81);
    m.mem().template store<std::uint8_t>(0x3FF5, 0x82);
    check(!execute(m, strided_segment(8, 2, false, 8, 3, 4)) &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "strided segment resumes at vstart and retires after the address is repaired");
    check(get_byte(m.regs().v.reg, 8, 1) == 0x71 && get_byte(m.regs().v.reg, 9, 1) == 0x72 &&
              get_byte(m.regs().v.reg, 8, 2) == 0x81 && get_byte(m.regs().v.reg, 9, 2) == 0x82,
          "restart completes every field from the faulting segment onward");

    configure(m, 0, 2); // e8,m1 gives EMUL=8 for EEW=64.
    trap = execute(m, strided_segment(64, 2, false, 8, 3, 4));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "strided segment rejects NF times EMUL above eight");
    trap = execute(m, strided_segment(16, 2, false, 31, 3, 4));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "strided segment rejects register groups extending beyond v31");
    trap = execute(m, strided_segment(16, 2, false, 9, 3, 4));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "strided segment rejects misaligned field EMUL groups");
    trap = execute(m, strided_segment(16, 2, false, 8, 3, 4) | (1u << 28));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "strided segment rejects reserved mew encoding");

    configure(m, 0, 1); // e8,m1; EEW=16 gives EMUL=2 and a multi-register destination.
    m.regs().x.st(3, 0x2200);
    m.regs().x.st(4, 2);
    trap = execute(m, strided_segment(16, 2, false, 0, 3, 4, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked strided segment load rejects a destination group overlapping v0");
    check(!execute(m, strided_segment(16, 2, false, 0, 3, 4, true)),
          "unmasked strided segment load accepts a destination group starting at v0");
    trap = execute(m, strided_segment(16, 2, true, 0, 3, 4, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked strided segment store rejects source group overlapping mask register v0");
    check(!execute(m, strided_segment(16, 2, true, 0, 3, 4, true)),
          "unmasked strided segment store accepts source group starting at v0");
    vm64_no_v no_v{0x4000};
    no_v.mem().template store<std::uint32_t>(code, strided_segment(16, 2, false, 8, 3, 4));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "strided segment remains illegal when V is disabled");
}

CVMT_CASE(vector_segment_stores_vstart_equal_vl_skip_invalid_addresses) {
    vm64 m{0x4000};
    configure(m, 0u, 2u); // e8,m1, two segments
    m.regs().x.st(3, 0x5000); // outside RAM; any field access must fault
    m.regs().v.csr.vstart = 2;
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 0; lane < 16; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                               0x20u + field * 16u + lane);
    check(!execute(m, segment(8, 2, true, 8, 3)),
          "unit-stride segment store with vstart equal to vl performs no access");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "empty unit-stride segment store clears vstart and retires");

    configure(m, 0u, 2u);
    m.regs().x.st(3, 0x5000); // outside RAM; any field access must fault
    m.regs().x.st(4, 1);
    m.regs().v.csr.vstart = 2;
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 0; lane < 16; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                               0x40u + field * 16u + lane);
    check(!execute(m, strided_segment(8, 2, true, 8, 3, 4)),
          "strided segment store with vstart equal to vl performs no access");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "empty strided segment store clears vstart and retires");

    configure(m, 0u, 2u);
    m.regs().x.st(3, 0x5000);
    m.regs().v.csr.vstart = 2;
    m.regs().v.csr.vl = 2;
    set_vector_element(m.regs().v.reg, 12, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 12, 1, 8, 4);
    check(!execute(m, indexed_segment(8, 2, true, false, 8, 3, 12)),
          "indexed segment store with vstart equal to vl performs no access");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "empty indexed segment store clears vstart and retires");
}

CVMT_CASE(vlm_vsm_vstart_beyond_packed_length_skips_access) {
    vm64 m{0x4000};
    configure(m, 0u, 8u); // e8,m1: mask transfer EVL is one byte, VLMAX is 16.
    m.regs().x.st(3, 0x5000); // Any attempted memory access must fault.
    m.regs().v.csr.vstart = 2; // Above packed transfer EVL, within legal VLMAX range.
    set_byte(m.regs().v.reg, 9, 0, 0xA1);
    set_byte(m.regs().v.reg, 9, 1, 0xB2);
    check(!execute(m, vlm(9, 3)),
          "vlm with vstart beyond packed length skips memory access");
    check(get_byte(m.regs().v.reg, 9, 0) == 0xA1 &&
              get_byte(m.regs().v.reg, 9, 1) == 0xB2 &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "empty vlm preserves prestart bytes, clears vstart, and retires");

    configure(m, 0u, 8u);
    m.regs().x.st(3, 0x5000);
    m.regs().v.csr.vstart = 2;
    m.regs().pc = code;
    check(!execute(m, vsm(9, 3)),
          "vsm with vstart beyond packed length skips memory access");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "empty vsm clears vstart and retires without touching memory");
}

CVMT_CASE(vector_loads_vstart_equal_vl_skip_invalid_addresses) {
    vm64 m{0x4000};
    configure(m, 0u, 2u); // e8,m1; vl=2.
    m.regs().x.st(3, 0x5000); // outside RAM; any access must fault
    m.regs().x.st(4, 1);
    m.regs().v.csr.vstart = 2;
    for (unsigned lane = 0; lane < 16; ++lane)
        set_vector_element(m.regs().v.reg, 8, lane, 8, 0xA0u + lane);
    check(!execute(m, strided(8, false, 8, 3, 4)),
          "strided load with vstart equal to vl performs no memory access");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_byte(m.regs().v.reg, 8, 0) == 0xA0 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xA1,
          "empty strided load preserves destination, clears vstart, and retires");

    configure(m, 0u, 2u);
    m.regs().x.st(3, 0x5000);
    m.regs().v.csr.vstart = 2;
    set_vector_element(m.regs().v.reg, 12, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 12, 1, 8, 4);
    for (unsigned lane = 0; lane < 16; ++lane)
        set_vector_element(m.regs().v.reg, 8, lane, 8, 0xB0u + lane);
    check(!execute(m, indexed(8, false, 8, 3, 12)),
          "indexed load with vstart equal to vl performs no memory access");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_byte(m.regs().v.reg, 8, 0) == 0xB0 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xB1,
          "empty indexed load preserves destination, clears vstart, and retires");

    configure(m, 0u, 2u);
    m.regs().x.st(3, 0x5000);
    m.regs().v.csr.vstart = 2;
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 4);
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 0; lane < 16; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                               0xC0u + field * 16u + lane);
    check(!execute(m, indexed_segment(8, 2, false, false, 8, 3, 16)),
          "indexed segment load with vstart equal to vl performs no memory access");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_byte(m.regs().v.reg, 8, 0) == 0xC0 &&
              get_byte(m.regs().v.reg, 9, 0) == 0xD0,
          "empty indexed segment load preserves fields, clears vstart, and retires");

    const auto empty_segment_load = [&](std::uint32_t inst, const char* label) {
        configure(m, 0u, 2u);
        m.regs().x.st(3, 0x5000);
        m.regs().x.st(4, 1);
        m.regs().v.csr.vl = 2;
        m.regs().v.csr.vstart = 2;
        set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
        set_vector_element(m.regs().v.reg, 16, 1, 8, 4);
        for (unsigned field = 0; field < 2; ++field)
            for (unsigned lane = 0; lane < 16; ++lane)
                set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                                   0xE0u + field * 16u + lane);
        check(!execute(m, inst), label);
        check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
                  get_byte(m.regs().v.reg, 8, 0) == 0xE0 &&
                  get_byte(m.regs().v.reg, 9, 0) == 0xF0,
              "empty segment load preserves fields, clears vstart, and retires");
    };
    empty_segment_load(segment(8, 2, false, 8, 3),
                       "unit-stride segment load at vstart=vl performs no memory access");
    empty_segment_load(strided_segment(8, 2, false, 8, 3, 4),
                       "strided segment load at vstart=vl performs no memory access");
    empty_segment_load(indexed_segment(8, 2, false, false, 8, 3, 16),
                       "unordered indexed segment load at vstart=vl performs no access");
    empty_segment_load(indexed_segment(8, 2, false, true, 8, 3, 16),
                       "ordered indexed segment load at vstart=vl performs no access");
}

CVMT_CASE(vector_memory_vstart_greater_than_vl_skips_body_and_tail) {
    vm64 m{0x4000};
    constexpr unsigned vtype = (1u << 6); // e8,m1 with tail-agnostic enabled.

    const auto load_with_empty_body = [&](std::uint32_t inst, const char* label) {
        configure(m, vtype, 2);
        m.regs().x.st(3, 0x5000); // Invalid address: any load attempt must fault.
        m.regs().v.csr.vstart = 3; // vstart > vl, but still below VLMAX.
        for (unsigned field = 0; field < 2; ++field)
            for (unsigned lane = 0; lane < 16; ++lane)
                set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                                   0x30u + field * 16u + lane);
        set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
        set_vector_element(m.regs().v.reg, 16, 1, 8, 4);

        check(!execute(m, inst), label);
        check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
              "load with vstart greater than vl clears vstart and retires");
        for (unsigned field = 0; field < 2; ++field)
            for (unsigned lane = 0; lane < 16; ++lane)
                check(get_vector_element(m.regs().v.reg, 8 + field, lane, 8) ==
                          0x30u + field * 16u + lane,
                      "empty load body preserves destination and tail elements");
    };
    load_with_empty_body(segment(8, 2, false, 8, 3),
                         "unit-stride segment load with vstart greater than vl skips access");
    load_with_empty_body(indexed_segment(8, 2, false, false, 8, 3, 16),
                         "indexed segment load with vstart greater than vl skips access");

    const auto store_with_empty_body = [&](std::uint32_t inst, const char* label) {
        configure(m, vtype, 2);
        m.regs().x.st(3, 0x2200);
        m.regs().v.csr.vstart = 3;
        for (unsigned field = 0; field < 2; ++field)
            for (unsigned lane = 0; lane < 16; ++lane)
                set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                                   0x60u + field * 16u + lane);
        set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
        set_vector_element(m.regs().v.reg, 16, 1, 8, 4);
        for (unsigned byte = 0; byte < 16; ++byte)
            m.mem().template store<std::uint8_t>(0x2200 + byte,
                                                  static_cast<std::uint8_t>(0xA0 + byte));

        check(!execute(m, inst), label);
        check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
              "store with vstart greater than vl clears vstart and retires");
        for (unsigned byte = 0; byte < 16; ++byte)
            check(m.mem().template load<std::uint8_t>(0x2200 + byte).value == 0xA0 + byte,
                  "empty store body leaves memory unchanged");
    };
    store_with_empty_body(segment(8, 2, true, 8, 3),
                          "unit-stride segment store with vstart greater than vl is empty");
    store_with_empty_body(indexed_segment(8, 2, true, false, 8, 3, 16),
                          "indexed segment store with vstart greater than vl is empty");
}

CVMT_CASE(vector_masked_memory_sources_cannot_overlap_v0) {
    vm64 m{0x4000};
    configure(m, 2u << 3, 1); // e32,m1; vector data and index EEWs differ from mask EEW=1.
    const auto expect_illegal = [&](std::uint32_t inst, const char* message) {
        const auto trap = execute(m, inst);
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap), message);
    };

    expect_illegal(vse32(0, 3, false),
                   "masked unit-stride store rejects data source v0");
    expect_illegal(strided(32, true, 0, 3, 4, false),
                   "masked strided store rejects data source v0");
    expect_illegal(segment(32, 2, true, 0, 3, false),
                   "masked unit-stride segment store rejects data group v0");
    expect_illegal(strided_segment(32, 2, true, 0, 3, 4, false),
                   "masked strided segment store rejects data group v0");
    expect_illegal(indexed(32, true, 8, 3, 0, false),
                   "masked indexed store rejects index source v0");
    expect_illegal(indexed(32, true, 0, 3, 16, false),
                   "masked indexed store rejects data source v0");
    expect_illegal(indexed_segment(32, 2, true, false, 8, 3, 0, false),
                   "masked indexed segment store rejects index source v0");
    expect_illegal(indexed_segment(32, 2, true, true, 8, 3, 0, false),
                   "masked ordered indexed segment store rejects index source v0");
    check(!execute(m, indexed(32, true, 8, 3, 8, true)),
          "indexed store permits same-EEW data and index source overlap");
    expect_illegal(indexed(8, true, 8, 3, 8, true),
                   "indexed store rejects overlapping source groups with different EEWs");
    check(!execute(m, indexed_segment(32, 2, true, false, 8, 3, 8, true)),
          "indexed segment store permits same-EEW data and index source overlap");
    expect_illegal(indexed_segment(8, 2, true, false, 8, 3, 8, true),
                   "indexed segment store rejects overlapping source groups with different EEWs");

    configure(m, 1u, 0); // e8,m2; EI16 has EMUL=4, overlapping data groups begin at v10.
    expect_illegal(indexed_segment(16, 2, true, false, 10, 3, 8, true),
                   "indexed segment store rejects partial cross-register overlap at different EEWs");
    check(!execute(m, indexed_segment(16, 2, true, false, 16, 3, 8, true)),
          "indexed segment store accepts disjoint groups after partial-overlap validation");

    expect_illegal(indexed(32, false, 8, 3, 0, false),
                   "masked indexed load rejects index source v0");
    expect_illegal(indexed_segment(32, 2, false, false, 8, 3, 0, false),
                   "masked indexed segment load rejects index source v0");
}

CVMT_CASE(vector_unit_stride_segment_load_store_all_widths_and_fields) {
    vm64 m{0x4000};
    for (const unsigned eew : {8u, 16u, 32u, 64u}) {
        const unsigned sew_code = eew == 8 ? 0u : eew == 16 ? 1u : eew == 32 ? 2u : 3u;
        const unsigned vl = eew == 64 ? 2u : 3u;
        configure(m, sew_code << 3, vl);
        m.regs().x.st(3, 0x2200);
        for (unsigned nf = 2; nf <= 8; ++nf) {
            const unsigned bytes = eew / 8;
            for (unsigned i = 0; i < vl; ++i)
                for (unsigned field = 0; field < nf; ++field) {
                    const std::uint64_t value = 0x10u * field + i + 1u;
                    set_vector_element(m.regs().v.reg, 8 + field, i, eew, value);
                    const auto addr = 0x2200u + (i * nf + field) * bytes;
                    for (unsigned b = 0; b < bytes; ++b)
                        m.mem().template store<std::uint8_t>(addr + b,
                            static_cast<std::uint8_t>(value >> (b * 8)));
                }
            check(!execute(m, segment(eew, nf, false, 8, 3)),
                  "segment load accepts each NF/EEW combination and interleaved layout");
            for (unsigned i = 0; i < vl; ++i)
                for (unsigned field = 0; field < nf; ++field) {
                    const auto expected = std::uint64_t{0x10u * field + i + 1u};
                    check(get_vector_element(m.regs().v.reg, 8 + field, i, eew) == expected,
                          "segment load writes each field to its corresponding vector register");
                    set_vector_element(m.regs().v.reg, 8 + field, i, eew, expected ^ 0x55u);
                }
            check(!execute(m, segment(eew, nf, true, 8, 3)),
                  "segment store accepts each NF/EEW combination");
            for (unsigned i = 0; i < vl; ++i)
                for (unsigned field = 0; field < nf; ++field) {
                    const auto addr = 0x2200u + (i * nf + field) * bytes;
                    std::uint64_t got = 0;
                    for (unsigned b = 0; b < bytes; ++b)
                        got |= static_cast<std::uint64_t>(m.mem().template load<std::uint8_t>(addr + b).value) << (b * 8);
                    const auto expected = std::uint64_t{0x10u * field + i + 1u} ^ 0x55u;
                    check(got == expected, "segment store interleaves fields by segment");
                }
        }
    }
}

CVMT_CASE(vector_unit_stride_segment_mask_vstart_tail_and_validation) {
    vm64 m{0x4000};
    configure(m, (1u << 3) | (1u << 6) | (1u << 7), 3);
    m.regs().x.st(3, 0x2200);
    m.regs().v.reg[0] = {0b101, 0};
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 0; lane < 4; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 16, 0x1111 + lane);
    for (unsigned i = 0; i < 6; ++i)
        m.mem().template store<std::uint16_t>(0x2200 + i * 2, 0xA000 + i);
    check(!execute(m, segment(16, 2, false, 8, 3, false)),
          "masked segment load skips every field in inactive segment");
    check(get_vector_element(m.regs().v.reg, 8, 1, 16) == 0xFFFF &&
              get_vector_element(m.regs().v.reg, 9, 1, 16) == 0xFFFF,
          "vma marks all fields of a masked segment agnostic");
    check(get_vector_element(m.regs().v.reg, 8, 3, 16) == 0xFFFF &&
              get_vector_element(m.regs().v.reg, 9, 3, 16) == 0xFFFF,
          "vta marks each field tail through VLMAX agnostic");

    configure(m, 1u << 3, 3);
    m.regs().v.csr.vstart = 1;
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xAAAA);
    set_vector_element(m.regs().v.reg, 9, 0, 16, 0xBBBB);
    check(!execute(m, segment(16, 2, false, 8, 3)), "segment load resumes at vstart");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0xAAAA &&
              get_vector_element(m.regs().v.reg, 9, 0, 16) == 0xBBBB,
          "segments before vstart remain unchanged");

    configure(m, 0, 3); // e8,m1 gives EMUL=8 for EEW=64.
    auto trap = execute(m, segment(64, 2, false, 8, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment rejects NFIELDS times EMUL above eight");
    trap = execute(m, segment(16, 2, false, 31, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment rejects field registers extending beyond v31");
    trap = execute(m, segment(16, 2, false, 9, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment rejects misaligned EMUL register groups");
    trap = execute(m, segment(16, 2, false, 8, 3) | (1u << 28));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment rejects reserved mew encoding");

    configure(m, 0, 1); // e8,m1; EEW=16 gives EMUL=2 and a multi-register destination.
    m.regs().x.st(3, 0x2200);
    trap = execute(m, segment(16, 2, false, 0, 3, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked unit-stride segment load rejects a destination group overlapping v0");
    check(!execute(m, segment(16, 2, false, 0, 3, true)),
          "unmasked unit-stride segment load accepts a destination group starting at v0");
    trap = execute(m, segment(16, 2, true, 0, 3, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked unit-stride segment store rejects data group overlapping mask register v0");
    check(!execute(m, segment(16, 2, true, 0, 3, true)),
          "unmasked unit-stride segment store accepts data group starting at v0");

    vm64_no_v no_v{0x4000};
    no_v.mem().template store<std::uint32_t>(code, segment(16, 2, false, 8, 3));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment instructions remain illegal when V is disabled");
}

CVMT_CASE(vector_segment_fractional_emul_tail_covers_physical_register) {
    vm64 m{0x4000};
    const auto initialize = [&] {
        configure(m, (2u << 3) | 7u | (1u << 6), 1); // e32,mf2,vl=1,vta=1
        m.regs().x.st(3, 0x2200);
        m.regs().x.st(4, 8);
        m.mem().template store<std::uint32_t>(0x2200, 0x11223344u);
        m.mem().template store<std::uint32_t>(0x2204, 0x55667788u);
        for (unsigned field = 0; field < 2; ++field)
            for (unsigned lane = 0; lane < 4; ++lane)
                set_vector_element(m.regs().v.reg, 8 + field, lane, 32,
                                   0xA0000000u + field * 0x100u + lane);
    };
    const auto check_tail = [&](const char* context) {
        check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
                  get_vector_element(m.regs().v.reg, 9, 0, 32) == 0x55667788u,
              std::string(context) + " loads the active fields");
        for (unsigned field = 0; field < 2; ++field)
            for (unsigned lane = 1; lane < 4; ++lane)
                check(get_vector_element(m.regs().v.reg, 8 + field, lane, 32) == 0xFFFFFFFFu,
                      std::string(context) + " makes the fractional physical-register tail agnostic");
    };

    initialize();
    check(!execute(m, segment(32, 2, false, 8, 3)),
          "unit-stride fractional-EMUL segment load executes");
    check_tail("unit-stride segment load");

    initialize();
    check(!execute(m, strided_segment(32, 2, false, 8, 3, 4)),
          "strided fractional-EMUL segment load executes");
    check_tail("strided segment load");

    initialize();
    check(!execute(m, segment_ff(32, 2, 8, 3)),
          "fault-only-first fractional-EMUL segment load executes");
    check_tail("fault-only-first segment load");

    configure(m, (2u << 3) | 7u | (1u << 6), 3); // e32,mf2,vl=3,vta=1
    m.regs().x.st(3, 0x3FF8);
    m.mem().template store<std::uint32_t>(0x3FF8, 0x11223344u);
    m.mem().template store<std::uint32_t>(0x3FFC, 0x55667788u);
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 0; lane < 4; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 32,
                               0xA0000000u + field * 0x100u + lane);
    check(!execute(m, segment_ff(32, 2, 8, 3)),
          "fractional-EMUL segment FOF suppresses a later out-of-range segment");
    check(m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0,
          "fractional-EMUL segment FOF shortens vl at the faulting segment");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
              get_vector_element(m.regs().v.reg, 9, 0, 32) == 0x55667788u,
          "fractional-EMUL segment FOF retains the completed segment");
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 1; lane < 4; ++lane)
            check(get_vector_element(m.regs().v.reg, 8 + field, lane, 32) == 0xFFFFFFFFu,
                  "fractional-EMUL segment FOF agnostic-fills physical tail after shortening vl");
}

CVMT_CASE(vector_unit_stride_segment_fault_only_first_all_nf_eew_and_tail) {
    vm64 m{0x4000};
    for (const unsigned eew : {8u, 16u, 32u, 64u}) {
        const unsigned sew_code = eew == 8 ? 0u : eew == 16 ? 1u : eew == 32 ? 2u : 3u;
        const unsigned bytes = eew / 8;
        configure(m, sew_code << 3, 2);
        m.regs().x.st(3, 0x2200);
        for (unsigned nf = 2; nf <= 8; ++nf) {
            for (unsigned i = 0; i < 2; ++i)
                for (unsigned field = 0; field < nf; ++field) {
                    const std::uint64_t value = 0x10u * (field + 1) + i + 1;
                    const auto address = 0x2200 + (i * nf + field) * bytes;
                    if (eew == 8) m.mem().template store<std::uint8_t>(address, value);
                    else if (eew == 16) m.mem().template store<std::uint16_t>(address, value);
                    else if (eew == 32) m.mem().template store<std::uint32_t>(address, value);
                    else m.mem().template store<std::uint64_t>(address, value);
                    set_vector_element(m.regs().v.reg, 8 + field, i, eew, 0xCC);
                }
            check(!execute(m, segment_ff(eew, nf, 8, 3)),
                  "segment fault-only-first loads every NF and EEW combination");
            check(m.regs().v.csr.vl == 2 && m.regs().v.csr.vstart == 0,
                  "successful segment fault-only-first preserves vl and clears vstart");
            for (unsigned i = 0; i < 2; ++i)
                for (unsigned field = 0; field < nf; ++field)
                    check(get_vector_element(m.regs().v.reg, 8 + field, i, eew) ==
                              0x10u * (field + 1) + i + 1,
                          "segment fault-only-first writes each field to its register group");
        }
    }

    configure(m, (1u << 6), 4); // e8,m1, vta=1
    m.regs().x.st(3, 0x3FF8);
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned f = 0; f < 3; ++f)
            set_vector_element(m.regs().v.reg, 8 + f, i, 8, 0xA0 + f);
    for (unsigned i = 0; i < 6; ++i)
        m.mem().template store<std::uint8_t>(0x3FF8 + i, 0x40 + i);
    check(!execute(m, segment_ff(8, 3, 8, 3)),
          "later segment fault is suppressed after prior segments complete");
    check(m.regs().v.csr.vl == 2 && m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "suppressed segment fault trims vl to its segment index and retires");
    for (unsigned f = 0; f < 3; ++f)
        check(get_vector_element(m.regs().v.reg, 8 + f, 2, 8) == 0xFF,
              "vta marks all fields from the shortened vl as agnostic");

    configure(m, 0, 2); // vta=0, expose implementation's partial-field commit order.
    m.regs().x.st(3, 0x3FFB);
    for (unsigned f = 0; f < 3; ++f) {
        set_vector_element(m.regs().v.reg, 8 + f, 1, 8, 0xA0 + f);
        m.mem().template store<std::uint8_t>(0x3FFB + 3 + f, 0x61 + f);
    }
    check(!execute(m, segment_ff(8, 3, 8, 3)),
          "later segment's field fault is suppressed");
    check(m.regs().v.csr.vl == 1 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0x61 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0x62 &&
              get_vector_element(m.regs().v.reg, 10, 1, 8) == 0xA2,
          "earlier fields in the faulting segment commit while the faulting field is unchanged");

    configure(m, 0, 1);
    m.regs().x.st(3, 0x3FFF);
    m.mem().template store<std::uint8_t>(0x3FFF, 0x71);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    auto trap = execute(m, segment_ff(8, 2, 8, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code &&
              get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x71 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0xA2,
          "fault in the first segment traps precisely after earlier fields commit");

    configure(m, 0, 1);
    trap = execute(m, segment_ff(16, 2, 8, 3) | (1u << 28));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment fault-only-first rejects reserved mew encoding");
    trap = execute(m, segment_ff(16, 2, 9, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment fault-only-first rejects misaligned EMUL register groups");
    trap = execute(m, segment_ff(64, 2, 8, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment fault-only-first rejects NF times EMUL above eight");
    trap = execute(m, segment_ff(8, 2, 0, 3, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked segment fault-only-first rejects a destination overlapping v0");

    vm64_no_v no_v{0x4000};
    no_v.mem().template store<std::uint32_t>(code, segment_ff(8, 2, 8, 3));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment fault-only-first is illegal when V is disabled");
}

CVMT_CASE(vector_segment_fault_only_first_masked_before_first_active_fault) {
    vm64 m{0x4000};
    configure(m, 0, 2); // e8,m1; vma=0, vta=0.
    m.regs().v.reg[0] = {0b10u, 0}; // lane 0 masked; lane 1 active.
    m.regs().x.st(3, 0x4000); // First field of lane 1 is outside RAM.
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0x31);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0x42);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0x53);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0x64);

    check(!execute(m, segment_ff(8, 2, 8, 3, false)),
          "segment FOF suppresses a first-active-element fault after a masked element");
    check(m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0 &&
              m.regs().pc == code + 4,
          "masked lane is skipped, later first field fault shortens vl and retires");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x31 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x42,
          "vma=0 preserves both fields of the masked lane before the fault");
    // Segment FOF permits implementation-dependent writeback among fields of
    // the faulting element, so lane 1 is deliberately not checked here.
}

CVMT_CASE(vector_segment_fault_only_first_vstart_lane_fault_is_suppressed) {
    vm64 m{0x4000};
    configure(m, 0, 3); // e8,m1; vta=0, vl=3.
    m.regs().v.csr.vstart = 1;
    m.regs().x.st(3, 0x4000); // Both fields of lane 1 are outside RAM.
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0x31);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0x42);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0x53);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0x64);

    check(!execute(m, segment_ff(8, 2, 8, 3)),
          "segment FOF suppresses a fault at nonzero-vstart lane index one");
    check(m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0 &&
              m.regs().pc == code + 4,
          "segment FOF trims vl to the architectural fault index and retires");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x31 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x42,
          "segment FOF preserves every field in the prestart lane");
    // Segment FOF permits implementation-dependent writes among fields of
    // the faulting lane; lane 1 is intentionally not asserted.
}

CVMT_CASE(vector_segment_fault_only_first_mask_vstart_and_fault_interaction) {
    vm64 m{0x4000};
    configure(m, 1u << 7, 4); // e8,m1; vma=1, vta=0.
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b1101u, 0}; // lane 1 masked; lanes 2 and 3 active.
    m.regs().x.st(3, 0x3FFDu);
    m.mem().template store<std::uint8_t>(0x3FFD, 0x41);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x42);
    for (unsigned field = 0; field < 2; ++field) {
        set_vector_element(m.regs().v.reg, 8 + field, 0, 8, 0x10 + field);
        set_vector_element(m.regs().v.reg, 8 + field, 1, 8, 0x20 + field);
        set_vector_element(m.regs().v.reg, 8 + field, 2, 8, 0x30 + field);
        set_vector_element(m.regs().v.reg, 8 + field, 3, 8, 0x40 + field);
    }

    check(!execute(m, segment_ff(8, 2, 8, 3, false)),
          "segment fault-only-first suppresses a later active lane fault after vstart");
    check(m.regs().v.csr.vl == 2 && m.regs().v.csr.vstart == 0 &&
              m.regs().pc == code + 4,
          "masked lane does not become a fault; later segment fault shortens vl and retires");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x10 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x11,
          "segment FOF preserves prestart lane fields");
    check(get_vector_element(m.regs().v.reg, 8, 1, 8) == 0xFF &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0xFF,
          "segment FOF applies vma to both fields in the masked lane");
    check(get_vector_element(m.regs().v.reg, 8, 2, 8) == 0x30 &&
              get_vector_element(m.regs().v.reg, 9, 2, 8) == 0x31 &&
              get_vector_element(m.regs().v.reg, 8, 3, 8) == 0x40 &&
              get_vector_element(m.regs().v.reg, 9, 3, 8) == 0x41,
          "segment FOF leaves faulting and vta-undisturbed tail fields unchanged");
}
namespace {
    using vm64_zicclsm_sv39 = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u,
                                          isa::sv39, isa::zicclsm, isa::v>;
    using vm64_supm_sv39 = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u,
                                   isa::sv39, isa::supm, isa::v>;
    constexpr std::uint64_t sv39_root = 0x10000;
    constexpr std::uint64_t sv39_l1 = 0x11000;
    constexpr std::uint64_t sv39_l0 = 0x12000;
    constexpr std::uint64_t sv39_data0 = 0x20000;
    constexpr std::uint64_t sv39_data1 = 0x23000;
    constexpr std::uint64_t sv39_va1 = 0x9000;
    constexpr std::uint64_t sv39_mstatus = 0x300;
    constexpr std::uint64_t sv39_satp = 0x180;
    constexpr std::uint64_t mstatus_mprv = (1ull << 17) | (3ull << 9); // Keep VS enabled in vector cases.
    constexpr std::uint64_t mstatus_mpp_s = 1ull << 11;
    constexpr std::uint64_t sv39_leaf_rw_ad = 0xC7;

    template <class VM>
    auto execute_vector_handler(VM& m, std::uint32_t inst) {
        using cpu = typename VM::cpu_t;
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        return cvm2::detail::exec::execute(cpu::inst_map, m.regs(), m.mem(), m.io(), inst);
    }
    template <class VM>
    void set_sv39_page(VM& m, unsigned vpn, std::uint64_t pa) {
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t),
                  ((pa >> 12) << 10) | sv39_leaf_rw_ad),
              "Sv39 page-table leaf is stored in physical memory");
        m.mem().bump_version(); // page-table changes must be paired with a translation fence
    }
    template <class VM>
    void init_sv39_vector_machine(VM& m, bool map_second_page) {
        constexpr std::uint64_t napot_all = ((0x40000ull / 2) - 1) >> 2;
        m.mem().pmp().set_addr(0, napot_all);
        m.mem().pmp().set_cfg(0, 0x1F);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_root, ((sv39_l1 >> 12) << 10) | 1), "Sv39 root pointer is stored");
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l1, ((sv39_l0 >> 12) << 10) | 1), "Sv39 middle pointer is stored");
        set_sv39_page(m, 8, sv39_data0);
        if (map_second_page) {
            set_sv39_page(m, 9, sv39_data1);
        } else {
            check(!m.mem().template store_phys<std::uint64_t>(sv39_l0 + 9 * sizeof(std::uint64_t), 0),
                  "missing Sv39 page is explicitly unmapped");
            m.mem().bump_version();
        }
        check(m.regs().csr.write(sv39_satp, (8ull << 60) | (sv39_root >> 12)),
              "Sv39 SATP accepts the root page table");
        check(m.regs().csr.write(sv39_mstatus, mstatus_mprv | mstatus_mpp_s),
              "MPRV selects supervisor translation for vector data accesses");
        cvm2::detail::deliver::sync(m.regs(), m.mem());
    }
    template <class VM, class T>
    void store_sv39_pa(VM& m, std::uint64_t pa, T value) {
        check(!m.mem().template store_phys<T>(pa, value), "vector test data is initialized physically");
    }
    template <class VM, class T>
    auto load_sv39_pa(VM& m, std::uint64_t pa) {
        return m.mem().template load_phys<T>(pa);
    }
}

CVMT_CASE(zicclsm_sv39_unit_segment_field_cross_page_fault_and_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().v.csr.vtype = 1u << 3; // e16,m1; each segment field is 16 bits.
    m.regs().v.csr.vl = 1;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 3); // field 0 at 8FFD; field 1 starts at 8FFF.
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0x1234});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x56});
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xAAAA);
    set_vector_element(m.regs().v.reg, 9, 0, 16, 0xBBBB);

    auto trap = execute_vector_handler(m, segment(16, 2, false, 8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1,
          "segment load reports the missing second page while one field crosses the boundary");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code &&
              get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1234 &&
              get_vector_element(m.regs().v.reg, 9, 0, 16) == 0xBBBB,
          "segment load keeps the completed field and leaves the faulting field unchanged");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x78});
    check(!execute_vector_handler(m, segment(16, 2, false, 8, 3)),
          "segment load restarts the lane after the crossing field's page is mapped");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1234 &&
              get_vector_element(m.regs().v.reg, 9, 0, 16) == 0x7856,
          "segment restart replays the prior field and assembles the crossing field");
}


CVMT_CASE(zicclsm_sv39_unit_segment_nonzero_vstart_cross_page_fault_mask_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 is mapped; VPN 9 is missing.
    m.regs().v.csr.vtype = 1u << 3; // e16,m1; vma=vta=0.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b010, 0}; // lane 1 active; lane 2 masked.
    m.regs().x.st(3, sv39_va1 - 7); // lane 1 starts at 8FFD; field 1 crosses at 8FFF.
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA0A0);
    set_vector_element(m.regs().v.reg, 9, 0, 16, 0xB0B0);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0xA1A1);
    set_vector_element(m.regs().v.reg, 9, 1, 16, 0xB1B1);
    set_vector_element(m.regs().v.reg, 8, 2, 16, 0xA2A2);
    set_vector_element(m.regs().v.reg, 9, 2, 16, 0xB2B2);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0x1122});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x33});

    const auto inst = segment(16, 2, false, 8, 3, false);
    const auto trap = execute_vector_handler(m, inst);
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1,
          "nonzero-vstart segment reports the missing page in the active lane's crossing field");
    check(m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "segment fault preserves the active segment index and instruction PC");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0xA0A0 &&
              get_vector_element(m.regs().v.reg, 9, 0, 16) == 0xB0B0 &&
              get_vector_element(m.regs().v.reg, 8, 2, 16) == 0xA2A2 &&
              get_vector_element(m.regs().v.reg, 9, 2, 16) == 0xB2B2,
          "prestart and masked segments retain their destination values across the fault");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x44});
    check(!execute_vector_handler(m, inst),
          "unit segment restarts from nonzero vstart after mapping the crossing field");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "restarted unit segment clears vstart and retires");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0xA0A0 &&
              get_vector_element(m.regs().v.reg, 9, 0, 16) == 0xB0B0 &&
              get_vector_element(m.regs().v.reg, 8, 1, 16) == 0x1122 &&
              get_vector_element(m.regs().v.reg, 9, 1, 16) == 0x4433 &&
              get_vector_element(m.regs().v.reg, 8, 2, 16) == 0xA2A2 &&
              get_vector_element(m.regs().v.reg, 9, 2, 16) == 0xB2B2,
          "restart completes the active segment while preserving prestart and masked segments");
}

CVMT_CASE(zicclsm_sv39_unit_segment_store_field_cross_page_fault_and_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().v.csr.vtype = 1u << 3; // e16,m1; each segment field is 16 bits.
    m.regs().v.csr.vl = 1;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 3); // field 0 at 8FFD; field 1 starts at 8FFF.
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0x1234);
    set_vector_element(m.regs().v.reg, 9, 0, 16, 0xABCD);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0xEEEE});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xEE});

    auto trap = execute_vector_handler(m, segment(16, 2, true, 8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1,
          "segment store reports the missing second page inside a field");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFD).value ==
                  0x1234 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value ==
                  0xCD,
          "store keeps the completed field and the mapped byte of the crossing field");

    set_sv39_page(m, 9, sv39_data1);
    check(!execute_vector_handler(m, segment(16, 2, true, 8, 3)),
          "segment store restarts after the crossing field's page is mapped");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFD).value ==
                  0x1234 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value ==
                  0xCD &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0xAB,
          "restart rewrites the faulting field and retires with both pages updated");
}

CVMT_CASE(zicclsm_sv39_unit_segment_store_nonzero_vstart_cross_page_fault_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 is mapped; VPN 9 is missing.
    m.regs().v.csr.vtype = 1u << 3; // e16,m1; vma=vta=0.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b010, 0}; // lane 1 active; lanes 0 and 2 are skipped.
    m.regs().x.st(3, sv39_va1 - 7); // lane 1 field 0 at 8FFD; field 1 starts at 8FFF.
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA0A0);
    set_vector_element(m.regs().v.reg, 9, 0, 16, 0xB0B0);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0xA1A1);
    set_vector_element(m.regs().v.reg, 9, 1, 16, 0xB1B1);
    set_vector_element(m.regs().v.reg, 8, 2, 16, 0xA2A2);
    set_vector_element(m.regs().v.reg, 9, 2, 16, 0xB2B2);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0xEEEE});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xEE});

    const auto inst = segment(16, 2, true, 8, 3, false);
    const auto trap = execute_vector_handler(m, inst);
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1,
          "nonzero-vstart segment store faults when the active lane's second field crosses VPN 9");
    check(m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "segment store fault records lane 1 and leaves the instruction unretired");
    cvm2test::check_eq(load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFD).value,
                      std::uint16_t{0xA1A1},
                      "segment store commits lane 1 field 0 before the later field faults");
    cvm2test::check_eq(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xB1},
                      "cross-page segment store commits the mapped byte of lane 1 field 1");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0xEE});
    store_sv39_pa(m, sv39_data1 + 1, std::uint8_t{0xE1}); // lane 2 field 0 sentinel.
    store_sv39_pa(m, sv39_data1 + 3, std::uint8_t{0xE3}); // lane 2 field 1 sentinel.
    check(!execute_vector_handler(m, inst),
          "segment store replays lane 1 after mapping its crossing field page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "segment store restart clears vstart and retires the instruction");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFD).value == 0xA1A1 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0xB1 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0xB1,
          "restart replays lane 1 field 0 and completes both bytes of field 1");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1 + 1).value == 0xE1 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1 + 3).value == 0xE3,
          "masked lane 2 remains untouched after the page is mapped and the instruction replays");
}
CVMT_CASE(zicclsm_sv39_indexed_access_cross_page_fault_and_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().v.csr.vtype = 1u << 3; // e16,m1; index EEW=16.
    m.regs().v.csr.vl = 2;
    m.regs().x.st(3, sv39_va1 - 2); // Index 0 is mapped; index 1 crosses into VPN 9.
    set_vector_element(m.regs().v.reg, 16, 0, 16, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 16, 1);
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint16_t{0x1234});
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xAAAA);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0xBBBB);

    auto trap = execute_vector_handler(m, indexed(16, false, 8, 3, 16));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap),
          "unordered indexed load reports a fault on the second byte across an unmapped page");
    check(m.regs().v.csr.vstart == 1 && m.regs().pc == code &&
              get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1234 &&
              get_vector_element(m.regs().v.reg, 8, 1, 16) == 0xBBBB,
          "indexed load commits the prior lane and preserves the faulting lane for restart");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x56});
    check(!execute_vector_handler(m, indexed(16, false, 8, 3, 16)),
          "unordered indexed load resumes at vstart after mapping the missing page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 1, 16) == 0x5612,
          "indexed load restart assembles the cross-page element and retires");

    // Ordered indexed operations use the same cross-page element translation
    // while retaining their distinct instruction encoding and dispatch path.
    set_vector_element(m.regs().v.reg, 18, 0, 16, 0);
    set_vector_element(m.regs().v.reg, 18, 1, 16, 1);
    check(!execute_vector_handler(m, ordered_indexed(16, false, 12, 3, 18)),
          "ordered indexed load reads an element spanning two mapped pages");
    check(get_vector_element(m.regs().v.reg, 12, 1, 16) == 0x5612,
          "ordered indexed load assembles both bytes from their physical pages");

    set_vector_element(m.regs().v.reg, 20, 0, 16, 0xA1B2);
    set_vector_element(m.regs().v.reg, 20, 1, 16, 0xC3D4);
    check(!execute_vector_handler(m, indexed(16, true, 20, 3, 16)),
          "unordered indexed store writes an element spanning two mapped pages");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0xD4 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0xC3,
          "indexed store writes cross-page bytes to the correct physical pages");

    set_vector_element(m.regs().v.reg, 22, 0, 16, 0xE5F6);
    set_vector_element(m.regs().v.reg, 22, 1, 16, 0x0718);
    check(!execute_vector_handler(m, ordered_indexed(16, true, 22, 3, 16)),
          "ordered indexed store writes an element spanning two mapped pages");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0x18 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0x07,
          "ordered indexed store writes cross-page bytes to the correct physical pages");
}

CVMT_CASE(zicclsm_sv39_indexed_store_cross_page_fault_and_restart) {
    for (const bool ordered : {false, true}) {
        vm64_zicclsm_sv39 m{0x40000};
        init_sv39_vector_machine(m, false); // VPN 8 is mapped; VPN 9 is missing.
        m.regs().v.csr.vtype = 1u << 3; // e16,m1; index EEW=16.
        m.regs().v.csr.vl = 2;
        m.regs().v.csr.vstart = 0;
        m.regs().x.st(3, sv39_va1 - 6); // lane 0 at 8FFA; lane 1 starts at 8FFF.
        set_vector_element(m.regs().v.reg, 16, 0, 16, 0);
        set_vector_element(m.regs().v.reg, 16, 1, 16, 5);
        set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA1B2);
        set_vector_element(m.regs().v.reg, 8, 1, 16, 0xC3D4);
        store_sv39_pa(m, sv39_data0 + 0xFFA, std::uint16_t{0xEEEE});
        store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xEE});

        const auto inst = ordered ? ordered_indexed(16, true, 8, 3, 16)
                                  : indexed(16, true, 8, 3, 16);
        auto trap = execute_vector_handler(m, inst);
        check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
                  std::get<cvm2::page_fault>(*trap).kind == cvm2::page_fault::access::store &&
                  std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1,
              ordered ? "ordered indexed store faults on the second byte across an unmapped page"
                      : "unordered indexed store faults on the second byte across an unmapped page");
        check(m.regs().v.csr.vstart == 1 && m.regs().pc == code &&
                  load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFA).value ==
                      0xA1B2 &&
                  load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value ==
                      0xD4,
              ordered ? "ordered indexed store preserves lane 0 and the first byte of faulting lane 1"
                      : "unordered indexed store preserves lane 0 and the first byte of faulting lane 1");

        set_sv39_page(m, 9, sv39_data1);
        check(!execute_vector_handler(m, inst),
              ordered ? "ordered indexed store restarts after mapping the missing page"
                      : "unordered indexed store restarts after mapping the missing page");
        check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
                  load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFA).value ==
                      0xA1B2 &&
                  load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value ==
                      0xD4 &&
                  load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0xC3,
              ordered ? "ordered indexed restart completes the crossing store and retires"
                      : "unordered indexed restart completes the crossing store and retires");
    }
}

CVMT_CASE(zicclsm_sv39_indexed_segment_field_cross_page_fault_restart_and_mask) {
    for (const bool ordered : {false, true}) {
        for (const bool store : {false, true}) {
            vm64_zicclsm_sv39 m{0x40000};
            init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 and VPN 10 missing.
            m.regs().v.csr.vtype = 1u << 3; // e16,m1; index EEW=16.
            m.regs().v.csr.vl = 3;
            m.regs().v.csr.vstart = 0;
            m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 targets VPN 10 but is masked.
            m.regs().x.st(3, sv39_va1 - 7); // lane 1 field 1 starts at 0x8FFF and crosses pages.
            set_vector_element(m.regs().v.reg, 16, 0, 16, 0);
            set_vector_element(m.regs().v.reg, 16, 1, 16, 4);
            set_vector_element(m.regs().v.reg, 16, 2, 16, 0x2000);
            store_sv39_pa(m, sv39_data0 + 0xFF9, std::uint16_t{0x1122});
            store_sv39_pa(m, sv39_data0 + 0xFFB, std::uint16_t{0x3344});
            store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0x5566});
            store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x77});
            if (store) {
                set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA1A2);
                set_vector_element(m.regs().v.reg, 9, 0, 16, 0xA3A4);
                set_vector_element(m.regs().v.reg, 8, 1, 16, 0xB1B2);
                set_vector_element(m.regs().v.reg, 9, 1, 16, 0xB3B4);
                store_sv39_pa(m, sv39_data0 + 0xFF9, std::uint16_t{0xEEEE});
                store_sv39_pa(m, sv39_data0 + 0xFFB, std::uint16_t{0xEEEE});
                store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0xEEEE});
                store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xEE});
            } else {
                set_vector_element(m.regs().v.reg, 8, 0, 16, 0xCCCC);
                set_vector_element(m.regs().v.reg, 9, 0, 16, 0xDDDD);
                set_vector_element(m.regs().v.reg, 8, 1, 16, 0xEEEE);
                set_vector_element(m.regs().v.reg, 9, 1, 16, 0xFFFF);
            }

            const auto inst = indexed_segment(16, 2, store, ordered, 8, 3, 16, false);
            auto trap = execute_vector_handler(m, inst);
            check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
                      std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1,
                  store ? "indexed segment store faults on the second page of a field"
                        : "indexed segment load faults on the second page of a field");
            check(m.regs().v.csr.vstart == 1 && m.regs().pc == code,
                  store ? "indexed segment store records the faulting lane and keeps PC"
                        : "indexed segment load records the faulting lane and keeps PC");
            if (store) {
                const auto lane0_field0 = load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFF9).value;
                const auto lane0_field1 = load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFB).value;
                const auto lane1_field0 = load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFD).value;
                const auto lane1_field1_low = load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value;
                check(lane0_field0 == 0xA1A2 && lane0_field1 == 0xA3A4 &&
                          lane1_field0 == 0xB1B2 && lane1_field1_low == 0xB4,
                      std::format("ordered={} store partial values {:04x} {:04x} {:04x} {:02x}",
                                  ordered, lane0_field0, lane0_field1, lane1_field0, lane1_field1_low));
            } else {
                check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1122 &&
                          get_vector_element(m.regs().v.reg, 9, 0, 16) == 0x3344 &&
                          get_vector_element(m.regs().v.reg, 8, 1, 16) == 0x5566 &&
                          get_vector_element(m.regs().v.reg, 9, 1, 16) == 0xFFFF,
                      "indexed segment load commits earlier fields and preserves the faulting field");
            }

            set_sv39_page(m, 9, sv39_data1);
            store_sv39_pa(m, sv39_data1, static_cast<std::uint8_t>(store ? 0xB4 : 0x88));
            store_sv39_pa(m, sv39_data1 + 1, static_cast<std::uint8_t>(store ? 0xB3 : 0x99));
            check(!execute_vector_handler(m, inst),
                  store ? "indexed segment store restarts after mapping the crossing field"
                        : "indexed segment load restarts after mapping the crossing field");
            check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
                  store ? "indexed segment store restart clears vstart and retires"
                        : "indexed segment load restart clears vstart and retires");
            if (store) {
                check(load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFD).value ==
                          0xB1B2 &&
                          load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value ==
                          0xB4 &&
                          load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0xB3,
                      "indexed segment store replays the faulting lane across both pages");
            } else {
                check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1122 &&
                          get_vector_element(m.regs().v.reg, 9, 0, 16) == 0x3344 &&
                          get_vector_element(m.regs().v.reg, 8, 1, 16) == 0x5566 &&
                          get_vector_element(m.regs().v.reg, 9, 1, 16) == 0x8877,
                      "indexed segment load replays the whole faulting lane across both pages");
            }
            check(m.mem().template load_phys<std::uint64_t>(
                      sv39_l0 + 10 * sizeof(std::uint64_t)).value == 0,
                  "masked indexed segment lane remains unmapped through fault and restart");
        }
    }
}
CVMT_CASE(zicclsm_sv39_vector_cross_page_and_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, true);

    m.regs().v.csr.vtype = 1u << 3; // e16,m1
    m.regs().v.csr.vl = 3;
    m.regs().x.st(3, sv39_va1 - 1); // first e16 element itself crosses pages
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x34});
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x12});
    store_sv39_pa(m, sv39_data1 + 1, std::uint16_t{0x5678});
    store_sv39_pa(m, sv39_data1 + 3, std::uint16_t{0x9ABC});
    check(!execute_vector_handler(m, vle16(8, 3)),
          "Zicclsm vector e16 load crosses a translated Sv39 page boundary");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x34 && get_byte(m.regs().v.reg, 8, 1) == 0x12 &&
              get_byte(m.regs().v.reg, 8, 2) == 0x78 && get_byte(m.regs().v.reg, 8, 3) == 0x56,
          "cross-page e16 load assembles bytes from both physical pages");
    m.regs().x.st(3, sv39_va1 - 1);
    check(!execute_vector_handler(m, vse16(8, 3)),
          "Zicclsm vector e16 store crosses a translated Sv39 page boundary");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0x34 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0x12 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data1 + 1).value == 0x5678,
          "cross-page e16 store writes through both translated pages");

    m.regs().v.csr.vtype = 2u << 3; // e32,m1
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 3); // first e32 element crosses the page boundary
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0xEF});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0xCD});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xAB});
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x78});
    store_sv39_pa(m, sv39_data1 + 1, std::uint32_t{0x12345678});
    check(!execute_vector_handler(m, vle32(12, 3)),
          "Zicclsm vector e32 load crosses a translated Sv39 page boundary");
    check(get_byte(m.regs().v.reg, 12, 0) == 0xEF && get_byte(m.regs().v.reg, 12, 1) == 0xCD &&
              get_byte(m.regs().v.reg, 12, 2) == 0xAB && get_byte(m.regs().v.reg, 12, 3) == 0x78,
          "cross-page e32 load assembles bytes from both physical pages");
    m.regs().x.st(3, sv39_va1 - 3);
    check(!execute_vector_handler(m, vse32(12, 3)),
          "Zicclsm vector e32 store crosses a translated Sv39 page boundary");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFD).value == 0xEF &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value == 0xCD &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0xAB &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0x78,
          "cross-page e32 store writes each byte to the correct physical page");

    m.regs().v.csr.vtype = 3u << 3; // e64,m1
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 7); // first e64 element crosses with one byte in VPN 9
    for (unsigned i = 0; i < 7; ++i)
        store_sv39_pa(m, sv39_data0 + 0xFF9 + i, static_cast<std::uint8_t>(i + 1));
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x08});
    store_sv39_pa(m, sv39_data1 + 1, std::uint64_t{0x1122334455667788ull});
    check(!execute_vector_handler(m, vle64(16, 3)),
          "Zicclsm vector e64 load crosses a translated Sv39 page boundary");
    const auto vector_u64 = [&](unsigned index) {
        std::uint64_t value = 0;
        for (unsigned byte = 0; byte < 8; ++byte)
            value |= static_cast<std::uint64_t>(get_byte(m.regs().v.reg, 16, index * 8 + byte))
                     << (byte * 8);
        return value;
    };
    check(vector_u64(0) == 0x0807060504030201ull &&
              vector_u64(1) == 0x1122334455667788ull,
          "cross-page e64 load assembles both elements from their translated pages");
    m.regs().x.st(3, sv39_va1 - 7);
    check(!execute_vector_handler(m, vse64(16, 3)),
          "Zicclsm vector e64 store crosses a translated Sv39 page boundary");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 7 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 8 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint64_t>(m, sv39_data1 + 1).value ==
                  0x1122334455667788ull,
          "cross-page e64 store writes both elements through the page mapping");

    init_sv39_vector_machine(m, false);
    m.regs().v.csr.vtype = 1u << 3;
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 4); // elements 0-1 mapped; element 2 faults on VPN 9
    store_sv39_pa(m, sv39_data0 + 0xFFC, std::uint16_t{0x1234});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint16_t{0x5678});
    auto trap = execute_vector_handler(m, vle16(8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap),
          "vector load returns the page fault at the first missing element");
    if (trap && std::holds_alternative<cvm2::page_fault>(*trap)) {
        const auto& fault = std::get<cvm2::page_fault>(*trap);
        check(fault.kind == cvm2::page_fault::access::load && fault.vaddr == sv39_va1,
              "vector page fault reports load access and exact faulting VA");
    }
    check(m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "vector page fault records vstart and leaves PC at the faulting instruction");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x34 && get_byte(m.regs().v.reg, 8, 1) == 0x12 &&
              get_byte(m.regs().v.reg, 8, 2) == 0x78 && get_byte(m.regs().v.reg, 8, 3) == 0x56,
          "elements before the page fault remain committed");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint16_t{0x9ABC});
    store_sv39_pa(m, sv39_data1 + 2, std::uint16_t{0xDEF0});
    check(!execute_vector_handler(m, vle16(8, 3)),
          "vector load restarts at the saved vstart after mapping the missing page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_byte(m.regs().v.reg, 8, 4) == 0xBC && get_byte(m.regs().v.reg, 8, 5) == 0x9A &&
              get_byte(m.regs().v.reg, 8, 6) == 0xF0 && get_byte(m.regs().v.reg, 8, 7) == 0xDE,
          "restarted vector load completes remaining elements and retires");
}

CVMT_CASE(sv39_vlm_vsm_fault_and_restart_across_page_boundary) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().v.csr.vtype = 0; // e8,m1; vlm/vsm use packed bytes.
    m.regs().v.csr.vl = 24; // three packed bytes, with the last two on unmapped VPN 9.
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 1);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xA5});
    check(!m.mem().template store_phys<std::uint32_t>(code, vlm(8, 3)),
          "Sv39 vlm instruction is installed physically");
    auto trap = execute_vector_handler(m, vlm(8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).kind == cvm2::page_fault::access::load &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1 &&
              m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "vlm page fault reports the first missing packed byte and restart index");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA5,
          "vlm retains packed bytes before the page fault");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x5A});
    store_sv39_pa(m, sv39_data1 + 1, std::uint8_t{0xC3});
    check(!execute_vector_handler(m, vlm(8, 3)),
          "vlm restarts at saved vstart after mapping the missing page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_byte(m.regs().v.reg, 8, 0) == 0xA5 &&
              get_byte(m.regs().v.reg, 8, 1) == 0x5A &&
              get_byte(m.regs().v.reg, 8, 2) == 0xC3,
          "vlm restart completes remaining packed bytes and preserves the first byte");

    init_sv39_vector_machine(m, false);
    m.regs().v.csr.vtype = 0;
    m.regs().v.csr.vl = 24;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 1);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0x11);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0x22);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0x33);
    check(!m.mem().template store_phys<std::uint32_t>(code, vsm(8, 3)),
          "Sv39 vsm instruction is installed physically");
    trap = execute_vector_handler(m, vsm(8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).kind == cvm2::page_fault::access::store &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1 &&
              m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "vsm page fault reports the first missing packed byte and restart index");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0x11,
          "vsm retains packed bytes stored before the page fault");

    set_sv39_page(m, 9, sv39_data1);
    check(!execute_vector_handler(m, vsm(8, 3)),
          "vsm restarts at saved vstart after mapping the missing page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0x22 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1 + 1).value == 0x33,
          "vsm restart completes remaining packed bytes in address order");
}

CVMT_CASE(sv39_whole_register_nonzero_vstart_cross_page_element_fault_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().x.st(3, sv39_va1 - 10); // Lane 2 starts at VA1-2 and crosses into VPN 9.
    m.regs().v.csr.vstart = 2;
    for (unsigned lane = 0; lane < 4; ++lane)
        set_vector_element(m.regs().v.reg, 8, lane, 32, 0xA0A00000u + lane);
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0xD4});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xC3});

    auto trap = execute_vector_handler(m, whole_register(32, 1, false, 8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).kind == cvm2::page_fault::access::load &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1 &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "whole-register load reports the second-page fault VA at nonzero vstart");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0xA0A00000u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0xA0A00001u &&
              get_vector_element(m.regs().v.reg, 8, 2, 32) == 0xA0A00002u,
          "cross-page load fault preserves prestart lanes and does not partially write its element");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint16_t{0xB2A1});
    check(!execute_vector_handler(m, whole_register(32, 1, false, 8, 3)),
          "whole-register load restarts the cross-page element after mapping its second page");
    check(m.regs().v.csr.vstart == 0 &&
              get_vector_element(m.regs().v.reg, 8, 0, 32) == 0xA0A00000u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0xA0A00001u &&
              get_vector_element(m.regs().v.reg, 8, 2, 32) == 0xB2A1C3D4u,
          "restarted cross-page load preserves prestart lanes and assembles the full element");

    init_sv39_vector_machine(m, false);
    m.regs().x.st(3, sv39_va1 - 10);
    m.regs().v.csr.vstart = 2;
    for (unsigned lane = 0; lane < 4; ++lane)
        set_vector_element(m.regs().v.reg, 8, lane, 32, 0x11223340u + lane);
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x55});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x66});
    store_sv39_pa(m, sv39_data1, std::uint16_t{0x8877});

    trap = execute_vector_handler(m, whole_register(32, 1, true, 8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).kind == cvm2::page_fault::access::store &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1 &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "whole-register store reports the second-page fault VA at nonzero vstart");
    cvm2test::check_eq(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value,
                      std::uint8_t{0x42}, "cross-page store commits the first byte before the page fault");
    cvm2test::check_eq(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0x33}, "cross-page store commits the second byte before the page fault");
    cvm2test::check_eq(load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data1).value,
                      std::uint16_t{0x8877}, "cross-page store preserves mapped second-page bytes");

    set_sv39_page(m, 9, sv39_data1);
    check(!execute_vector_handler(m, whole_register(32, 1, true, 8, 3)),
          "whole-register store restarts the cross-page element after mapping its second page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value == 0x42 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0x33 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0x22 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1 + 1).value == 0x11,
          "restarted cross-page store writes every byte of the element and retires");
}

CVMT_CASE(sv39_whole_register_fault_and_restart_across_page_boundary) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().x.st(3, sv39_va1 - 8); // EEW=32: elements 0-1 mapped; element 2 faults.
    for (unsigned i = 0; i < 4; ++i)
        set_vector_element(m.regs().v.reg, 8, i, 32, 0xA0A00000u + i);
    store_sv39_pa(m, sv39_data0 + 0xFF8, std::uint32_t{0x11223344u});
    store_sv39_pa(m, sv39_data0 + 0xFFC, std::uint32_t{0x55667788u});

    auto trap = execute_vector_handler(m, whole_register(32, 1, false, 8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).kind == cvm2::page_fault::access::load &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1 &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "whole-register load page fault records the first missing element for restart");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0x55667788u &&
              get_vector_element(m.regs().v.reg, 8, 2, 32) == 0xA0A00002u &&
              get_vector_element(m.regs().v.reg, 8, 3, 32) == 0xA0A00003u,
          "whole-register load commits mapped elements and preserves the faulting tail");
    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint32_t{0x99AABBCCu});
    store_sv39_pa(m, sv39_data1 + 4, std::uint32_t{0xDDEEFF00u});
    check(!execute_vector_handler(m, whole_register(32, 1, false, 8, 3)),
          "whole-register load restarts after mapping the missing page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0x55667788u &&
              get_vector_element(m.regs().v.reg, 8, 2, 32) == 0x99AABBCCu &&
              get_vector_element(m.regs().v.reg, 8, 3, 32) == 0xDDEEFF00u,
          "whole-register load restart preserves prior elements and completes the tail");

    init_sv39_vector_machine(m, false);
    m.regs().x.st(3, sv39_va1 - 8);
    for (unsigned i = 0; i < 4; ++i)
        set_vector_element(m.regs().v.reg, 8, i, 32, 0x10203040u + i);
    store_sv39_pa(m, sv39_data0 + 0xFF8, std::uint32_t{0});
    store_sv39_pa(m, sv39_data0 + 0xFFC, std::uint32_t{0});
    store_sv39_pa(m, sv39_data1, std::uint32_t{0xDEADBEEFu});
    store_sv39_pa(m, sv39_data1 + 4, std::uint32_t{0xCAFEBABEu});
    trap = execute_vector_handler(m, whole_register(32, 1, true, 8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).kind == cvm2::page_fault::access::store &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1 &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "whole-register store page fault records the first missing element for restart");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint32_t>(m, sv39_data0 + 0xFF8).value ==
              0x10203040u &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint32_t>(m, sv39_data0 + 0xFFC).value ==
              0x10203041u &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint32_t>(m, sv39_data1).value ==
              0xDEADBEEFu &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint32_t>(m, sv39_data1 + 4).value ==
              0xCAFEBABEu,
          "whole-register store commits mapped elements and leaves the unmapped tail untouched");
    set_sv39_page(m, 9, sv39_data1);
    check(!execute_vector_handler(m, whole_register(32, 1, true, 8, 3)),
          "whole-register store restarts after mapping the missing page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint32_t>(m, sv39_data1).value ==
                  0x10203042u &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint32_t>(m, sv39_data1 + 4).value ==
                  0x10203043u,
          "whole-register store restart writes the remaining elements and retires");
}

CVMT_CASE(sv39_whole_register_load_trap_csrs_and_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().x.st(3, sv39_va1 - 8); // vl1re32: elements 0-1 mapped; element 2 faults.
    m.regs().v.csr.vstart = 0;
    for (unsigned lane = 0; lane < 4; ++lane)
        set_vector_element(m.regs().v.reg, 8, lane, 32, 0xA0A00000u + lane);
    store_sv39_pa(m, sv39_data0 + 0xFF8, std::uint32_t{0x11223344u});
    store_sv39_pa(m, sv39_data0 + 0xFFC, std::uint32_t{0x55667788u});
    check(!m.mem().template store_phys<std::uint32_t>(
              code, whole_register(32, 1, false, 8, 3)),
          "whole-register load instruction is installed physically for trap test");
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "whole-register page fault is delivered through m.step");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 0x100 &&
              m.regs().v.csr.vstart == 2,
          "whole-register trap reports cause, exact mtval, mepc, handler PC, and vstart");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0x55667788u &&
              get_vector_element(m.regs().v.reg, 8, 2, 32) == 0xA0A00002u,
          "whole-register trap preserves completed writes and the faulting element");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint32_t{0x99AABBCCu});
    store_sv39_pa(m, sv39_data1 + 4, std::uint32_t{0xDDEEFF00u});
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv | mstatus_mpp_s),
          "whole-register retry restores MPRV supervisor translation");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code; // Resume the faulting instruction as a trap handler would via mepc.
    check(!m.step(), "whole-register load restarts through m.step after mapping the page");
    check(m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0x55667788u &&
              get_vector_element(m.regs().v.reg, 8, 2, 32) == 0x99AABBCCu &&
              get_vector_element(m.regs().v.reg, 8, 3, 32) == 0xDDEEFF00u,
          "whole-register trap retry clears vstart and completes the remaining elements");
}

CVMT_CASE(zicclsm_sv39_fault_only_first_cross_page_element_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().v.csr.vtype = 1u << 3; // e16,m1, undisturbed tail.
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 1); // element zero crosses into the missing page.
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA55A);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0x5AA5);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x34});
    const auto inst = vleff(16, 8, 3);

    const auto first_fault = execute_vector_handler(m, inst);
    check(first_fault && std::holds_alternative<cvm2::page_fault>(*first_fault),
          "fault-only-first element-zero cross-page fault is not suppressed");
    if (first_fault && std::holds_alternative<cvm2::page_fault>(*first_fault)) {
        const auto& fault = std::get<cvm2::page_fault>(*first_fault);
        check(fault.kind == cvm2::page_fault::access::load && fault.vaddr == sv39_va1,
              "fault-only-first reports the missing second byte of element zero");
    }
    check(m.regs().v.csr.vstart == 0 && m.regs().v.csr.vl == 2 && m.regs().pc == code &&
              get_vector_element(m.regs().v.reg, 8, 0, 16) == 0xA55A,
          "faulting FOF element remains wholly undisturbed and restartable");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x12});
    store_sv39_pa(m, sv39_data1 + 1, std::uint16_t{0x5678});
    check(!execute_vector_handler(m, inst),
          "fault-only-first cross-page element restarts after mapping its second page");
    check(m.regs().v.csr.vstart == 0 && m.regs().v.csr.vl == 2 && m.regs().pc == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1234 &&
              get_vector_element(m.regs().v.reg, 8, 1, 16) == 0x5678,
          "FOF restart commits both complete elements and retires");

    // Unmap VPN 9 again. Element zero is fully mapped; element one straddles
    // the page boundary and its later fault must be suppressed by FOF.
    check(!m.mem().template store_phys<std::uint64_t>(sv39_l0 + 9 * sizeof(std::uint64_t), 0),
          "second FOF cross-page mapping is removed");
    m.mem().bump_version();
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 3);
    for (unsigned lane = 0; lane < 3; ++lane)
        set_vector_element(m.regs().v.reg, 12, lane, 16, 0xA5A5);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0x11});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x22});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x33});
    m.regs().pc = code;
    check(!execute_vector_handler(m, vleff(16, 12, 3)),
          "later FOF cross-page element fault is suppressed");
    check(m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_vector_element(m.regs().v.reg, 12, 0, 16) == 0x2211 &&
              get_vector_element(m.regs().v.reg, 12, 1, 16) == 0xA5A5,
          "suppressed cross-page fault truncates vl without partially writing the faulting element");
}

CVMT_CASE(supm_sv39_cross_page_vector_element_fault_mtval_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "cross-page vector element user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 1u << 3; // e16,m1
    m.regs().v.csr.vl = 1;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull);
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA55A);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x34});
    check(!m.mem().template store_phys<std::uint32_t>(code, vle16(8, 3)),
          "cross-page e16 load instruction is installed physically");
    check(!m.mem().template store_phys<std::uint32_t>(code + 4, vse16(8, 3)),
          "cross-page e16 store instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "cross-page e16 load faults on its unmapped second byte");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code &&
              m.regs().v.csr.vstart == 0,
          "cross-page e16 load reports the exact faulting byte and keeps element vstart");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0xA55A,
          "cross-page e16 load does not partially commit a faulting vector element");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x12});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "cross-page e16 load restarts after mapping the second byte");
    check(m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1234,
          "cross-page e16 load retry commits the complete element and retires");

    check(!m.mem().template store_phys<std::uint64_t>(sv39_l0 + 9 * sizeof(std::uint64_t), 0),
          "second page is unmapped before testing the crossing store");
    m.mem().bump_version();
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xBEEF);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x77});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code + 4;
    check(!m.step(), "cross-page e16 store faults on its unmapped second byte");
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code + 4 &&
              m.regs().v.csr.vstart == 0,
          "cross-page e16 store reports the exact faulting byte and keeps element vstart");
    check(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0xEF,
          "cross-page e16 store exposes the first byte written before the second-byte fault");

    map_user_page(9, sv39_data1);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code + 4;
    check(!m.step(), "cross-page e16 store restarts after mapping the second byte");
    check(m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 8 &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0xEF &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value == 0xBE,
          "cross-page e16 store retry completes the element across both physical pages and retires");
}

CVMT_CASE(supm_sv39_strided_e16_cross_page_fault_partial_commit_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "strided e16 user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 1u << 3; // e16,m1
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull - 2); // lane 0 at 8FFD; lane 1 crosses at 8FFF.
    m.regs().x.st(4, 2);
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA1B2);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0xC3D4);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0x1122});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x33});
    const auto load_inst = strided(16, false, 8, 3, 4);
    check(!m.mem().template store_phys<std::uint32_t>(code, load_inst),
          "strided e16 load instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "strided e16 load faults on the unmapped second page");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code &&
              m.regs().v.csr.vstart == 1,
          "strided e16 load reports the faulting byte and lane precisely");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1122 &&
              get_vector_element(m.regs().v.reg, 8, 1, 16) == 0xC3D4,
          "strided e16 load commits the prior lane and preserves the faulting lane");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x44});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "strided e16 load restarts at the faulting lane");
    check(m.regs().v.csr.vstart == 0 && static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1122 &&
              get_vector_element(m.regs().v.reg, 8, 1, 16) == 0x4433,
          "strided e16 load restart preserves the prior lane and completes the faulting lane");

    check(!m.mem().template store_phys<std::uint64_t>(sv39_l0 + 9 * sizeof(std::uint64_t), 0),
          "second page is unmapped before the strided e16 store");
    m.mem().bump_version();
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull - 2);
    m.regs().v.csr.vstart = 0;
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0x5566});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x77});
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA1B2);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0xE5F6);
    const auto store_inst = strided(16, true, 8, 3, 4);
    check(!m.mem().template store_phys<std::uint32_t>(code, store_inst),
          "strided e16 store instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "strided e16 store faults on the unmapped second page");
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code &&
              m.regs().v.csr.vstart == 1,
          "strided e16 store reports the faulting byte and lane precisely");
    check(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFD).value == 0xB2 &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value == 0xA1 &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0xF6,
          "strided e16 store commits prior lane and first byte of the faulting lane");

    map_user_page(9, sv39_data1);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "strided e16 store restarts at the faulting lane");
    check(m.regs().v.csr.vstart == 0 && static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value == 0xE5,
          "strided e16 store restart completes the faulting lane and retires");
}
CVMT_CASE(supm_sv39_fp_payload_vector_load_fault_and_restart) {
    using vm64_supm_fp_sv39 = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u,
                                      isa::sv39, isa::supm, isa::v, isa::f>;
    vm64_supm_fp_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm FP payload page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm vector data accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());

    constexpr std::uint64_t payload0 = 0x7FF8000000000042ull;
    constexpr std::uint64_t payload1 = 0xFFF0000000000001ull;
    constexpr std::uint64_t payload2 = 0x0000000000000001ull;
    m.regs().v.csr.vtype = 3u << 3; // e64,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FF8ull);
    store_sv39_pa(m, sv39_data0 + 0xFF8, payload0);
    check(!m.mem().template store_phys<std::uint32_t>(code, vle64(8, 3)),
          "ordinary vle64 instruction is installed physically");
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "later-lane Supm page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "payload load fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "payload load fault records the failing lane in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "payload load page fault reports cause 13 and mtval 0x9000");
    cvm2test::check_eq(get_vector_element(m.regs().v.reg, 8, 0, 64), payload0,
                      "completed floating-point payload bits survive the later-lane fault");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, payload1);
    store_sv39_pa(m, sv39_data1 + 8, payload2);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv); // MPP=U after trap return setup.
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "payload load restarts after mapping the missing page");
    check(m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 64) == payload0 &&
              get_vector_element(m.regs().v.reg, 8, 1, 64) == payload1 &&
              get_vector_element(m.regs().v.reg, 8, 2, 64) == payload2,
          "restarted ordinary vector load preserves prior and loads remaining payload bits");
}
CVMT_CASE(supm_sv39_unit_segment_fault_reports_masked_mtval_and_restarts) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for segment data accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm segment user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFEull);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB1);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xB2);
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x41});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x42});
    const auto inst = segment(8, 2, false, 8, 3);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "segment instruction is installed through physical memory while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "segment load page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "segment fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "segment fault records the failing segment in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "segment Supm page fault reports the masked field VA in mtval");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
              get_byte(m.regs().v.reg, 9, 0) == 0x42 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xB1 &&
              get_byte(m.regs().v.reg, 9, 1) == 0xB2,
          "completed segment remains committed and faulting segment remains untouched");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x51});
    store_sv39_pa(m, sv39_data1 + 1, std::uint8_t{0x52});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "segment load restarts after mapping the missing masked page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "segment restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "segment restart retires the instruction");
    check(get_byte(m.regs().v.reg, 8, 1) == 0x51 &&
              get_byte(m.regs().v.reg, 9, 1) == 0x52,
          "segment restart loads every field in the previously faulting segment");
}

CVMT_CASE(supm_sv39_unit_segment_nf3_field2_fault_partial_writeback_and_restart) {
    const auto map_user_page = [](auto& m, unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "NF=3 segment user page-table leaf is stored");
        m.mem().bump_version();
    };

    // This checks CVM's current sequential field-access behavior. RVV records
    // vstart per segment, but does not require a particular partial-field order.
    {
        vm64_supm_sv39 m{0x40000};
        init_sv39_vector_machine(m, false);
        m.regs().upm.set_pmlen(7);
        check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
              "MPRV with MPP=U enables Supm for NF=3 loads");
        cvm2::detail::deliver::sync(m.regs(), m.mem());
        map_user_page(m, 8, sv39_data0);
        m.regs().v.csr.vtype = 0; // e8,m1
        m.regs().v.csr.vl = 2;
        m.regs().v.csr.vstart = 0;
        m.regs().x.st(3, 0xFE00'0000'0000'8FFBull);
        for (unsigned field = 0; field < 3; ++field) {
            set_vector_element(m.regs().v.reg, 8 + field, 0, 8, 0xD0 + field);
            set_vector_element(m.regs().v.reg, 8 + field, 1, 8, 0xE0 + field);
        }
        for (unsigned offset = 0; offset < 5; ++offset)
            store_sv39_pa(m, sv39_data0 + 0xFFB + offset,
                          static_cast<std::uint8_t>(0x41 + offset));
        const auto inst = segment(8, 3, false, 8, 3);
        check(!m.mem().template store_phys<std::uint32_t>(code, inst),
              "NF=3 segment load instruction is installed physically");
        m.regs().csr.write(sv39_mstatus, mstatus_mprv);
        m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
        m.regs().pc = code;

        check(!m.step(), "NF=3 third-field load fault is delivered to M mode");
        std::uint64_t mcause = 0, mtval = 0, mepc = 0;
        m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
        m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
        m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
        check(mcause == 13, "NF=3 load reports a load page fault");
        check(mtval == sv39_va1, std::format("NF=3 load reports third field address (got {:#x})", mtval));
        check(mepc == code, "NF=3 load reports the segment instruction PC");
        check(m.regs().v.csr.vstart == 1,
              "NF=3 load reports the faulting segment in vstart");
        check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
                  get_byte(m.regs().v.reg, 9, 0) == 0x42 &&
                  get_byte(m.regs().v.reg, 10, 0) == 0x43 &&
                  get_byte(m.regs().v.reg, 8, 1) == 0x44 &&
                  get_byte(m.regs().v.reg, 9, 1) == 0x45 &&
                  get_byte(m.regs().v.reg, 10, 1) == 0xE2,
              "NF=3 load commits earlier fields and preserves the faulting field");

        map_user_page(m, 9, sv39_data1);
        store_sv39_pa(m, sv39_data1, std::uint8_t{0x46});
        m.regs().csr.write(sv39_mstatus, mstatus_mprv);
        cvm2::detail::deliver::sync(m.regs(), m.mem());
        m.regs().pc = code;
        check(!m.step() && m.regs().v.csr.vstart == 0 &&
                  static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
                  get_byte(m.regs().v.reg, 10, 1) == 0x46,
              "NF=3 load restart completes the remaining field and retires");
    }

    {
        vm64_supm_sv39 m{0x40000};
        init_sv39_vector_machine(m, false);
        m.regs().upm.set_pmlen(7);
        check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
              "MPRV with MPP=U enables Supm for NF=3 stores");
        cvm2::detail::deliver::sync(m.regs(), m.mem());
        map_user_page(m, 8, sv39_data0);
        m.regs().v.csr.vtype = 0; // e8,m1
        m.regs().v.csr.vl = 2;
        m.regs().v.csr.vstart = 0;
        m.regs().x.st(3, 0xFE00'0000'0000'8FFBull);
        for (unsigned field = 0; field < 3; ++field) {
            set_vector_element(m.regs().v.reg, 8 + field, 0, 8, 0x51 + field);
            set_vector_element(m.regs().v.reg, 8 + field, 1, 8, 0x61 + field);
        }
        const auto inst = segment(8, 3, true, 8, 3);
        check(!m.mem().template store_phys<std::uint32_t>(code, inst),
              "NF=3 segment store instruction is installed physically");
        m.regs().csr.write(sv39_mstatus, mstatus_mprv);
        m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
        m.regs().pc = code;

        check(!m.step(), "NF=3 third-field store fault is delivered to M mode");
        std::uint64_t mcause = 0, mtval = 0, mepc = 0;
        m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
        m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
        m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
        check(mcause == 15 && mtval == sv39_va1 && mepc == code &&
                  m.regs().v.csr.vstart == 1,
              "NF=3 store reports the third field page fault and segment vstart");
        for (unsigned offset = 0; offset < 5; ++offset) {
            const auto value = load_sv39_pa<decltype(m), std::uint8_t>(m, sv39_data0 + 0xFFB + offset);
            const std::uint8_t expected = offset < 3
                                              ? static_cast<std::uint8_t>(0x51 + offset)
                                              : static_cast<std::uint8_t>(0x61 + offset - 3);
            check(!value.err && value.value == expected,
                  std::format("NF=3 store field offset {} expected {:#x}, got {:#x}",
                              offset, expected, value.value));
        }

        map_user_page(m, 9, sv39_data1);
        m.regs().csr.write(sv39_mstatus, mstatus_mprv);
        cvm2::detail::deliver::sync(m.regs(), m.mem());
        m.regs().pc = code;
        check(!m.step() && m.regs().v.csr.vstart == 0 &&
                  static_cast<std::uint64_t>(m.regs().pc) == code + 4,
              "NF=3 store restart completes the remaining field and retires");
        const auto last = load_sv39_pa<decltype(m), std::uint8_t>(m, sv39_data1);
        check(!last.err && last.value == 0x63,
              "NF=3 store restart writes the previously faulting field");
    }
}

CVMT_CASE(supm_sv39_unit_segment_load_nonzero_field_fault_mask_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for unit-segment loads");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm unit-segment-load user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFDu);
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 masked.
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xD1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xD2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xD3);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xD4);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xD5);
    set_vector_element(m.regs().v.reg, 9, 2, 8, 0xD6);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0xA1}); // lane 0, field 0
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0xA2}); // lane 0, field 1
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xB1}); // lane 1, field 0
    const auto inst = segment(8, 2, false, 8, 3, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "unit-segment load instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "unit-segment load field page fault is delivered to M mode");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code &&
              m.regs().v.csr.vstart == 1,
          "unit-segment load reports field VA, load-page-fault cause, and failing lane");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA1 &&
              get_byte(m.regs().v.reg, 9, 0) == 0xA2 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xB1 &&
              get_byte(m.regs().v.reg, 9, 1) == 0xD4 &&
              get_byte(m.regs().v.reg, 8, 2) == 0xD5 &&
              get_byte(m.regs().v.reg, 9, 2) == 0xD6,
          "unit-segment load commits prior fields, preserves the faulting field, and skips the masked lane");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0xB2});
    store_sv39_pa(m, sv39_data1 + 1, std::uint8_t{0xE1});
    store_sv39_pa(m, sv39_data1 + 2, std::uint8_t{0xE2});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "unit-segment load restarts after mapping the missing field page");
    check(m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4,
          "unit-segment load restart clears vstart and retires");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA1 &&
              get_byte(m.regs().v.reg, 9, 0) == 0xA2 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xB1 &&
              get_byte(m.regs().v.reg, 9, 1) == 0xB2 &&
              get_byte(m.regs().v.reg, 8, 2) == 0xD5 &&
              get_byte(m.regs().v.reg, 9, 2) == 0xD6,
          "unit-segment restart completes the faulting lane and leaves the masked lane undisturbed");
}

CVMT_CASE(supm_sv39_unit_segment_store_field_fault_mtval_vstart_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for unit-segment stores");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm unit-segment store user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFDu);
    for (unsigned lane = 0; lane < 3; ++lane) {
        set_vector_element(m.regs().v.reg, 8, lane, 8, 0xA0 + lane);
        set_vector_element(m.regs().v.reg, 9, lane, 8, 0xB0 + lane);
    }
    m.regs().v.reg[0] = {0b011, 0}; // lane 2 masked
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0x41});
    const auto inst = segment(8, 2, true, 8, 3, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "unit-segment store instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "unit-segment store field page fault is delivered to M mode");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code &&
              m.regs().v.csr.vstart == 1,
          "unit-segment store reports exact field VA, store-page-fault cause, and failing lane");
    check(m.mem().template load_phys<std::uint8_t>(sv39_data0 + 0xFFD).value == 0xA0 &&
              m.mem().template load_phys<std::uint8_t>(sv39_data0 + 0xFFE).value == 0xB0 &&
              m.mem().template load_phys<std::uint8_t>(sv39_data0 + 0xFFF).value == 0xA1,
          "unit-segment store commits earlier fields and the first field before the fault");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1 + 1, std::uint8_t{0x61});
    store_sv39_pa(m, sv39_data1 + 2, std::uint8_t{0x62});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "unit-segment store restarts after mapping the missing field page");
    check(m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4,
          "unit-segment store restart clears vstart and retires");
    check(m.mem().template load_phys<std::uint8_t>(sv39_data0 + 0xFFD).value == 0xA0 &&
              m.mem().template load_phys<std::uint8_t>(sv39_data0 + 0xFFE).value == 0xB0 &&
              m.mem().template load_phys<std::uint8_t>(sv39_data0 + 0xFFF).value == 0xA1 &&
              m.mem().template load_phys<std::uint8_t>(sv39_data1).value == 0xB1,
          "unit-segment store restart replays the faulting lane and preserves earlier writes");
    check(m.mem().template load_phys<std::uint8_t>(sv39_data1 + 1).value == 0x61 &&
              m.mem().template load_phys<std::uint8_t>(sv39_data1 + 2).value == 0x62,
          "unit-segment store skips the masked lane after restart");
}

CVMT_CASE(supm_sv39_indexed_load_fault_reports_masked_mtval_and_restarts) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for indexed data accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm indexed user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFEull);
    check(cvm2::detail::exec::mask_user_data_pointer(m.regs(),
              m.regs().x.ld(3)) == sv39_va1 - 2,
          "Supm indexed base strips the tag to the expected Sv39 VA");
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 2); // masked VA 0x9000, VPN 9
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x41});
    auto mapped_probe = m.mem().template load<std::uint8_t>(sv39_va1 - 2);
    check(!mapped_probe.err && mapped_probe.value == 0x41,
          "VPN 8 mapping resolves the first indexed lane before the fault");
    check(!m.mem().template store_phys<std::uint32_t>(code, indexed(8, false, 8, 3, 16)),
          "indexed instruction is installed through physical memory while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "indexed load page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "indexed fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "indexed fault records the failing lane in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "indexed Supm page fault reports the masked VA in mtval");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41,
          "indexed element before the page fault remains committed");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x52});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv); // MPP=U after trap return setup.
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "indexed load restarts after mapping the missing masked page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "indexed restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "indexed restart retires the instruction");
    cvm2test::check_eq(static_cast<unsigned>(get_byte(m.regs().v.reg, 8, 1)), 0x52u,
                      "indexed restart loads the previously faulting lane");
}

CVMT_CASE(supm_sv39_ordered_indexed_load_fault_mtval_vstart_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for ordered indexed loads");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "ordered indexed load user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFEull);
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 masked.
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 2); // masked VA 0x9000
    set_vector_element(m.regs().v.reg, 16, 2, 8, 0x2000); // unmapped VA 0xAFFE
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA0);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xA1);
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x51});
    check(!m.mem().template store_phys<std::uint32_t>(
              code, ordered_indexed(8, false, 8, 3, 16, false)),
          "ordered indexed load instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "ordered indexed load page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "ordered indexed load fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "ordered indexed load fault records the faulting element");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "ordered indexed load reports cause 13 and masked fault VA in mtval");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x51 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xA1,
          "ordered indexed load commits the completed lane and preserves the faulting lane");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x62});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv); // MPP=U for retried data access.
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "ordered indexed load restarts after mapping the missing page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "ordered indexed restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "ordered indexed restart retires the instruction");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x51 &&
              get_byte(m.regs().v.reg, 8, 1) == 0x62,
          "ordered indexed restart loads the faulting lane and preserves the committed lane");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked ordered indexed lane remains unmapped and does not fault");
}

CVMT_CASE(supm_sv39_ordered_indexed_store_fault_mtval_vstart_mask_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for ordered indexed stores");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm ordered indexed-store user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 0 commits in VPN 8, lane 1 faults in unmapped VPN 9, and masked
    // lane 2 points into unmapped VPN 10 and must remain unaccessed.
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull);
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 masked.
    set_vector_element(m.regs().v.reg, 16, 0, 32, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 32, 1);
    set_vector_element(m.regs().v.reg, 16, 2, 32, 0x1001);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB2);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xC3);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x41});
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x52});
    check(!m.mem().template store_phys<std::uint32_t>(
              code, ordered_indexed(32, true, 8, 3, 16, false)),
          "ordered indexed store is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "ordered indexed store page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "ordered indexed store fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "ordered indexed store fault records lane 1 in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code,
          "ordered indexed store reports cause 15 and exact fault VA in mtval");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(
                          m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xA1},
                      "ordered indexed store preserves lane 0 write before the fault");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0x52},
                      "ordered indexed store does not write faulting lane 1");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked ordered indexed lane 2 remains unmapped after the fault");

    map_user_page(9, sv39_data1);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "ordered indexed store restarts after mapping lane 1 page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "ordered indexed store restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "ordered indexed store restart advances PC");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0xB2},
                      "ordered indexed store restart writes lane 1");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked ordered indexed lane 2 remains unmapped after restart");
}

CVMT_CASE(supm_sv39_indexed_unordered_store_fault_reports_masked_mtval_and_restarts) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for indexed store accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm indexed-store user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 0 commits through VPN 8, lane 1 faults in VPN 9, and masked lane 2
    // points into the still-unmapped VPN 10.
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull);
    set_vector_element(m.regs().v.reg, 0, 0, 8, 0x03); // lanes 0 and 1 active
    set_vector_element(m.regs().v.reg, 16, 0, 32, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 32, 1);
    set_vector_element(m.regs().v.reg, 16, 2, 32, 0x2000);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB2);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xC3);
    check(!m.mem().template store_phys<std::uint32_t>(code, indexed(32, true, 8, 3, 16, false)),
          "indexed-unordered store is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "indexed-unordered store page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "indexed-unordered store fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "indexed-unordered store fault records the failing lane in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code,
          "indexed-unordered store page fault reports cause 15 and exact masked VA in mtval");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xA1},
                      "indexed-unordered store preserves the element committed before the fault");

    map_user_page(9, sv39_data1);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "indexed-unordered store restarts after mapping the missing page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "indexed-unordered store restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "indexed-unordered store restart retires the instruction");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0xB2},
                      "indexed-unordered store restart writes the previously faulting lane");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked-off indexed store lane remains unmapped and does not fault");
}

CVMT_CASE(supm_sv39_indexed_segment_store_nonzero_field_fault_restarts_and_skips_masked_lane) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for indexed segment stores");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm indexed segment-store user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 0 writes fields at VA 0x8FFD and 0x8FFE. Lane 1's field 0
    // writes at 0x8FFF; its field 1 faults at 0x9000 (unmapped VPN 9).
    // Masked lane 2 points at VPN 10 and must not be accessed.
    m.regs().v.csr.vtype = 0; // data SEW=e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFDull);
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 masked
    set_vector_element(m.regs().v.reg, 16, 0, 32, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 32, 2);
    set_vector_element(m.regs().v.reg, 16, 2, 32, 0x2000);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB1);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xB2);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0x41});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x42});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x43});
    const auto inst = indexed_segment(32, 2, true, false, 8, 3, 16, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "indexed segment-store instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "indexed segment-store field page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "indexed segment-store fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "indexed segment-store fault records the failing nonzero lane");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code,
          "indexed segment-store fault reports cause 15 and exact masked field VA in mtval");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFD).value,
                      std::uint8_t{0xA1},
                      "indexed segment store preserves lane 0 field 0 before the fault");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value,
                      std::uint8_t{0xA2},
                      "indexed segment store preserves lane 0 field 1 before the fault");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xB1},
                      "indexed segment store commits lane 1 field 0 before field 1 faults");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x44});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "indexed segment store restarts after mapping the missing field page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "indexed segment-store restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "indexed segment-store restart retires the instruction");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xB1},
                      "indexed segment-store restart correctly replays lane 1 field 0");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0xB2},
                      "indexed segment-store restart writes the faulting field at VPN 9");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked-off indexed segment lane remains unmapped and does not fault");
}

CVMT_CASE(supm_sv39_ordered_indexed_segment_store_later_lane_field_fault_restarts_and_skips_masked_lane) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for ordered indexed segment stores");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm ordered indexed segment-store user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 0 writes fields at VA 0x8FFD and 0x8FFE. Lane 1's field 0
    // writes at 0x8FFF; its field 1 faults at 0x9000 (unmapped VPN 9).
    // Masked lane 2 points at VPN 10 and must not be accessed.
    m.regs().v.csr.vtype = 0; // data SEW=e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFDull);
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 masked
    set_vector_element(m.regs().v.reg, 16, 0, 32, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 32, 2);
    set_vector_element(m.regs().v.reg, 16, 2, 32, 0x2000);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB1);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xB2);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0x41});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x42});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x43});
    const auto inst = indexed_segment(32, 2, true, true, 8, 3, 16, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "ordered indexed segment-store instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "ordered indexed segment-store field page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "ordered indexed segment-store fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "ordered indexed segment-store fault records the failing nonzero lane");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code,
          "ordered indexed segment-store fault reports cause 15 and exact masked field VA in mtval");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFD).value,
                      std::uint8_t{0xA1},
                      "ordered indexed segment store preserves lane 0 field 0 before the fault");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value,
                      std::uint8_t{0xA2},
                      "ordered indexed segment store preserves lane 0 field 1 before the fault");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xB1},
                      "ordered indexed segment store commits lane 1 field 0 before field 1 faults");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x44});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "ordered indexed segment store restarts after mapping the missing field page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "ordered indexed segment-store restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "ordered indexed segment-store restart retires the instruction");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xB1},
                      "ordered indexed segment-store restart correctly replays lane 1 field 0");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0xB2},
                      "ordered indexed segment-store restart writes the faulting field at VPN 9");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked-off indexed segment lane remains unmapped and does not fault");
}

CVMT_CASE(supm_sv39_indexed_segment_load_later_lane_field_fault_restarts_and_skips_masked_lane) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables indexed segment loads");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "indexed segment-load user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 0 loads fields at 0x8FFD/0x8FFE. Lane 1 loads field 0 at
    // 0x8FFF, then faults on field 1 at 0x9000. Masked lane 2 targets VPN 10.
    m.regs().v.csr.vtype = 0; // data SEW=e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFDull);
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 masked
    set_vector_element(m.regs().v.reg, 16, 0, 32, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 32, 2);
    set_vector_element(m.regs().v.reg, 16, 2, 32, 0x2000);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB1);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xB2);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0x41});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x42});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x43});
    const auto inst = indexed_segment(32, 2, false, false, 8, 3, 16, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "indexed segment-load instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "later indexed segment field page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "indexed segment-load fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "indexed segment-load fault records the failing nonzero lane");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "indexed segment-load fault reports cause 13 and exact masked field VA");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
              get_byte(m.regs().v.reg, 9, 0) == 0x42 &&
              get_byte(m.regs().v.reg, 8, 1) == 0x43 &&
              get_byte(m.regs().v.reg, 9, 1) == 0xB2,
          "completed lane and first field commit while faulting field stays unchanged");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x52});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "indexed segment load restarts after mapping the missing field page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "indexed segment-load restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "indexed segment-load restart retires the instruction");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
              get_byte(m.regs().v.reg, 9, 0) == 0x42 &&
              get_byte(m.regs().v.reg, 8, 1) == 0x43 &&
              get_byte(m.regs().v.reg, 9, 1) == 0x52,
          "restart replays the faulting lane and completes both segment fields");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked indexed segment lane remains unmapped and does not fault");
}

CVMT_CASE(supm_sv39_indexed_segment_field_fault_reports_masked_mtval_and_restarts) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for indexed segment accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm indexed segment user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 1;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull);
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0); // fields address VA 0x8FFF and 0x9000.
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x41});
    const auto inst = indexed_segment(8, 2, false, false, 8, 3, 16);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "indexed segment instruction is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "indexed segment field page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "indexed segment fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "indexed segment field fault records the failing segment in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "indexed segment field page fault reports exact masked VA in mtval");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
              get_byte(m.regs().v.reg, 9, 0) == 0xA2,
          "mapped field commits while the faulting field remains untouched");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x52});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "indexed segment load restarts after mapping the missing field page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "indexed segment restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "indexed segment restart retires the instruction");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
              get_byte(m.regs().v.reg, 9, 0) == 0x52,
          "indexed segment restart completes both fields");
}

CVMT_CASE(supm_sv39_ordered_indexed_segment_field_fault_mtval_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for ordered indexed segment accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm ordered indexed segment user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 1;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull);
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0); // fields address VA 0x8FFF and 0x9000.
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x41});
    const auto inst = indexed_segment(8, 2, false, true, 8, 3, 16);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "ordered indexed segment instruction is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "ordered indexed segment field page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "ordered indexed segment fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "ordered indexed segment field fault records the failing segment in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "ordered indexed segment field page fault reports exact masked VA in mtval");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
              get_byte(m.regs().v.reg, 9, 0) == 0xA2,
          "mapped field commits while the faulting field remains untouched");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x52});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "ordered indexed segment load restarts after mapping the missing field page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "ordered indexed segment restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "ordered indexed segment restart retires the instruction");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
              get_byte(m.regs().v.reg, 9, 0) == 0x52,
          "ordered indexed segment restart completes both fields");
}

CVMT_CASE(supm_sv39_fault_only_first_suppression_mtval_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for fault-only-first data accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm fault-only-first user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFEull);
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x41});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x42});
    check(!m.mem().template store_phys<std::uint32_t>(code, vleff(8, 8, 3)),
          "fault-only-first instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "later Sv39 page fault is suppressed by fault-only-first");
    check(m.regs().v.csr.vl == 2 && m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4,
          "Sv39 suppressed fault trims vl, clears vstart, and retires");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 && get_byte(m.regs().v.reg, 8, 1) == 0x42,
          "Sv39 fault-only-first commits elements before the missing page");

    m.regs().v.csr.vl = 1;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'9000ull);
    m.regs().pc = code;
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    check(!m.step(), "fault on FOF element zero is delivered to M mode");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code &&
              m.regs().v.csr.vstart == 0,
          "Supm element-zero page fault reports masked mtval and retains vstart zero");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x53});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "FOF element-zero load restarts after mapping the masked page");
    check(m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
              get_byte(m.regs().v.reg, 8, 0) == 0x53,
          "restarted FOF load completes and retires with the original vl");
}


CVMT_CASE(supm_sv39_segment_fault_only_first_later_lane_field_fault_is_suppressed) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 missing.
    m.regs().upm.set_pmlen(7);
    check(!m.mem().template store_phys<std::uint64_t>(
              sv39_l0 + 8 * sizeof(std::uint64_t),
              ((sv39_data0 >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u)),
          "mapped segment FOF page is marked U-accessible");
    m.mem().bump_version();
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with U effective privilege enables Supm segment FOF accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().v.csr.vtype = 0; // e8,m1; vma=0, vta=0.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().v.reg[0] = {0b011u, 0}; // lanes 0 and 1 active; lane 2 masked.
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull - 2u); // lane 1 field 1 is at VA 0x9000.
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0x41}); // lane 0 field 0
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x42}); // lane 0 field 1
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x51}); // lane 1 field 0
    for (unsigned field = 0; field < 2; ++field) {
        set_vector_element(m.regs().v.reg, 8 + field, 0, 8, 0xA0 + field);
        set_vector_element(m.regs().v.reg, 8 + field, 1, 8, 0xB0 + field);
        set_vector_element(m.regs().v.reg, 8 + field, 2, 8, 0xC0 + field);
    }
    check(!m.mem().template store_phys<std::uint32_t>(code, segment_ff(8, 2, 8, 3, false)),
          "segment FOF instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;

    check(!m.step(), "later-lane segment field page fault is suppressed by FOF");
    check(m.regs().v.csr.vl == 1, "suppressed field fault trims vl to lane 1");
    check(m.regs().v.csr.vstart == 0, "suppressed field fault clears vstart");
    check(static_cast<std::uint64_t>(m.regs().pc) == code + 4,
          "suppressed field fault retires and advances PC");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x41 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x42,
          "segment FOF retains both fields completed in lane 0");
    check(get_vector_element(m.regs().v.reg, 8, 1, 8) == 0x51 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0xB1,
          "segment FOF retains lane 1 field 0 and leaves faulting field 1 unchanged");
    check(get_vector_element(m.regs().v.reg, 8, 2, 8) == 0xC0 &&
              get_vector_element(m.regs().v.reg, 9, 2, 8) == 0xC1,
          "masked lane 2 stays undisturbed and does not access the unmapped page");
}
CVMT_CASE(zicclsm_sv39_segment_fof_e16_field_cross_page_fault_is_suppressed) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VA page 0x8000 is mapped; 0x9000 is not.
    m.regs().v.csr.vtype = 1u << 3; // e16,m1; vma=0, vta=0.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0x8FF9);
    store_sv39_pa(m, sv39_data0 + 0xFF9, std::uint16_t{0x1122}); // lane 0, field 0
    store_sv39_pa(m, sv39_data0 + 0xFFB, std::uint16_t{0x3344}); // lane 0, field 1
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0x5566}); // lane 1, field 0
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA001);
    set_vector_element(m.regs().v.reg, 9, 0, 16, 0xA002);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0xB001);
    set_vector_element(m.regs().v.reg, 9, 1, 16, 0xB002);
    check(!m.mem().template store_phys<std::uint32_t>(
              code, segment_ff(16, 2, 8, 3)),
          "Sv39 e16 segment FOF instruction is installed physically");
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv | mstatus_mpp_s),
          "MPRV selects supervisor translation for the e16 segment FOF");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;

    check(!m.step(), "Sv39 page fault in a later e16 segment is suppressed by FOF");
    check(m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4,
          "cross-page field fault trims vl to its lane and retires the segment FOF");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1122 &&
              get_vector_element(m.regs().v.reg, 9, 0, 16) == 0x3344,
          "fields completed before the cross-page fault remain loaded");
    // Lane 1 field writeback is intentionally unspecified when its segment faults.
}

CVMT_CASE(zicclsm_sv39_segment_fof_e16_cross_page_fault_after_vstart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VA 0x8000 is mapped; VA 0x9000 is not.
    m.regs().v.csr.vtype = 1u << 3; // e16,m1; vma=0, vta=0.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0010u, 0}; // Restarted lane 1 is active.
    m.regs().x.st(3, 0x8FF9); // Lane 1 field 1 begins at 0x8FFF and crosses the page.
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0x5566});
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA001);
    set_vector_element(m.regs().v.reg, 9, 0, 16, 0xA002);
    check(!m.mem().template store_phys<std::uint32_t>(
              code, segment_ff(16, 2, 8, 3, false)),
          "Sv39 restarted e16 segment FOF instruction is installed physically");
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv | mstatus_mpp_s),
          "MPRV selects supervisor translation for restarted e16 segment FOF");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;

    check(!m.step(), "cross-page field fault at restarted segment lane one is suppressed");
    check(m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4,
          "restarted segment FOF trims vl to architectural lane one and retires");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0xA001 &&
              get_vector_element(m.regs().v.reg, 9, 0, 16) == 0xA002,
          "restarted segment FOF preserves prestart lane fields");
    // Lane 1 field writes are unspecified when the segment faults.
}

CVMT_CASE(supm_sv39_segment_fault_only_first_partial_fault_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with U effective privilege enables Supm segment data accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm segment fault-only-first page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x41});
    const auto inst = segment_ff(8, 2, 8, 3);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "segment fault-only-first instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "fault in the zeroth segment is delivered to M mode");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code &&
              m.regs().v.csr.vstart == 0 && m.regs().v.csr.vl == 2,
          "faulting field reports its masked VA precisely and preserves vstart and vl");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x41 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0xA2,
          "field before the zeroth-segment page fault may commit independently");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x52});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "segment fault-only-first restarts after the missing page is mapped");
    check(m.regs().v.csr.vstart == 0 && m.regs().v.csr.vl == 2 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x41 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x52,
          "restarted zeroth segment reloads all fields and retires with original vl");
}

CVMT_CASE(supm_sv39_strided_store_fault_mtval_vstart_mask_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for strided store accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm strided-store user page-table leaf is stored");
        m.mem().bump_version();
    };

    // Lane 0 is mapped, lane 1 faults at VPN 9, and masked lane 2 targets unmapped VPN 10.
    map_user_page(7, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'7FFFull);
    m.regs().x.st(4, 0x1001);
    set_vector_element(m.regs().v.reg, 0, 0, 8, 0x03); // lanes 0 and 1 active; lane 2 masked off
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB2);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xC3);
    const auto inst = strided(8, true, 8, 3, 4, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "strided store instruction is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "strided store page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "strided store fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "strided store fault records the failing lane in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code,
          "strided store page fault reports cause 15 and exact masked VA in mtval");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xA1},
                      "strided store preserves the element committed before the fault");

    map_user_page(9, sv39_data1);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "strided store restarts after mapping the missing page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "strided store restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "strided store restart retires the instruction");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0xB2},
                      "strided store restart writes the previously faulting lane");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked-off strided lane remains unmapped and does not fault");
}


CVMT_CASE(supm_sv39_unit_stride_store_fault_mtval_vstart_mask_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for unit-stride store accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm unit-stride-store user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 0 is mapped, masked lane 1 targets missing VPN 9, and lane 2 faults there.
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull);
    set_vector_element(m.regs().v.reg, 0, 0, 8, 0x05); // lanes 0 and 2 active; lane 1 masked off
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB2);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xC3);
    check(!m.mem().template store_phys<std::uint32_t>(code, vse8(8, 3, false)),
          "unit-stride store instruction is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "unit-stride store page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "unit-stride store fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{2},
                      "unit-stride store fault records lane 2 in vstart after skipping masked lane 1");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 + 1 && mepc == code,
          "unit-stride store page fault reports cause 15 and exact masked VA 0x9001 in mtval");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xA1},
                      "unit-stride store preserves the element committed before the fault");

    map_user_page(9, sv39_data1);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "unit-stride store restarts after mapping the missing page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "unit-stride store restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "unit-stride store restart retires the instruction");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1 + 1).value,
                      std::uint8_t{0xC3},
                      "unit-stride store restart writes the previously faulting lane");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 9 * sizeof(std::uint64_t)).value != 0,
                      true, "faulting unit-stride lane is mapped for restart");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0},
                      "masked-off unit-stride lane left its mapped byte unchanged on restart");
}

CVMT_CASE(supm_sv39_strided_load_fault_mtval_vstart_mask_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for strided load accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm strided-load user page-table leaf is stored");
        m.mem().bump_version();
    };

    // Lane 0 maps; lane 1 faults at VPN 9; masked lane 2 targets unmapped VPN 10.
    map_user_page(7, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'7FFFull);
    m.regs().x.st(4, 0x1001);
    set_vector_element(m.regs().v.reg, 0, 0, 8, 0x03); // lanes 0 and 1 active; lane 2 masked off
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xCC);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xDD);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xEE);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xA1});
    const auto inst = strided(8, false, 8, 3, 4, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "strided load instruction is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "strided load page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "strided load fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "strided load fault records the failing lane in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "strided load page fault reports cause 13 and exact masked VA in mtval");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0xA1 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0xDD,
          "strided load commits earlier lane and preserves the faulting lane");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xB2});
    store_sv39_pa(m, sv39_data1, std::uint8_t{0xA2});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "strided load restarts after mapping the missing page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "strided load restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "strided load restart retires the instruction");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0xA1 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0xA2 &&
              get_vector_element(m.regs().v.reg, 8, 2, 8) == 0xEE,
          "strided restart resumes at vstart and skips the unmapped masked lane");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked-off strided load lane remains unmapped without faulting");
}

CVMT_CASE(supm_sv39_strided_segment_load_field_fault_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for strided segment loads");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm strided-segment user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 1 field 0 is mapped at 0x8FFF; its field 1 at 0x9000 faults.
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull - 2); // 0x8FFD
    m.regs().x.st(4, 2);
    set_vector_element(m.regs().v.reg, 0, 0, 8, 0x03); // lanes 0 and 1 active; lane 2 masked off
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xD1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xD2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xD3);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xD4);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xD5);
    set_vector_element(m.regs().v.reg, 9, 2, 8, 0xD6);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0xA1});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0xA2});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xB1});
    const auto inst = strided_segment(8, 2, false, 8, 3, 4, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "strided-segment load instruction is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "strided-segment load field fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "strided-segment fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "strided-segment fault records the failing segment in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "strided-segment fault reports cause 13 and exact faulting-field VA in mtval");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0xA1 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0xA2 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0xB1 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0xD4,
          "strided-segment load commits prior fields and lanes before faulting field");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0xC1});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0xC2});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xC3});
    store_sv39_pa(m, sv39_data1, std::uint8_t{0xB2});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "strided-segment load restarts after mapping the missing page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "strided-segment restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "strided-segment restart retires the instruction");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0xA1 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0xA2 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0xC3 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0xB2 &&
              get_vector_element(m.regs().v.reg, 8, 2, 8) == 0xD5 &&
              get_vector_element(m.regs().v.reg, 9, 2, 8) == 0xD6,
          "restart replays the faulting segment, preserves completed segment, and skips masked lane");
}

CVMT_CASE(supm_sv39_strided_segment_store_field_fault_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for strided segment stores");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm strided-segment-store page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 1 field 0 stores at 0x8FFF; field 1 at 0x9000 faults.
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull - 2); // 0x8FFD
    m.regs().x.st(4, 2);
    set_vector_element(m.regs().v.reg, 0, 0, 8, 0x03); // lanes 0 and 1 active; lane 2 masked off
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB1);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xB2);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xC1);
    set_vector_element(m.regs().v.reg, 9, 2, 8, 0xC2);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0xD1});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0xD2});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xD3});
    store_sv39_pa(m, sv39_data1, std::uint8_t{0xE0}); // Sentinel for the faulting field.
    const auto inst = strided_segment(8, 2, true, 8, 3, 4, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "strided-segment store instruction is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "strided-segment store field fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "strided-segment store fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "strided-segment store records the failing segment in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code,
          "strided-segment store fault reports cause 15 and exact faulting-field VA in mtval");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFD).value,
                      std::uint8_t{0xA1}, "strided-segment store commits lane 0 field 0");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value,
                      std::uint8_t{0xA2}, "strided-segment store commits lane 0 field 1");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xB1}, "strided-segment store commits lane 1 field 0 before field 1 faults");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0xE0}, "strided-segment store leaves the faulting field unchanged");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1 + 1, std::uint8_t{0xE1});
    store_sv39_pa(m, sv39_data1 + 2, std::uint8_t{0xE2});
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xC1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xC2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB3);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "strided-segment store restarts after mapping the missing page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "strided-segment store restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "strided-segment store restart retires the instruction");
    check(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFD).value == 0xA1 &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value == 0xA2 &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0xB3 &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value == 0xB2,
          "restart preserves completed lane, replays faulting segment, and stores its second field");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1 + 1).value,
                      std::uint8_t{0xE1}, "masked lane skips its first field after restart");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1 + 2).value,
                      std::uint8_t{0xE2}, "masked lane skips its second field after restart");
}

CVMT_CASE(vector_segment_widening_eew_emul_boundary_matrix) {
    vm64 m{0x4000};
    m.regs().x.st(3, 0x2200);
    m.regs().x.st(4, 8);

    // e8,m1 with EEW=32 gives data EMUL=4. NF=2 reaches the
    // architectural NF*EMUL limit exactly, and the last legal base is v24.
    configure(m, 0, 2);
    for (unsigned lane = 0; lane < 2; ++lane) {
        m.mem().template store<std::uint32_t>(0x2200 + lane * 8, 0x11223340u + lane);
        m.mem().template store<std::uint32_t>(0x2204 + lane * 8, 0x55667780u + lane);
    }
    auto trap = execute(m, segment(32, 2, false, 24, 3));
    check(!trap, "widening unit segment accepts NF times EMUL equal to eight at v24");
    check(get_vector_element(m.regs().v.reg, 24, 0, 32) == 0x11223340u &&
              get_vector_element(m.regs().v.reg, 28, 1, 32) == 0x55667781u,
          "widening unit segment maps fields into aligned four-register groups");
    check(!execute(m, strided_segment(32, 2, false, 24, 3, 4)),
          "widening strided segment accepts the same exact EMUL boundary");
    check(get_vector_element(m.regs().v.reg, 24, 1, 32) == 0x11223341u &&
              get_vector_element(m.regs().v.reg, 28, 1, 32) == 0x55667781u,
          "widening strided segment transfers each field at the configured stride");

    trap = execute(m, segment(32, 3, false, 24, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "widening unit segment rejects NF times EMUL above eight");
    trap = execute(m, strided_segment(32, 2, false, 28, 3, 4));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "widening strided segment rejects a final field group extending beyond v31");
    trap = execute(m, segment(32, 2, false, 25, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "widening unit segment rejects a base misaligned to data EMUL");

    // e8,m1 with EEW=64 gives EMUL=8; a single field group at v24
    // is legal, while adding a second field exceeds the total group limit.
    configure(m, 0, 2);
    m.mem().template store<std::uint64_t>(0x2200, 0x0123456789ABCDEFull);
    trap = execute(m, segment(64, 1, false, 24, 3));
    check(!trap && get_vector_element(m.regs().v.reg, 24, 0, 64) ==
                      0x0123456789ABCDEFull,
          "EEW=64 segment accepts its maximum legal EMUL=8 field group");
    trap = execute(m, segment(64, 2, false, 24, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "EEW=64 segment rejects a second field beyond the EMUL limit");
}

CVMT_CASE(vector_indexed_segment_register_group_boundary_matrix) {
    vm64 m{0x4000};
    configure(m, 0, 2); // e8,m1: indexed segment data EMUL=1.
    m.regs().x.st(3, 0x2300);
    set_vector_element(m.regs().v.reg, 16, 0, 64, 0);
    for (unsigned field = 0; field < 8; ++field)
        m.mem().template store<std::uint8_t>(0x2300 + field,
                                             static_cast<std::uint8_t>(0x40 + field));

    // NF=8 places the final field in v31, the last legal destination register.
    auto trap = execute(m, indexed_segment(64, 8, false, false, 24, 3, 16));
    check(!trap, "indexed segment accepts eight fields ending at v31");
    bool final_field_loaded = true;
    for (unsigned field = 0; field < 8; ++field)
        final_field_loaded &= get_vector_element(m.regs().v.reg, 24 + field, 0, 8) ==
                              0x40 + field;
    check(final_field_loaded,
          "indexed segment loads every field through the final legal vector register");

    trap = execute(m, indexed_segment(64, 8, false, true, 25, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "ordered indexed segment rejects an eight-field group extending beyond v31");

    // EI64 reaches the exact index EMUL=8 limit at e8,m1. The adjacent
    // e8,m2 configuration makes index EMUL=16 and must be rejected, even
    // though its one-field data group is otherwise legal.
    configure(m, 0, 1); // e8,m1; data EMUL=1 and EI64 index EMUL=8.
    m.regs().x.st(3, 0x2300);
    set_vector_element(m.regs().v.reg, 16, 0, 64, 0);
    m.mem().template store<std::uint8_t>(0x2300, 0xA7);
    trap = execute(m, indexed_segment(64, 1, false, false, 8, 3, 16));
    check(!trap, "indexed segment accepts index EMUL equal to the maximum legal value eight");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0xA7,
          "indexed segment at index EMUL eight loads its selected data field");

    configure(m, 1u, 1); // e8,m2; data EMUL=2, index EMUL=16.
    trap = execute(m, indexed_segment(64, 1, false, false, 8, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment rejects index EMUL above eight independently of data EMUL");

    // At e8,m2, NF=4 reaches data NF*EMUL=8 while NF=5 is reserved.
    trap = execute(m, indexed_segment(8, 4, false, false, 8, 3, 16));
    check(!trap, "indexed segment accepts NF times data EMUL equal to eight");
    trap = execute(m, indexed_segment(8, 5, false, false, 8, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment rejects NF times data EMUL above eight");
}
