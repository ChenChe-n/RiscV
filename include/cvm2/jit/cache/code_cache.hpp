#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include "cvm2/jit/cache/allocator.hpp"
#include "cvm2/jit/cache/block.hpp"
#include "cvm2/jit/control/context.hpp"
#include "cvm2/jit/frontend/riscv/decode.hpp"

namespace cvm2::jit {

    template <class Backend>
    class code_cache {
    public:
        using translated = translated_instruction;
        struct block : code_block { jit_code_allocator::slot code{}; };

        /// Physical-page code-presence bytes are indexed by PPN (pa_page >> 12).
        /// The initial allocation covers this many pages (4 GiB of 4K pages, 1 MiB
        /// of bytes); it grows by doubling when a block needs a higher page.
        static constexpr std::size_t default_page_flag_capacity = std::size_t{1} << 20;

        explicit code_cache(jit_code_allocator& alloc) : alloc_(alloc) {
            ensure_page_capacity(default_page_flag_capacity);
        }
        code_cache(const code_cache&) = delete;
        code_cache& operator=(const code_cache&) = delete;
        ~code_cache() {
            for (auto& [_, blocks] : pages_)
                for (auto& b : blocks)
                    alloc_.release(b->code);
        }

        block* find(std::uint64_t pa_page, std::uint16_t guest_off) noexcept {
            auto it = pages_.find(pa_page);
            if (it == pages_.end()) return nullptr;
            for (auto& b : it->second)
                if (b->entry(guest_off) != code_block::no_entry) return b.get();
            return nullptr;
        }

        block* create(std::uint64_t pa_page, std::uint16_t guest_off,
                      const frontend::riscv::decoded_instruction& d,
                      std::size_t va_base_off, std::size_t pc_off, std::size_t retired_off) {
            if (!valid_instruction(guest_off, d)) return nullptr;

            // The page-presence byte must exist before the block becomes visible in
            // pages_. Growing first also keeps a failed create from changing flags.
            const auto ppn = static_cast<std::size_t>(pa_page >> 12);
            ensure_page_capacity(ppn + 1);

            // Layout: [prologue_dispatch][I0]...[Ik][exit_stub]. Every instruction
            // body is emitted exactly once with its own guest offset baked in. The
            // shared prologue_dispatch reads ctx->entry_host and jumps to the body
            // offset selected by the caller, so machine code stays position independent.
            typename Backend::emitter_type e;
            e.set_va_context(va_base_off);
            e.prologue_dispatch(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb),
                                offsetof(jit_run_context, entry_host));
            const auto body0 = e.size();
            e.set_guest_offset(guest_off);
            if (!Backend::emit_instruction(e, d)) return nullptr;
            const auto body_end = e.size();
            e.exit_stub(va_base_off, pc_off, retired_off,
                        std::uint64_t(guest_off) + d.length);

            const auto& bytes = e.bytes();
            auto slot = alloc_.allocate(bytes.size());
            if (!slot.valid()) return nullptr;

            auto owned = std::make_unique<block>();
            owned->pa_page = pa_page;
            owned->instructions.push_back({guest_off, d});
            owned->body_offsets.push_back(body0);
            owned->body_end = body_end;
            owned->trap_offset = body_end;
            owned->next_guest_offset = static_cast<std::uint16_t>(std::uint64_t(guest_off) + d.length);
            std::memcpy(slot.rw, bytes.data(), bytes.size());
            owned->code = slot;
            owned->code_used = bytes.size();
            alloc_.flush(owned->code, owned->code_used);
            auto* result = owned.get();
            try {
                pages_[pa_page].push_back(std::move(owned));
            } catch (...) {
                // Keep the page table and flag array consistent if a container
                // allocation fails: undo a freshly created empty bucket and return
                // the already-allocated code slot (the flag was never set).
                auto it = pages_.find(pa_page);
                if (it != pages_.end() && it->second.empty())
                    pages_.erase(it);
                alloc_.release(slot);
                throw;
            }
            set_page_flag(ppn, 1);
            ++resident_blocks_;
            ++blocks_created_;
            ++instructions_translated_;
            return result;
        }

