#pragma once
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

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
