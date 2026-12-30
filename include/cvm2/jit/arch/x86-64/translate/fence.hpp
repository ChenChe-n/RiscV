#pragma once

#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::x86_64::translate {

    inline bool fence_mem(emitter& e, const frontend::riscv::decoded_instruction& in) {
        if (in.op != frontend::riscv::guest_op::fence_barrier || in.length != 4)
            return false;
        // x86-64 TSO plus atomic_thread_fence(acq_rel) is a compiler-only barrier;
        // shared memory needs no instruction-cache flush because store hooks invalidate JIT code.
        e.retire();
        return true;
    }

} // namespace cvm2::jit::x86_64::translate