        bool append(block& b, std::uint16_t guest_off,
                    const frontend::riscv::decoded_instruction& d,
                    std::size_t va_base_off, std::size_t pc_off, std::size_t retired_off) {
            if (b.instructions.empty() || b.body_offsets.size() != b.instructions.size() ||
                !b.code.valid() || !valid_instruction(guest_off, d) ||
                guest_off != b.last_guest_offset() + b.instructions.back().inst.length ||
                b.body_end > b.code_used)
                return false;

            // Emit only the new instruction's body. Old bodies are copied as bytes;
            // Backend::emit_instruction is never called for them again.
            typename Backend::emitter_type ne;
            ne.set_va_context(va_base_off);
            ne.set_guest_offset(guest_off);
            if (!Backend::emit_instruction(ne, d)) return false;

            const auto old_body_end = b.body_end;

            // Reserve metadata first: once the code slot is replaced, committing the
            // remaining fields must not be able to throw.
            b.instructions.reserve(b.instructions.size() + 1);
            b.body_offsets.reserve(b.body_offsets.size() + 1);
            std::vector<std::size_t> new_body_offsets = b.body_offsets;
            new_body_offsets.push_back(old_body_end);

            // Rebuild the image from the old prefix (its old exit stub is dropped),
            // the new body, and one new exit stub. No entry stubs exist.
            typename Backend::emitter_type full;
            full.set_va_context(va_base_off);
            if (old_body_end != 0)
                full.append_bytes(b.code.rw, old_body_end);
            if (ne.size() != 0)
                full.append_bytes(ne.bytes().data(), ne.size());
            const auto new_body_end = full.size();
            full.exit_stub(va_base_off, pc_off, retired_off,
                           std::uint64_t(guest_off) + d.length);
            const auto new_size = full.size();

            if (new_size > b.code.capacity) {
                auto grown = alloc_.relocate(b.code, new_size);
                if (!grown.valid()) return false;
                b.code = grown;
            }
            std::memcpy(b.code.rw, full.bytes().data(), new_size);
            b.code_used = new_size;
            alloc_.flush(b.code, b.code_used);
            b.body_offsets = std::move(new_body_offsets);
            b.body_end = new_body_end;
            b.trap_offset = new_body_end;
            b.next_guest_offset = static_cast<std::uint16_t>(std::uint64_t(guest_off) + d.length);
            b.instructions.push_back({guest_off, d});
            ++instructions_translated_;
            return true;
        }

        /// Invalidate every block whose physical instruction range intersects
        /// [pa, pa + len). Only the pages_ buckets for the physical pages touched
        /// by the write are visited, so the cost is O(number of pages intersected
        /// + number of blocks on those pages); no other page is scanned.
        /// Returns true iff at least one block was removed. A zero-length write is
        /// a no-op and returns false. Ranges clipping past the top of the address
        /// space are clamped without wrapping.
        bool invalidate_write(std::uint64_t pa, std::uint64_t len) {
            if (len == 0) return false;
            const auto last_byte =
                (len - 1 > u64_max - pa) ? u64_max : pa + (len - 1);
            const auto end = last_byte == u64_max ? u64_max : last_byte + 1;
            const auto first_ppn = pa >> 12;
            const auto last_ppn = last_byte >> 12;

            bool removed_any = false;
            for (auto ppn = first_ppn;; ++ppn) {
                // Bucket key is the 4K-aligned physical page base. ppn <=
                // (UINT64_MAX >> 12), so ppn << 12 never wraps.
                auto it = pages_.find(ppn << 12);
                if (it != pages_.end()) {
                    auto& blocks = it->second;
                    for (auto b = blocks.begin(); b != blocks.end();) {
                        const auto& blk = **b;
                        if (blk.instructions.empty()) { ++b; continue; }
                        const std::uint64_t first =
                            blk.pa_page + blk.first_guest_offset();
                        const std::uint64_t last =
                            blk.pa_page + blk.last_guest_offset() +
                            blk.instructions.back().inst.length;
                        if (pa < last && first < end) {
                            alloc_.release(blk.code);
                            b = blocks.erase(b);
                            --resident_blocks_;
                            removed_any = true;
                        } else {
                            ++b;
                        }
                    }
                    if (blocks.empty()) {
                        // Clear the presence byte before the page entry disappears
                        // so a store fast path observing 0 cannot race with a
                        // still-registered block on this page.
                        if (ppn < page_flag_count_)
                            set_page_flag(static_cast<std::size_t>(ppn), 0);
                        pages_.erase(it);
                    }
                }
                if (ppn == last_ppn) break;
            }
            return removed_any;
        }

