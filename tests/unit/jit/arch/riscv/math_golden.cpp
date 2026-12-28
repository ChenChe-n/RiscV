// RISC-V backend unit test for plan 3C pure-computation helper calls (M and
// Zbb). Verifies exact host instruction words for representative helper
// translations, including the per-call ra save/restore stack slot, plus
// routing, rejection and decode gating. Runs natively on any host; the
// companion math_runtime.cpp executes generated RV64 code under qemu-riscv64.

#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

#include "cvm2/isa/isa.hpp"
#include "cvm2/jit/arch/riscv/backend.hpp"
#include "cvm2/jit/arch/riscv/translate/math_ext.hpp"
#include "cvm2/jit/control/math_helpers.hpp"
#include "cvm2/jit/frontend/riscv/decode.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2::jit::frontend::riscv::decoded_instruction;
    using cvm2::jit::frontend::riscv::guest_op;
    using cvm2::jit::riscv::emitter;

    // Reference encoder used only by this test to predict exact host words.
    constexpr std::uint32_t enc_i(unsigned opcode, unsigned rd, unsigned f3,
                                  unsigned rs1, std::int32_t imm) {
        return ((static_cast<std::uint32_t>(imm) & 0xfffu) << 20) |
               ((rs1 & 31u) << 15) | ((f3 & 7u) << 12) |
               ((rd & 31u) << 7) | (opcode & 0x7fu);
    }
    constexpr std::uint32_t enc_s(unsigned f3, unsigned rs2, unsigned rs1, std::int32_t imm) {
        const auto u = static_cast<std::uint32_t>(imm) & 0xfffu;
        return ((u >> 5) << 25) | ((rs2 & 31u) << 20) | ((rs1 & 31u) << 15) |
               ((f3 & 7u) << 12) | ((u & 31u) << 7) | 0x23u;
    }
    constexpr std::uint32_t enc_r(unsigned opcode, unsigned rd, unsigned f3,
                                  unsigned rs1, unsigned rs2, unsigned f7) {
        return ((f7 & 0x7fu) << 25) | ((rs2 & 31u) << 20) | ((rs1 & 31u) << 15) |
               ((f3 & 7u) << 12) | ((rd & 31u) << 7) | (opcode & 0x7fu);
    }
    constexpr std::uint32_t ld_word(unsigned rd, unsigned base, std::int32_t imm) {
        return enc_i(0x03, rd, 3, base, imm);
    }
    constexpr std::uint32_t sd_word(unsigned src, unsigned base, std::int32_t imm) {
        return enc_s(3, src, base, imm);
    }
    constexpr std::uint32_t addi_word(unsigned rd, unsigned rs1, std::int32_t imm) {
        return enc_i(0x13, rd, 0, rs1, imm);
    }

    // Fixed host register assignment from abi.hpp.
    constexpr unsigned k_guest_base = 18; // s2
    constexpr unsigned k_t0 = 5;
    constexpr std::uint32_t k_addi_sp_m16 = 0xff010113u; // addi sp, sp, -16
    constexpr std::uint32_t k_sd_ra_sp0 = 0x00113023u;   // sd ra, 0(sp)
    constexpr std::uint32_t k_ld_ra_sp0 = 0x00013083u;   // ld ra, 0(sp)
    constexpr std::uint32_t k_jalr_ra_t0 = 0x000280e7u;  // jalr ra, t0, 0
    constexpr std::uint32_t k_addi_sp_p16 = 0x01010113u; // addi sp, sp, 16
    constexpr std::uint32_t k_retire = 0x001a8a93u;      // addi s5, s5, 1

    std::uint32_t word_at(const emitter& e, std::size_t index) {
        const auto& b = e.bytes();
        const auto p = index * 4;
        return std::uint32_t(b[p]) | (std::uint32_t(b[p + 1]) << 8) |
               (std::uint32_t(b[p + 2]) << 16) | (std::uint32_t(b[p + 3]) << 24);
    }

    void check_words(const emitter& e, const std::vector<std::uint32_t>& expected,
                     const std::string& what) {
        check(e.size() == expected.size() * 4,
              std::format("{}: got {} bytes ({} words), expected {} bytes ({} words)",
                          what, e.size(), e.size() / 4,
                          expected.size() * 4, expected.size()));
        for (std::size_t i = 0; i < expected.size(); ++i) {
            const auto got = word_at(e, i);
            check(got == expected[i],
                  std::format("{}: word {} is {:#010x}, expected {:#010x}",
                              what, i, got, expected[i]));
        }
    }

    /// Independent model of the emitter's 64-bit immediate materialization:
    /// signed high chunks first, each followed by slli 12, then the low addi.
    void ref_load_imm(std::vector<std::uint32_t>& w, unsigned dst, std::int64_t value) {
        if (value >= -2048 && value <= 2047) {
            w.push_back(addi_word(dst, 0, static_cast<std::int32_t>(value)));
            return;
        }
        const auto low = static_cast<std::int32_t>(
            static_cast<std::uint64_t>(value) & 0xfffu);
        const auto signed_low = low >= 2048 ? low - 4096 : low;
        ref_load_imm(w, dst, (value - signed_low) / 4096);
        w.push_back((12u << 20) | ((dst & 31u) << 15) | (1u << 12) |
                    ((dst & 31u) << 7) | 0x13u); // slli dst, dst, 12
        if (signed_low != 0)
            w.push_back(addi_word(dst, dst, signed_low));
    }

    bool helper_is_unary(guest_op op) {
        switch (op) {
        case guest_op::clz: case guest_op::ctz: case guest_op::cpop:
        case guest_op::sext_b: case guest_op::sext_h: case guest_op::zext_h:
        case guest_op::rev8: case guest_op::orc_b:
            return true;
        default:
            return false;
        }
    }

    void append_expected_helper_words(std::vector<std::uint32_t>& w, guest_op op,
                                      std::uint8_t rd, std::uint8_t rs1,
                                      std::uint8_t rs2, std::int64_t imm) {
        w.push_back(k_addi_sp_m16);
        w.push_back(k_sd_ra_sp0);
        w.push_back(rs1 ? ld_word(10, k_guest_base, static_cast<std::int32_t>(rs1) * 8)
                        : addi_word(10, 0, 0));
        if (op == guest_op::rori)
            ref_load_imm(w, 11, imm);
        else if (helper_is_unary(op))
            ref_load_imm(w, 11, 0);
        else
            w.push_back(rs2 ? ld_word(11, k_guest_base, static_cast<std::int32_t>(rs2) * 8)
                            : addi_word(11, 0, 0));
        ref_load_imm(w, k_t0,
                     static_cast<std::int64_t>(cvm2::jit::math_helpers::address_of(op)));
        w.push_back(k_jalr_ra_t0);
        w.push_back(k_ld_ra_sp0);
        w.push_back(k_addi_sp_p16);
        if (rd != 0)
            w.push_back(sd_word(10, k_guest_base, static_cast<std::int32_t>(rd) * 8));
        w.push_back(k_retire);
    }

    decoded_instruction insn(guest_op op, std::uint8_t rd, std::uint8_t rs1,
                             std::uint8_t rs2 = 0, std::int64_t imm = 0) {
        decoded_instruction in{};
        in.op = op;
        in.rd = rd;
        in.rs1 = rs1;
        in.rs2 = rs2;
        in.imm = imm;
        return in;
    }
} // namespace

