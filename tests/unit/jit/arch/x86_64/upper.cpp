#include <cstdint>
#include <algorithm>

#include "cvm2/jit/arch/x86-64/translate/upper.hpp"
#include "cvm2/jit/control/context.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2::jit::frontend::riscv::decoded_instruction;
    using cvm2::jit::frontend::riscv::guest_op;
    using cvm2::jit::x86_64::emitter;
    using cvm2::jit::x86_64::translate::upper;
    using cvm2test::check;
}

CVMT_CASE(jit_x86_64_upper_translation) {
    // LUI's decoded immediate is already sign-extended to 64 bits.
    emitter lui_emit;
    decoded_instruction lui{};
    lui.op = guest_op::lui;
    lui.rd = 5;
    lui.imm = -0x12345000;
    check(upper(lui_emit, lui), "LUI is emitted");
    check(!lui_emit.bytes().empty(), "LUI emits machine code");
    const auto sign_extended = static_cast<std::uint64_t>(-0x12345000ll);
    std::uint8_t immediate_bytes[8]{};
    for (unsigned i = 0; i < 8; ++i)
        immediate_bytes[i] = static_cast<std::uint8_t>(sign_extended >> (i * 8));
    check(std::search(lui_emit.bytes().begin(), lui_emit.bytes().end(),
                      std::begin(immediate_bytes), std::end(immediate_bytes)) !=
              lui_emit.bytes().end(),
          "LUI embeds the sign-extended 64-bit immediate");
    emitter positive_lui_emit;
    lui.imm = 0x12345000;
    check(upper(positive_lui_emit, lui), "positive LUI is emitted");
    check(lui_emit.bytes().size() != positive_lui_emit.bytes().size() ||
          !std::equal(lui_emit.bytes().begin(), lui_emit.bytes().end(),
                      positive_lui_emit.bytes().begin()),
          "LUI sign-extended immediate changes emitted value");

    // AUIPC reads both values at runtime, so aliases use identical code.
    emitter auipc_a, auipc_b;
    decoded_instruction auipc{};
    auipc.op = guest_op::auipc;
    auipc.rd = 6;
    auipc.imm = -3;
    auipc_a.set_va_context(offsetof(cvm2::jit::jit_run_context, va_page_base));
    auipc_b.set_va_context(offsetof(cvm2::jit::jit_run_context, va_page_base));
    auipc_a.set_guest_offset(0x2a4);
    auipc_b.set_guest_offset(0x2a4);
    check(upper(auipc_a, auipc), "AUIPC is emitted");
    check(upper(auipc_b, auipc), "AUIPC alias is emitted");
    check(auipc_a.bytes().size() == auipc_b.bytes().size(), "alias code size matches");
    check(std::equal(auipc_a.bytes().begin(), auipc_a.bytes().end(), auipc_b.bytes().begin()),
          "runtime VA aliases share code bytes");

    emitter x0_emit;
    auipc.rd = 0;
    check(upper(x0_emit, auipc), "AUIPC to x0 still retires");
    check(x0_emit.bytes().size() < auipc_a.bytes().size(), "x0 store is suppressed");

    emitter unsupported_emit;
    decoded_instruction unsupported{};
    unsupported.op = guest_op::addi;
    check(!upper(unsupported_emit, unsupported), "non-upper instruction is rejected");
    check(unsupported_emit.bytes().empty(), "rejected instruction emits nothing");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
