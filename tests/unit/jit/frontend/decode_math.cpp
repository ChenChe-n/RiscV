// Exhaustive legality + semantic differential for the M/Zbb helper encodings.
//
// Every encoding in the four 32-bit major opcodes 0x13/0x1B/0x33/0x3B is swept
// over its immediate/funct7, funct3 (and rs2 for R-type, which also gates
// ZEXT.H). Whenever decode_for<rv64i,m,zbb> marks a helper as JIT-able, the raw
// word is executed in the reference interpreter and its result compared with
// the math_helpers C++ function for the same arguments. This catches both an
// illegally marked reserved encoding and a helper formula/decode mismatch.

#include <array>
#include <cstddef>
#include <cstdint>
#include <random>
#include <variant>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/control/math_helpers.hpp"
#include "cvm2/jit/frontend/riscv/decode.hpp"
#include "framework/framework.hpp"

using cvm2test::check;
using cvm2::isa::m;
using cvm2::isa::rv64i;
using cvm2::isa::zbb;
using cvm2::jit::frontend::riscv::decode;
using cvm2::jit::frontend::riscv::decode_for;
using cvm2::jit::frontend::riscv::guest_op;
using cvm2::jit::frontend::riscv::is_math_helper;

namespace {
constexpr std::uint32_t r(std::uint32_t f7, std::uint32_t rs2, std::uint32_t rs1,
                          std::uint32_t f3, std::uint32_t rd, std::uint32_t opc) {
    return (f7 << 25) | (rs2 << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | opc;
}
constexpr std::uint32_t i(std::uint32_t imm, std::uint32_t rs1, std::uint32_t f3,
                          std::uint32_t rd, std::uint32_t opc) {
    return ((imm & 0xfffu) << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | opc;
}

// Must match the unary set in the x86-64 math_ext translator.
constexpr bool is_unary_helper(guest_op op) noexcept {
    switch (op) {
    case guest_op::clz: case guest_op::ctz: case guest_op::cpop:
    case guest_op::sext_b: case guest_op::sext_h: case guest_op::zext_h:
    case guest_op::rev8: case guest_op::orc_b:
        return true;
    default:
        return false;
    }
}

bool same_decoded(const cvm2::jit::frontend::riscv::decoded_instruction& a,
                  const cvm2::jit::frontend::riscv::decoded_instruction& b) {
    return a.raw == b.raw && a.length == b.length && a.op == b.op &&
           a.rd == b.rd && a.rs1 == b.rs1 && a.rs2 == b.rs2 &&
           a.funct3 == b.funct3 && a.funct7 == b.funct7 &&
           a.imm == b.imm && a.jit_able == b.jit_able;
}
} // namespace

CVMT_CASE(riscv_decode_math_helpers_exhaustive) {
    constexpr std::uint64_t mem_size = 0x4000;
    constexpr std::uint64_t start = 0x1000;
    cvm2::vm<rv64i, m, zbb> ref(mem_size);
    std::mt19937_64 rng(0x5EED1234ULL);
    constexpr std::uint64_t edges[] = {
        0, 1, 2, 0xFFFFFFFFFFFFFFFFULL, 0x8000000000000000ULL, 0x7FFFFFFFFFFFFFFFULL,
        0x00000000FFFFFFFFULL, 0x0000000080000000ULL, 0x000000007FFFFFFFULL,
        0x0123456789ABCDEFULL, 0x00FF00FF00FF00FFULL, 0x8080808080808080ULL,
        31, 32, 63, 64,
    };
    constexpr std::size_t edge_count = sizeof(edges) / sizeof(edges[0]);
    bool seen[31]{};
    int executed = 0;

    const auto verify = [&](std::uint32_t raw) {
        const auto plain = decode(raw);
        const auto base = decode_for<rv64i>(raw);
        check(same_decoded(base, plain),
              "decode_for<rv64i> leaves every base RV64I ALU encoding identical");
        const auto d = decode_for<rv64i, m, zbb>(raw);
        if (!(d.jit_able && is_math_helper(d.op))) {
            check(!(base.jit_able && is_math_helper(base.op)),
                  "without m/zbb no helper encoding is marked JIT-able");
            check(d.op == plain.op && d.imm == plain.imm && d.jit_able == plain.jit_able,
                  "extension-enabled decode only changes helper encodings");
            return;
        }
        check(!base.jit_able, "extension-gated helper is not JIT-able in base RV64I decode");
        check(!is_math_helper(base.op), "extension-gated helper is not classified as helper");

        const bool m_op = d.op >= guest_op::mul && d.op <= guest_op::remuw;
        const bool zbb_op = d.op >= guest_op::andn && d.op <= guest_op::orc_b;
        check(m_op || zbb_op, "JIT-able helper is either an M or a Zbb operation");
        if (m_op) {
            const auto dm = decode_for<rv64i, m>(raw);
            const auto dz = decode_for<rv64i, zbb>(raw);
            check(dm.jit_able && dm.op == d.op, "isa::m alone enables the M helper");
            check(!dz.jit_able && !is_math_helper(dz.op),
                  "isa::zbb alone does not enable an M helper");
        } else {
            const auto dz = decode_for<rv64i, zbb>(raw);
            const auto dm = decode_for<rv64i, m>(raw);
            check(dz.jit_able && dz.op == d.op, "isa::zbb alone enables the Zbb helper");
            check(!dm.jit_able && !is_math_helper(dm.op),
                  "isa::m alone does not enable a Zbb helper");
        }

        const auto address = cvm2::jit::math_helpers::address_of(d.op);
        check(address != 0, "JIT-able helper has a C++ implementation");
        const auto fn = reinterpret_cast<cvm2::jit::math_helpers::fn_t>(address);

        // Randomise every register, mixing edge values with PRNG values.
        for (std::uint32_t reg = 0; reg < 32; ++reg) {
            const std::uint64_t value =
                (rng() & 3u) != 0
                    ? rng()
                    : edges[static_cast<std::size_t>((rng() >> 8) % edge_count)];
            ref.regs().x.st(static_cast<std::uint8_t>(reg), value);
        }
        check(!ref.mem().store(start, raw), "store helper encoding in reference memory");
        ref.regs().pc = start;
        const std::uint64_t a = ref.regs().x.x[d.rs1];
        const std::uint64_t b = ref.regs().x.x[d.rs2];
        const std::uint64_t helper_b =
            d.op == guest_op::rori ? static_cast<std::uint64_t>(d.imm)
            : is_unary_helper(d.op) ? 0
                                    : b;
        std::array<std::uint64_t, 32> before{};
        for (std::uint32_t reg = 0; reg < 32; ++reg)
            before[reg] = ref.regs().x.x[reg];

        const auto trap = ref.step();
        check(!trap, "interpreter accepts every JIT-able math helper encoding");
        check(ref.regs().pc == start + 4, "helper instruction advances pc by four");
        const std::uint64_t expected = fn(a, helper_b);
        check(ref.regs().x.x[d.rd] == expected,
              "interpreter result equals the math_helpers function result");
        for (std::uint32_t reg = 0; reg < 32; ++reg) {
            if (reg == d.rd)
                continue;
            check(ref.regs().x.x[reg] == before[reg],
                  "helper instruction writes only x[rd]");
        }
        check(ref.regs().x.x[0] == 0, "x0 stays zero after helper execution");

        const auto index = static_cast<unsigned>(d.op) - static_cast<unsigned>(guest_op::mul);
        check(index < 31u, "helper op lies inside the contiguous helper range");
        seen[index] = true;
        ++executed;
    };

    // I-type majors: imm12 covers funct7/shamt/rs2 bits 31:20 exactly.
    for (std::uint32_t major : {0x13u, 0x1Bu}) {
        for (std::uint32_t funct3 = 0; funct3 < 8u; ++funct3) {
            for (std::uint32_t imm12 = 0; imm12 < 4096u; ++imm12) {
                verify((imm12 << 20) | (1u << 15) | (funct3 << 12) | (3u << 7) | major);
            }
        }
    }
    // R-type majors: funct7/funct3/rs2 sweep; rs2 matters for ZEXT.H legality.
    for (std::uint32_t major : {0x33u, 0x3Bu}) {
        for (std::uint32_t funct7 = 0; funct7 < 128u; ++funct7) {
            for (std::uint32_t funct3 = 0; funct3 < 8u; ++funct3) {
                for (std::uint32_t rs2 = 0; rs2 < 32u; ++rs2) {
                    verify((funct7 << 25) | (rs2 << 20) | (1u << 15) | (funct3 << 12) |
                           (3u << 7) | major);
                }
            }
        }
    }
    check(executed > 0, "the exhaustive sweep executed helper encodings");
    for (bool covered : seen)
        check(covered, "every one of the 31 helper ops is exercised by the sweep");
}

CVMT_CASE(riscv_decode_math_helper_gating_boundaries) {
    const std::uint32_t mul = r(0x01, 2, 1, 0, 3, 0x33);
    const std::uint32_t divuw = r(0x01, 2, 1, 5, 3, 0x3B);
    const std::uint32_t andn = r(0x20, 2, 1, 7, 3, 0x33);
    const std::uint32_t rol = r(0x30, 2, 1, 1, 3, 0x33);
    const std::uint32_t rori = i(0x600u | 7u, 1, 5, 3, 0x13);
    const std::uint32_t clz = i(0x600u, 1, 1, 3, 0x13);
    const std::uint32_t rev8 = i(0x6B8u, 1, 5, 3, 0x13);
    const std::uint32_t orc_b = i(0x287u, 1, 5, 3, 0x13);
    const std::uint32_t zext_h = r(0x04, 0, 1, 4, 3, 0x3B);

    const std::array<std::uint32_t, 9> helper_words = {
        mul, divuw, andn, rol, rori, clz, rev8, orc_b, zext_h,
    };
    const std::array<guest_op, 9> helper_ops = {
        guest_op::mul, guest_op::divuw, guest_op::andn, guest_op::rol, guest_op::rori,
        guest_op::clz, guest_op::rev8, guest_op::orc_b, guest_op::zext_h,
    };
    for (std::size_t k = 0; k < helper_words.size(); ++k) {
        const std::uint32_t raw = helper_words[k];
        const auto full = decode_for<rv64i, m, zbb>(raw);
        check(full.jit_able && full.op == helper_ops[k] && is_math_helper(full.op),
              "m+zbb decode marks the sampled helper");
        const auto plain = decode(raw);
        const auto base = decode_for<rv64i>(raw);
        check(same_decoded(base, plain), "base decode equals raw decode");
        check(!base.jit_able && !is_math_helper(base.op),
              "sampled helper stays interpreter-only without m/zbb");
    }
    // Partial configurations enable exactly one family.
    check(decode_for<rv64i, m>(mul).jit_able && decode_for<rv64i, m>(mul).op == guest_op::mul,
          "isa::m alone enables MUL");
    check(!decode_for<rv64i, m>(rev8).jit_able, "isa::m alone does not enable REV8");
    check(!decode_for<rv64i, m>(rori).jit_able, "isa::m alone does not enable RORI");
    check(decode_for<rv64i, zbb>(rev8).jit_able &&
              decode_for<rv64i, zbb>(rev8).op == guest_op::rev8,
          "isa::zbb alone enables REV8");
    check(!decode_for<rv64i, zbb>(mul).jit_able, "isa::zbb alone does not enable MUL");
    check(!decode_for<rv64i, zbb>(divuw).jit_able, "isa::zbb alone does not enable DIVUW");

    // Base RV64I ALU decode is untouched by the extension-aware overload.
    const std::array<std::uint32_t, 10> base_words = {
        r(0, 2, 1, 0, 3, 0x33),         // add
        r(0x20, 2, 1, 0, 3, 0x33),      // sub
        i(63, 1, 1, 3, 0x13),           // slli
        i(63, 1, 5, 3, 0x13),           // srli
        i(0x420, 1, 5, 3, 0x13),        // srai
        i(15, 1, 2, 3, 0x23),           // store (not ALU, still unchanged)
        i(15, 1, 3, 3, 0x03),           // load (not ALU, still unchanged)
        i(1, 1, 0, 3, 0x1B),            // addiw
        r(0, 2, 1, 0, 3, 0x3B),         // addw
        r(0x20, 2, 1, 0, 3, 0x3B),      // subw
    };
    for (std::uint32_t raw : base_words) {
        check(same_decoded(decode_for<rv64i>(raw), decode(raw)),
              "base decode_for<rv64i> equals decode for non-helper encodings");
        check(same_decoded(decode_for<rv64i, m, zbb>(raw), decode(raw)),
              "extension decode leaves non-helper encodings identical");
    }

    // is_math_helper covers exactly the 31 helper values.
    check(is_math_helper(guest_op::mul) && is_math_helper(guest_op::remuw) &&
              is_math_helper(guest_op::andn) && is_math_helper(guest_op::orc_b),
          "helper classification covers the M/Zbb range endpoints");
    check(!is_math_helper(guest_op::invalid) && !is_math_helper(guest_op::add) &&
              !is_math_helper(guest_op::sraw) && !is_math_helper(guest_op::load),
          "non-helper operations are outside the math helper range");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
