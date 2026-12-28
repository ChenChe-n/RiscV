#include <cstddef>
#include <cstdint>

#if defined(__linux__) && defined(__riscv)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <sys/mman.h>
#endif

#include "cvm2/jit/arch/riscv/backend.hpp"
#include "cvm2/jit/control/context.hpp"

#if defined(__linux__) && defined(__riscv)
namespace {
    cvm2::jit::frontend::riscv::decoded_instruction make_instruction(
        cvm2::jit::frontend::riscv::guest_op op, std::uint8_t rd, std::uint8_t rs1,
        std::uint8_t rs2 = 0, std::int64_t imm = 0) {
        cvm2::jit::frontend::riscv::decoded_instruction in{};
        in.op = op;
        in.rd = rd;
        in.rs1 = rs1;
        in.rs2 = rs2;
        in.imm = imm;
        return in;
    }
}
#endif

int main() {
#if !defined(__linux__) || !defined(__riscv)
    return 77;
#else
    using namespace cvm2::jit;
    using frontend::riscv::guest_op;
    std::uint64_t x[32]{};
    x[1] = 41;
    x[2] = 1;
    jit_run_context ctx{};
    ctx.x = x;
    ctx.va_page_base = 0x4000;

    riscv::emitter e;
    e.prologue(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb));
    e.set_va_context(offsetof(jit_run_context, va_page_base));

    bool translated = true;
    const auto emit = [&](std::uint64_t off,
                          const frontend::riscv::decoded_instruction& in) {
        e.set_guest_offset(off);
        translated = translated && riscv::backend::emit_instruction(e, in);
    };
    emit(8, make_instruction(guest_op::add, 3, 1, 2));
    emit(12, make_instruction(guest_op::auipc, 4, 0));
    emit(16, make_instruction(guest_op::sub, 5, 3, 2));
    emit(20, make_instruction(guest_op::sltu, 6, 2, 3));
    emit(24, make_instruction(guest_op::sltu, 7, 3, 2));
    emit(28, make_instruction(guest_op::slli, 8, 2, 0, 4));
    emit(32, make_instruction(guest_op::srli, 9, 8, 0, 2));
    emit(36, make_instruction(guest_op::addi, 11, 0, 0, -8));
    emit(40, make_instruction(guest_op::srai, 12, 11, 0, 1));
    emit(44, make_instruction(guest_op::lui, 13, 0, 0, 0x12345000));
    if (!translated)
        return 1;
    e.exit_stub(offsetof(jit_run_context, va_page_base), offsetof(jit_run_context, guest_pc),
                offsetof(jit_run_context, retired), 48);

    void* page = mmap(nullptr, e.size(), PROT_READ | PROT_WRITE | PROT_EXEC,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (page == MAP_FAILED)
        return 3;
    auto* dst = static_cast<std::uint8_t*>(page);
    const auto& code = e.bytes();
    for (std::size_t i = 0; i < code.size(); ++i)
        dst[i] = code[i];
    __builtin___clear_cache(static_cast<char*>(page), static_cast<char*>(page) + e.size());
    using entry = void (*)(jit_run_context*);
    reinterpret_cast<entry>(page)(&ctx);
    const bool ok =
        x[3] == 42 && x[4] == 0x400c && x[5] == 41 &&
        x[6] == 1 && x[7] == 0 && x[8] == 16 && x[9] == 4 &&
        x[11] == 0xfffffffffffffff8ULL && x[12] == 0xfffffffffffffffcULL &&
        x[13] == 0x12345000ULL &&
        ctx.retired == 10 && ctx.guest_pc == 0x4030;
    munmap(page, e.size());
    return ok ? 0 : 4;
#endif
}
