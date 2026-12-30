#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/cache/allocator.hpp"
#include "cvm2/jit/control/context.hpp"

int main() {
    using cvm2::jit::jit_code_allocator;
    using cvm2::jit::jit_run_context;
    using cvm2::jit::x86_64::emitter;

    // Keep direct byte goldens for the batched ModRM/SIB, immediate, and
    // indexed-load paths. The opcode stream must stay byte-for-byte identical.
    emitter encoded;
    encoded.load_mem64(0, 12, 0x123);
    encoded.store_mem(0, 7, 4, 1);
    encoded.store_mem(12, 0x20, 9, 2);
    encoded.load8_zx_indexed(9, 13, 10, 4);
    encoded.set_exit_reason(0x12c, 0x1234);
    constexpr std::uint8_t golden[] = {
        0x49, 0x8b, 0x84, 0x24, 0x23, 0x01, 0x00, 0x00,
        0x40, 0x88, 0x60, 0x07,
        0x66, 0x45, 0x89, 0x4c, 0x24, 0x20,
        0x47, 0x0f, 0xb6, 0x4c, 0x95, 0x00,
        0x49, 0xc7, 0x85, 0x2c, 0x01, 0x00, 0x00,
        0x34, 0x12, 0x00, 0x00
    };
    if (encoded.size() != sizeof(golden) ||
        std::memcmp(encoded.bytes().data(), golden, sizeof(golden)) != 0)
        return 3;

#ifdef NDEBUG
    // Exercise the release fallback when an instruction exceeds its budget.
    // The append forces buffer growth; following immediates must use the new
    // allocation and leave size()/bytes() consistent.
    emitter fallback;
    std::array<std::uint8_t, 300> oversized{};
    for (std::size_t i = 0; i < oversized.size(); ++i)
        oversized[i] = static_cast<std::uint8_t>(i);
    fallback.begin_instruction_emission(1);
    fallback.append_bytes(oversized.data(), oversized.size());
    fallback.load_imm(0, 0xfeedcafe);
    fallback.load_imm(0, 0x0123456789abcdefull);
    fallback.end_instruction_emission();
    constexpr std::uint8_t tail[] = {
        0xb8, 0xfe, 0xca, 0xed, 0xfe, 0x48, 0xb8,
        0xef, 0xcd, 0xab, 0x89,
        0x67, 0x45, 0x23, 0x01
    };
    if (fallback.size() != oversized.size() + sizeof(tail) ||
        std::memcmp(fallback.bytes().data(), oversized.data(), oversized.size()) != 0 ||
        std::memcmp(fallback.bytes().data() + oversized.size(), tail, sizeof(tail)) != 0)
        return 4;
#endif

    std::uint64_t x[32]{};
    x[1] = 41;
    x[2] = 1;
    jit_run_context ctx{x, nullptr, 0x4000, 0, 0, 0};

    emitter e;
    e.prologue(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb));
    e.load_guest(0, 1);
    e.load_guest(1, 2);
    e.add_rr(0, 1);
    e.store_guest(3, 0);
    e.retire();
    e.load_imm(0, 0xfeed);
    e.store_guest(0, 0); // x0 writes are suppressed by the emitter.
    e.retire();
    e.set_va_context(offsetof(jit_run_context, va_page_base));
    e.set_guest_offset(8);
    e.load_current_va(0);
    e.store_guest(4, 0);
    e.retire();
    e.exit_stub(offsetof(jit_run_context, va_page_base),
                offsetof(jit_run_context, guest_pc),
                offsetof(jit_run_context, retired), 12);

    jit_code_allocator allocator;
    auto slot = allocator.allocate(e.size());
    if (!slot.valid()) return 1;
    std::memcpy(slot.rw, e.bytes().data(), e.size());
    allocator.flush(slot, e.size());
    using entry = void(*)(jit_run_context*);
    reinterpret_cast<entry>(slot.rx)(&ctx);

    const bool ok = x[0] == 0 && x[3] == 42 && x[4] == 0x4008 &&
                    ctx.retired == 3 && ctx.guest_pc == 0x400c;
    allocator.release(slot);
    return ok ? 0 : 2;
}
