#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace cvm2::jit {

    inline constexpr unsigned jump_table_bits = 15;
    inline constexpr std::size_t jump_table_size = std::size_t{1} << jump_table_bits;

    struct jump_table_entry {
        std::uint64_t key_va = 0;
        std::uint64_t code_rx_base = 0;
        std::uint64_t link_version = 0;
        std::uint64_t target_host = 0;
    };
    static_assert(sizeof(jump_table_entry) == 32);
    static_assert(offsetof(jump_table_entry, key_va) == 0);
    static_assert(offsetof(jump_table_entry, code_rx_base) == 8);
    static_assert(offsetof(jump_table_entry, link_version) == 16);
    static_assert(offsetof(jump_table_entry, target_host) == 24);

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
        std::uint64_t tlb_version = 0;      // expected memory version (mem().jit_version())
        std::uint64_t store_pa = 0;         // last inline store physical address
        std::uint64_t store_len = 0;        // last inline store byte count (0 = none)
        std::uint64_t entry_host = 0;       // absolute host address of target instruction body
        // Physical page code-presence bitmap (uint8_t per physical 4K page).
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
        jump_table_entry* jump_table = nullptr;
    };
    static_assert(offsetof(jit_run_context, jump_table) ==
                  offsetof(jit_run_context, jalr_align_mask) + 8,
                  "jump_table appended at end");
    enum exit_reason : std::uint64_t {
        exit_block_end       = 0,
        exit_tlb_miss        = 1,
        exit_access_boundary = 2,
        exit_store_retired   = 3,
        exit_link_miss       = 4,   // native jump link miss/version/target mismatch (C++ relink/resume)
        exit_chain_budget    = 5,   // native chain budget or stop_pc boundary exit (guest_pc = next target VA)
        exit_jump_table_miss = 6,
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

} // namespace cvm2::jit
