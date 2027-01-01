#pragma once

/// Native JIT-to-JIT branch/block link layout and shared interface contract.
/// Frozen by lead (2026-12-29 user directive). Parallel agents MUST NOT rename
/// or change these constants/fields without lead coordination.
///
/// Self-contained control instruction body:
///   A control terminator body (branch/jal/jalr) emitted by Backend::emit_instruction
///   is a 100% SELF-CONTAINED byte unit (like load_store.hpp's inline exits): every
///   local jump/branch placeholder is patched to targets INSIDE this instruction's
///   own emitted byte range before emit_instruction returns. NO jumps reference
///   outside the instruction body — therefore code_cache::append can copy old body
///   bytes verbatim and emit ONLY the new instruction in a fresh emitter `ne`
///   without fixing any old instruction's branches.
///   Control body emits `retire()` exactly once on each normal retirement path
///   (taken or not-taken branch), so JIT-retired R15 includes the branch itself.
///
/// Native-capable block image layout (only when backend_supports_native_branches):
///   offset 0  : uint64 link_version  (8 bytes; live version read by native links)
///   offset 8  : 8 bytes zero padding (never executed; C++ enters at block.dispatch_off = 16)
///   offset 16 : prologue_dispatch ... (prologue zeroes R15 once at initial C++ entry)
///   [I0]...[Ik] bodies — last body is control terminator (branch/jal/jalr)
///   [exit_stub] (restores 4 saved regs and ret — native chain jumps use JMP never
///               CALL, so chain shares the single prologue frame and returns to C++ once).
///   Non-native blocks keep old layout (dispatch_off == 0, empty native_links).

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace cvm2::jit {

    inline constexpr std::size_t block_header_bytes = 16;
    inline constexpr std::size_t block_version_header_off = 0;
    /// Embedded per-site JALR target cache record:
    /// {target VA, target RX base, block link_version, target host,
    ///  stable context ID, global mapping epoch}.
    inline constexpr std::size_t native_link_cache_entry_bytes = 48;
    /// Maximum guest instructions retired inside one native machine-code chain
    /// before returning to generic environment (block/chain boundary IRQ sample,
    /// stop_pc/max_steps checks, host polling). R15 accumulates across linked blocks.
    inline constexpr std::uint64_t chain_budget_instructions = 512;

    /// Byte offsets (block-image-relative) of patchable fields of ONE native link slot.
    /// Each field is an 8-byte little-endian imm64 field of a fixed-length `movabs`
    /// instruction inside a fixed-length self-contained link sequence.
    struct native_link_site {
        std::size_t seq_off = 0;                 // link sequence start offset in block image (diagnostic)
        std::size_t patch_target_va_off = 0;     // 8B imm64: expected runtime target VA (compared vs ctx.indirect_target_va)
        std::size_t patch_target_base_off = 0;   // 8B imm64: target block code.rx base (0 = unlinked; loaded for version read)
        std::size_t patch_version_off = 0;       // 8B imm64: expected target 64-bit link_version
        std::size_t patch_target_host_off = 0;   // 8B imm64: target body host entry pointer (code.rx + body_offsets[j])
        std::size_t patch_context_id_off = 0;    // 8B imm64: expected stable context ID
        std::size_t patch_mapping_epoch_off = 0; // 8B imm64: expected global mapping epoch
        std::size_t cache_table_off = 0;          // embedded jalr secondary-target cache table (0 if unused)
        std::uint32_t cache_entries = 0;          // 48B records: VA, base, block version, host, context, epoch
    };

    /// Host-only translation identity for a live primary or secondary target.
    /// Kept beside native_link_site so the frozen generated link layout stays 48B.
    struct native_link_target_scope {
        static constexpr std::size_t not_indexed = (std::numeric_limits<std::size_t>::max)();
        std::uint64_t va = 0;
        std::uint16_t asid = 0;
        std::uint8_t leaf_shift = 0;
        bool global = false;
        bool translated = false;
        bool known = false;
        std::size_t leaf_index_pos = not_indexed;
        std::size_t asid_index_pos = not_indexed;
        std::size_t global_index_pos = not_indexed;
        std::size_t unknown_index_pos = not_indexed;
    };

    /// Primary followed by the up to three embedded JALR history records.
    inline constexpr std::size_t native_link_target_slots = 4;
    using native_link_scope_history =
        std::array<native_link_target_scope, native_link_target_slots>;

    /// Runtime context field byte offsets used by backend native-link code.
    struct native_link_ctx_offsets {
        std::size_t va_page_base = 0;
        std::size_t guest_pc = 0;
        std::size_t retired = 0;
        std::size_t exit_reason = 0;
        std::size_t indirect_target_va = 0;
        std::size_t link_src_pa = 0;
        std::size_t link_block_id = 0;
        std::size_t link_slot_id = 0;
        std::size_t stop_pc = 0;
        std::size_t jalr_align_mask = 0;
        std::size_t tlb_version = 0;              // current global mapping epoch
        std::size_t context_id = 0;               // current stable address-space identity
    };

    inline native_link_site shift_native_link_site(native_link_site s, std::size_t delta) noexcept {
        s.seq_off += delta;
        s.patch_target_va_off += delta;
        s.patch_target_base_off += delta;
        s.patch_version_off += delta;
        s.patch_target_host_off += delta;
        s.patch_context_id_off += delta;
        s.patch_mapping_epoch_off += delta;
        if (s.cache_entries != 0)
            s.cache_table_off += delta;
        return s;
    }

    inline void write_u64_le(std::byte* dst, std::uint64_t v) noexcept {
        std::memcpy(dst, &v, sizeof(v));
    }

    template <class Backend>
    constexpr bool backend_supports_native_branches() noexcept {
        if constexpr (requires { Backend::supports_native_branches; }) {
            return static_cast<bool>(Backend::supports_native_branches);
        } else {
            return false;
        }
    }

    // Emitter native-link interface (code_cache guards with `if constexpr (requires ...)`):
    //   void set_native_link_ctx(native_link_ctx_offsets c);  // set once before emitting instructions
    //   void set_native_link_src(std::uint64_t pa_page, std::uint64_t block_id);
    //       // set current instruction's owning pa_page/block_id before emit_instruction so cold failure
    //       // stubs can record them into ctx.link_src_pa / ctx.link_block_id (or set block_id via setter)
    //   std::vector<native_link_site> take_native_links();    // returns & clears native link sites recorded
    //       // for the most recently emitted control instruction; offsets are relative to this emitter
    //       // buffer's start (code_cache shifts by the instruction's body block offset before storing).
    //
    // code_cache<Backend>::relink_native_link exact contract for jit_vm:
    //   bool relink_native_link(std::uint64_t src_pa_page, std::uint64_t src_block_id,
    //                           std::uint64_t slot_id, std::uint64_t target_va,
    //                           std::uint64_t target_pa_page, std::uint64_t context_id,
    //                           std::uint64_t mapping_epoch);
    //   // Both snapshots qualify the VA resolution; neither is folded into the other.
    // Also code_cache must expose block's dispatch offset via block.dispatch_off.
}
