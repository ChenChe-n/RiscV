#pragma once

/// x86-64 指令分派：按客户机指令族路由到 translate/*.hpp。
/// 每个族一个文件，便于并行编写和独立测试。

#include "cvm2/jit/arch/x86-64/translate/alu.hpp"
#include "cvm2/jit/arch/x86-64/translate/control.hpp"
#include "cvm2/jit/arch/x86-64/translate/fence.hpp"
#include "cvm2/jit/arch/x86-64/translate/load_store.hpp"
#include "cvm2/jit/arch/x86-64/translate/math_ext.hpp"
#include "cvm2/jit/arch/x86-64/translate/shift.hpp"
#include "cvm2/jit/arch/x86-64/translate/system.hpp"
#include "cvm2/jit/arch/x86-64/translate/upper.hpp"
#include "cvm2/jit/arch/x86-64/translate/word.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::x86_64::translate {

    inline bool emit(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        if (in.op == guest_op::fence_barrier)
            return fence_mem(e, in);
        if (in.op == guest_op::satp_write || in.op == guest_op::sfence_vma)
            return system(e, in);
        if (in.op == guest_op::branch || in.op == guest_op::jal || in.op == guest_op::jalr)
            return control(e, in);
        if (frontend::riscv::is_word(in.op))
            return word(e, in);
        if (frontend::riscv::is_alu(in.op))
            return alu(e, in);
        if (frontend::riscv::is_shift(in.op))
            return shift(e, in);
        if (frontend::riscv::is_upper(in.op))
            return upper(e, in);
        if (frontend::riscv::is_math_helper(in.op))
            return math_ext(e, in);
        if (in.op == guest_op::load || in.op == guest_op::store)
            return load_store(e, in);
        return false;
    }

} // namespace cvm2::jit::x86_64::translate
