#pragma once

#include <cstdint>

#include "cvm/cpu/isa.hpp"
#include "cvm/port.hpp"

namespace cvm::detail::debug {

    struct no_steps {};

    struct step_stats {
        std::uint64_t attempted = 0;
        std::uint64_t retired   = 0;
        std::uint64_t traps     = 0;
        std::uint64_t waits     = 0;
    };

    template <class Tag, class Value, class... Ext>
    struct slot {
        CVM_NO_UNIQUE_ADDRESS std::conditional_t<::cvm::isa::has<Tag, Ext...>, Value, no_steps>
            value{};
    };

    template <class... Ext>
    struct state {
        slot<::cvm::isa::dbg_steps, step_stats, Ext...> steps;

        static constexpr bool has_steps = ::cvm::isa::has<::cvm::isa::dbg_steps, Ext...>;
    };

} // namespace cvm::detail::debug
