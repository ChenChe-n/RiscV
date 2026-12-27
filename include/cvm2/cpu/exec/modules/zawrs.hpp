#pragma once

/// Zawrs: WRS.NTO and WRS.STO may complete immediately when the implementation
/// does not wait for a reservation-set event. They leave the reservation intact.

#include <cstdint>

#include "cvm2/cpu/exec/dispatch.hpp"
#include "cvm2/isa/isa.hpp"

namespace cvm2::detail::exec::zawrs {

    inline constexpr std::uint32_t wrs_nto_encoding = 0x00D00073u;
    inline constexpr std::uint32_t wrs_sto_encoding = 0x01D00073u;

    constexpr bool is_encoding(std::uint32_t raw) noexcept {
        return raw == wrs_nto_encoding || raw == wrs_sto_encoding;
    }

    template <class Regs, class Mem, class Io>
    trap_ptr dispatcher::exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
        // Waiting is optional. Immediate completion preserves the LR/SC reservation.
        if (!is_encoding(raw))
            return make_trap(illegal_instruction{raw});
        c.pc += 4;
        return nullptr;
    }
} // namespace cvm2::detail::exec::zawrs

namespace cvm2::detail::exec {

    inline constexpr auto zawrs_set = bundle<>{};

    template <>
    struct inst_set_of<::cvm2::isa::zawrs> {
        static constexpr auto value = zawrs_set;
    };

} // namespace cvm2::detail::exec
