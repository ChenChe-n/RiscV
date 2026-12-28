#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

#if defined(__linux__) && defined(__riscv)
#include <sys/mman.h>
#endif

#include "cvm2/jit/arch/riscv/backend.hpp"
#include "cvm2/jit/control/context.hpp"
#include "framework/framework.hpp"

namespace {
    using namespace cvm2::jit;
    using cvm2test::check;
    using frontend::riscv::decoded_instruction;
    using frontend::riscv::guest_op;
    using riscv::emitter;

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

    decoded_instruction instruction(guest_op op, std::uint8_t rd, std::uint8_t rs1,
                                    std::uint8_t rs2 = 0, std::int64_t imm = 0,
                                    std::uint8_t funct3 = 0) {
        decoded_instruction in{};
        in.op = op;
        in.rd = rd;
        in.rs1 = rs1;
        in.rs2 = rs2;
        in.funct3 = funct3;
        in.imm = imm;
        return in;
    }

    std::int64_t sign_extend_bits(std::uint32_t value, unsigned bits) {
        const std::uint32_t sign = std::uint32_t(1) << (bits - 1);
        const std::uint32_t mask = (std::uint32_t(1) << bits) - 1;
        value &= mask;
        return (value & sign)
            ? static_cast<std::int64_t>(value) - (static_cast<std::int64_t>(1) << bits)
            : static_cast<std::int64_t>(value);
    }

    std::int64_t branch_immediate(std::uint32_t word) {
        const std::uint32_t raw =
            (((word >> 31) & 1u) << 12) | (((word >> 25) & 0x3fu) << 5) |
            (((word >> 8) & 0xfu) << 1) | (((word >> 7) & 1u) << 11);
        return sign_extend_bits(raw, 13);
    }

    std::int64_t jal_immediate(std::uint32_t word) {
        const std::uint32_t raw =
            (((word >> 31) & 1u) << 20) | (((word >> 21) & 0x3ffu) << 1) |
            (((word >> 20) & 1u) << 11) | (((word >> 12) & 0xffu) << 12);
        return sign_extend_bits(raw, 21);
    }
} // namespace

CVMT_CASE(jit_riscv_abi_and_emitter_primitives_have_golden_encodings) {
    static_assert(std::is_same_v<cvm2::jit::riscv::backend::emitter_type,
                                 cvm2::jit::riscv::emitter>);
    static_assert(cvm2::jit::riscv::abi_traits::guest_x == 18);
    static_assert(cvm2::jit::riscv::abi_traits::context == 19);
    static_assert(cvm2::jit::riscv::abi_traits::tlb == 20);
    static_assert(cvm2::jit::riscv::abi_traits::retired == 21);

    emitter load;
    load.load_guest(5, 18);
    check(equals_words(load, {0x09093283}), "ld uses s2 plus guest register byte offset");

    emitter store;
    store.store_guest(18, 5);
    check(equals_words(store, {0x08593823}), "sd uses s2 plus guest register byte offset");

    emitter zero;
    zero.store_guest(0, 5);
    check(zero.size() == 0, "guest x0 store emits no instruction");

    emitter arithmetic;
    arithmetic.add_rr(5, 6);
    arithmetic.shift_left(5);
    arithmetic.retire();
    check(equals_words(arithmetic, {0x006282b3, 0x006292b3, 0x001a8a93}),
          "ADD, SLL and retirement use the assigned temporary/fixed registers");

    emitter current_va;
    current_va.set_va_context(16);
    current_va.set_guest_offset(8);
    current_va.load_current_va(5);
    check(equals_words(current_va, {0x0109b283, 0x00800313, 0x006282b3}),
          "runtime VA loads context base and adds guest offset");
}

CVMT_CASE(jit_riscv_categories_dispatch_and_emit_exact_sequences) {
    emitter alu;
    check(riscv::backend::emit_instruction(alu, instruction(guest_op::addi, 3, 4, 0, -7)),
          "ADDI is accepted by backend");
    check(equals_words(alu, {0x02093283, 0xff900313, 0x006282b3,
                             0x00593c23, 0x001a8a93}),
          "ADDI loads operands, computes, stores and retires once");

    emitter shift;
    check(riscv::backend::emit_instruction(shift, instruction(guest_op::srai, 1, 2, 0, 63)),
          "SRAI is accepted by backend");
    check(equals_words(shift, {0x01093283, 0x03f00313, 0x4062d2b3,
                               0x00593423, 0x001a8a93}),
          "SRAI uses six-bit shift count and retires once");

    emitter lui;
    check(riscv::backend::emit_instruction(lui, instruction(guest_op::lui, 3, 0, 0, 0)),
          "LUI is accepted by backend");
    check(equals_words(lui, {0x00000293, 0x00593c23, 0x001a8a93}),
          "LUI zero writes via x0 source, guest store and one retirement");

    emitter auipc;
    auipc.set_va_context(16);
    auipc.set_guest_offset(8);
    check(riscv::backend::emit_instruction(auipc, instruction(guest_op::auipc, 3, 0, 0, 0)),
          "AUIPC is accepted by backend");
    check(equals_words(auipc, {0x0109b283, 0x00800313, 0x006282b3,
                               0x00000313, 0x006282b3, 0x00593c23, 0x001a8a93}),
          "AUIPC uses runtime VA and retires once");

    emitter unsupported;
    check(!riscv::backend::emit_instruction(unsupported, instruction(guest_op::branch, 0, 0)),
          "branch remains unsupported");
    check(unsupported.size() == 0, "unsupported operation emits no bytes");
}

