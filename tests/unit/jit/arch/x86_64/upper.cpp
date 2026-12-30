#include <cstdint>
#include <algorithm>
#include <cstddef>
#include <cstring>

#include "cvm2/jit/arch/x86-64/translate/upper.hpp"
#include "cvm2/jit/cache/allocator.hpp"
#include "cvm2/jit/control/context.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2::jit::frontend::riscv::decoded_instruction;
    using cvm2::jit::frontend::riscv::guest_op;
    using cvm2::jit::x86_64::emitter;
    using cvm2::jit::x86_64::translate::upper;
    using cvm2test::check;

    bool run_lui(std::int64_t immediate, std::uint64_t& result) {
        using cvm2::jit::jit_code_allocator;
        using cvm2::jit::jit_run_context;
        std::uint64_t x[32]{};
        jit_run_context ctx{};
        ctx.x = x;
        emitter e;
        e.prologue(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb));
        decoded_instruction in{};
        in.op = guest_op::lui;
        in.rd = 5;
        in.imm = immediate;
        if (!upper(e, in))
            return false;
        e.exit_stub(offsetof(jit_run_context, va_page_base),
                    offsetof(jit_run_context, guest_pc),
                    offsetof(jit_run_context, retired), 4);
        jit_code_allocator allocator;
        const auto slot = allocator.allocate(e.size());
        if (!slot.valid())
            return false;
        std::memcpy(slot.rw, e.bytes().data(), e.size());
        allocator.flush(slot, e.size());
        using entry = void (*)(jit_run_context*);
        reinterpret_cast<entry>(slot.rx)(&ctx);
        result = x[5];
        allocator.release(slot);
        return ctx.retired == 1 && ctx.guest_pc == 4;
    }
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
    check(lui_emit.bytes().size() >= 7 && lui_emit.bytes()[0] == 0x48 &&
          lui_emit.bytes()[1] == 0xc7 && lui_emit.bytes()[2] == 0xc0,
          "negative LUI uses the compact sign-extending immediate form");
    emitter positive_lui_emit;
    lui.imm = 0x12345000;
    check(upper(positive_lui_emit, lui), "positive LUI is emitted");
    check(positive_lui_emit.bytes().size() >= 5 &&
          positive_lui_emit.bytes()[0] == 0xb8,
          "positive LUI uses the zero-extending 32-bit immediate form");

    bool all_lui_encodings_match = true;
    emitter exhaustive;
    decoded_instruction every_lui{};
    every_lui.op = guest_op::lui;
    every_lui.rd = 5;
    for (std::uint32_t raw = 0; raw < (1u << 20); ++raw) {
        const auto signed_value = static_cast<std::int32_t>(raw << 12);
        every_lui.imm = signed_value;
        exhaustive.clear();
        if (!upper(exhaustive, every_lui)) {
            all_lui_encodings_match = false;
            break;
        }
        const auto& bytes = exhaustive.bytes();
        if (signed_value >= 0) {
            all_lui_encodings_match = bytes.size() >= 5 && bytes[0] == 0xb8 &&
                bytes[1] == static_cast<std::uint8_t>(signed_value) &&
                bytes[2] == static_cast<std::uint8_t>(signed_value >> 8) &&
                bytes[3] == static_cast<std::uint8_t>(signed_value >> 16) &&
                bytes[4] == static_cast<std::uint8_t>(signed_value >> 24);
        } else {
            all_lui_encodings_match = bytes.size() >= 7 && bytes[0] == 0x48 &&
                bytes[1] == 0xc7 && bytes[2] == 0xc0 &&
                bytes[3] == static_cast<std::uint8_t>(signed_value) &&
                bytes[4] == static_cast<std::uint8_t>(signed_value >> 8) &&
                bytes[5] == static_cast<std::uint8_t>(signed_value >> 16) &&
                bytes[6] == static_cast<std::uint8_t>(signed_value >> 24);
        }
        if (!all_lui_encodings_match)
            break;
    }
    check(all_lui_encodings_match,
          "all 20-bit LUI immediates preserve sign extension in compact encodings");

    std::uint64_t executed_lui = 0;
    check(run_lui(-0x12345000, executed_lui) &&
          executed_lui == static_cast<std::uint64_t>(-0x12345000ll),
          "negative LUI execution matches its sign-extended value");
    check(run_lui(0x12345000, executed_lui) && executed_lui == 0x12345000u,
          "positive LUI execution matches the zero-extended value");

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
