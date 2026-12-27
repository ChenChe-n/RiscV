#pragma once

/// Zicbop: PREFETCH.R/W/I encodings are architectural no-effect hints here.
/// They advance PC without reading memory or changing register state.

#include <cstdint>

#include "cvm2/cpu/exec/dispatch.hpp"

namespace cvm2::detail::exec::zicbop {

    inline constexpr std::uint32_t opcode = 0x13u; // OP-IMM
    inline constexpr std::uint32_t funct3 = 0x6u;  // ORI

    enum class kind : std::uint8_t { instruction = 0, read = 1, write = 3 };

    constexpr std::uint32_t encode(kind type, std::uint32_t rs1 = 0,
                                   std::uint32_t offset_hi = 0) noexcept {
        return ((offset_hi & 0x7Fu) << 25) |
               ((static_cast<std::uint32_t>(type) & 0x1Fu) << 20) |
               ((rs1 & 0x1Fu) << 15) | (funct3 << 12) | opcode;
    }

    constexpr bool is_encoding(std::uint32_t raw) noexcept {
        const std::uint32_t op = raw & 0x7Fu;
        const std::uint32_t rd_or_offset_lo = (raw >> 7) & 0x1Fu;
        const std::uint32_t f3 = (raw >> 12) & 0x7u;
        const std::uint32_t prefetch_kind = (raw >> 20) & 0x1Fu;
        return op == opcode && f3 == funct3 && rd_or_offset_lo == 0 &&
               (prefetch_kind == 0 || prefetch_kind == 1 || prefetch_kind == 3);
    }

    template <class Regs, class Mem, class Io>
    trap_ptr dispatcher::exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
        if (!is_encoding(raw))
            return make_trap(illegal_instruction{raw});
        c.pc += 4;
        return nullptr;
    }

} // namespace cvm2::detail::exec::zicbop
