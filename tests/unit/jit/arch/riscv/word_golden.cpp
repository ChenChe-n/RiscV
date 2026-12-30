// RISC-V backend unit test for RV64I word-size (*W) translations: exact host
// instruction words for representative sequences plus routing/rejection checks.
// Runs natively on any host; word_runtime.cpp executes generated RV64 code
// under qemu-riscv64.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "cvm2/jit/arch/riscv/backend.hpp"
#include "cvm2/jit/arch/riscv/translate/word.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2::jit::frontend::riscv::decoded_instruction;
    using cvm2::jit::frontend::riscv::guest_op;
    using cvm2::jit::riscv::emitter;

    std::uint32_t word_at(const emitter& e, std::size_t index) {
        const auto& b = e.bytes();
        const auto p = index * 4;
        return std::uint32_t(b[p]) | (std::uint32_t(b[p + 1]) << 8) |
               (std::uint32_t(b[p + 2]) << 16) | (std::uint32_t(b[p + 3]) << 24);
    }

    bool equals_words(const emitter& e, const std::vector<std::uint32_t>& expected) {
        if (e.size() != expected.size() * 4) return false;
        for (std::size_t i = 0; i < expected.size(); ++i)
            if (word_at(e, i) != expected[i]) return false;
        return true;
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

CVMT_CASE(jit_riscv_word_golden_encodings) {
    // ADDIW x3, x1, -7 uses the native word-immediate operation.
    {
        emitter e;
        check(cvm2::jit::riscv::backend::emit_instruction(e, insn(guest_op::addiw, 3, 1, 0, -7)),
              "ADDIW is routed to the word translator");
        check(equals_words(e, {0x00893283, 0xff92829b, 0x00593c23, 0x001a8a93}),
              "ADDIW emits load/native-word-add/store/retire sequence");
    }
    // ADDW x3, x1, x2.
    {
        emitter e;
        check(cvm2::jit::riscv::backend::emit_instruction(e, insn(guest_op::addw, 3, 1, 2)),
              "ADDW is routed to the word translator");
        check(equals_words(e, {0x00893283, 0x01093303, 0x006282bb, 0x00593c23, 0x001a8a93}),
              "ADDW emits native word-add with one sign-extending operation");
    }
    // SUBW x3, x1, x2.
    {
        emitter e;
        check(cvm2::jit::riscv::backend::emit_instruction(e, insn(guest_op::subw, 3, 1, 2)),
              "SUBW is routed to the word translator");
        check(equals_words(e, {0x00893283, 0x01093303, 0x406282bb, 0x00593c23, 0x001a8a93}),
              "SUBW emits native word-sub with one sign-extending operation");
    }
    // SLLIW x3, x1, 31 uses its native immediate word-shift encoding.
    {
        emitter e;
        check(cvm2::jit::riscv::backend::emit_instruction(e, insn(guest_op::slliw, 3, 1, 0, 31)),
              "SLLIW is routed to the word translator");
        check(equals_words(e, {0x00893283, 0x01f2929b, 0x00593c23, 0x001a8a93}),
              "SLLIW emits native word-shift with one sign-extending operation");
    }
    // SRLW x3, x1, x2 uses the native register-form word shift.
    {
        emitter e;
        check(cvm2::jit::riscv::backend::emit_instruction(e, insn(guest_op::srlw, 3, 1, 2)),
              "SRLW is routed to the word translator");
        check(equals_words(e, {0x00893283, 0x01093303, 0x0062d2bb, 0x00593c23, 0x001a8a93}),
              "SRLW emits native word-shift with one sign-extending operation");
    }
    // SLLW and SRAW use their register-form host word instructions directly.
    {
        emitter e;
        check(cvm2::jit::riscv::backend::emit_instruction(e, insn(guest_op::sllw, 3, 1, 2)),
              "SLLW is routed to the word translator");
        check(equals_words(e, {0x00893283, 0x01093303, 0x006292bb, 0x00593c23, 0x001a8a93}),
              "SLLW emits a native register word-shift");
    }
    {
        emitter e;
        check(cvm2::jit::riscv::backend::emit_instruction(e, insn(guest_op::sraw, 3, 1, 2)),
              "SRAW is routed to the word translator");
        check(equals_words(e, {0x00893283, 0x01093303, 0x4062d2bb, 0x00593c23, 0x001a8a93}),
              "SRAW emits a native register word-shift");
    }
    // SRLIW x3, x1, 31 uses the logical immediate word-shift encoding.
    {
        emitter e;
        check(cvm2::jit::riscv::backend::emit_instruction(e, insn(guest_op::srliw, 3, 1, 0, 31)),
              "SRLIW is routed to the word translator");
        check(equals_words(e, {0x00893283, 0x01f2d29b, 0x00593c23, 0x001a8a93}),
              "SRLIW emits native logical word-shift with sign-extended result");
    }
    // SRAIW x3, x1, 31 uses its native immediate word-shift encoding.
    {
        emitter e;
        check(cvm2::jit::riscv::backend::emit_instruction(e, insn(guest_op::sraiw, 3, 1, 0, 31)),
              "SRAIW is routed to the word translator");
        check(equals_words(e, {0x00893283, 0x41f2d29b, 0x00593c23, 0x001a8a93}),
              "SRAIW emits native word-shift with one sign-extending operation");
    }
}

CVMT_CASE(jit_riscv_word_rejects_non_word_operations) {
    emitter e;
    decoded_instruction in{};
    in.op = guest_op::add;
    in.rd = 3;
    in.rs1 = 1;
    in.rs2 = 2;
    check(!cvm2::jit::riscv::translate::word(e, in), "ADD is rejected by word translator");
    check(e.size() == 0, "rejected op emits no bytes");
    in.op = guest_op::slli;
    in.imm = 4;
    check(!cvm2::jit::riscv::translate::word(e, in), "SLLI is rejected by word translator");
    check(e.size() == 0, "rejected shift emits no bytes");

    check(cvm2::jit::frontend::riscv::is_word(guest_op::subw) &&
              cvm2::jit::frontend::riscv::is_word(guest_op::sraiw) &&
              !cvm2::jit::frontend::riscv::is_word(guest_op::sub) &&
              !cvm2::jit::frontend::riscv::is_word(guest_op::srai),
          "word classifier separates *W operations from base operations");

    // Non-word ALU still translates through the backend (nowhere near word).
    emitter alu;
    check(cvm2::jit::riscv::backend::emit_instruction(alu, insn(guest_op::addi, 3, 4, 0, -7)),
          "ADDI remains accepted by backend");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