CVMT_CASE(jit_riscv_math_ext_call_primitives_and_add_baseline) {
    {
        emitter prims;
        prims.save_callee(1);
        prims.call_reg(5);
        prims.restore_callee(1);
        check_words(prims,
                    {k_addi_sp_m16, k_sd_ra_sp0, k_jalr_ra_t0, k_ld_ra_sp0, k_addi_sp_p16},
                    "save_callee(1)/call_reg(5)/restore_callee(1)");
    }
    {
        emitter add;
        check(cvm2::jit::riscv::backend::emit_instruction(add, insn(guest_op::add, 3, 1, 2)),
              "ADD still routes through the base ALU translator");
        check_words(add,
                    {ld_word(5, k_guest_base, 8), ld_word(6, k_guest_base, 16),
                     enc_r(0x33, 5, 0, 5, 6, 0), sd_word(5, k_guest_base, 24), k_retire},
                    "ADD baseline words are unchanged");
        check(!cvm2::jit::frontend::riscv::is_math_helper(guest_op::add),
              "ADD is not a helper operation");
    }
}

CVMT_CASE(jit_riscv_math_ext_exact_words_for_all_31_ops) {
    struct sample {
        guest_op op;
        std::uint8_t rd, rs1, rs2;
        std::int64_t imm;
        const char* name;
    };
    const sample samples[] = {
        {guest_op::mul, 5, 1, 2, 0, "mul"},
        {guest_op::mulh, 6, 3, 4, 0, "mulh"},
        {guest_op::mulhsu, 7, 5, 6, 0, "mulhsu"},
        {guest_op::mulhu, 8, 7, 8, 0, "mulhu"},
        {guest_op::div, 9, 9, 10, 0, "div"},
        {guest_op::divu, 10, 11, 12, 0, "divu"},
        {guest_op::rem, 11, 13, 14, 0, "rem"},
        {guest_op::remu, 12, 15, 16, 0, "remu"},
        {guest_op::mulw, 13, 17, 18, 0, "mulw"},
        {guest_op::divw, 14, 19, 20, 0, "divw"},
        {guest_op::divuw, 15, 21, 22, 0, "divuw"},
        {guest_op::remw, 16, 23, 24, 0, "remw"},
        {guest_op::remuw, 17, 25, 26, 0, "remuw"},
        {guest_op::andn, 18, 27, 28, 0, "andn"},
        {guest_op::orn, 19, 29, 30, 0, "orn"},
        {guest_op::xnor, 20, 1, 2, 0, "xnor"},
        {guest_op::min_s, 21, 3, 4, 0, "min_s"},
        {guest_op::min_u, 22, 5, 6, 0, "min_u"},
        {guest_op::max_s, 23, 7, 8, 0, "max_s"},
        {guest_op::max_u, 24, 9, 10, 0, "max_u"},
        {guest_op::rol, 25, 11, 12, 0, "rol"},
        {guest_op::ror, 26, 13, 14, 0, "ror"},
        {guest_op::rori, 27, 15, 0, 37, "rori"},
        {guest_op::clz, 28, 16, 0, 0, "clz"},
        {guest_op::ctz, 29, 17, 0, 0, "ctz"},
        {guest_op::cpop, 30, 18, 0, 0, "cpop"},
        {guest_op::sext_b, 3, 19, 0, 0, "sext_b"},
        {guest_op::sext_h, 4, 20, 0, 0, "sext_h"},
        {guest_op::zext_h, 5, 21, 0, 0, "zext_h"},
        {guest_op::rev8, 6, 22, 0, 0, "rev8"},
        {guest_op::orc_b, 7, 23, 0, 0, "orc_b"},
    };
    for (const auto& s : samples) {
        emitter e;
        const auto in = insn(s.op, s.rd, s.rs1, s.rs2, s.imm);
        check(cvm2::jit::riscv::backend::emit_instruction(e, in),
              std::format("{} is routed to the math helper translator", s.name));
        std::vector<std::uint32_t> expected;
        append_expected_helper_words(expected, s.op, s.rd, s.rs1, s.rs2, s.imm);
        check_words(e, expected, s.name);
        const auto words = e.size() / 4;
        check(words >= 10 && word_at(e, 0) == k_addi_sp_m16 &&
                  word_at(e, 1) == k_sd_ra_sp0 && word_at(e, words - 1) == k_retire,
              std::format("{} brackets its helper call with ra save/restore and retires once",
                          s.name));

        emitter again;
        check(cvm2::jit::riscv::backend::emit_instruction(again, in),
              std::format("{} translates deterministically", s.name));
        check(e.bytes() == again.bytes(),
              std::format("{} emits identical bytes on repeat", s.name));
    }
}

