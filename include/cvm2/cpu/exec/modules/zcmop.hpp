#pragma once

/// Zcmop：在 C 的保留编码中定义八条 C.MOP.N 提示指令。
/// 未启用时这些编码仍是保留指令；启用后作为无架构副作用的提示执行。

#include <cstdint>

#include "cvm2/cpu/exec/dispatch.hpp"

namespace cvm2::detail::exec::zcmop {

    constexpr bool is_encoding(std::uint32_t inst) noexcept {
        // inst[15:11]=01100，inst[7]=1，inst[6:0] 其余固定为 0000001；
        // inst[10:8] 编码 N=1,3,...,15。
        return (inst & 0xF8FFu) == 0x6081u;
    }

    template <class Regs, class Mem, class Io>
    trap_ptr dispatcher::exec(Regs& c, Mem&, Io&, std::uint32_t) {
        c.pc += 2;
        return nullptr;
    }

} // namespace cvm2::detail::exec::zcmop