CVMT_CASE(jit_riscv_prologue_exit_are_stable_and_save_all_callee_saved) {
    emitter a;
    emitter b;
    a.prologue(24, 32);
    b.prologue(24, 32);
    check(a.bytes() == b.bytes(), "prologue output is deterministic");
    check(word_at(a, 0) == 0xff010113 && word_at(a, 1) == 0x00813023,
          "prologue begins by allocating aligned stack space and saving s0");
    check(word_at(a, 25) == 0x0189b903 && word_at(a, 26) == 0x0209ba03,
          "prologue loads guest base into s2 and TLB into s4");

    a.exit_stub(16, 24, 32, 12);
    b.exit_stub(16, 24, 32, 12);
    check(a.bytes() == b.bytes(), "exit stub output is deterministic");
    check(a.bytes().size() > 24 * 4, "exit stub emits context writes and all restores");
}

CVMT_CASE(jit_riscv_load_store_goldens_and_local_fixups) {
    emitter lb;
    lb.set_va_context(16);
    lb.set_guest_offset(0x40);
    check(riscv::backend::emit_instruction(lb, instruction(guest_op::load, 3, 1, 0, 16, 0)),
          "LB is accepted by backend");
    check(word_at(lb, 0) == 0x00893783 && word_at(lb, 1) == 0x01000293 &&
              word_at(lb, 2) == 0x005787b3,
          "LB begins with EA = x[rs1] + sign-extended immediate");
    check(lb.size() > 16 * 4, "LB emits the inline TLB fast path and bail exits");

    emitter sb;
    sb.set_va_context(16);
    sb.set_guest_offset(0x40);
    check(riscv::backend::emit_instruction(sb, instruction(guest_op::store, 0, 1, 2, 5, 0)),
          "SB is accepted by backend");
    check(word_at(sb, 0) == 0x00893783 && word_at(sb, 1) == 0x00500293 &&
              word_at(sb, 2) == 0x005787b3,
          "SB begins with EA = x[rs1] + sign-extended immediate");

    emitter bad;
    check(!riscv::backend::emit_instruction(bad, instruction(guest_op::load, 3, 1, 0, 0, 7)),
          "invalid load funct3 is rejected");
    check(bad.size() == 0, "rejected load emits no bytes");
    check(!riscv::backend::emit_instruction(bad, instruction(guest_op::store, 0, 1, 2, 0, 4)),
          "invalid store funct3 is rejected");
    check(bad.size() == 0, "rejected store emits no bytes");

    emitter fix;
    const std::size_t b_eq = fix.branch_eq(5, 6);
    const std::size_t b_ne = fix.branch_ne(7, 0);
    const std::size_t b_ltu = fix.branch_ltu(6, 5);
    const std::size_t b_geu = fix.branch_geu(10, 11);
    fix.retire();
    const std::size_t j0 = fix.emit_jal(0);
    fix.retire();
    const std::size_t j1 = fix.emit_jal(1);
    fix.retire();
    const std::size_t target = fix.size();
    fix.patch_branch(b_eq, target);
    fix.patch_branch(b_ne, target);
    fix.patch_branch(b_ltu, target);
    fix.patch_branch(b_geu, target);
    fix.patch_jal(j0, target);
    fix.patch_jal(j1, target);
    const auto word = [&](std::size_t off) { return word_at(fix, off / 4); };
    check((word(b_eq) & 0x7fu) == 0x63 && ((word(b_eq) >> 12) & 7u) == 0 &&
              ((word(b_eq) >> 15) & 31u) == 5 && ((word(b_eq) >> 20) & 31u) == 6 &&
              branch_immediate(word(b_eq)) == static_cast<std::int64_t>(target - b_eq),
          "BEQ fixup preserves operands and stores the forward displacement");
    check(((word(b_ne) >> 12) & 7u) == 1 && ((word(b_ne) >> 15) & 31u) == 7 &&
              ((word(b_ne) >> 20) & 31u) == 0 &&
              branch_immediate(word(b_ne)) == static_cast<std::int64_t>(target - b_ne),
          "BNE fixup preserves operands and stores the forward displacement");
    check(((word(b_ltu) >> 12) & 7u) == 6 && ((word(b_ltu) >> 15) & 31u) == 6 &&
              ((word(b_ltu) >> 20) & 31u) == 5 &&
              branch_immediate(word(b_ltu)) == static_cast<std::int64_t>(target - b_ltu),
          "BLTU fixup preserves operands and stores the forward displacement");
    check(((word(b_geu) >> 12) & 7u) == 7 && ((word(b_geu) >> 15) & 31u) == 10 &&
              ((word(b_geu) >> 20) & 31u) == 11 &&
              branch_immediate(word(b_geu)) == static_cast<std::int64_t>(target - b_geu),
          "BGEU fixup preserves operands and stores the forward displacement");
    check((word(j0) & 0x7fu) == 0x6f && ((word(j0) >> 7) & 31u) == 0 &&
              jal_immediate(word(j0)) == static_cast<std::int64_t>(target - j0),
          "JAL x0 fixup stores the forward displacement");
    check((word(j1) & 0x7fu) == 0x6f && ((word(j1) >> 7) & 31u) == 1 &&
              jal_immediate(word(j1)) == static_cast<std::int64_t>(target - j1),
          "JAL fixup preserves a non-zero link register");

    emitter backward;
    const std::size_t anchor = backward.size();
    backward.retire();
    backward.retire();
    const std::size_t b_back = backward.branch_ne(5, 0);
    const std::size_t j_back = backward.emit_jal(0);
    backward.retire();
    backward.patch_branch(b_back, anchor);
    backward.patch_jal(j_back, anchor);
    check(branch_immediate(word_at(backward, b_back / 4)) ==
              static_cast<std::int64_t>(anchor - b_back) &&
              branch_immediate(word_at(backward, b_back / 4)) == -8,
          "BNE fixup encodes a negative backward displacement");
    check(jal_immediate(word_at(backward, j_back / 4)) ==
              static_cast<std::int64_t>(anchor - j_back) &&
              jal_immediate(word_at(backward, j_back / 4)) == -12,
          "JAL fixup encodes a negative backward displacement");

    emitter prefix;
    prefix.retire();
    emitter appended;
    appended.retire();
    appended.retire();
    appended.append_bytes(prefix.bytes().data(), prefix.size());
    check(appended.size() == 12 && word_at(appended, 2) == 0x001a8a93,
          "append_bytes copies raw machine code in order");

    emitter near;
    near.retire();
    near.jump_rel_to(16);
    check(near.size() == 8 && word_at(near, 1) == 0x00c0006f,
          "jump_rel_to emits a PC-relative jal within ±1MiB");
    emitter far;
    far.jump_rel_to((std::size_t(1) << 20) + 8);
    check(far.size() == 8 && word_at(far, 0) == 0x00100397 && word_at(far, 1) == 0x00838067,
          "jump_rel_to falls back to auipc+jalr beyond ±1MiB");
}

