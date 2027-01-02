#pragma once

#include "cvm2/jit/arch/riscv/translate/alu.hpp"
#include "cvm2/jit/arch/riscv/translate/shift.hpp"
#include "cvm2/jit/arch/riscv/translate/upper.hpp"
#include "cvm2/jit/arch/riscv/translate/load_store.hpp"
#include "cvm2/jit/arch/riscv/translate/word.hpp"
#include "cvm2/jit/arch/riscv/translate/math_ext.hpp"
#include "cvm2/jit/arch/riscv/translate/system.hpp"

namespace cvm2::jit::riscv::translate {
    inline bool emit(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::is_alu;
        using frontend::riscv::is_shift;
        using frontend::riscv::is_upper;
        if (in.op == frontend::riscv::guest_op::satp_write ||
            in.op == frontend::riscv::guest_op::sfence_vma)
            return system(e, in);
        // Plan 3C helper ops (M / Zbb) are disjoint from the base integer
        // families; helper calls continue in-block after returning.
        if (frontend::riscv::is_math_helper(in.op)) return math_ext(e, in);
        if (frontend::riscv::is_word(in.op)) return word(e, in);
        if (is_alu(in.op)) return alu(e, in);
        if (is_shift(in.op)) return shift(e, in);
        if (is_upper(in.op)) return upper(e, in);
        if (in.op == frontend::riscv::guest_op::load ||
            in.op == frontend::riscv::guest_op::store)
            return load_store(e, in);
        return false;
    }
} // namespace cvm2::jit::riscv::translate
