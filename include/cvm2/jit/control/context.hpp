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
        std::uint64_t tlb_version = 0;      // expected memory version (mem().jit_version())
        std::uint64_t store_pa = 0;         // last inline store physical address
        std::uint64_t store_len = 0;        // last inline store byte count (0 = none)
        std::uint64_t entry_host = 0;       // absolute host address of target instruction body
        // Physical page code-presence bitmap (uint8_t per physical 4K page).
        // 0 on the store's physical page proves no translated block overlaps it.
        const void* page_code_flags = nullptr;   // const std::uint8_t* array
        std::uint64_t page_code_flag_count = 0;  // number of physical page entries
    };
    enum exit_reason : std::uint64_t {
        exit_block_end       = 0,
        exit_tlb_miss        = 1,
        exit_access_boundary = 2,
        exit_store_retired   = 3,
    };
    static_assert(std::is_standard_layout_v<jit_run_context>);
    static_assert(offsetof(jit_run_context, x) == 0);

} // namespace cvm2::jit
