#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/arch/x86-64/translate/alu.hpp"
#include "cvm2/jit/arch/x86-64/translate/load_store.hpp"
#include "cvm2/jit/arch/x86-64/translate/math_ext.hpp"
#include "cvm2/jit/arch/x86-64/translate/shift.hpp"
#include "cvm2/jit/cache/allocator.hpp"
#include "cvm2/jit/control/context.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"
#include "cvm2/jit/memory/va_table.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2::jit::jit_code_allocator;
    using cvm2::jit::jit_run_context;
    using cvm2::jit::x86_64::abi_traits;
    using cvm2::jit::x86_64::emitter;

    struct saved_state {
        std::uint64_t gpr[8]{}; // RBX, RBP, RSI, RDI, R12, R13, R14, R15
        std::uint64_t rsp_before = 0;
        std::uint64_t rsp_after = 0;
    };

    using entry_fn = void (*)(jit_run_context*);

#if (defined(__GNUC__) || defined(__clang__)) && !defined(_MSC_VER)
#if defined(__GNUC__) && !defined(__clang__)
    __attribute__((noinline, optimize("omit-frame-pointer")))
#else
    __attribute__((noinline))
#endif
    void invoke_with_sentinels(entry_fn fn, jit_run_context* ctx, saved_state& out) {
        saved_state* out_ptr = &out;
#if defined(_WIN32)
        asm volatile(
            "movabs $0x1122334455667703, %%rbx\n\t"
            "movabs $0x1122334455667705, %%rbp\n\t"
            "movabs $0x1122334455667706, %%rsi\n\t"
            "movabs $0x1122334455667707, %%rdi\n\t"
            "movabs $0x1122334455667712, %%r12\n\t"
            "movabs $0x1122334455667713, %%r13\n\t"
            "movabs $0x1122334455667714, %%r14\n\t"
            "movabs $0x1122334455667715, %%r15\n\t"
            "mov %[fn], %%rax\n\t"
            "mov %[ctx], %%rcx\n\t"
            "mov %[out], %%r11\n\t"
            "mov %%rsp, 64(%%r11)\n\t"
            "push %%r11\n\t"
            "sub $32, %%rsp\n\t"
            "call *%%rax\n\t"
            "add $32, %%rsp\n\t"
            "pop %%r11\n\t"
            "mov %%rbx, 0(%%r11)\n\t mov %%rbp, 8(%%r11)\n\t"
            "mov %%rsi, 16(%%r11)\n\t mov %%rdi, 24(%%r11)\n\t"
            "mov %%r12, 32(%%r11)\n\t mov %%r13, 40(%%r11)\n\t"
            "mov %%r14, 48(%%r11)\n\t mov %%r15, 56(%%r11)\n\t"
            "mov %%rsp, 72(%%r11)\n\t"
            :
            : [fn] "m"(fn), [ctx] "m"(ctx), [out] "m"(out_ptr)
            : "rax", "rcx", "rdx", "r8", "r9", "r10", "r11", "rbx", "rbp",
              "rsi", "rdi", "r12", "r13", "r14", "r15", "memory", "cc");
#else
        asm volatile(
            "movabs $0x1122334455667703, %%rbx\n\t"
            "movabs $0x1122334455667705, %%rbp\n\t"
            "movabs $0x1122334455667706, %%rsi\n\t"
            "movabs $0x1122334455667707, %%rdi\n\t"
            "movabs $0x1122334455667712, %%r12\n\t"
            "movabs $0x1122334455667713, %%r13\n\t"
            "movabs $0x1122334455667714, %%r14\n\t"
            "movabs $0x1122334455667715, %%r15\n\t"
            "mov %[fn], %%rax\n\t"
            "mov %[ctx], %%rdi\n\t"
            "mov %[out], %%r11\n\t"
            "mov %%rsp, 64(%%r11)\n\t"
            "push %%r11\n\t"
            "call *%%rax\n\t"
            "pop %%r11\n\t"
            "mov %%rbx, 0(%%r11)\n\t mov %%rbp, 8(%%r11)\n\t"
            "mov %%rsi, 16(%%r11)\n\t mov %%rdi, 24(%%r11)\n\t"
            "mov %%r12, 32(%%r11)\n\t mov %%r13, 40(%%r11)\n\t"
            "mov %%r14, 48(%%r11)\n\t mov %%r15, 56(%%r11)\n\t"
            "mov %%rsp, 72(%%r11)\n\t"
            :
            : [fn] "m"(fn), [ctx] "m"(ctx), [out] "m"(out_ptr)
            : "rax", "rcx", "rdx", "r8", "r9", "r10", "r11", "rbx", "rbp",
              "rsi", "rdi", "r12", "r13", "r14", "r15", "memory", "cc");
#endif
    }
