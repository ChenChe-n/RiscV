#pragma once

/// Zimop：32 个 MOP.R.N 与 8 个 MOP.RR.N 编码。
/// 目前它们均读作将 rd 清零的提示指令；未启用时编码保持非法。

#include <cstdint>

#include "cvm2/cpu/exec/dispatch.hpp"

namespace cvm2::detail::exec::zimop {

    constexpr std::uint32_t mop_r_match(std::uint32_t n) noexcept {
        return 0x81C04073u | ((n & 0x03u) << 20) | ((n & 0x0Cu) << 24) |
               ((n & 0x10u) << 26);
    }

    constexpr std::uint32_t mop_rr_match(std::uint32_t n) noexcept {
        return 0x82004073u | ((n & 0x03u) << 26) | ((n & 0x04u) << 28);
    }

    constexpr bool is_encoding(std::uint32_t inst) noexcept {
        // 选择编号的位在掩码中忽略：R 形有 5 位，RR 形有 3 位，
        // 所有取值组合都有效，因此每种格式只需一次掩码比较。
        return (inst & 0xB3C0707Fu) == 0x81C04073u ||
               (inst & 0xB200707Fu) == 0x82004073u;
    }

    template <class Regs, class Mem, class Io>
    trap_ptr dispatcher::exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
        const std::uint8_t rd = static_cast<std::uint8_t>((raw >> 7) & 0x1Fu);
        c.x.st(rd, 0);
        c.pc += 4;
        return nullptr;
    }

} // namespace cvm2::detail::exec::zimop
