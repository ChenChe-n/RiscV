#include <cstddef>
#include <cstdint>

#include "cvm2/jit/arch/x86-64/translate/alu.hpp"
#include "cvm2/jit/cache/allocator.hpp"
#include "cvm2/jit/control/context.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2::jit::jit_code_allocator;
    using cvm2::jit::jit_run_context;
    using cvm2::jit::frontend::riscv::decoded_instruction;
    using cvm2::jit::frontend::riscv::guest_op;
    using cvm2::jit::x86_64::emitter;

    bool run_one(guest_op op, std::uint64_t lhs, std::uint64_t rhs_or_imm,
                 std::uint64_t expected, std::uint8_t rd = 3,
                 std::uint8_t rs1 = 1, std::uint8_t rs2 = 2) {
        jit_code_allocator allocator;
        const auto slot = allocator.allocate(128);
        if (!slot.valid())
            return false;

        std::uint64_t x[32]{};
        x[rs1] = lhs;
        x[rs2] = rhs_or_imm;
        jit_run_context ctx{};
        ctx.x = x;
        emitter e;
        e.prologue(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb));
        e.set_va_context(offsetof(jit_run_context, va_page_base));
        e.set_guest_offset(4);
        decoded_instruction in{};
        in.op = op;
        in.rd = rd;
        in.rs1 = rs1;
        in.rs2 = rs2;
        in.imm = static_cast<std::int64_t>(rhs_or_imm);
        if (!cvm2::jit::x86_64::translate::alu(e, in))
            return false;
        e.exit_stub(offsetof(jit_run_context, va_page_base),
                    offsetof(jit_run_context, guest_pc),
                    offsetof(jit_run_context, retired), 4);
        const auto& bytes = e.bytes();
        for (std::size_t i = 0; i < bytes.size(); ++i)
            slot.rw[i] = static_cast<std::byte>(bytes[i]);
        allocator.flush(slot, bytes.size());
        using entry = void (*)(jit_run_context*);
        reinterpret_cast<entry>(slot.rx)(&ctx);
        return (rd == 0 || x[rd] == expected) && ctx.retired == 1 && ctx.guest_pc == 4;
    }

    bool rejects(guest_op op) {
        emitter e;
        decoded_instruction in{};
        in.op = op;
        const auto before = e.size();
        return !cvm2::jit::x86_64::translate::alu(e, in) && e.size() == before;
    }
} // namespace

CVMT_CASE(jit_x64_alu_signed_unsigned_and_immediate_edges) {
    check(run_one(guest_op::slt, UINT64_MAX, 1, 1), "slt compares signed 64-bit operands");
    check(run_one(guest_op::sltu, UINT64_MAX, 1, 0), "sltu compares unsigned 64-bit operands");
    check(run_one(guest_op::sltiu, 0, UINT64_MAX, 1),
          "sltiu compares against sign-extended negative immediate as unsigned");
    check(run_one(guest_op::addi, 5, static_cast<std::uint64_t>(-7), UINT64_MAX - 1),
          "addi sign-extends negative immediate");
}

CVMT_CASE(jit_x64_alu_zero_destination_and_classification) {
    check(run_one(guest_op::addi, 42, 9, 0, 0), "writes to x0 are suppressed");
    check(rejects(guest_op::sll), "shift instruction is outside ALU translator");
    check(rejects(guest_op::lui), "upper instruction is outside ALU translator");
    check(rejects(guest_op::invalid), "invalid instruction is rejected without emission");
}

CVMT_CASE(jit_x64_alu_guest_register_index_fallbacks) {
    const std::uint8_t regs[] = {0, 1, 4, 5, 8, 12, 15, 16, 31};
    for (const auto rs2 : regs) {
        const std::uint64_t rhs = rs2 == 0 ? 0 : 0x123456789abcdef0ull;
        const std::uint8_t rs1 = rs2 == 2 ? 1 : 2;
        check(run_one(guest_op::add, 0xfedcba9876543210ull, rhs,
                      0xfedcba9876543210ull + rhs, 3, rs1, rs2),
              "add handles guest register index");
        check(run_one(guest_op::sub, 0xfedcba9876543210ull, rhs,
                      0xfedcba9876543210ull - rhs, 3, rs1, rs2),
              "sub handles guest register index");
        check(run_one(guest_op::bit_and, 0xfedcba9876543210ull, rhs,
                      0xfedcba9876543210ull & rhs, 3, rs1, rs2),
              "and handles guest register index");
        check(run_one(guest_op::bit_or, 0xfedcba9876543210ull, rhs,
                      0xfedcba9876543210ull | rhs, 3, rs1, rs2),
              "or handles guest register index");
        check(run_one(guest_op::bit_xor, 0xfedcba9876543210ull, rhs,
                      0xfedcba9876543210ull ^ rhs, 3, rs1, rs2),
              "xor handles guest register index");
        check(run_one(guest_op::slt, 0xfedcba9876543210ull, rhs,
                      static_cast<std::int64_t>(0xfedcba9876543210ull) <
                              static_cast<std::int64_t>(rhs), 3, rs1, rs2),
              "slt handles guest register index");
        check(run_one(guest_op::sltu, 0xfedcba9876543210ull, rhs,
                      0xfedcba9876543210ull < rhs, 3, rs1, rs2),
              "sltu handles guest register index");
    }
}

CVMT_CASE(jit_x64_alu_cached_x14_x15_direct_destinations) {
    check(run_one(guest_op::addi, 91, 7, 98, 15, 1, 0), "addi writes cached x15 on exit");
    check(run_one(guest_op::bit_xor, 0x55, 0xaa, 0xff, 14, 1, 2),
          "xor writes cached x14 on exit");
    check(run_one(guest_op::add, 0x1234, 0x5678, 0x68ac, 15, 1, 14),
          "cached x14 is a direct second ALU operand");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
