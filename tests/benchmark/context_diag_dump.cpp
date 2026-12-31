#include <cstdint>
#include <iostream>

#include "cvm2/debug/stats.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "cvm2/jit/jit_vm.hpp"

using context_diag_vm = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend,
    cvm2::isa::rv64i, cvm2::isa::m, cvm2::isa::a, cvm2::isa::c,
    cvm2::isa::zicsr, cvm2::isa::sv39, cvm2::isa::mode_s,
    cvm2::isa::mode_u, cvm2::isa::dbg_context_diag>;

int main() {
    context_diag_vm vm(0x20000);
    auto& mem = vm.mem();
    if (mem.store_phys<std::uint32_t>(0, 0x00100093u) != nullptr ||
        mem.store_phys<std::uint32_t>(4, 0x00000073u) != nullptr)
        return 1;

    vm.regs().pc = 0;
    (void)vm.jit_step();
    vm.regs().pc = 4;
    (void)vm.jit_step();

    // A workload runner can call this same formatter after each sampling
    // interval; consecutive CTXDIAG lines are cumulative snapshots to diff.
    cvm2::detail::debug::write_context_diag(std::cout, vm.debug());
    return 0;
}