CVMT_CASE(jit_riscv_math_ext_rd_zero_and_operand_positions) {
    // rd=x0: no guest store, but the helper still runs and retires once.
    {
        emitter z;
        emitter nz;
        check(cvm2::jit::riscv::backend::emit_instruction(z, insn(guest_op::mul, 0, 1, 2)),
              "mul x0, x1, x2 is accepted");
        check(cvm2::jit::riscv::backend::emit_instruction(nz, insn(guest_op::mul, 3, 1, 2)),
              "mul x3, x1, x2 is accepted");
        check(z.size() + 4 == nz.size(),
              "rd=x0 drops exactly the one guest store word");
        std::vector<std::uint32_t> expected;
        append_expected_helper_words(expected, guest_op::mul, 0, 1, 2, 0);
        check_words(z, expected, "mul x0");
        check(word_at(z, z.size() / 4 - 1) == k_retire,
              "mul x0 still retires the helper instruction");
    }
    // rori reads its rotate amount from imm, never from guest x[rs2].
    {
        emitter e;
        check(cvm2::jit::riscv::backend::emit_instruction(e, insn(guest_op::rori, 6, 7, 0, 37)),
              "rori is accepted");
        check(word_at(e, 3) == addi_word(11, 0, 37),
              "rori loads the immediate shamt into a1");
        check(word_at(e, 2) == ld_word(10, k_guest_base, 56),
              "rori loads x[rs1] into a0");
        std::vector<std::uint32_t> expected;
        append_expected_helper_words(expected, guest_op::rori, 6, 7, 0, 37);
        check_words(e, expected, "rori x6, x7, 37");
    }
    // A unary helper zeroes its ignored second argument.
    {
        emitter e;
        check(cvm2::jit::riscv::backend::emit_instruction(e, insn(guest_op::clz, 3, 1)),
              "clz is accepted");
        check(word_at(e, 3) == addi_word(11, 0, 0),
              "clz sets a1 to zero for the ignored second argument");
        std::vector<std::uint32_t> expected;
        append_expected_helper_words(expected, guest_op::clz, 3, 1, 0, 0);
        check_words(e, expected, "clz x3, x1");
    }
    // Guest x0 as a source operand reads as zero without touching memory.
    {
        emitter e;
        check(cvm2::jit::riscv::backend::emit_instruction(e, insn(guest_op::clz, 3, 0)),
              "clz with rs1=x0 is accepted");
        check(word_at(e, 2) == addi_word(10, 0, 0),
              "rs1=x0 materializes a zero instead of loading memory");
        std::vector<std::uint32_t> expected;
        append_expected_helper_words(expected, guest_op::clz, 3, 0, 0, 0);
        check_words(e, expected, "clz x3, x0");

        emitter b;
        check(cvm2::jit::riscv::backend::emit_instruction(b, insn(guest_op::mul, 3, 1, 0)),
              "mul with rs2=x0 is accepted");
        check(word_at(b, 3) == addi_word(11, 0, 0),
              "rs2=x0 materializes a zero for the second argument");
        expected.clear();
        append_expected_helper_words(expected, guest_op::mul, 3, 1, 0, 0);
        check_words(b, expected, "mul x3, x1, x0");
    }
    // rd aliasing rs1/rs2 is safe because the guest store happens after the call.
    {
        emitter a;
        check(cvm2::jit::riscv::backend::emit_instruction(a, insn(guest_op::mul, 1, 1, 2)),
              "mul x1, x1, x2 is accepted");
        std::vector<std::uint32_t> expected;
        append_expected_helper_words(expected, guest_op::mul, 1, 1, 2, 0);
        check_words(a, expected, "mul with rd==rs1");

        emitter b;
        check(cvm2::jit::riscv::backend::emit_instruction(b, insn(guest_op::mul, 2, 1, 2)),
              "mul x2, x1, x2 is accepted");
        expected.clear();
        append_expected_helper_words(expected, guest_op::mul, 2, 1, 2, 0);
        check_words(b, expected, "mul with rd==rs2");
    }
}

