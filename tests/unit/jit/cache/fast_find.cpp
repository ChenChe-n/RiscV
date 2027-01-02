// Direct-mapped, generation-checked code-cache entry lookup (`find_fast`).
//
// These cases pin the internal fast-lookup invariants:
//   * a block removed by write invalidation can never be returned from a
//     previously populated direct-mapped slot;
//   * an emptied page that is translated again resolves to the new block with
//     the new host offset, and old entries of that page stay absent;
//   * `append` (including a code-slot relocation) keeps existing body offsets
//     exact and exposes newly appended instruction entries;
//   * two keys that hash to the same slot still resolve to their own block;
//   * unrelated generation bumps (sibling create, non-overlapping write on the
//     same page) never change the block/host offset a valid entry resolves to.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

#include "cvm2/jit/cache/code_cache.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;

    struct memory_state {
        std::size_t flushes = 0;
        std::size_t releases = 0;
    };
    bool reserve_code(void*, std::size_t bytes, void** rw, void** rx) {
        auto* p = new std::byte[bytes];
        *rw = p;
        *rx = p;
        return true;
    }
    void release_code(void* self, void* rw, void*, std::size_t) {
        ++static_cast<memory_state*>(self)->releases;
        delete[] static_cast<std::byte*>(rw);
    }
    void flush_code(void* self, void*, std::size_t) {
        ++static_cast<memory_state*>(self)->flushes;
    }
    cvm2::jit::code_memory_ops fake_memory(memory_state& state) {
        return {&state, reserve_code, release_code, flush_code, 4096};
    }

    // Fixed fake emission sizes: prologue_dispatch = 2, body = 3, exit stub = 2.
    constexpr std::size_t fake_prologue = 2;
    constexpr std::size_t fake_inst = 3;
    constexpr std::uint32_t unsupported_raw = 0xFFFF0000u;

    struct fake_emitter_base {
        std::vector<std::byte> code;
        std::uint64_t guest = 0;
        void set_va_context(std::size_t) {}
        void set_guest_offset(std::uint64_t off) { guest = off; }
        void prologue(std::size_t, std::size_t) { code.push_back(std::byte{0xA1}); }
        void prologue_dispatch(std::size_t, std::size_t, std::size_t) {
            prologue(0, 0);
            code.push_back(std::byte{0xDD});
        }
        void exit_stub(std::size_t, std::size_t, std::size_t, std::uint64_t next) {
            code.push_back(static_cast<std::byte>(next & 0xff));
            code.push_back(std::byte{0xEE});
        }
        void append_bytes(const void* src, std::size_t n) {
            if (n == 0) return;
            const auto* p = static_cast<const std::byte*>(src);
            code.insert(code.end(), p, p + n);
        }
        std::size_t size() const { return code.size(); }
        const std::vector<std::byte>& bytes() const { return code; }
        void emit(std::uint32_t raw) {
            code.push_back(static_cast<std::byte>(raw & 0xff));
            code.push_back(static_cast<std::byte>((raw >> 8) & 0xff));
            code.push_back(static_cast<std::byte>(guest & 0xff));
        }
    };
    using fake_emitter = fake_emitter_base;
    struct fake_backend {
        using emitter_type = fake_emitter;
        static inline std::size_t emits = 0;
        static bool emit_instruction(emitter_type& e,
            const cvm2::jit::frontend::riscv::decoded_instruction& d) {
            ++emits;
            if (d.raw == unsupported_raw) return false;
            e.emit(d.raw);
            return true;
        }
    };
    using cache_t = cvm2::jit::code_cache<fake_backend>;
    using decoded = cvm2::jit::frontend::riscv::decoded_instruction;
    decoded inst(std::uint8_t length, std::uint32_t raw) {
        decoded d{};
        d.length = length;
        d.raw = raw;
        d.jit_able = true;
        return d;
    }

    struct fixture {
        memory_state state;
        cvm2::jit::jit_code_allocator allocator{fake_memory(state), 4096};
        cache_t cache{allocator};
        fixture() { fake_backend::emits = 0; }
    };

    // Mirrors code_cache::fast_index (the slot selection is an internal detail
    // the collision test needs to reproduce).
    std::size_t slot_index(std::uint64_t key) {
        return static_cast<std::size_t>(
            ((key + 1) * 0x9E3779B97F4A7C15ull) >> (64 - 18)) & ((std::size_t{1} << 18) - 1);
    }
}

