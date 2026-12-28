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
