#pragma once

/// M / Zbb 纯计算指令：调用 control/math_helpers.hpp 里的 C++ helper 完成运算。
/// helper 不接触客户机内存、PC、CSR 或特权级，也不会失败，因此返回后直接
/// 留在当前块内继续执行，不需要任何出口分支（计划 3C）。

#include <cstdint>

#include "cvm2/jit/arch/x86-64/abi.hpp"
#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/control/math_helpers.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::x86_64::translate {

    /// 发射一条 M / Zbb helper 调用。调用约定是
    /// `uint64_t fn(uint64_t a, uint64_t b) noexcept`：a = x[rs1]，
    /// b = x[rs2]（RORI 为立即数，单目 helper 传 0）。入口处 RSP 恒为
    /// 8 mod 16，prologue 保存四个寄存器不改变这个偏移，所以每次调用前
    /// 按 abi_traits::call_stack_reservation 预留对齐填充与 Win64 home 区。
    inline bool math_ext(emitter& e, const frontend::riscv::decoded_instruction& in) {
        using frontend::riscv::guest_op;
        if (!frontend::riscv::is_math_helper(in.op))
            return false;

        const auto address = math_helpers::address_of(in.op);
        if (address == 0)
            return false; // 分类与地址表不一致时宁可不发射，留在解释器

        // C 函数入参寄存器：arg0 与 prologue 接收 run context 的寄存器相同。
        constexpr unsigned arg0 = abi_traits::context_arg;
        constexpr unsigned arg1 = native_abi == abi::windows ? 2u : 6u;
        static_assert(arg0 != arg1, "the two helper arguments need distinct registers");
        // RAX 不在任何一家的入参寄存器里，用来装载 helper 地址。
        static_assert(arg0 != 0 && arg1 != 0, "RAX must stay free for the helper address");

        e.load_guest(arg0, in.rs1);
        switch (in.op) {
        case guest_op::rori:
            e.load_imm(arg1, static_cast<std::uint64_t>(in.imm));
            break;
        case guest_op::clz:
        case guest_op::ctz:
        case guest_op::cpop:
        case guest_op::sext_b:
        case guest_op::sext_h:
        case guest_op::zext_h:
        case guest_op::rev8:
        case guest_op::orc_b:
            // 单目 helper 忽略第二个参数，传 0 省掉一次客户机寄存器装载。
            e.load_imm(arg1, 0);
            break;
        default:
            e.load_guest(arg1, in.rs2);
            break;
        }

        constexpr int reservation = static_cast<int>(abi_traits::call_stack_reservation);
        e.preserve_cached_for_call();
        e.adjust_stack(-reservation);
        e.load_imm(0, static_cast<std::uint64_t>(address));
        e.call_reg(0);
        e.adjust_stack(reservation);
        e.restore_cached_after_call();

        e.store_guest(in.rd, 0);
        e.retire();
        return true;
    }

} // namespace cvm2::jit::x86_64::translate