#endif

    void emit_body(emitter& e) {
        cvm2::jit::frontend::riscv::decoded_instruction alu{};
        alu.op = cvm2::jit::frontend::riscv::guest_op::addi;
        alu.rd = 6;
        alu.rs1 = 1;
        alu.imm = 3;
        (void)cvm2::jit::x86_64::translate::alu(e, alu);
        cvm2::jit::frontend::riscv::decoded_instruction shift{};
        shift.op = cvm2::jit::frontend::riscv::guest_op::slli;
        shift.rd = 7;
        shift.rs1 = 6;
        shift.imm = 1;
        (void)cvm2::jit::x86_64::translate::shift(e, shift);
        // A helper call exercises stack reservation and caller-clobber behavior.
        cvm2::jit::frontend::riscv::decoded_instruction in{};
        in.op = cvm2::jit::frontend::riscv::guest_op::clz;
        in.rd = 4;
        in.rs1 = 1;
        (void)cvm2::jit::x86_64::translate::math_ext(e, in);
        cvm2::jit::frontend::riscv::decoded_instruction load{};
        load.op = cvm2::jit::frontend::riscv::guest_op::load;
        load.funct3 = 3;
        load.rd = 5;
        load.rs1 = 1;
        load.length = 4;
        (void)cvm2::jit::x86_64::translate::load_store(e, load);
        cvm2::jit::frontend::riscv::decoded_instruction store{};
        store.op = cvm2::jit::frontend::riscv::guest_op::store;
        store.funct3 = 3;
        store.rs1 = 1;
        store.rs2 = 2;
        store.length = 4;
        (void)cvm2::jit::x86_64::translate::load_store(e, store);
        e.exit_stub(offsetof(jit_run_context, va_page_base),
                    offsetof(jit_run_context, guest_pc),
                    offsetof(jit_run_context, retired), 4);
    }

    bool execute(emitter& e, jit_run_context& ctx, saved_state* state = nullptr) {
        jit_code_allocator allocator;
        const auto slot = allocator.allocate(e.size());
        if (!slot.valid()) return false;
        std::memcpy(slot.rw, e.bytes().data(), e.size());
        allocator.flush(slot, e.size());
#if (defined(__GNUC__) || defined(__clang__)) && !defined(_MSC_VER)
        if (state)
            invoke_with_sentinels(reinterpret_cast<entry_fn>(slot.rx), &ctx, *state);
        else
#else
        (void)state;
#endif
            reinterpret_cast<entry_fn>(slot.rx)(&ctx);
        allocator.release(slot);
        return true;
    }
}

CVMT_CASE(jit_x64_four_register_prologue_preserves_host_abi) {
    std::uint64_t x[32]{};
    alignas(4096) std::byte page[4096]{};
    std::array<std::uint8_t, 10> page_flags{};
    cvm2::jit::va_table tlb{1};
    tlb.insert(0x4000, 0x9000, 1,
               cvm2::jit::va_table::read | cvm2::jit::va_table::write,
               page, 12);
    x[1] = 0x4040;
    x[2] = 0x1122334455667788ULL;
    jit_run_context ctx{};
    ctx.x = x;
    ctx.tlb_entries = tlb.data();
    ctx.tlb_count = tlb.size();
    ctx.tlb_mask = tlb.mask();
    ctx.tlb_version = 1;
    ctx.va_page_base = 0x4000;
    ctx.page_code_flags = page_flags.data();
    ctx.page_code_flag_count = page_flags.size();

    emitter flat;
    flat.prologue(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb));
    emit_body(flat);