CVMT_CASE(jit_riscv_math_ext_classification_and_rejection) {
    using cvm2::jit::frontend::riscv::is_math_helper;
    using cvm2::jit::frontend::riscv::is_alu;
    using cvm2::jit::frontend::riscv::is_shift;
    using cvm2::jit::frontend::riscv::is_upper;
    using cvm2::jit::frontend::riscv::is_word;

    emitter rejected;
    const guest_op non_helpers[] = {
        guest_op::invalid, guest_op::add, guest_op::sub, guest_op::bit_and,
        guest_op::bit_or, guest_op::bit_xor, guest_op::slt, guest_op::sltu,
        guest_op::sll, guest_op::srl, guest_op::sra, guest_op::addi,
        guest_op::srai, guest_op::lui, guest_op::auipc, guest_op::load,
        guest_op::store, guest_op::branch, guest_op::jal, guest_op::jalr,
        guest_op::system, guest_op::misc, guest_op::addw, guest_op::srlw,
        guest_op::sraiw,
    };
    for (const auto op : non_helpers) {
        check(!cvm2::jit::riscv::translate::math_ext(rejected, insn(op, 3, 1, 2)),
              "non-helper op is rejected by math_ext");
        check(rejected.size() == 0, "rejected op emits no bytes");
        check(!is_math_helper(op), "non-helper op is outside the helper classifier");
    }
    {
        emitter branch;
        check(!cvm2::jit::riscv::backend::emit_instruction(branch, insn(guest_op::branch, 0, 1, 2)),
              "branch remains unsupported by the backend");
        check(branch.size() == 0, "unsupported branch emits no bytes");
    }
    int helpers = 0;
    int classified = 0;
    int mapped = 0;
    for (int v = static_cast<int>(guest_op::invalid);
         v <= static_cast<int>(guest_op::orc_b); ++v) {
        const auto op = static_cast<guest_op>(v);
        if (is_math_helper(op)) {
            ++classified;
            check(!is_alu(op) && !is_shift(op) && !is_upper(op) && !is_word(op),
                  "helper op is disjoint from the base integer families");
        }
        if (cvm2::jit::math_helpers::address_of(op) != 0)
            ++mapped;
    }
    for (int v = static_cast<int>(guest_op::mul);
         v <= static_cast<int>(guest_op::orc_b); ++v) {
        const auto op = static_cast<guest_op>(v);
        ++helpers;
        check(is_math_helper(op), "every op from mul through orc_b is a helper op");
        check(cvm2::jit::math_helpers::address_of(op) != 0,
              "every helper op has a C++ helper address");
    }
    check(classified == 31, "is_math_helper covers exactly 31 operations");
    check(helpers == 31, "the mul..orc_b range contains exactly 31 operations");
    check(mapped == 31, "address_of maps exactly the 31 helper operations");
}

