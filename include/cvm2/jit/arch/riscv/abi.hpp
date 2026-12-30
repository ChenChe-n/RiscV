#pragma once

/// RV64 Linux LP64D host ABI and fixed JIT register assignment.
#include <cstddef>

namespace cvm2::jit::riscv {
    struct abi_traits {
        static constexpr std::size_t stack_alignment = 16;
        static constexpr unsigned context_arg = 10; // a0
        // s2=guest x base, s3=run context, s4=JIT TLB, s5=retired count.
        // t0-t2 (x5-x7) are caller-clobbered translation temporaries.
        static constexpr unsigned guest_x = 18;
        static constexpr unsigned context = 19;
        static constexpr unsigned tlb = 20;
        static constexpr unsigned retired = 21;
        static constexpr unsigned tmp0 = 5;
        static constexpr unsigned tmp1 = 6;
        static constexpr unsigned tmp2 = 7;
    };
} // namespace cvm2::jit::riscv