        /// Total number of blocks currently held in pages_ (O(1)).
        std::size_t resident_blocks() const noexcept { return resident_blocks_; }

        /// Read-only byte array indexed by physical page number (PPN): 1 iff the
        /// page currently holds at least one block, 0 otherwise. C++ updates use
        /// std::atomic_ref with relaxed ordering; generated code may issue a plain
        /// byte load on the same thread. Never null after construction. The pointer
        /// is invalidated only by growth of the array (see ensure_page_capacity),
        /// so publish it into jit_run_context only after reserving the full guest
        /// RAM page count during setup. Later code-cache growth beyond that reserve
        /// stays correct for C++ callers.
        const std::uint8_t* page_code_flags() const noexcept { return page_flags_.get(); }

        /// Number of physical page entries currently addressable through
        /// page_code_flags() (always a power of two, >= requested sizes).
        std::size_t page_code_flag_count() const noexcept { return page_flag_count_; }

        /// Reserve page-presence bytes for physical page numbers [0, num_pages),
        /// doubling the current capacity as needed and preserving existing flags.
        /// New entries start at 0. This may reallocate page_code_flags(); it is not
        /// thread-safe against concurrent cache use, so callers that hand the pointer
        /// to generated code should call it once during setup with at least
        /// (guest RAM size >> 12) + 1 pages before publishing the pointer.
        void ensure_page_capacity(std::size_t num_pages) {
            if (num_pages <= page_flag_count_) return;
            std::size_t next = page_flag_count_ != 0 ? page_flag_count_ : 1;
            while (next < num_pages) {
                if (next > (std::numeric_limits<std::size_t>::max)() / 2) {
                    next = num_pages;
                    break;
                }
                next <<= 1;
            }
            auto grown = std::make_unique<std::uint8_t[]>(next);
            if (page_flag_count_ != 0)
                std::memcpy(grown.get(), page_flags_.get(), page_flag_count_);
            page_flags_ = std::move(grown);
            page_flag_count_ = next;
        }

        std::uint64_t blocks_created() const noexcept { return blocks_created_; }
        std::uint64_t instructions_translated() const noexcept { return instructions_translated_; }

    private:
        static constexpr std::uint64_t u64_max =
            (std::numeric_limits<std::uint64_t>::max)();
        static_assert(std::atomic_ref<std::uint8_t>::is_always_lock_free,
                      "page code flags require lock-free byte atomics");

        void set_page_flag(std::size_t ppn, std::uint8_t value) noexcept {
            std::atomic_ref<std::uint8_t>(page_flags_[ppn])
                .store(value, std::memory_order_relaxed);
        }

        jit_code_allocator& alloc_;
        std::unordered_map<std::uint64_t,std::vector<std::unique_ptr<block>>> pages_;
        std::unique_ptr<std::uint8_t[]> page_flags_;
        std::size_t page_flag_count_ = 0;
        std::uint64_t blocks_created_=0, instructions_translated_=0;
        std::size_t resident_blocks_ = 0;

        static bool valid_instruction(std::uint16_t off,
                                      const frontend::riscv::decoded_instruction& d) noexcept {
            return (d.length == 2 || d.length == 4) && off < 4096 &&
                   std::size_t(off) + d.length <= 4096;
        }
    };

} // namespace cvm2::jit