CVMT_CASE(jit_riscv_prologue_dispatch_appends_indirect_entry_jump) {
    emitter plain;
    plain.prologue(24, 32);
    emitter dispatch;
    dispatch.prologue_dispatch(24, 32, offsetof(jit_run_context, entry_host));
    check(dispatch.size() == plain.size() + 8,
          "prologue_dispatch appends exactly two instructions");
    check(std::memcmp(plain.bytes().data(), dispatch.bytes().data(), plain.size()) == 0,
          "prologue_dispatch starts with the exact prologue bytes");
    const std::size_t base = plain.size() / 4;
    check(word_at(dispatch, base) == 0x0589b283,
          "prologue_dispatch loads ctx->entry_host into t0");
    check(word_at(dispatch, base + 1) == 0x00028067,
          "prologue_dispatch jumps through t0 with jalr");
}

CVMT_CASE(jit_riscv_generated_code_executes_on_linux_riscv) {
#if defined(__linux__) && defined(__riscv)
    std::uint64_t x[32]{};
    x[1] = 41;
    x[2] = 1;
    jit_run_context ctx{};
    ctx.x = x;
    ctx.va_page_base = 0x4000;
    emitter e;
    e.prologue(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb));
    e.set_va_context(offsetof(jit_run_context, va_page_base));
    e.set_guest_offset(8);
    check(riscv::backend::emit_instruction(e, instruction(guest_op::add, 3, 1, 2)),
          "runtime ADD translation succeeds");
    check(riscv::backend::emit_instruction(e, instruction(guest_op::auipc, 4, 0, 0, 0)),
          "runtime AUIPC translation succeeds");
    e.exit_stub(offsetof(jit_run_context, va_page_base), offsetof(jit_run_context, guest_pc),
                offsetof(jit_run_context, retired), 12);

    void* page = mmap(nullptr, e.size(), PROT_READ | PROT_WRITE | PROT_EXEC,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    check(page != MAP_FAILED, "mmap executable JIT page");
    std::memcpy(page, e.bytes().data(), e.size());
    __builtin___clear_cache(static_cast<char*>(page), static_cast<char*>(page) + e.size());
    using entry = void (*)(jit_run_context*);
    reinterpret_cast<entry>(page)(&ctx);
    const bool ok = x[3] == 42 && x[4] == 0x4008 && ctx.retired == 2 && ctx.guest_pc == 0x400c;
    munmap(page, e.size());
    check(ok, "generated RV64 block updates guest state and exit context");
#else
    throw cvm2test::skipped{"requires Linux RISC-V host or qemu-riscv64"};
#endif
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