CVMT_CASE(fast_find_rejects_invalidated_block) {
    fixture f;
    auto* b = f.cache.create(0x4000, 0x20, inst(2, 1), 0, 8, 16);
    check(b != nullptr, "block created on the hot page");
    std::size_t off = 0;
    check(f.cache.find_fast(0x4000, 0x20, off) == b && off == b->entry(0x20),
          "find_fast resolves a live block and its host body offset");

    check(f.cache.invalidate_write(0x4020, 1), "overlapping write removes the block");
    check(f.cache.find(0x4000, 0x20) == nullptr, "authoritative find no longer sees it");
    std::size_t stale_off = 12345;
    check(f.cache.find_fast(0x4000, 0x20, stale_off) == nullptr,
          "previously populated direct-mapped slot must not return the stale block pointer");

    auto* other = f.cache.create(0x4000, 0x80, inst(4, 2), 0, 8, 16);
    check(other != nullptr, "page can be translated again after becoming empty");
    check(f.cache.find_fast(0x4000, 0x20, stale_off) == nullptr,
          "the removed entry stays absent after a sibling block is created");
    check(f.cache.find_fast(0x4000, 0x80, stale_off) == other &&
              stale_off == other->entry(0x80),
          "the new sibling entry resolves with its own host offset");
}

CVMT_CASE(fast_find_page_empty_recreate_returns_new_block) {
    fixture f;
    auto* first = f.cache.create(0x5000, 0x10, inst(2, 1), 0, 8, 16);
    auto* second = f.cache.create(0x5000, 0x40, inst(4, 2), 0, 8, 16);
    check(first != nullptr && second != nullptr, "two blocks on one page");
    std::size_t off = 0;
    check(f.cache.find_fast(0x5000, 0x10, off) == first && off == first->entry(0x10),
          "first entry cached");
    check(f.cache.find_fast(0x5000, 0x40, off) == second && off == second->entry(0x40),
          "second entry cached");

    // A page-wide write empties the bucket (retaining it with generation bumped).
    check(f.cache.invalidate_write(0x5000, 0x1000),
          "page-wide write removes every block on the page");
    check(f.cache.resident_blocks() == 0, "no blocks remain on the page");
    check(f.cache.find_fast(0x5000, 0x10, off) == nullptr,
          "old first entry fails after the page became empty");
    check(f.cache.find_fast(0x5000, 0x40, off) == nullptr,
          "old second entry fails after the page became empty");

    auto* recreated = f.cache.create(0x5000, 0x10, inst(4, 3), 0, 8, 16);
    check(recreated != nullptr, "same guest offset can be recreated on the emptied page");
    check(f.cache.find_fast(0x5000, 0x10, off) == recreated &&
              off == recreated->entry(0x10) && off != cache_t::block::no_entry,
          "recreated block resolves through the fast table with its new host offset");
    check(f.cache.find_fast(0x5000, 0x40, off) == nullptr,
          "the other old entry of the emptied page is still absent");
}

CVMT_CASE(fast_find_rewrite_churn_reclaims_retired_metadata) {
    fixture f;
    constexpr std::uint64_t pa = 0x9000;
    constexpr std::size_t rewrites = 20'000;
    std::uint64_t previous_id = 0;
    std::size_t off = 0;

    for (std::size_t i = 0; i < rewrites; ++i) {
        auto* current = f.cache.create(pa, 0x20,
            inst(4, static_cast<std::uint32_t>(i + 1)), 0, 8, 16);
        check(current != nullptr, "rewrite creates current block");
        check(current->block_id != previous_id, "recreated block receives a fresh identity");
        check(f.cache.resident_blocks() == 1 && f.allocator.allocated_slots() == 1,
              "only the current block owns metadata and a code slot");
        check(f.cache.find_fast(pa, 0x20, off) == current && off == current->entry(0x20),
              "fast index resolves the current rewrite");

        previous_id = current->block_id;
        check(f.cache.invalidate_write(pa + 0x20, 4), "rewrite invalidates prior block");
        check(f.cache.resident_blocks() == 0 && f.allocator.allocated_slots() == 0,
              "invalidation immediately releases the retired owner and code slot");
        check(f.cache.find_fast(pa, 0x20, off) == nullptr,
              "erased index entry cannot observe a destroyed or reused block");
    }

    auto* final = f.cache.create(pa, 0x20, inst(4, 0xFFFFu), 0, 8, 16);
    check(final && final->block_id != previous_id &&
          f.cache.find_fast(pa, 0x20, off) == final,
          "final rewrite remains valid after sustained owner reclamation");
    check(f.cache.resident_blocks() == 1 && f.allocator.allocated_slots() == 1,
          "retained metadata is bounded by resident blocks after rewrite churn");
}

