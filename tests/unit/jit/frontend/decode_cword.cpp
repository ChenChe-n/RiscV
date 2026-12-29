#include <array>
#include <cstdint>
#include <format>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/frontend/riscv/decode.hpp"
#include "framework/framework.hpp"

using namespace cvm2::jit::frontend::riscv;
using cvm2test::check;

namespace {
constexpr std::uint64_t base = 0x1000;
constexpr std::uint64_t mem_size = 0x4000;
using regs = std::array<std::uint64_t, 32>;

std::uint32_t encode(const decoded_instruction& d) {
    const std::uint32_t rd = d.rd, rs1 = d.rs1, rs2 = d.rs2;
    const auto imm = static_cast<std::uint32_t>(d.imm);
    switch (d.op) {
    case guest_op::addiw:
        return ((imm & 0xfffu) << 20) | (rs1 << 15) | (rd << 7) | 0x1bu;
    case guest_op::addw:
        return (rs2 << 20) | (rs1 << 15) | (rd << 7) | 0x3bu;
    case guest_op::subw:
        return (0x20u << 25) | (rs2 << 20) | (rs1 << 15) | (rd << 7) | 0x3bu;
    default:
        return 0;
    }
}

bool expected_q1_jit(std::uint16_t raw) {
    const unsigned f3 = (raw >> 13) & 7u;
    const unsigned rd = (raw >> 7) & 31u;
    if (f3 == 3) {
        if (rd == 2)
            return detail::c_addi16sp_imm(raw) != 0;
        return rd != 0 && detail::c_ci_simm(raw) != 0;
    }
    if (f3 == 0)
        return true;
    if (f3 == 2)
        return rd != 0;
    if (f3 == 1)
        return rd != 0;
    if (f3 == 4) {
        const unsigned f2 = (raw >> 10) & 3u;
        if (f2 != 3)
            return true;
        return ((raw >> 12) & 1u) == 0 || ((raw >> 5) & 3u) < 2;
    }
    return false;
}

void compare_word(std::uint16_t raw, const decoded_instruction& d, const regs& values) {
    cvm2::vm<cvm2::isa::rv64i, cvm2::isa::c> compressed{mem_size};
    cvm2::vm<cvm2::isa::rv64i> expanded{mem_size};
    for (unsigned i = 0; i < values.size(); ++i) {
        const auto r = static_cast<std::uint8_t>(i);
        const auto value = i == 0 ? 0 : values[i];
        compressed.regs().x.st(r, value);
        expanded.regs().x.st(r, value);
    }
    compressed.regs().pc = base;
    expanded.regs().pc = base;
    compressed.mem().store<std::uint16_t>(base, raw);
    expanded.mem().store<std::uint32_t>(base, encode(d));
    const auto ct = compressed.step();
    const auto et = expanded.step();
    check(!ct && !et, std::format("interpreter trap for {:#06x}", raw));
    check(compressed.pc() == base + 2 && expanded.pc() == base + 4,
          std::format("retirement length mismatch for {:#06x}", raw));
    for (unsigned i = 0; i < values.size(); ++i) {
        const auto r = static_cast<std::uint8_t>(i);
        check(compressed.regs().x.ld(r) == expanded.regs().x.ld(r),
              std::format("x{} mismatch for {:#06x}", i, raw));
    }
}

std::uint64_t next(std::uint64_t& x) {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return x;
}
} // namespace

CVMT_CASE(rv64c_q1_exhaustive_decode_and_word_differential) {
    regs values{};
    std::uint64_t rng = 0xD1B54A32D192ED03ull;
    unsigned jit_count = 0;
    unsigned word_count = 0;
    for (unsigned raw = 0; raw < 0x10000u; ++raw) {
        if ((raw & 3u) != 1u)
            continue;
        const auto d = decode(raw);
        check(d.length == 2, "quadrant 1 decode length is two");
        const bool expected = expected_q1_jit(static_cast<std::uint16_t>(raw));
        check(d.jit_able == expected, std::format("Q1 JIT set mismatch at {:#06x}", raw));
        if (!d.jit_able)
            continue;
        ++jit_count;
        if (d.op != guest_op::addiw && d.op != guest_op::addw && d.op != guest_op::subw)
            continue;
        ++word_count;
        for (unsigned i = 1; i < values.size(); ++i)
            values[i] = next(rng);
        values[0] = 0;
        compare_word(static_cast<std::uint16_t>(raw), d, values);
    }
    check(jit_count == 9889, std::format("Q1 JIT count {}, expected 9889", jit_count));
    check(word_count == 2112, std::format("Q1 word count {}, expected 2112", word_count));
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
