#pragma once

/// Zicbom/Zicboz cache-block operations. The VM has no modeled data cache,
/// so management operations validate translation/protection and then complete
/// as no-ops; CBO.ZERO writes the selected physical 64-byte block.

#include <cstdint>

#include "cvm2/cpu/exec/dispatch.hpp"

namespace cvm2::detail::exec::cmo {

    inline constexpr std::uint32_t cbo_inval = 0x0000200Fu;
    inline constexpr std::uint32_t cbo_clean = 0x0010200Fu;
    inline constexpr std::uint32_t cbo_flush = 0x0020200Fu;
    inline constexpr std::uint32_t cbo_zero  = 0x0040200Fu;
    inline constexpr std::uint32_t rs1_mask = 0x000F8000u;
    inline constexpr std::uint32_t fixed_mask = ~rs1_mask;

    enum class operation : std::uint8_t { inval, clean, flush, zero };

    constexpr bool is_encoding(std::uint32_t raw) noexcept {
        const std::uint32_t fixed = raw & fixed_mask;
        return fixed == cbo_inval || fixed == cbo_clean || fixed == cbo_flush || fixed == cbo_zero;
    }

    template <bool HasZicbom, bool HasZicboz>
    constexpr bool enabled(std::uint32_t raw) noexcept {
        if (!is_encoding(raw))
            return false;
        const std::uint32_t fixed = raw & fixed_mask;
        if (fixed == cbo_zero)
            return HasZicboz;
        return HasZicbom;
    }

    template <bool HasZicbom, bool HasZicboz, class Regs, class Mem, class Io>
    trap_ptr dispatcher::exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
        if (!enabled<HasZicbom, HasZicboz>(raw))
            return make_trap(illegal_instruction{raw});

        const std::uint32_t fixed = raw & fixed_mask;
        const std::uint64_t va = address_of(c, static_cast<std::uint8_t>((raw >> 15) & 0x1Fu), 0);
        if (fixed == cbo_zero) {
            if constexpr (requires(Regs& r) { r.csr.cbo_can_zero(); }) {
                if (!c.csr.cbo_can_zero())
                    return make_trap(illegal_instruction{raw});
            }
            if (auto err = mem.cmo_zero(va))
                return err;
        } else if (fixed == cbo_clean || fixed == cbo_flush) {
            if constexpr (requires(Regs& r) { r.csr.cbo_can_clean_flush(); }) {
                if (!c.csr.cbo_can_clean_flush())
                    return make_trap(illegal_instruction{raw});
            }
            if (auto p = mem.cmo_phys_of(va); p.err)
                return std::move(p.err);
        } else {
            if constexpr (requires(Regs& r) { r.csr.cbo_inval_permission(); }) {
                using action = typename std::remove_reference_t<decltype(c.csr)>::cbo_inval_action;
                if (c.csr.cbo_inval_permission() == action::illegal)
                    return make_trap(illegal_instruction{raw});
            }
            if (auto p = mem.cmo_phys_of(va); p.err)
                return std::move(p.err);
        }
        c.pc += 4;
        return nullptr;
    }

} // namespace cvm2::detail::exec::cmo
