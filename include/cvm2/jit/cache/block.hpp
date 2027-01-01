#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

#include "cvm2/jit/control/link_layout.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit {

    struct translated_instruction {
        std::uint16_t guest_offset = 0;
        frontend::riscv::decoded_instruction inst{};
    };

    struct code_block {
        std::uint64_t pa_page = 0;
        std::uint64_t block_id = 0; // unique while alive; 0 once retired/invalidated
        std::vector<translated_instruction> instructions;
        // Host offset of each instruction's body in the block image. The layout is
        // [prologue_dispatch][I0]...[Ik][exit_stub]; body_offsets stays aligned
        // with instructions so appends and exits never re-emit old bodies.
        // instructions is strictly ascending by guest_offset, so entry() resolves
        // a guest offset directly in this vector instead of a per-block table.
        std::vector<std::size_t> body_offsets;
        // guest instruction byte offset -> byte offset in the host code slot
        static constexpr std::size_t no_entry = std::numeric_limits<std::size_t>::max();
        std::size_t code_used = 0;
        // Offset of the end of the last instruction body / start of the current
        // block-level exit stub.
        std::size_t body_end = 0;
        // Compatibility mirrors: trap_offset == body_end; next_guest_offset is the
        // guest offset immediately after the last translated instruction.
        std::size_t trap_offset = 0;
        std::uint16_t next_guest_offset = 0;
        // Mirrors of instructions.back().guest_offset / .inst.length kept in the
        // block header so the block-entry fast path does not chase into the
        // translated_instruction vector just to read the block's tail. Updated
        // by code_cache::create and append whenever the instruction list grows.
        std::uint16_t tail_guest_offset = 0;
        std::uint8_t tail_length = 0;
        // Native-link fields (non-native blocks keep dispatch_off = 0, link_version = 0, empty native_links):
        std::size_t dispatch_off = 0;         // byte offset of prologue_dispatch (16 when 16B link header present)
        std::uint64_t link_version = 0;       // monotonic 64-bit block version (header word at block base + 0)
        std::vector<native_link_site> native_links;
        // Host-only target scopes: primary plus the site's 1-3 JALR history entries.
        // Kept index-aligned with native_links; never embedded in generated code.
        std::vector<native_link_scope_history> native_link_scopes;

        std::uint16_t first_guest_offset() const noexcept {
            return instructions.empty() ? 0 : instructions.front().guest_offset;
        }
        std::uint16_t last_guest_offset() const noexcept {
            return instructions.empty() ? 0 : instructions.back().guest_offset;
        }
        std::size_t entry(std::uint16_t off) const noexcept {
            const auto count = instructions.size();
            if (count == 0 || body_offsets.size() != count) return no_entry;
            if (count <= 16) {
                for (std::size_t i = 0; i < count; ++i)
                    if (instructions[i].guest_offset == off) return body_offsets[i];
                return no_entry;
            }
            const auto it = std::lower_bound(
                instructions.begin(), instructions.end(), off,
                [](const translated_instruction& t, std::uint16_t value) noexcept {
                    return t.guest_offset < value;
                });
            if (it == instructions.end() || it->guest_offset != off) return no_entry;
            return body_offsets[static_cast<std::size_t>(it - instructions.begin())];
        }
    };

} // namespace cvm2::jit
