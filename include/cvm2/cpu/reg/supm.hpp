#pragma once

/// Supm execution-environment configuration state.
/// Address masking is deliberately handled by the memory-access implementation.

#include <cstdint>
#include <type_traits>
#include <utility>

#include "cvm2/isa/isa.hpp"
#include "cvm2/cpu/reg/bank.hpp"

namespace cvm2::detail::reg {

    /// Per-VM PMLEN selection. The execution environment may select only the
    /// supported modes: disabled (0), or seven masked bits on RV64.
    template <unsigned XLEN>
    class upm_state {
        static_assert(XLEN == 32 || XLEN == 64);
    public:
        static constexpr std::uint8_t pmlen_disabled = 0;
        static constexpr std::uint8_t pmlen_7 = 7;

        constexpr bool set_pmlen(unsigned value) noexcept {
            if (value == pmlen_disabled) {
                pmlen_ = pmlen_disabled;
                return true;
            }
            if constexpr (XLEN != 64) {
                // Pointer masking is unavailable in RV32. A rejected WARL
                // selection must leave the previously selected value intact.
                return false;
            } else {
                if (value != pmlen_7)
                    return false;
                pmlen_ = pmlen_7;
                return true;
            }
        }

        [[nodiscard]] constexpr std::uint8_t pmlen() const noexcept {
            return pmlen_;
        }

    private:
        std::uint8_t pmlen_ = pmlen_disabled;
    };

    template <class... Ext>
    struct reg_groups_of<isa::supm, Ext...> {
        static constexpr bool present = true;
        upm_state<::cvm2::detail::xlen_v<Ext...>> upm;
    };

    template <class Regs, class = void>
    struct has_upm_state : std::false_type {};

    template <class Regs>
    struct has_upm_state<Regs, std::void_t<decltype(std::declval<Regs&>().upm)>>
        : std::true_type {};

} // namespace cvm2::detail::reg