CVMT_CASE(fast_find_append_relocation_refreshes_mapping) {
    fixture f;
    auto* b = f.cache.create(0x8000, 0, inst(4, 1), 0, 8, 16);
    check(b != nullptr, "block created");
    std::size_t first_off = 0;
    check(f.cache.find_fast(0x8000, 0, first_off) == b &&
              first_off == b->body_offsets[0],
          "entry instruction cached before appends");
    const auto old_rw = b->code.rw;
    const auto expected_first = first_off;

    std::uint16_t next = 4;
    for (; next < 256; next += 4)
        check(f.cache.append(*b, next, inst(4, next), 0, 8, 16), "append succeeds");
    check(b->code.rw != old_rw, "appending grew and relocated the code slot");
    check(b->code.rx == b->code.rw, "RX alias tracks the relocation");

    check(f.cache.find_fast(0x8000, 0, first_off) == b && first_off == expected_first,
          "existing instruction keeps its exact body offset after relocation");
    std::size_t tail_off = 0;
    check(f.cache.find_fast(0x8000, 252, tail_off) == b &&
              tail_off == b->body_offsets.back() && tail_off != expected_first,
          "newly appended instruction is resolvable with its own host offset");
    check(f.cache.find_fast(0x8000, 2, tail_off) == nullptr,
          "a mid-instruction offset has no fast entry");

    // The code bytes visible through the block's current RX alias are the
    // authoritative ones: re-reading b->code.rx after the lookup (as the JIT
    // front end does) lands on the moved image, not the old slot.
    check(std::memcmp(b->code.rx, b->code.rw, b->code_used) == 0,
          "relocated image is readable through the current RX alias");
}

CVMT_CASE(fast_find_hash_collision_returns_exact_entry) {
    // Find two exact physical instruction addresses on different pages that map
    // to the same direct-mapped slot.
    constexpr std::uint64_t none = (std::numeric_limits<std::uint64_t>::max)();
    std::vector<std::uint64_t> seen(std::size_t{1} << 18, none);
    std::uint64_t key_a = 0, key_b = 0;
    bool found = false;
    for (std::uint64_t pa = 0x1000; pa <= 0x100000 && !found; pa += 0x1000) {
        for (std::uint64_t off = 0; off <= 4092; off += 4) {
            const auto key = pa | off;
            const auto idx = slot_index(key);
            if (seen[idx] != none) {
                if ((seen[idx] >> 12) != (key >> 12)) {
                    key_a = seen[idx];
                    key_b = key;
                    found = true;
                    break;
                }
            } else {
                seen[idx] = key;
            }
        }
    }
    check(found, "found two pages whose keys collide in the direct-mapped table");

    fixture f;
    auto* a = f.cache.create(key_a & ~std::uint64_t{0xfff},
                             static_cast<std::uint16_t>(key_a & 0xfff),
                             inst(4, 1), 0, 8, 16);
    auto* b = f.cache.create(key_b & ~std::uint64_t{0xfff},
                             static_cast<std::uint16_t>(key_b & 0xfff),
                             inst(4, 2), 0, 8, 16);
    check(a != nullptr && b != nullptr, "both colliding blocks created");
    const auto pa_a = key_a & ~std::uint64_t{0xfff};
    const auto pa_b = key_b & ~std::uint64_t{0xfff};
    const auto off_a = static_cast<std::uint16_t>(key_a & 0xfff);
    const auto off_b = static_cast<std::uint16_t>(key_b & 0xfff);
    std::size_t oa = 0, ob = 0;

    check(f.cache.find_fast(pa_a, off_a, oa) == a && oa == a->entry(off_a),
          "colliding key A resolves to block A");
    check(f.cache.find_fast(pa_b, off_b, ob) == b && ob == b->entry(off_b),
          "colliding key B resolves to block B, never A");
    check(f.cache.find_fast(pa_a, off_a, oa) == a && oa == a->entry(off_a),
          "A still resolves after B occupied the same slot");
    check(f.cache.find_fast(pa_b, off_b, ob) == b && ob == b->entry(off_b),
          "B still resolves after A re-populated the slot");

    // Invalidating one colliding page must not disturb the other page's block.
    check(f.cache.invalidate_write(pa_a, 0x1000), "invalidate page A");
    check(f.cache.find_fast(pa_a, off_a, oa) == nullptr, "key A is gone");
    check(f.cache.find_fast(pa_b, off_b, ob) == b && ob == b->entry(off_b),
          "page B block is unaffected by page A's generation bump");
}

CVMT_CASE(fast_find_generation_bump_keeps_valid_entries) {
    fixture f;
    auto* a = f.cache.create(0x6000, 0x20, inst(4, 1), 0, 8, 16);
    check(a != nullptr, "block A created");
    std::size_t off = 0;
    check(f.cache.find_fast(0x6000, 0x20, off) == a && off == a->entry(0x20),
          "A is cached before the sibling create");
    check(f.cache.create(0x6000, 0x80, inst(4, 2), 0, 8, 16) != nullptr,
          "block B created on the same page");
    check(f.cache.find_fast(0x6000, 0x20, off) == a && off == a->entry(0x20),
          "creating a sibling bumps the generation but A re-resolves exactly");

    check(!f.cache.invalidate_write(0x6100, 8),
          "non-overlapping write on the same page removes no block");
    check(f.cache.find_fast(0x6000, 0x20, off) == a && off == a->entry(0x20),
          "after a non-overlapping write A still resolves with the same host offset");
    check(f.cache.find_fast(0x6000, 0x80, off) != nullptr,
          "sibling B remains resolvable too");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
