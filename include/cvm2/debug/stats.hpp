#pragma once

#include <cstdint>
#include <array>
#include <vector>

#include "cvm2/isa/isa.hpp"
#include "cvm2/core/port.hpp"

namespace cvm2::detail::debug {

    struct step_stats {
        std::uint64_t attempted = 0;
        std::uint64_t retired   = 0;
        std::uint64_t traps     = 0;
        std::uint64_t waits     = 0;
    };

    struct no_debug_state {
        static constexpr bool has_translate = false;
        static constexpr bool has_memory = false;
        static constexpr bool has_protection = false;
        static constexpr bool has_interrupt = false;
        static constexpr bool has_trap = false;
        static constexpr bool has_decode = false;
    };

    struct no_debug_pointer {};

    struct translate_stats {
        std::uint64_t tlb_hits   = 0;
        std::uint64_t tlb_misses = 0;
        std::uint64_t fast_hits  = 0;
        std::uint64_t page_walks = 0;
        std::uint64_t pte_reads  = 0;
    };

    struct memory_stats {
        std::uint64_t fetches      = 0;
        std::uint64_t loads        = 0;
        std::uint64_t stores       = 0;
        std::uint64_t fetch_bytes  = 0;
        std::uint64_t load_bytes   = 0;
        std::uint64_t store_bytes  = 0;
    };

    struct protection_stats {
        std::uint64_t checks      = 0;
        std::uint64_t code_checks = 0;
        std::uint64_t data_checks = 0;
        std::uint64_t failures    = 0;
    };

    struct interrupt_stats {
        std::uint64_t samples       = 0;
        std::uint64_t line_changes  = 0;
        std::uint64_t pending       = 0;
        std::uint64_t delivered     = 0;
    };

    struct trap_stats {
        std::uint64_t fetch_faults  = 0;
        std::uint64_t execute_faults = 0;
        std::uint64_t delivered     = 0;
    };

    struct decode_stats {
        static constexpr std::size_t key_count = 1u << 17;
        std::vector<std::uint64_t> standard = std::vector<std::uint64_t>(key_count);
        std::array<std::uint64_t, 32> compressed{};
        std::uint64_t standard_total = 0;
        std::uint64_t compressed_total = 0;
    };

    template <class Tag, class Value, bool Enabled>
    struct slot_impl {};

    template <class Tag, class Value>
    struct slot_impl<Tag, Value, true> {
        Value value{};
    };

    template <class Tag, class Value, class... Ext>
    struct slot : slot_impl<Tag, Value, ::cvm2::isa::has<Tag, Ext...>> {};

    template <class... Ext>
    struct state {
        CVM_NO_UNIQUE_ADDRESS slot<::cvm2::isa::dbg_steps, step_stats, Ext...> steps;
        CVM_NO_UNIQUE_ADDRESS slot<::cvm2::isa::dbg_translate, translate_stats, Ext...>
            translate;
        CVM_NO_UNIQUE_ADDRESS slot<::cvm2::isa::dbg_memory, memory_stats, Ext...> memory;
        CVM_NO_UNIQUE_ADDRESS slot<::cvm2::isa::dbg_protection, protection_stats, Ext...>
            protection;
        CVM_NO_UNIQUE_ADDRESS slot<::cvm2::isa::dbg_interrupt, interrupt_stats, Ext...>
            interrupt;
        CVM_NO_UNIQUE_ADDRESS slot<::cvm2::isa::dbg_trap, trap_stats, Ext...> trap;
        CVM_NO_UNIQUE_ADDRESS slot<::cvm2::isa::dbg_decode, decode_stats, Ext...> decode;

        static constexpr bool has_steps = ::cvm2::isa::has<::cvm2::isa::dbg_steps, Ext...>;
        static constexpr bool has_translate =
            ::cvm2::isa::has<::cvm2::isa::dbg_translate, Ext...>;
        static constexpr bool has_memory = ::cvm2::isa::has<::cvm2::isa::dbg_memory, Ext...>;
        static constexpr bool has_protection =
            ::cvm2::isa::has<::cvm2::isa::dbg_protection, Ext...>;
        static constexpr bool has_interrupt = ::cvm2::isa::has<::cvm2::isa::dbg_interrupt, Ext...>;
        static constexpr bool has_trap = ::cvm2::isa::has<::cvm2::isa::dbg_trap, Ext...>;
        static constexpr bool has_decode = ::cvm2::isa::has<::cvm2::isa::dbg_decode, Ext...>;
    };

} // namespace cvm2::detail::debug