CVMT_CASE(jit_riscv_math_ext_decode_gating) {
    using cvm2::jit::frontend::riscv::decode;
    using cvm2::jit::frontend::riscv::decode_for;
    using cvm2::isa::m;
    using cvm2::isa::zbb;

    const auto mul_raw = enc_r(0x33, 3, 0, 1, 2, 0x01);
    const auto divu_raw = enc_r(0x33, 3, 5, 1, 2, 0x01);
    const auto mulw_raw = enc_r(0x3B, 3, 0, 1, 2, 0x01);
    const auto andn_raw = enc_r(0x33, 3, 7, 1, 2, 0x20);
    const auto min_s_raw = enc_r(0x33, 3, 4, 1, 2, 0x05);
    const auto ror_raw = enc_r(0x33, 3, 5, 1, 2, 0x30);
    const auto zext_h_raw = enc_r(0x3B, 3, 4, 1, 0, 0x04); // RV64 ZEXT.H 位于 OP-32
    const auto rori_raw = enc_i(0x13, 3, 5, 1, static_cast<std::int32_t>((0x18u << 6) | 37u));
    const auto clz_raw = enc_i(0x13, 3, 1, 1, 0x600);
    const auto rev8_raw = enc_i(0x13, 3, 5, 1, 0x6b8);

    // Base decode() is unchanged: M/Zbb encodings stay invalid there.
    check(decode(mul_raw).op == guest_op::invalid && !decode(mul_raw).jit_able,
          "plain decode() leaves mul invalid");
    check(decode(andn_raw).op == guest_op::invalid && !decode(andn_raw).jit_able,
          "plain decode() leaves andn invalid");
    check(decode(clz_raw).op == guest_op::invalid && !decode(clz_raw).jit_able,
          "plain decode() leaves clz invalid");

    // M-extension ops need the m tag.
    {
        check(!decode_for<>(mul_raw).jit_able && decode_for<>(mul_raw).op == guest_op::invalid,
              "decode_for<> leaves mul invalid");
        check(!decode_for<zbb>(mul_raw).jit_able, "zbb alone does not enable mul");
        const auto d = decode_for<m>(mul_raw);
        check(d.op == guest_op::mul && d.jit_able && d.rd == 3 && d.rs1 == 1 && d.rs2 == 2,
              "decode_for<m> enables mul with correct operands");
        const auto d2 = decode_for<m, zbb>(mul_raw);
        check(d2.op == guest_op::mul && d2.jit_able, "m+zbb also enables mul");
    }
    {
        const auto d = decode_for<m>(divu_raw);
        check(d.op == guest_op::divu && d.jit_able, "decode_for<m> enables divu");
        check(!decode_for<zbb>(divu_raw).jit_able, "zbb alone does not enable divu");
    }
    {
        const auto d = decode_for<m>(mulw_raw);
        check(d.op == guest_op::mulw && d.jit_able, "decode_for<m> enables mulw");
        check(!decode_for<zbb>(mulw_raw).jit_able, "zbb alone does not enable mulw");
    }

    // Zbb ops need the zbb tag.
    {
        check(!decode_for<m>(andn_raw).jit_able && !decode_for<>(andn_raw).jit_able,
              "andn needs the zbb tag");
        const auto d = decode_for<zbb>(andn_raw);
        check(d.op == guest_op::andn && d.jit_able && d.rd == 3 && d.rs1 == 1 && d.rs2 == 2,
              "decode_for<zbb> enables andn");
    }
    {
        const auto d = decode_for<zbb>(min_s_raw);
        check(d.op == guest_op::min_s && d.jit_able, "decode_for<zbb> enables min_s");
        check(!decode_for<m>(min_s_raw).jit_able, "m alone does not enable min_s");
    }
    {
        const auto d = decode_for<zbb>(ror_raw);
        check(d.op == guest_op::ror && d.jit_able, "decode_for<zbb> enables ror");
    }
    {
        const auto d = decode_for<zbb>(zext_h_raw);
        check(d.op == guest_op::zext_h && d.jit_able, "decode_for<zbb> enables zext_h");
    }
    {
        check(!decode_for<m>(rori_raw).jit_able && !decode_for<>(rori_raw).jit_able,
              "rori needs the zbb tag");
        const auto d = decode_for<zbb>(rori_raw);
        check(d.op == guest_op::rori && d.jit_able && d.imm == 37,
              "decode_for<zbb> enables rori with its six-bit rotate amount");
        check(!decode_for<m, zbb>(rori_raw).jit_able == false,
              "m+zbb also enables rori");
    }
    {
        const auto d = decode_for<zbb>(clz_raw);
        check(d.op == guest_op::clz && d.jit_able, "decode_for<zbb> enables clz");
        check(!decode_for<m>(clz_raw).jit_able, "m alone does not enable clz");
    }
    {
        const auto d = decode_for<zbb>(rev8_raw);
        check(d.op == guest_op::rev8 && d.jit_able, "decode_for<zbb> enables rev8");
    }

    // Decoded helper instructions route through the backend and emit exact words.
    {
        const auto d = decode_for<m, zbb>(andn_raw);
        emitter e;
        check(cvm2::jit::riscv::backend::emit_instruction(e, d),
              "decoded andn routes through the backend");
        std::vector<std::uint32_t> expected;
        append_expected_helper_words(expected, guest_op::andn, 3, 1, 2, 0);
        check_words(e, expected, "decoded andn");
    }
    {
        const auto d = decode_for<zbb>(rori_raw);
        emitter e;
        check(cvm2::jit::riscv::backend::emit_instruction(e, d),
              "decoded rori routes through the backend");
        std::vector<std::uint32_t> expected;
        append_expected_helper_words(expected, guest_op::rori, 3, 1, d.rs2, 37);
        check_words(e, expected, "decoded rori");
    }
    {
        const auto d = decode_for<m>(mulw_raw);
        emitter e;
        check(cvm2::jit::riscv::backend::emit_instruction(e, d),
              "decoded mulw routes through the backend");
        std::vector<std::uint32_t> expected;
        append_expected_helper_words(expected, guest_op::mulw, 3, 1, 2, 0);
        check_words(e, expected, "decoded mulw");
    }
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
