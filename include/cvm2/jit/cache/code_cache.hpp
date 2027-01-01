#pragma once

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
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
        static constexpr bool native_capable = backend_supports_native_branches<Backend>();
        static constexpr bool emitter_has_native_links = requires(
            typename Backend::emitter_type& e, const native_link_ctx_offsets& c,
            std::uint64_t pa, std::uint64_t id) {
                e.set_native_link_ctx(c);
                e.set_native_link_src(pa, id);
                e.take_native_links();
            };
        static constexpr bool native_layout = native_capable && emitter_has_native_links;
        static constexpr bool can_reuse_emitter = requires(typename Backend::emitter_type& e) {
            e.clear();
            e.reserve(std::size_t{1});
        };

        /// One physical-page bucket. Keep empty buckets in `pages_` so the
        /// physical-page generation state survives invalidation and recreation.
        struct page_bucket {
            std::vector<std::unique_ptr<block>> blocks;
            std::uint64_t gen = 1;
        };

        struct native_link_record_ref {
            block* owner = nullptr;
            std::size_t site = 0;
            std::size_t record = 0;
        };
        struct native_link_dirty_range {
            block* owner = nullptr;
            std::size_t first = 0;
            std::size_t last = 0;
        };
        struct native_link_leaf_key {
            std::uint64_t base = 0;
            std::uint8_t shift = 0;
            bool operator==(const native_link_leaf_key&) const noexcept = default;
        };
        struct native_link_leaf_hash {
            std::size_t operator()(const native_link_leaf_key& key) const noexcept {
                const auto mixed = key.base ^ (key.base >> 29) ^
                    (std::uint64_t(key.shift) * 0x9E3779B97F4A7C15ull);
                return static_cast<std::size_t>(mixed ^ (mixed >> 32));
            }
        };

        /// Authoritative O(1) open-addressing index from exact physical
        /// instruction address (key = pa + 1, 0 reserved for empty) to the
        /// owning block and its body offset. Linear probing with low load
        /// factor and backward-shift deletion: no tombstones, no block-list
        /// scans and no per-block binary searches on lookup.
        struct idx_entry {
            std::uint64_t key = 0;   // pa + 1; 0 means empty slot
            block* b = nullptr;
            std::uint64_t id = 0;    // block_id cached at insert; entry erased before owner destruction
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
            ensure_page_capacity(default_page_flag_capacity);
        }
        code_cache(const code_cache&) = delete;
        code_cache& operator=(const code_cache&) = delete;
        ~code_cache() {
            for (auto& [_, bucket] : pages_)
                for (auto& b : bucket->blocks)
                    alloc_.release(b->code);
        }

        /// Returned block pointers are borrowed from this cache and remain valid
        /// only until the next cache mutation. Cache mutation and lookup must be
        /// serialized by the owner; this type is not thread-safe.
        block* find(std::uint64_t pa_page, std::uint16_t guest_off) noexcept {
            std::size_t off = 0;
            return find_fast(pa_page, guest_off, off);
        }

        /// `host_off` is copied out, but the returned raw pointer is borrowed and
        /// expires on the next cache mutation. Callers must not retain it across
        /// mutation or use this cache concurrently with mutation.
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

        /// The returned pointer is cache-owned and expires on the next mutation.
        block* create(std::uint64_t pa_page, std::uint16_t guest_off,
                      const frontend::riscv::decoded_instruction& d,
                      std::size_t va_base_off, std::size_t pc_off, std::size_t retired_off) {
            if (!valid_instruction(guest_off, d)) return nullptr;

            // The page-presence byte must exist before the block becomes visible in
            // pages_. Growing first also keeps a failed create from changing flags.
            const auto ppn = static_cast<std::size_t>(pa_page >> 12);
            ensure_page_capacity(ppn + 1);

            const auto new_block_id = next_block_id_++;
            if (next_block_id_ == 0) next_block_id_ = 1;
            const auto new_link_version = native_layout ? alloc_link_version() : 0;

            // Layout: [optional native header][prologue_dispatch][I0]...[Ik][exit_stub]. Every instruction
            // body is emitted exactly once with its own guest offset baked in. The
            // shared prologue_dispatch reads ctx->entry_host and jumps to the body
            // offset selected by the caller, so machine code stays position independent.
            const auto build_block = [&](auto& e) -> block* {
                if constexpr (requires { e.clear(); }) e.clear();
                if constexpr (requires { e.reserve(std::size_t{}); }) e.reserve(4096);
                e.set_va_context(va_base_off);
                if constexpr (native_layout) {
                    const std::uint64_t hdr[2]{new_link_version, 0};
                    e.append_bytes(hdr, sizeof(hdr));
                    e.set_native_link_ctx(make_native_link_ctx_offsets());
                }
                e.prologue_dispatch(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb),
                                    offsetof(jit_run_context, entry_host));
                const auto body0 = e.size();
                e.set_guest_offset(guest_off);
                if constexpr (native_layout)
                    e.set_native_link_src(pa_page, new_block_id);
                if (!Backend::emit_instruction(e, d)) return nullptr;
                const auto body_end = e.size();
                e.exit_stub(va_base_off, pc_off, retired_off,
                            std::uint64_t(guest_off) + d.length);

                const auto& bytes = e.bytes();
            auto slot = alloc_.allocate(bytes.size());
            if (!slot.valid()) return nullptr;

            auto owned = std::make_unique<block>();
            owned->pa_page = pa_page;
            owned->block_id = new_block_id;
            if constexpr (native_layout) {
                owned->dispatch_off = block_header_bytes;
                owned->link_version = new_link_version;
                owned->native_links = e.take_native_links();
                owned->native_link_scopes.resize(owned->native_links.size());
            }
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
            if constexpr (native_layout) {
                if (!zero_native_link_slots(slot.rw, owned->code_used, owned->native_links)) {
                    alloc_.release(slot);
                    return nullptr;
                }
                write_u64_le(slot.rw + block_version_header_off, owned->link_version);
            }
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
            };
            if constexpr (can_reuse_emitter) {
                return build_block(scratch_);
            } else {
                typename Backend::emitter_type e;
                return build_block(e);
            }
        }

        /// Translate and publish a straight-line run prefix with one emitter.
        /// If the backend declines a later frontend-approved instruction, the
        /// already emitted prefix ends here and that instruction falls back on
        /// its next guest entry.
        block* create_run(std::uint64_t pa_page, const translated* run, std::size_t count,
                          std::size_t va_base_off, std::size_t pc_off,
                          std::size_t retired_off) {
            if (run == nullptr || count == 0) return nullptr;
            for (std::size_t i = 0; i < count; ++i) {
                if (!valid_instruction(run[i].guest_offset, run[i].inst)) return nullptr;
                if (i && run[i].guest_offset !=
                    run[i - 1].guest_offset + run[i - 1].inst.length) return nullptr;
            }
            const auto ppn = static_cast<std::size_t>(pa_page >> 12);
            ensure_page_capacity(ppn + 1);
            const auto new_block_id = next_block_id_++;
            if (next_block_id_ == 0) next_block_id_ = 1;
            const auto new_link_version = native_layout ? alloc_link_version() : 0;
            const auto build = [&](auto& e) -> block* {
                if constexpr (requires { e.clear(); }) e.clear();
                if constexpr (requires { e.reserve(std::size_t{}); }) e.reserve(16384);
                e.set_va_context(va_base_off);
                if constexpr (native_layout) {
                    const std::uint64_t hdr[2]{new_link_version, 0};
                    e.append_bytes(hdr, sizeof(hdr));
                    e.set_native_link_ctx(make_native_link_ctx_offsets());
                }
                e.prologue_dispatch(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb),
                                    offsetof(jit_run_context, entry_host));
                std::vector<std::size_t> body_offsets;
                body_offsets.reserve(count);
                std::size_t accepted_count = 0;
                for (std::size_t i = 0; i < count; ++i) {
                    const auto body_off = e.size();
                    e.set_guest_offset(run[i].guest_offset);
                    if constexpr (native_layout) e.set_native_link_src(pa_page, new_block_id);
                    if (!Backend::emit_instruction(e, run[i].inst)) {
                        // Some frontend-approved operations are unsupported by
                        // this backend. Close the accepted prefix so only that
                        // instruction falls back on the next guest entry.
                        if (e.size() != body_off || accepted_count == 0) return nullptr;
                        break;
                    }
                    body_offsets.push_back(body_off);
                    ++accepted_count;
                }
                if (accepted_count == 0) return nullptr;
                const auto body_end = e.size();
                const auto& tail = run[accepted_count - 1];
                const auto next = std::size_t(tail.guest_offset) + tail.inst.length;
                e.exit_stub(va_base_off, pc_off, retired_off, next);
                const auto& bytes = e.bytes();
                auto slot = alloc_.allocate(bytes.size());
                if (!slot.valid()) return nullptr;
                auto owned = std::make_unique<block>();
                owned->pa_page = pa_page;
                owned->block_id = new_block_id;
                owned->instructions.assign(run, run + accepted_count);
                owned->body_offsets = std::move(body_offsets);
                owned->body_end = body_end;
                owned->trap_offset = body_end;
                owned->next_guest_offset = static_cast<std::uint16_t>(next);
                owned->tail_guest_offset = tail.guest_offset;
                owned->tail_length = tail.inst.length;
                if constexpr (native_layout) {
                    owned->dispatch_off = block_header_bytes;
                    owned->link_version = new_link_version;
                    owned->native_links = e.take_native_links();
                    owned->native_link_scopes.resize(owned->native_links.size());
                }
                owned->code = slot;
                owned->code_used = bytes.size();
                std::memcpy(slot.rw, bytes.data(), bytes.size());
                if constexpr (native_layout) {
                    if (!zero_native_link_slots(slot.rw, bytes.size(), owned->native_links)) {
                        alloc_.release(slot);
                        return nullptr;
                    }
                    write_u64_le(slot.rw + block_version_header_off, new_link_version);
                }
                alloc_.flush(slot, bytes.size());
                auto* result = owned.get();
                auto it = pages_.find(pa_page);
                page_bucket* bucket = nullptr;
                if (it == pages_.end()) {
                    auto created = std::make_unique<page_bucket>();
                    bucket = created.get();
                    pages_.emplace(pa_page, std::move(created));
                } else bucket = it->second.get();
                bucket->blocks.push_back(std::move(owned));
                bump_generation(*bucket);
                set_page_flag(ppn, 1);
                ++resident_blocks_;
                ++blocks_created_;
                instructions_translated_ += accepted_count;
                for (std::size_t i = 0; i < accepted_count; ++i)
                    index_upsert(pa_page + run[i].guest_offset, result, result->body_offsets[i]);
                return result;
            };
            if constexpr (can_reuse_emitter) return build(scratch_);
            else { typename Backend::emitter_type e; return build(e); }
        }

        bool append(block& b, std::uint16_t guest_off,
                    const frontend::riscv::decoded_instruction& d,
                    std::size_t va_base_off, std::size_t pc_off, std::size_t retired_off) {
            if (b.instructions.empty() || b.body_offsets.size() != b.instructions.size() ||
                !b.code.valid() || !valid_instruction(guest_off, d) ||
                is_control_terminator_op(b.instructions.back().inst.op) ||
                guest_off != b.last_guest_offset() + b.instructions.back().inst.length ||
                b.body_end > b.code_used)
                return false;

            // Emit only the new instruction's body. The existing body prefix is
            // left in place; Backend::emit_instruction is never called for it again.
            const auto append_with = [&](auto& ne, auto& stub) {
            if constexpr (requires { ne.clear(); }) ne.clear();
            if constexpr (requires { ne.reserve(std::size_t{}); }) ne.reserve(2048);
            ne.set_va_context(va_base_off);
            ne.set_guest_offset(guest_off);
            if constexpr (native_layout) {
                ne.set_native_link_ctx(make_native_link_ctx_offsets());
                ne.set_native_link_src(b.pa_page, b.block_id);
            }
            if (!Backend::emit_instruction(ne, d)) return false;

            const auto old_body_end = b.body_end;
            std::vector<native_link_site> new_native_links;
            std::vector<native_link_scope_history> new_native_link_scopes;
            std::vector<native_link_site> emitted_sites;
            if constexpr (native_layout) {
                emitted_sites = ne.take_native_links();
                new_native_links = b.native_links;
                new_native_links.reserve(new_native_links.size() + emitted_sites.size());
                for (auto site : emitted_sites)
                    new_native_links.push_back(shift_native_link_site(site, old_body_end));
                new_native_link_scopes = b.native_link_scopes;
                new_native_link_scopes.resize(new_native_links.size());
            }

            // Reserve metadata first: once the code slot is replaced, committing the
            // remaining fields must not be able to throw.
            b.instructions.reserve(b.instructions.size() + 1);
            b.body_offsets.reserve(b.body_offsets.size() + 1);
            std::vector<std::size_t> new_body_offsets = b.body_offsets;
            new_body_offsets.push_back(old_body_end);

            // Build only the replacement exit stub. The old body prefix remains
            // in place when the block's slot has enough capacity.
            if constexpr (requires { stub.clear(); }) stub.clear();
            if constexpr (requires { stub.reserve(std::size_t{}); }) stub.reserve(512);
            stub.set_va_context(va_base_off);
            const auto instr_len = ne.size();
            const auto new_body_end = old_body_end + instr_len;
            stub.exit_stub(va_base_off, pc_off, retired_off,
                           std::uint64_t(guest_off) + d.length);
            const auto stub_len = stub.size();
            const auto new_size = new_body_end + stub_len;
            std::uint64_t new_version = b.link_version;
            if constexpr (native_layout) new_version = alloc_link_version();

            if (new_size > b.code.capacity) {
                if constexpr (native_layout) {
                    write_u64_le(b.code.rw + block_version_header_off, 0);
                    alloc_.flush(b.code, block_header_bytes);
                }
                auto grown = alloc_.relocate(b.code, new_size);
                if (!grown.valid()) {
                    if constexpr (native_layout)
                        write_u64_le(b.code.rw + block_version_header_off, b.link_version);
                    return false;
                }
                b.code = grown;
            }
            if (instr_len != 0)
                std::memcpy(b.code.rw + old_body_end, ne.bytes().data(), instr_len);
            if (stub_len != 0)
                std::memcpy(b.code.rw + new_body_end, stub.bytes().data(), stub_len);
            b.code_used = new_size;
            if constexpr (native_layout) {
                std::vector<native_link_site> shifted_new;
                shifted_new.reserve(emitted_sites.size());
                for (auto site : emitted_sites)
                    shifted_new.push_back(shift_native_link_site(site, old_body_end));
                if (!zero_native_link_slots(b.code.rw, b.code_used, shifted_new))
                    return false;
                b.link_version = new_version;
                write_u64_le(b.code.rw + block_version_header_off, b.link_version);
                write_u64_le(b.code.rw + block_version_header_off + sizeof(std::uint64_t), 0);
                b.native_links = std::move(new_native_links);
                b.native_link_scopes = std::move(new_native_link_scopes);
            }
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
            };
            if constexpr (can_reuse_emitter) {
                return append_with(scratch_, stub_scratch_);
            } else {
                typename Backend::emitter_type ne;
                typename Backend::emitter_type stub;
                return append_with(ne, stub);
            }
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
                            if constexpr (native_layout) {
                                unregister_native_link_block(blk);
                                blk.link_version = 0;
                                if (blk.dispatch_off == block_header_bytes && blk.code.valid()) {
                                    write_u64_le(blk.code.rw + block_version_header_off, 0);
                                    alloc_.flush(blk.code, block_header_bytes);
                                }
                            }
                            blk.block_id = 0;
                            index_erase_block(blk);
                            alloc_.release(blk.code);
                            blk.code = {};
                            // index_erase_block removed every idx_slots_ entry
                            // that could name blk. The cache is owner-serialized,
                            // find_fast callers may not retain borrowed pointers
                            // across invalidation, and PC/native-link caches retain
                            // only code addresses or IDs. Destroy metadata now so
                            // rewrite churn is bounded by currently resident blocks.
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
                        // Keep the empty bucket (and its generation word) alive;
                        // the bucket is reused by the next create on this page.
                    }
                }
                if (ppn == last_ppn) break;
            }
            return removed_any;
        }

        /// Conservative all-link fallback used when link sidecars or generated
        /// site bounds are malformed. Normal scoped SFENCE uses the selective path.
        void invalidate_native_links() noexcept {
            if constexpr (native_layout) {
                for (auto& [pa, bucket] : pages_) {
                    (void)pa;
                    for (auto& owned : bucket->blocks) {
                        auto& blk = *owned;
                        ++blk.link_version;
                        if (blk.link_version == 0)
                            ++blk.link_version;
                        if (blk.code.valid()) {
                            write_u64_le(blk.code.rw + block_version_header_off,
                                         blk.link_version);
                            alloc_.flush(blk.code, block_header_bytes);
                        }
                    }
                }
            }
        }

        /// Invalidate only live link records affected by a scoped SFENCE.VMA.
        /// Missing sidecars fail closed per record; malformed block metadata falls
        /// back to the established all-link version bump.
        void invalidate_native_links_scoped(std::optional<std::uint64_t> va,
                                            std::optional<std::uint16_t> asid,
                                            bool include_global,
                                            std::uint64_t current_epoch) noexcept {
            if constexpr (native_layout) {
                native_link_candidates_.clear();
                native_link_dirty_ranges_.clear();
                struct scratch_clear_guard {
                    std::vector<native_link_record_ref>& candidates;
                    std::vector<native_link_dirty_range>& dirty;
                    ~scratch_clear_guard() { candidates.clear(); dirty.clear(); }
                } guard{native_link_candidates_, native_link_dirty_ranges_};
                if (!native_link_index_valid_ || (!va && !asid)) {
                    invalidate_native_links();
                    return;
                }
                auto& candidates = native_link_candidates_;
                auto& dirty_ranges = native_link_dirty_ranges_;
                try {
                    candidates.insert(candidates.end(), unknown_link_records_.begin(),
                                      unknown_link_records_.end());
                    if (candidates.size() > native_link_unknown_limit) {
                        native_link_index_valid_ = false;
                        invalidate_native_links();
                        return;
                    }
                    if (va) {
                        constexpr std::uint8_t shifts[] = {12, 21, 22, 30};
                        for (const auto shift : shifts) {
                            const auto mask = (std::uint64_t{1} << shift) - 1;
                            const native_link_leaf_key key{*va & ~mask, shift};
                            const auto it = native_link_leaf_index_.find(key);
                            if (it != native_link_leaf_index_.end())
                                candidates.insert(candidates.end(), it->second.begin(),
                                                  it->second.end());
                        }
                    } else if (asid) {
                        const auto it = native_link_asid_index_.find(*asid);
                        if (it != native_link_asid_index_.end())
                            candidates.insert(candidates.end(), it->second.begin(),
                                              it->second.end());
                        if (include_global)
                            candidates.insert(candidates.end(), native_link_global_records_.begin(),
                                              native_link_global_records_.end());
                    }
                    for (const auto& ref : candidates) {
                        if (!ref.owner || !ref.owner->code.valid() ||
                            ref.site >= ref.owner->native_links.size() ||
                            ref.site >= ref.owner->native_link_scopes.size()) {
                            native_link_index_valid_ = false;
                            break;
                        }
                        auto& blk = *ref.owner;
                        if (blk.native_link_scopes.size() != blk.native_links.size() ||
                            ref.record > blk.native_links[ref.site].cache_entries ||
                            ref.record >= native_link_target_slots) {
                            native_link_index_valid_ = false;
                            break;
                        }
                        const auto& site = blk.native_links[ref.site];
                        const auto base_off = native_link_base_offset(site, ref.record);
                        const auto epoch_off = ref.record == 0
                            ? site.patch_mapping_epoch_off : base_off + 32;
                        if (!patch_field_in_bounds(base_off, blk.code_used) ||
                            !patch_field_in_bounds(epoch_off, blk.code_used)) {
                            native_link_index_valid_ = false;
                            break;
                        }
                        auto& target = blk.native_link_scopes[ref.site][ref.record];
                        const auto base = read_u64_le(blk.code.rw + base_off);
                        if (base == 0) {
                            unregister_native_link_record(ref);
                            continue;
                        }
                        if (read_u64_le(blk.code.rw + epoch_off) != current_epoch) {
                            write_u64_le(blk.code.rw + base_off, 0);
                            unregister_native_link_record(ref);
                            target = {};
                            add_dirty_range(dirty_ranges, &blk, base_off);
                            continue;
                        }
                        bool match = !target.known;
                        if (target.known) {
                            if (!target.translated) continue;
                            const bool malformed_leaf =
                                target.leaf_shift < 12 || target.leaf_shift >= 63;
                            if (malformed_leaf) {
                                match = true; // fail closed, regardless of ASID/VA filters
                            } else {
                                if (target.global) {
                                    if (!include_global) continue;
                                } else if (asid && target.asid != *asid) {
                                    continue;
                                }
                                if (va) {
                                    const auto mask = (std::uint64_t{1} << target.leaf_shift) - 1;
                                    match = (target.va & ~mask) == (*va & ~mask);
                                } else {
                                    match = true;
                                }
                            }
                        }
                        if (!match) continue;
                        write_u64_le(blk.code.rw + base_off, 0);
                        unregister_native_link_record(ref);
                        target = {};
                        add_dirty_range(dirty_ranges, &blk, base_off);
                    }
                    if (!native_link_index_valid_) {
                        invalidate_native_links();
                        return;
                    }
                    for (const auto& range : dirty_ranges) {
                        alloc_.flush_range(range.owner->code, range.first,
                                           range.last - range.first);
                    }
                } catch (...) {
                    native_link_index_valid_ = false;
                    invalidate_native_links();
                }
            }
        }

        bool relink_native_link(std::uint64_t src_pa_page, std::uint64_t src_block_id,
                                std::uint64_t slot_id, std::uint64_t target_va,
                                std::uint64_t target_pa_page,
                                std::uint64_t context_id,
                                std::uint64_t mapping_epoch,
                                native_link_target_scope target_scope = {}) noexcept {
            if constexpr (!native_layout) {
                (void)src_pa_page; (void)src_block_id; (void)slot_id;
                (void)target_va; (void)target_pa_page; (void)context_id;
                (void)mapping_epoch;
                (void)target_scope;
                return false;
            } else {
                const auto it = pages_.find(src_pa_page);
                if (it == pages_.end() || !it->second) return false;
                block* src = nullptr;
                for (auto& candidate : it->second->blocks) {
                    if (candidate && candidate->block_id == src_block_id && src_block_id != 0 &&
                        candidate->code.valid() && candidate->dispatch_off == block_header_bytes &&
                        slot_id < candidate->native_links.size()) {
                        src = candidate.get();
                        break;
                    }
                }
                if (!src) return false;
                if (src->native_link_scopes.size() != src->native_links.size())
                    return false;
                const auto target_page = target_pa_page & ~std::uint64_t{0xfff};
                const auto guest_off = static_cast<std::uint16_t>(target_va & 0xfff);
                std::size_t body_off = 0;
                auto* target = find_fast(target_page, guest_off, body_off);
                if (!target || target->block_id == 0 || !target->code.valid() ||
                    target->link_version == 0 || body_off == block::no_entry ||
                    body_off >= target->code_used)
                    return false;
                const auto& site = src->native_links[static_cast<std::size_t>(slot_id)];
                if (!patch_field_in_bounds(site.patch_target_va_off, src->code_used) ||
                    !patch_field_in_bounds(site.patch_target_base_off, src->code_used) ||
                    !patch_field_in_bounds(site.patch_version_off, src->code_used) ||
                    !patch_field_in_bounds(site.patch_target_host_off, src->code_used) ||
                    !patch_field_in_bounds(site.patch_context_id_off, src->code_used) ||
                    !patch_field_in_bounds(site.patch_mapping_epoch_off, src->code_used))
                    return false;
                const std::size_t table_bytes =
                    std::size_t(site.cache_entries) * native_link_cache_entry_bytes;
                if (site.cache_entries != 0 &&
                    (site.cache_table_off > src->code_used ||
                     table_bytes > src->code_used - site.cache_table_off))
                    return false;
                const std::uint64_t old[6] = {
                    read_u64_le(src->code.rw + site.patch_target_va_off),
                    read_u64_le(src->code.rw + site.patch_target_base_off),
                    read_u64_le(src->code.rw + site.patch_version_off),
                    read_u64_le(src->code.rw + site.patch_target_host_off),
                    read_u64_le(src->code.rw + site.patch_context_id_off),
                    read_u64_le(src->code.rw + site.patch_mapping_epoch_off)};
                if (site.cache_entries != 0) {
                    for (std::size_t i = site.cache_entries; i-- > 1;) {
                        const auto* from = src->code.rw + site.cache_table_off +
                            (i - 1) * native_link_cache_entry_bytes;
                        auto* to = src->code.rw + site.cache_table_off +
                            i * native_link_cache_entry_bytes;
                        for (std::size_t field = 0; field < 6; ++field)
                            write_u64_le(to + field * 8, read_u64_le(from + field * 8));
                    }
                    auto* first = src->code.rw + site.cache_table_off;
                    for (std::size_t field = 0; field < 6; ++field)
                        write_u64_le(first + field * 8, old[field]);
                }
                auto& history = src->native_link_scopes[static_cast<std::size_t>(slot_id)];
                for (std::size_t record = 0; record <= site.cache_entries; ++record)
                    unregister_native_link_record({src, static_cast<std::size_t>(slot_id), record});
                for (std::size_t i = site.cache_entries; i > 1; --i)
                    history[i] = history[i - 1];
                const native_link_target_scope previous_inline = history[0];
                if (site.cache_entries != 0)
                    history[1] = previous_inline;
                history[0] = target_scope;
                history[0].va = target_va;
                history[0].known = target_scope.known;
                write_u64_le(src->code.rw + site.patch_target_va_off, target_va);
                write_u64_le(src->code.rw + site.patch_target_base_off,
                             reinterpret_cast<std::uint64_t>(target->code.rx));
                write_u64_le(src->code.rw + site.patch_version_off, target->link_version);
                write_u64_le(src->code.rw + site.patch_target_host_off,
                             reinterpret_cast<std::uint64_t>(target->code.rx) + body_off);
                write_u64_le(src->code.rw + site.patch_context_id_off, context_id);
                write_u64_le(src->code.rw + site.patch_mapping_epoch_off, mapping_epoch);
                for (std::size_t record = 0; record <= site.cache_entries; ++record)
                    register_native_link_record({src, static_cast<std::size_t>(slot_id), record});
                // Relinking changes only imm64 fields; source body offsets and its incoming version stay valid.
                alloc_.flush(src->code, src->code_used);
                return true;
            }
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

        static constexpr std::uint8_t page_flag_code = 0x01;
        static constexpr std::uint8_t page_flag_pt = 0x02;

        bool mark_pt_page(std::size_t ppn) noexcept {
            if (ppn >= page_flag_count_) return false;
            std::atomic_ref<std::uint8_t>(page_flags_[ppn])
                .fetch_or(page_flag_pt, std::memory_order_relaxed);
            return true;
        }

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
        enum class native_link_index_kind : std::uint8_t { leaf, asid, global, unknown };

        static std::size_t native_link_base_offset(const native_link_site& site,
                                                   std::size_t record) noexcept {
            return record == 0 ? site.patch_target_base_off
                : site.cache_table_off + (record - 1) * native_link_cache_entry_bytes + 8;
        }

        static std::size_t& native_link_index_position(native_link_target_scope& scope,
                                                       native_link_index_kind kind) noexcept {
            switch (kind) {
            case native_link_index_kind::leaf: return scope.leaf_index_pos;
            case native_link_index_kind::asid: return scope.asid_index_pos;
            case native_link_index_kind::global: return scope.global_index_pos;
            case native_link_index_kind::unknown: return scope.unknown_index_pos;
            }
            return scope.leaf_index_pos;
        }

        static native_link_leaf_key native_link_key(const native_link_target_scope& scope) noexcept {
            if (scope.leaf_shift >= 63) return {0, scope.leaf_shift};
            const auto mask = (std::uint64_t{1} << scope.leaf_shift) - 1;
            return {scope.va & ~mask, scope.leaf_shift};
        }

        void set_moved_index_position(const native_link_record_ref& ref,
                                      native_link_index_kind kind, std::size_t pos) noexcept {
            if (!ref.owner || ref.site >= ref.owner->native_link_scopes.size() ||
                ref.record >= native_link_target_slots)
                return;
            native_link_index_position(ref.owner->native_link_scopes[ref.site][ref.record], kind) = pos;
        }

        void erase_index_ref(std::vector<native_link_record_ref>& entries, std::size_t pos,
                             native_link_index_kind kind) noexcept {
            if (pos >= entries.size()) return;
            const auto last = entries.size() - 1;
            if (pos != last) {
                entries[pos] = entries[last];
                set_moved_index_position(entries[pos], kind, pos);
            }
            entries.pop_back();
        }

        void unregister_native_link_record(const native_link_record_ref& ref) noexcept {
            if (!ref.owner || ref.site >= ref.owner->native_link_scopes.size() ||
                ref.record >= native_link_target_slots)
                return;
            auto& scope = ref.owner->native_link_scopes[ref.site][ref.record];
            if (scope.unknown_index_pos != native_link_target_scope::not_indexed) {
                erase_index_ref(unknown_link_records_, scope.unknown_index_pos,
                                native_link_index_kind::unknown);
                scope.unknown_index_pos = native_link_target_scope::not_indexed;
            }
            if (scope.global_index_pos != native_link_target_scope::not_indexed) {
                erase_index_ref(native_link_global_records_, scope.global_index_pos,
                                native_link_index_kind::global);
                scope.global_index_pos = native_link_target_scope::not_indexed;
            }
            if (scope.asid_index_pos != native_link_target_scope::not_indexed) {
                const auto it = native_link_asid_index_.find(scope.asid);
                if (it != native_link_asid_index_.end()) {
                    erase_index_ref(it->second, scope.asid_index_pos, native_link_index_kind::asid);
                    if (it->second.empty()) native_link_asid_index_.erase(it);
                }
                scope.asid_index_pos = native_link_target_scope::not_indexed;
            }
            if (scope.leaf_index_pos != native_link_target_scope::not_indexed) {
                const auto it = native_link_leaf_index_.find(native_link_key(scope));
                if (it != native_link_leaf_index_.end()) {
                    erase_index_ref(it->second, scope.leaf_index_pos, native_link_index_kind::leaf);
                    if (it->second.empty()) native_link_leaf_index_.erase(it);
                }
                scope.leaf_index_pos = native_link_target_scope::not_indexed;
            }
        }

        void unregister_native_link_block(block& blk) noexcept {
            for (std::size_t site = 0; site < blk.native_link_scopes.size(); ++site)
                for (std::size_t record = 0; record < native_link_target_slots; ++record)
                    unregister_native_link_record({&blk, site, record});
        }

        void register_native_link_record(const native_link_record_ref& ref) noexcept {
            if (!native_link_index_valid_) return;
            if (!ref.owner || ref.site >= ref.owner->native_links.size() ||
                ref.site >= ref.owner->native_link_scopes.size() || ref.record >= native_link_target_slots)
                return;
            const auto& site = ref.owner->native_links[ref.site];
            const auto off = native_link_base_offset(site, ref.record);
            if (!ref.owner->code.valid() || !patch_field_in_bounds(off, ref.owner->code_used) ||
                read_u64_le(ref.owner->code.rw + off) == 0)
                return;
            auto& scope = ref.owner->native_link_scopes[ref.site][ref.record];
            try {
                if (!scope.known ||
                    (scope.translated && (scope.leaf_shift < 12 || scope.leaf_shift >= 63))) {
                    scope.unknown_index_pos = unknown_link_records_.size();
                    unknown_link_records_.push_back(ref);
                } else if (scope.translated) {
                    if (scope.global) {
                        scope.global_index_pos = native_link_global_records_.size();
                        native_link_global_records_.push_back(ref);
                    } else {
                        auto& asid_records = native_link_asid_index_[scope.asid];
                        scope.asid_index_pos = asid_records.size();
                        asid_records.push_back(ref);
                    }
                    const auto key = native_link_key(scope);
                    auto& leaf_records = native_link_leaf_index_[key];
                    scope.leaf_index_pos = leaf_records.size();
                    leaf_records.push_back(ref);
                }
            } catch (...) {
                native_link_index_valid_ = false;
            }
        }

        void add_dirty_range(std::vector<native_link_dirty_range>& ranges, block* owner,
                             std::size_t base_off) {
            for (auto& range : ranges) {
                if (range.owner == owner) {
                    range.first = (std::min)(range.first, base_off);
                    range.last = (std::max)(range.last, base_off + sizeof(std::uint64_t));
                    return;
                }
            }
            ranges.push_back({owner, base_off, base_off + sizeof(std::uint64_t)});
        }

        static constexpr bool is_control_terminator_op(frontend::riscv::guest_op op) noexcept {
            using frontend::riscv::guest_op;
            return op == guest_op::branch || op == guest_op::jal || op == guest_op::jalr;
        }

        static native_link_ctx_offsets make_native_link_ctx_offsets() noexcept {
            return {offsetof(jit_run_context, va_page_base), offsetof(jit_run_context, guest_pc),
                    offsetof(jit_run_context, retired), offsetof(jit_run_context, exit_reason),
                    offsetof(jit_run_context, indirect_target_va), offsetof(jit_run_context, link_src_pa),
                    offsetof(jit_run_context, link_block_id), offsetof(jit_run_context, link_slot_id),
                    offsetof(jit_run_context, stop_pc), offsetof(jit_run_context, jalr_align_mask),
                    offsetof(jit_run_context, tlb_version),
                    offsetof(jit_run_context, context_id)};
        }

        std::uint64_t alloc_link_version() noexcept {
            if (next_link_version_ == 0) next_link_version_ = 1;
            return next_link_version_++;
        }

        static bool patch_field_in_bounds(std::size_t off, std::size_t used) noexcept {
            return off <= used && sizeof(std::uint64_t) <= used - off;
        }

        static bool zero_native_link_slots(std::byte* rw, std::size_t used,
                                           const std::vector<native_link_site>& links) noexcept {
            for (const auto& site : links) {
                const std::size_t fields[] = {site.patch_target_va_off, site.patch_target_base_off,
                                              site.patch_version_off, site.patch_target_host_off,
                                              site.patch_context_id_off,
                                              site.patch_mapping_epoch_off};
                for (const auto off : fields) {
                    if (!patch_field_in_bounds(off, used)) {
                        assert(false && "native link patch field outside code image");
                        return false;
                    }
                    write_u64_le(rw + off, 0);
                }
            }
            return true;
        }

        static std::uint64_t read_u64_le(const std::byte* src) noexcept {
            std::uint64_t value = 0;
            std::memcpy(&value, src, sizeof(value));
            return value;
        }

        static constexpr std::uint64_t u64_max =
            (std::numeric_limits<std::uint64_t>::max)();
        static_assert(std::atomic_ref<std::uint8_t>::is_always_lock_free,
                      "page code flags require lock-free byte atomics");

        void set_page_flag(std::size_t ppn, std::uint8_t value) noexcept {
            auto flag = std::atomic_ref<std::uint8_t>(page_flags_[ppn]);
            if (value != 0)
                flag.fetch_or(page_flag_code, std::memory_order_relaxed);
            else
                flag.fetch_and(static_cast<std::uint8_t>(~page_flag_code),
                               std::memory_order_relaxed);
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
            // Keep load factor below 0.75; grow before insert if needed.
            if ((idx_used_ + 1) * 4 >= idx_slots_.size() * 3)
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
                    index_insert_raw(s.key, s.b, s.id, s.host_off);
        }

        jit_code_allocator& alloc_;
        typename Backend::emitter_type scratch_;
        typename Backend::emitter_type stub_scratch_;
        std::vector<idx_entry> idx_slots_;
        std::size_t idx_used_ = 0;
        std::uint64_t next_block_id_ = 1;
        std::unordered_map<std::uint64_t,std::unique_ptr<page_bucket>> pages_;
        std::unique_ptr<std::uint8_t[]> page_flags_;
        std::size_t page_flag_count_ = 0;
        std::uint64_t blocks_created_=0, instructions_translated_=0;
        std::size_t resident_blocks_ = 0;

        static bool valid_instruction(std::uint16_t off,
                                      const frontend::riscv::decoded_instruction& d) noexcept {
            const bool valid_length = d.length == 2 || d.length == 4;
            const bool memory_instruction = valid_length &&
                (d.op == frontend::riscv::guest_op::load ||
                 d.op == frontend::riscv::guest_op::store);
            return (d.jit_able || memory_instruction ||
                    (native_capable && is_control_terminator_op(d.op))) &&
                   valid_length && off < 4096 &&
                   std::size_t(off) + d.length <= 4096;
        }
        std::uint64_t next_link_version_ = 1;
        static constexpr std::size_t native_link_unknown_limit = 4096;
        std::unordered_map<native_link_leaf_key, std::vector<native_link_record_ref>,
                           native_link_leaf_hash> native_link_leaf_index_;
        std::unordered_map<std::uint16_t, std::vector<native_link_record_ref>> native_link_asid_index_;
        std::vector<native_link_record_ref> native_link_global_records_;
        std::vector<native_link_record_ref> unknown_link_records_;
        // Reused buffers keep scoped SFENCEs allocation-free after warm-up.
        std::vector<native_link_record_ref> native_link_candidates_;
        std::vector<native_link_dirty_range> native_link_dirty_ranges_;
        // Once index allocation/metadata consistency fails, keep the conservative
        // all-link fallback permanently; partial indexes cannot prove completeness.
        bool native_link_index_valid_ = true;
    };

} // namespace cvm2::jit
