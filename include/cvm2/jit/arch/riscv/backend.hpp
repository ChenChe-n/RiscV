#pragma once

#include "cvm2/jit/arch/riscv/emitter.hpp"
#include "cvm2/jit/arch/riscv/translate.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::riscv {
    struct backend {
        using emitter_type = emitter;
        static bool emit_instruction(emitter_type& e, const frontend::riscv::decoded_instruction& in) {
            return translate::emit(e, in);
        }
    };
} // namespace cvm2::jit::riscv
