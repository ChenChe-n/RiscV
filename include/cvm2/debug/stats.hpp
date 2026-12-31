#pragma once

#include <cstdint>
#include <array>
#include <ostream>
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

    struct context_diag_stats {
        // Valid executed SFENCE.VMA instructions after legality checks. The
        // all_* fields count x0 source-register encodings, regardless of value.
        std::uint64_t sfence_vma = 0;
        std::uint64_t sfence_all_va = 0;
        std::uint64_t sfence_all_asid = 0;
        std::uint64_t satp_changes = 0;
        // Calls to the global translation-version bump facade: global x0,x0
        // SFENCE, observer callback failure/table overflow fallback, and any
        // direct host bump_version() call. An empty observer list is success.
        std::uint64_t translation_version_bump_sfence = 0;
        // Legal non-global SFENCE invalidation requests, including observer fallback.
        std::uint64_t sfence_scoped_invalidations = 0;
        // Scoped requests for which an observer callback failed (including
        // observer-table overflow) and therefore conservatively bumped globally.
        std::uint64_t sfence_observer_fallbacks = 0;
        // Scoped requests that failed closed because a cached original leaf
        // size was missing or inconsistent, and therefore bumped globally.
        std::uint64_t sfence_leaf_metadata_fallbacks = 0;
        // Scoped SFENCE observer callbacks completed by this JIT instance.
        std::uint64_t sfence_observer_callbacks = 0;
        // Mapping invalidations through map_borrowed/unmap/write_mapping.
        // Counts include failed operations because invalidation occurs first.
        std::uint64_t version_bump_mapping = 0;
        std::uint64_t translation_version_bump_satp = 0;
        // Distinct mapping_epoch transitions observed by jit_version().
        std::uint64_t mapping_epoch_changes = 0;
        // PMP generation changes noticed during mapping_epoch selection.
        std::uint64_t pmp_generation_changes = 0;
        std::uint64_t registry_active_hits = 0;
        std::uint64_t registry_key_hits = 0;
        std::uint64_t registry_misses = 0;
        std::uint64_t registry_evictions = 0;
        // Monotonic context IDs issued for new exact SATP/ASID/permission keys.
        std::uint64_t context_ids_issued = 0;
        std::uint64_t va_tlb_misses = 0;
        // translate() entries, including addresses rejected before PTE reads.
        std::uint64_t va_page_walks = 0;
        std::uint64_t jit_va_table_misses = 0;
        // PC-slot probes without a current positive or negative entry.
        std::uint64_t pc_slot_misses = 0;
        std::uint64_t code_cache_hits = 0;
        std::uint64_t code_cache_creates = 0;
        // A create after any earlier create observed a different jit_version.
        std::uint64_t code_cache_creations_after_version_change = 0;
        // Entries into the native-link resolver, including early-return cases.
        std::uint64_t native_link_resolver_entries = 0;
        std::uint64_t native_link_relinks = 0;
        std::uint64_t native_link_relink_failures = 0;
        // Interpreter fallback fetches for opcode 0x73, including illegal/trapping encodings.
        std::uint64_t system_csr_fallbacks = 0;
    };

    /// Print one opt-in `CTXDIAG key=value ...` line from a debug state.
    /// The empty-extension branch is compile-time discarded and has no output.
    template <class DebugState>
    void write_context_diag(std::ostream& out, const DebugState& debug) {
        if constexpr (DebugState::has_context_diag) {
            const auto& s = debug.context_diag.value;
            out << "CTXDIAG"
                << " sfence_vma=" << s.sfence_vma
                << " sfence_all_va=" << s.sfence_all_va
                << " sfence_all_asid=" << s.sfence_all_asid
                << " satp_changes=" << s.satp_changes
                << " translation_version_bump_sfence=" << s.translation_version_bump_sfence
                << " sfence_scoped_invalidations=" << s.sfence_scoped_invalidations
                << " sfence_observer_fallbacks=" << s.sfence_observer_fallbacks
                << " sfence_leaf_metadata_fallbacks=" << s.sfence_leaf_metadata_fallbacks
                << " sfence_observer_callbacks=" << s.sfence_observer_callbacks
                << " version_bump_mapping=" << s.version_bump_mapping
                << " translation_version_bump_satp=" << s.translation_version_bump_satp
                << " mapping_epoch_changes=" << s.mapping_epoch_changes
                << " pmp_generation_changes=" << s.pmp_generation_changes
                << " registry_active_hits=" << s.registry_active_hits
                << " registry_key_hits=" << s.registry_key_hits
                << " registry_misses=" << s.registry_misses
                << " registry_evictions=" << s.registry_evictions
                << " context_ids_issued=" << s.context_ids_issued
                << " va_tlb_misses=" << s.va_tlb_misses
                << " va_page_walks=" << s.va_page_walks
                << " jit_va_table_misses=" << s.jit_va_table_misses
                << " pc_slot_misses=" << s.pc_slot_misses
                << " code_cache_hits=" << s.code_cache_hits
                << " code_cache_creates=" << s.code_cache_creates
                << " code_cache_creations_after_version_change="
                << s.code_cache_creations_after_version_change
                << " native_link_resolver_entries=" << s.native_link_resolver_entries
                << " native_link_relinks=" << s.native_link_relinks
                << " native_link_relink_failures=" << s.native_link_relink_failures
                << " system_csr_fallbacks=" << s.system_csr_fallbacks << '\n';
        }
    }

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
        CVM_NO_UNIQUE_ADDRESS slot<::cvm2::isa::dbg_context_diag, context_diag_stats, Ext...>
            context_diag;

        static constexpr bool has_steps = ::cvm2::isa::has<::cvm2::isa::dbg_steps, Ext...>;
        static constexpr bool has_translate =
            ::cvm2::isa::has<::cvm2::isa::dbg_translate, Ext...>;
        static constexpr bool has_memory = ::cvm2::isa::has<::cvm2::isa::dbg_memory, Ext...>;
        static constexpr bool has_protection =
            ::cvm2::isa::has<::cvm2::isa::dbg_protection, Ext...>;
        static constexpr bool has_interrupt = ::cvm2::isa::has<::cvm2::isa::dbg_interrupt, Ext...>;
        static constexpr bool has_trap = ::cvm2::isa::has<::cvm2::isa::dbg_trap, Ext...>;
        static constexpr bool has_decode = ::cvm2::isa::has<::cvm2::isa::dbg_decode, Ext...>;
        static constexpr bool has_context_diag =
            ::cvm2::isa::has<::cvm2::isa::dbg_context_diag, Ext...>;
    };

} // namespace cvm2::detail::debug
