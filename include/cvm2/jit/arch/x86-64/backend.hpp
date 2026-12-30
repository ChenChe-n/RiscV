#pragma once

/// x86-64 宿主后端：公共层只依赖 `emitter_type` 和 `emit_instruction`。

#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/arch/x86-64/translate.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::x86_64 {

    struct backend {
        using emitter_type = x86_64::emitter;
        static constexpr bool supports_native_branches = true;

        static bool emit_instruction(emitter_type& e,
                                     const frontend::riscv::decoded_instruction& in) {
            e.begin_instruction_emission(1024);
            struct finish_emission {
                emitter_type& out;
                ~finish_emission() { out.end_instruction_emission(); }
            } finish{e};
            return translate::emit(e, in);
        }
    };

} // namespace cvm2::jit::x86_64
