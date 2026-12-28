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

        /// One physical-page bucket. Every block on the page shares this
        /// bucket's generation word; `find_fast` slots keep a pointer to it.
        /// Buckets are heap-allocated through `pages_` and an emptied bucket is
        /// kept in place (with no blocks and page flag 0) rather than destroyed:
        /// a direct-mapped slot may still reference `gen`, and keeping the word
        /// alive makes the generation check fail safely forever without any
        /// lookup in `pages_` on the fast path.
        struct page_bucket {
            std::vector<std::unique_ptr<block>> blocks;
            std::uint64_t gen = 1;
        };

        /// Authoritative O(1) open-addressing index from exact physical
        /// instruction address (key = pa + 1, 0 reserved for empty) to the
        /// owning block and its body offset. Linear probing with low load
        /// factor and backward-shift deletion: no tombstones, no block-list
        /// scans and no per-block binary searches on lookup.
        struct idx_entry {
            std::uint64_t key = 0;   // pa + 1; 0 means empty slot
            block* b = nullptr;
            std::uint64_t id = 0;    // block_id cached at insert (b lifetime guarded by graveyard)
            std::uint32_t host_off = 0;
            std::uint32_t pad = 0;
        };
        static constexpr std::size_t idx_init_bits = 18; // 262,144 slots (~6 MiB, low load)
        /// Physical-page code-presence bytes are indexed by PPN (pa_page >> 12).
        /// The initial allocation covers this many pages (4 GiB of 4K pages, 1 MiB
        /// of bytes); it grows by doubling when a block needs a higher page.
        static constexpr std::size_t default_page_flag_capacity = std::size_t{1} << 20;

        explicit code_cache(jit_code_allocator& alloc)
            : alloc_(alloc), idx_slots_(std::size_t{1} << idx_init_bits) {
            graveyard_.reserve(1024);
            ensure_page_capacity(default_page_flag_capacity);
        }
        code_cache(const code_cache&) = delete;
        code_cache& operator=(const code_cache&) = delete;
        ~code_cache() {
            for (auto& [_, bucket] : pages_)
                for (auto& b : bucket->blocks)
                    alloc_.release(b->code);
        }

        block* find(std::uint64_t pa_page, std::uint16_t guest_off) noexcept {
            std::size_t off = 0;
            return find_fast(pa_page, guest_off, off);
        }

        block* find_fast(std::uint64_t pa_page, std::uint16_t guest_off,
                         std::size_t& host_off) noexcept {
            const std::uint64_t key = (pa_page | guest_off) + 1; // nonzero
            std::size_t i = idx_hash(key) & (idx_slots_.size() - 1);
            while (true) {
                const auto& s = idx_slots_[i];
                if (s.key == key) {
                    if (s.b == nullptr || s.b->block_id != s.id || s.id == 0)
                        return nullptr; // stale owner slot: treat as miss
                    host_off = s.host_off;
                    return s.b;
                }
                if (s.key == 0)
                    return nullptr;
                i = (i + 1) & (idx_slots_.size() - 1);
            }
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
            owned->block_id = next_block_id_++;
            if (next_block_id_ == 0) next_block_id_ = 1;
            owned->instructions.push_back({guest_off, d});
            owned->body_offsets.push_back(body0);
            owned->body_end = body_end;
            owned->trap_offset = body_end;
            owned->next_guest_offset = static_cast<std::uint16_t>(std::uint64_t(guest_off) + d.length);
            owned->tail_guest_offset = guest_off;
            owned->tail_length = d.length;
            std::memcpy(slot.rw, bytes.data(), bytes.size());
            owned->code = slot;
            owned->code_used = bytes.size();
            alloc_.flush(owned->code, owned->code_used);
            auto* result = owned.get();
            bool fresh = false;
            try {
                auto it = pages_.find(pa_page);
                page_bucket* bucket = nullptr;
                if (it == pages_.end()) {
                    auto created = std::make_unique<page_bucket>();
                    bucket = created.get();
                    pages_.emplace(pa_page, std::move(created));
                    fresh = true;
                } else {
                    bucket = it->second.get();
                }
                bucket->blocks.push_back(std::move(owned));
                // A new block changes the set of valid entries on this page:
                // bump the generation so every cached slot for the page is
                // re-resolved against the authoritative bucket.
                bump_generation(*bucket);
            } catch (...) {
                // Keep the page table and flag array consistent if a container
                // allocation fails: undo a freshly created empty bucket and return
                // the already-allocated code slot (the flag was never set). A
                // pre-existing (retired) bucket is never destroyed here because a
                // stale fast slot may still point at its generation word.
                auto it = pages_.find(pa_page);
                if (fresh && it != pages_.end() && it->second->blocks.empty())
                    pages_.erase(it);
                alloc_.release(slot);
                throw;
            }
            set_page_flag(ppn, 1);
            ++resident_blocks_;
            ++blocks_created_;
            ++instructions_translated_;
            index_upsert(pa_page + static_cast<std::uint64_t>(guest_off), result, body0);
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
            b.tail_guest_offset = guest_off;
            b.tail_length = d.length;
            b.instructions.push_back({guest_off, d});
            index_upsert(b.pa_page + static_cast<std::uint64_t>(guest_off), &b, old_body_end);
            ++instructions_translated_;
            // The code slot may have been relocated or the block's entry set
            // extended. Bump the page generation so cached direct-mapped slots
            // are re-resolved on their next use (the body offsets themselves are
            // unchanged by append, but this also covers the relocation).
            if (auto it = pages_.find(b.pa_page); it != pages_.end() && it->second)
                bump_generation(*it->second);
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
                    auto& bucket = *it->second;
                    // Invalidate every direct-mapped lookup slot for this page
                    // before any block is erased.
                    bump_generation(bucket);
                    auto& blocks = bucket.blocks;
                    for (auto b = blocks.begin(); b != blocks.end();) {
                        auto& blk = **b;
                        if (blk.instructions.empty()) { ++b; continue; }
                        const std::uint64_t first =
                            blk.pa_page + blk.first_guest_offset();
                        const std::uint64_t last =
                            blk.pa_page + blk.last_guest_offset() +
                            blk.instructions.back().inst.length;
                        if (pa < last && first < end) {
                            blk.block_id = 0;
                            index_erase_block(blk);
                            alloc_.release(blk.code);
                            auto ptr = std::move(*b);
                            ptr->code = {};
                            try {
                                graveyard_.push_back(std::move(ptr));
                            } catch (...) {
                                // ptr destroyed safely here; all fast slots hold
                                // block_id 0 mismatch check or stale pointer? If ptr
                                // were destroyed here a slot would dangle -> leak ptr
                                // instead (bounded tiny OOM fallback) to stay safe.
                                if (ptr) (void)ptr.release();
                            }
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
                        // Keep the empty bucket (and its generation word) alive:
                        // stale fast slots still point at `gen` and must keep
                        // failing the generation check. `find`/`find_fast` on an
                        // empty bucket simply miss. The bucket is reused by the
                        // next `create` on this page.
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

        static void bump_generation(page_bucket& bucket) noexcept {
            ++bucket.gen;
            if (bucket.gen == 0) bucket.gen = 1;
        }

        static std::size_t idx_hash(std::uint64_t key) noexcept {
            return static_cast<std::size_t>(
                (key * 0x9E3779B97F4A7C15ull) >> (64 - 32));
        }

        void index_upsert(std::uint64_t pa, block* b, std::size_t off) {
            // Keep load factor <= ~0.5; grow before insert if needed.
            if ((idx_used_ + 1) * 2 >= idx_slots_.size())
                index_grow(idx_slots_.size() * 2);
            const std::size_t mask = idx_slots_.size() - 1;
            std::size_t i = idx_hash(pa + 1) & mask;
            while (true) {
                auto& s = idx_slots_[i];
                if (s.key == pa + 1) {
                    s.b = b;
                    s.id = b->block_id;
                    s.host_off = static_cast<std::uint32_t>(off);
                    return;
                }
                if (s.key == 0) {
                    s = {pa + 1, b, b->block_id, static_cast<std::uint32_t>(off), 0};
                    ++idx_used_;
                    return;
                }
                i = (i + 1) & mask;
            }
        }

        void index_insert_raw(std::uint64_t key, block* b, std::uint64_t id,
                              std::uint32_t host_off) noexcept {
            const std::size_t mask = idx_slots_.size() - 1;
            std::size_t i = idx_hash(key) & mask;
            while (true) {
                auto& s = idx_slots_[i];
                if (s.key == 0 || s.key == key) {
                    if (s.key == 0) ++idx_used_;
                    s = {key, b, id, host_off, 0};
                    return;
                }
                i = (i + 1) & mask;
            }
        }

        void index_erase_key(std::uint64_t pa, block* owner) noexcept {
            const std::uint64_t key = pa + 1;
            const std::size_t mask = idx_slots_.size() - 1;
            std::size_t i = idx_hash(key) & mask;
            while (true) {
                auto& s = idx_slots_[i];
                if (s.key == 0)
                    return;
                if (s.key == key && s.b == owner)
                    break;
                i = (i + 1) & mask;
            }
            // Remove slot i, then pull the following cluster entries back into
            // the hole using standard linear-probing cluster reinsertion.
            idx_slots_[i] = idx_entry{};
            --idx_used_;
            std::size_t j = (i + 1) & mask;
            while (idx_slots_[j].key != 0) {
                const auto saved = idx_slots_[j];
                idx_slots_[j] = idx_entry{};
                --idx_used_;
                index_insert_raw(saved.key, saved.b, saved.id, saved.host_off);
                j = (j + 1) & mask;
            }
        }

        void index_erase_block(const block& b) noexcept {
            for (const auto& ins : b.instructions)
                index_erase_key(b.pa_page + static_cast<std::uint64_t>(ins.guest_offset), const_cast<block*>(&b));
        }

        void index_grow(std::size_t new_cap) {
            auto old = std::move(idx_slots_);
            idx_slots_.assign(new_cap, idx_entry{});
            idx_used_ = 0;
            for (const auto& s : old)
                if (s.key != 0)
                    index_upsert(s.key - 1, s.b, s.host_off);
        }

        jit_code_allocator& alloc_;
        std::vector<idx_entry> idx_slots_;
        std::size_t idx_used_ = 0;
        std::vector<std::unique_ptr<block>> graveyard_;
        std::uint64_t next_block_id_ = 1;
        std::unordered_map<std::uint64_t,std::unique_ptr<page_bucket>> pages_;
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
