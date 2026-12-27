#pragma once

/// Zihintntl：四种 NTL 提示以 ADD x0,x0,x2..x5 编码；启用 C 时还包含
/// 对应的 C.ADD x0,x2..x5。它们不改变架构状态，只推进指令指针。

#include <cstdint>

#include "cvm2/cpu/exec/dispatch.hpp"

namespace cvm2::detail::exec::zihintntl {

    constexpr bool is_encoding(std::uint32_t inst) noexcept {
        return inst == 0x00200033u || inst == 0x00300033u ||
               inst == 0x00400033u || inst == 0x00500033u;
    }

    constexpr bool is_compressed_encoding(std::uint32_t inst) noexcept {
        return inst == 0x900Au || inst == 0x900Eu ||
               inst == 0x9012u || inst == 0x9016u;
    }

    template <class Regs, class Mem, class Io>
    trap_ptr dispatcher::exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
        c.pc += is_compressed_encoding(raw) ? 2u : 4u;
        return nullptr;
    }

} // namespace cvm2::detail::exec::zihintntl