#if (defined(__GNUC__) || defined(__clang__)) && !defined(_MSC_VER)
    saved_state flat_state{};
    check(execute(flat, ctx, &flat_state), "flat prologue block executes");
    constexpr std::uint64_t expected[] = {
        0x1122334455667703ULL, 0x1122334455667705ULL,
        0x1122334455667706ULL, 0x1122334455667707ULL,
        0x1122334455667712ULL, 0x1122334455667713ULL,
        0x1122334455667714ULL, 0x1122334455667715ULL};
    for (unsigned i = 0; i < 8; ++i) {
        // RSI/RDI are caller-clobbered under SysV, but callee-saved under Win64.
        if (cvm2::jit::x86_64::native_abi == cvm2::jit::x86_64::abi::windows ||
            (i != 2 && i != 3))
            cvm2test::check_eq(flat_state.gpr[i], expected[i],
                               "flat block preserves ABI callee-saved GPR");
    }
    cvm2test::check_eq(flat_state.rsp_before, flat_state.rsp_after,
                       "flat block restores RSP");

    emitter dispatch;
    dispatch.prologue_dispatch(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb),
                               offsetof(jit_run_context, entry_host));
    const auto body_offset = dispatch.size();
    emit_body(dispatch);
    jit_code_allocator allocator;
    const auto slot = allocator.allocate(dispatch.size());
    check(slot.valid(), "dispatch code allocation succeeds");
    if (slot.valid()) {
        std::memcpy(slot.rw, dispatch.bytes().data(), dispatch.size());
        allocator.flush(slot, dispatch.size());
        ctx.entry_host = reinterpret_cast<std::uintptr_t>(slot.rx) + body_offset;
        saved_state dispatch_state{};
        invoke_with_sentinels(reinterpret_cast<entry_fn>(slot.rx), &ctx, dispatch_state);
        for (unsigned i = 0; i < 8; ++i) {
            if (cvm2::jit::x86_64::native_abi == cvm2::jit::x86_64::abi::windows ||
                (i != 2 && i != 3))
                cvm2test::check_eq(dispatch_state.gpr[i], expected[i],
                                   "dispatch block preserves ABI callee-saved GPR");
        }
        cvm2test::check_eq(dispatch_state.rsp_before, dispatch_state.rsp_after,
                           "dispatch block restores RSP");
        allocator.release(slot);
    }
#else
    check(execute(flat, ctx), "flat prologue block executes");
    emitter dispatch;
    dispatch.prologue_dispatch(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb),
                               offsetof(jit_run_context, entry_host));
    const auto body_offset = dispatch.size();
    emit_body(dispatch);
    jit_code_allocator allocator;
    const auto slot = allocator.allocate(dispatch.size());
    check(slot.valid(), "dispatch code allocation succeeds");
    if (slot.valid()) {
        std::memcpy(slot.rw, dispatch.bytes().data(), dispatch.size());
        allocator.flush(slot, dispatch.size());
        ctx.entry_host = reinterpret_cast<std::uintptr_t>(slot.rx) + body_offset;
        reinterpret_cast<entry_fn>(slot.rx)(&ctx);
        allocator.release(slot);
    }
#endif

    // Win64 reserves 40 bytes; SysV reserves 8. Four pushes retain entry RSP%16.
    check(abi_traits::call_stack_reservation ==
              (cvm2::jit::x86_64::native_abi == cvm2::jit::x86_64::abi::windows ? 40u : 8u),
          "helper call reservation follows the native ABI");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
