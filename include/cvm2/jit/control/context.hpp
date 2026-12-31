#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace cvm2::jit {

    // Stable host/JIT boundary. The backend uses offsetof rather than relying
    // on compiler-generated access sequences or a particular C++ ABI layout.
    struct jit_run_context {
        std::uint64_t* x = nullptr;
        void* tlb = nullptr;
        std::uint64_t va_page_base = 0;
        std::uint64_t guest_pc = 0;
        std::uint64_t retired = 0;
        std::uint64_t exit_reason = 0;
        // JIT load/store fast-path contract (appended; existing offsets unchanged):
        void* tlb_entries = nullptr;        // va_table::entry* contiguous array
        std::uint64_t tlb_count = 0;        // number of entries
        std::uint64_t tlb_version = 0;      // expected global mapping epoch
        std::uint64_t store_pa = 0;         // last inline store physical address
        std::uint64_t store_len = 0;        // last inline store byte count (0 = none)
        std::uint64_t entry_host = 0;       // absolute host address of target instruction body
        // Physical page code-presence bitmap (uint8_t per physical 4K page).
        // The jit_vm run loop guarantees a non-null array covering every guest
        // RAM physical page. The x86 store fast path does not consult the count.
        // 0 on the store's physical page proves no translated block overlaps it.
        const void* page_code_flags = nullptr;   // const std::uint8_t* array
        std::uint64_t page_code_flag_count = 0;  // number of physical page entries
        void* tlb_retry_mem = nullptr;
        std::uint64_t (*tlb_retry_fn)(void*, jit_run_context*, std::uint64_t,
                                      std::uint64_t) noexcept = nullptr;
        // Native link / direct chain fields (appended; prior offsets unchanged):
        std::uint64_t indirect_target_va = 0;    // branch/jal/jalr target VA set by control body
        std::uint64_t link_src_pa = 0;           // source block pa_page recorded on link miss
        std::uint64_t link_block_id = 0;         // source block block_id recorded on link miss
        std::uint64_t link_slot_id = 0;          // native_links index that missed
        std::uint64_t stop_pc = 0xffffffffffffffffull; // run_until stop PC guard (~0 = disabled)
        std::uint64_t jalr_align_mask = 1;               // branch/jal/jalr target align mask (1 with C, 3 without C)
        std::uint64_t tlb_mask = 0;
        // Appended after all established fields. Context identity is independent
        // from tlb_version (the global mapping epoch).
        std::uint64_t context_id = 1;
        // Appended callback bridge for JIT SYSTEM operations. The helper returns
        // 1 on success and 0 on a trap; trap paths have no architectural effects.
        void* system_self = nullptr;
        std::uint64_t (*system_fn)(void*, std::uint32_t, std::uint64_t,
                                   std::uint64_t) noexcept = nullptr;
        std::uint32_t system_raw = 0;
    };
    enum exit_reason : std::uint64_t {
        exit_block_end       = 0,
        exit_tlb_miss        = 1,
        exit_access_boundary = 2,
        exit_store_retired   = 3,
        exit_link_miss       = 4,   // native jump link miss/version/target mismatch (C++ relink/resume)
        exit_chain_budget    = 5,   // native chain budget or stop_pc boundary exit (guest_pc = next target VA)
        exit_system          = 6,   // successful translation-context operation; dispatch next PC
        exit_system_trap     = 7    // SYSTEM helper rejected instruction; deliver from fetched raw
    };
    static_assert(std::is_standard_layout_v<jit_run_context>);
    static_assert(offsetof(jit_run_context, x) == 0);
    static_assert(offsetof(jit_run_context, tlb) == 8);
    static_assert(offsetof(jit_run_context, va_page_base) == 16);
    static_assert(offsetof(jit_run_context, guest_pc) == 24);
    static_assert(offsetof(jit_run_context, retired) == 32);
    static_assert(offsetof(jit_run_context, exit_reason) == 40);
    static_assert(offsetof(jit_run_context, tlb_entries) == 48);
    static_assert(offsetof(jit_run_context, tlb_count) == 56);
    static_assert(offsetof(jit_run_context, tlb_version) == 64);
    static_assert(offsetof(jit_run_context, store_pa) == 72);
    static_assert(offsetof(jit_run_context, store_len) == 80);
    static_assert(offsetof(jit_run_context, entry_host) == 88);
    static_assert(offsetof(jit_run_context, page_code_flags) == 96);
    static_assert(offsetof(jit_run_context, page_code_flag_count) == 104);
    static_assert(offsetof(jit_run_context, tlb_mask) == 176);
    static_assert(offsetof(jit_run_context, context_id) == 184);
    static_assert(offsetof(jit_run_context, system_self) == 192);
    static_assert(offsetof(jit_run_context, system_fn) == 200);
    static_assert(offsetof(jit_run_context, system_raw) == 208);

} // namespace cvm2::jit
