// 写失效的 O(1) 物理页桶查找与每物理页代码存在标志验收。
// 使用假 emitter 与假代码内存，不执行机器码，也不依赖平台绑定库：
// 可以快速在 20,000 个不同物理页上各建一个块，覆盖单页失效、跨页范围、
// 页标志容量增长、失败操作的不变式，并打印 20,000 个常驻块下的失效耗时。
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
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
        return {&state, reserve_code, release_code, flush_code, std::size_t{1} << 20};
    }

    // Fixed fake emission sizes: prologue_dispatch = 2, body = 3, exit stub = 2.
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
        static bool emit_instruction(emitter_type& e,
            const cvm2::jit::frontend::riscv::decoded_instruction& d) {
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

    // Read the presence byte the same way C++ updates it (atomic, relaxed).
    // Generated code performs the equivalent plain byte load on its own thread.
    std::uint8_t page_flag(const cache_t& cache, std::size_t ppn) {
        check(ppn < cache.page_code_flag_count(),
              "page flag index is inside the exposed array");
        const auto* flags = cache.page_code_flags();
        check(flags != nullptr, "page flag array is exposed");
        return std::atomic_ref<std::uint8_t>(
                   const_cast<std::uint8_t*>(flags)[ppn])
            .load(std::memory_order_relaxed);
    }

    struct fixture {
        memory_state state;
        cvm2::jit::jit_code_allocator allocator;
        cache_t cache;
        explicit fixture(std::size_t arena_bytes = std::size_t{1} << 20)
            : state{}, allocator(fake_memory(state), arena_bytes), cache(allocator) {}
    };

    constexpr std::size_t resident_pages = 20000;
}

CVMT_CASE(jit_cache_invalidate_write_single_page_scope_and_flags) {
    fixture f;
    check(f.cache.page_code_flags() != nullptr,
          "page flag array exists right after construction");
    check(f.cache.page_code_flag_count() >= cache_t::default_page_flag_capacity,
          "default page flag capacity is reserved");
    check(f.cache.resident_blocks() == 0, "new cache has no resident blocks");
    check(page_flag(f.cache, 0) == 0 && page_flag(f.cache, resident_pages + 7) == 0,
          "initial flags are zero");

    // One 4-byte block at offset 0 of each of 20,000 distinct physical pages 1..20000.
    for (std::size_t ppn = 1; ppn <= resident_pages; ++ppn) {
        auto* b = f.cache.create(ppn << 12, 0,
                                 inst(4, 0x100u + static_cast<std::uint32_t>(ppn)),
                                 0, 8, 16);
        check(b != nullptr, "block is created on its own physical page");
    }
    check(f.cache.resident_blocks() == resident_pages,
          "resident_blocks equals the number of created blocks");
    check(f.allocator.allocated_slots() == resident_pages,
          "one live code slot per resident block");
    check(page_flag(f.cache, 0) == 0,
          "never-translated physical page 0 stays at flag 0");
    for (std::size_t ppn = 1; ppn <= resident_pages; ++ppn)
        check(page_flag(f.cache, ppn) == 1, "every translated page has flag 1");
    check(f.cache.page_code_flag_count() >= resident_pages + 1,
          "page flag array covers all translated page numbers");

    // Three more blocks on page 8: extras at 0x100 and 0x104 are adjacent; 0x800
    // is far from them. The base block sits at offset 0 (range [0x8000, 0x8004)).
    constexpr std::uint64_t page8 = 8 << 12;
    auto* p8_100 = f.cache.create(page8, 0x100, inst(4, 0xA1), 0, 8, 16);
    auto* p8_104 = f.cache.create(page8, 0x104, inst(4, 0xA2), 0, 8, 16);
    auto* p8_800 = f.cache.create(page8, 0x800, inst(2, 0xA3), 0, 8, 16);
    check(p8_100 && p8_104 && p8_800, "extra blocks on page 8 are created");
    check(f.cache.resident_blocks() == resident_pages + 3,
          "resident_blocks counts extra blocks too");
    check(f.allocator.allocated_slots() == resident_pages + 3,
          "extra blocks each own one live code slot");
    check(f.cache.find(page8, 0) != nullptr && f.cache.find(page8, 0x100) == p8_100 &&
          f.cache.find(page8, 0x104) == p8_104 && f.cache.find(page8, 0x800) == p8_800,
          "page 8 exposes all four blocks");

    // A data write in the gap of a populated code page removes nothing.
    check(!f.cache.invalidate_write((5 << 12) + 0x800, 16),
          "data write on a populated page with no overlapping block returns false");
    check(f.cache.resident_blocks() == resident_pages + 3 && page_flag(f.cache, 5) == 1,
          "non-overlapping data write leaves every block and flag intact");
    check(!f.cache.invalidate_write((5 << 12) + 0x800, 0),
          "zero-length write is a no-op returning false");
    check(f.cache.resident_blocks() == resident_pages + 3,
          "zero-length write removes no block");

    // Partial overlap with the 0x100 block [0x8100, 0x8104): [0x8102, 0x8104).
    // The adjacent block starting at 0x8104 must survive because the write end is
    // exclusive, as must the blocks before and after it on the same page.
    check(f.cache.invalidate_write(page8 + 0x102, 2),
          "write overlapping only the 0x100 block removes something");
    check(f.cache.find(page8, 0x100) == nullptr,
          "the single overlapping block is removed");
    check(f.cache.find(page8, 0x104) == p8_104,
          "adjacent block starting at the write end survives");
    check(f.cache.find(page8, 0) != nullptr && f.cache.find(page8, 0x800) == p8_800,
          "blocks before and after the write on the same page survive");
    check(f.cache.find(7 << 12, 0) != nullptr && f.cache.find(9 << 12, 0) != nullptr,
          "blocks on the previous and next physical pages survive");
    check(f.cache.resident_blocks() == resident_pages + 2,
          "exactly one resident block was removed");
    check(f.allocator.allocated_slots() == resident_pages + 2,
          "exactly one code slot was released");
    check(page_flag(f.cache, 7) == 1 && page_flag(f.cache, 8) == 1 &&
          page_flag(f.cache, 9) == 1,
          "target page and neighbor flags stay 1 while blocks remain");

    // Remove the base block [0x8000, 0x8004) with a write at page start.
    check(f.cache.invalidate_write(page8, 4),
          "write at page start removes the base block");
    check(f.cache.find(page8, 0) == nullptr, "base block is removed");
    check(f.cache.find(page8, 0x104) == p8_104 && f.cache.find(page8, 0x800) == p8_800,
          "blocks starting at or after the write end survive");
    check(page_flag(f.cache, 8) == 1,
          "page 8 keeps flag 1 while two blocks remain");

    // Remove the 0x104 block with a one-byte write at its first byte.
    check(f.cache.invalidate_write(page8 + 0x104, 1),
          "one-byte write removes the block whose first byte it hits");
    check(f.cache.find(page8, 0x104) == nullptr, "the 0x104 block is removed");
    check(f.cache.find(page8, 0x800) == p8_800,
          "the last block on page 8 is still present");
    check(page_flag(f.cache, 8) == 1,
          "page 8 keeps flag 1 while its last block remains");
    // The page-8 base block is already gone, so removing the 0x104 block leaves the
    // same total as the base set: one extra block (0x800) replaces that base block.
    check(f.cache.resident_blocks() == resident_pages,
          "resident count equals the base set while the 0x800 extra block remains");

    // Remove the last block on page 8 via its second byte (2-byte instruction at
    // 0x800 covers [0x8800, 0x8802)); the flag must clear only now.
    check(f.cache.invalidate_write(page8 + 0x801, 1),
          "write hitting the second byte removes the last block on page 8");
    check(f.cache.find(page8, 0x800) == nullptr, "last block on page 8 is gone");
    check(page_flag(f.cache, 8) == 0,
          "page flag clears only after the last block on the page is removed");
    check(f.cache.resident_blocks() == resident_pages - 1,
          "resident count is one below the base set after page 8 loses every block");
    check(f.allocator.allocated_slots() == resident_pages - 1,
          "all extra page-8 slots were released exactly once");
    check(!f.cache.invalidate_write(page8 + 0x800, 0x100),
          "write to the now-empty page removes nothing");
    check(f.cache.resident_blocks() == resident_pages - 1,
          "empty page write leaves the resident count unchanged");

    // A 4-byte write straddling the 8 -> 9 page boundary: [0x8ffe, 0x9002).
    // Page 8 has no blocks left; page 9's base block [0x9000, 0x9004) overlaps.
    check(f.cache.invalidate_write((9 << 12) - 2, 4),
          "write straddling the page boundary removes a block on the second page");
    check(f.cache.find(9 << 12, 0) == nullptr,
          "page 9 block is removed by the boundary write");
    check(page_flag(f.cache, 9) == 0,
          "page 9 flag clears after its last block is removed");
    check(f.cache.find(8 << 12, 0) == nullptr && page_flag(f.cache, 8) == 0,
          "page 8 remains empty with flag 0");
    check(page_flag(f.cache, 10) == 1, "page 10 keeps flag 1");
    check(f.cache.resident_blocks() == resident_pages - 2,
          "only one more block was removed");

    // Nothing outside pages 8 and 9 may have been touched by any of the writes.
    check(f.cache.find(0, 0) == nullptr && page_flag(f.cache, 0) == 0,
          "never-translated page 0 has no block and keeps flag 0");
    for (std::size_t ppn = 1; ppn <= resident_pages; ++ppn) {
        if (ppn == 8 || ppn == 9) continue;
        check(f.cache.find(ppn << 12, 0) != nullptr,
              "every unrelated physical page keeps its block");
        check(page_flag(f.cache, ppn) == 1,
              "every unrelated physical page keeps flag 1");
    }
}

CVMT_CASE(jit_cache_invalidate_write_multi_page_ranges) {
    fixture f;
    constexpr std::uint64_t p0 = 0x2f000, p1 = 0x30000, p2 = 0x31000, p3 = 0x32000;
    auto* a = f.cache.create(p1, 0x000, inst(4, 0x201), 0, 8, 16);
    auto* b = f.cache.create(p1, 0xf00, inst(4, 0x202), 0, 8, 16);
    auto* c = f.cache.create(p1, 0xffc, inst(4, 0x203), 0, 8, 16);
    auto* d = f.cache.create(p2, 0x000, inst(4, 0x204), 0, 8, 16);
    auto* e = f.cache.create(p2, 0x100, inst(4, 0x205), 0, 8, 16);
    auto* g = f.cache.create(p0, 0x000, inst(4, 0x206), 0, 8, 16);
    auto* h = f.cache.create(p3, 0x000, inst(4, 0x207), 0, 8, 16);
    check(a && b && c && d && e && g && h,
          "blocks on both sides of the boundary are created");
    check(f.cache.resident_blocks() == 7, "seven resident blocks before invalidation");
    check(page_flag(f.cache, p0 >> 12) == 1 && page_flag(f.cache, p1 >> 12) == 1 &&
          page_flag(f.cache, p2 >> 12) == 1 && page_flag(f.cache, p3 >> 12) == 1,
          "each page holding a block has flag 1");

    // 4-byte write starting 2 bytes before the p1/p2 boundary. Block c ends at the
    // p1 boundary and block d starts at the p2 boundary; both must be removed while
    // earlier blocks on the same pages (a, b, e) and outer pages survive.
    check(f.cache.invalidate_write(p1 + 0xffe, 4),
          "cross-boundary write invalidates intersecting blocks on both pages");
    check(f.cache.find(p1, 0xffc) == nullptr,
          "block ending at the p1 boundary is removed");
    check(f.cache.find(p1, 0xf00) == b && f.cache.find(p1, 0x000) == a,
          "earlier blocks on page p1 survive");
    check(f.cache.find(p2, 0x000) == nullptr,
          "block starting at the p2 boundary is removed");
    check(f.cache.find(p2, 0x100) == e, "later block on page p2 survives");
    check(f.cache.find(p0, 0) == g && f.cache.find(p3, 0) == h,
          "outer pages are untouched");
    check(page_flag(f.cache, p1 >> 12) == 1 && page_flag(f.cache, p2 >> 12) == 1,
          "pages that still hold blocks keep flag 1");
    check(page_flag(f.cache, p0 >> 12) == 1 && page_flag(f.cache, p3 >> 12) == 1,
          "outer page flags are untouched");
    check(f.cache.resident_blocks() == 5,
          "exactly the two intersecting blocks were removed");
    check(f.allocator.allocated_slots() == 5,
          "their two code slots were released");

    // Exact boundary behavior: half-open [pa, pa+len) overlaps a block's physical
    // instruction range only when pa < block_end && block_start < pa+len.
    check(!f.cache.invalidate_write(p1 + 0xefc, 4),
          "write ending exactly at a block start does not overlap it");
    check(!f.cache.invalidate_write(p1 + 0xf04, 4),
          "write starting exactly at a block end does not overlap it");
    check(f.cache.find(p1, 0xf00) == b, "block b survives adjacent boundary writes");
    check(f.cache.resident_blocks() == 5, "adjacent writes remove nothing");
    check(f.cache.invalidate_write(p1 + 0xf03, 1),
          "write touching the last byte of block b removes it");
    check(f.cache.find(p1, 0xf00) == nullptr, "block b is removed");
    check(f.cache.find(p1, 0x000) == a, "block a on the same page survives");
    check(f.cache.resident_blocks() == 4, "one block was removed by the last-byte write");

    // Remove a, the last block on p1: the page flag clears.
    check(f.cache.invalidate_write(p1, 1), "write at the start of block a removes it");
    check(f.cache.find(p1, 0x000) == nullptr, "block a is removed");
    check(page_flag(f.cache, p1 >> 12) == 0,
          "page p1 flag clears after its last block is removed");
    check(page_flag(f.cache, p2 >> 12) == 1 && f.cache.find(p2, 0x100) == e,
          "page p2 is unaffected by p1's last-block removal");

    // Remove e (last block on p2).
    check(f.cache.invalidate_write(p2 + 0x100, 4),
          "write over block e removes it");
    check(f.cache.find(p2, 0x100) == nullptr && page_flag(f.cache, p2 >> 12) == 0,
          "page p2 loses its last block and clears its flag");
    check(f.cache.resident_blocks() == 2 && f.cache.find(p0, 0) == g &&
          f.cache.find(p3, 0) == h && page_flag(f.cache, p0 >> 12) == 1 &&
          page_flag(f.cache, p3 >> 12) == 1,
          "only blocks g and h remain, with their flags at 1");

    // A range spanning three physical pages where the middle page has no bucket
    // at all: [0x40ff0, 0x43000) covers all of q0's tail, q1, and the start of q2.
    constexpr std::uint64_t q0 = 0x40000, q1 = 0x41000, q2 = 0x42000;
    auto* x = f.cache.create(q0, 0xff0, inst(4, 0x210), 0, 8, 16);
    auto* y = f.cache.create(q2, 0x000, inst(4, 0x211), 0, 8, 16);
    auto* z = f.cache.create(q1, 0x800, inst(4, 0x212), 0, 8, 16);
    check(x && y && z, "blocks on the three-page range are created");
    check(f.cache.resident_blocks() == 5, "five resident blocks before the three-page write");
    check(f.cache.invalidate_write(q0 + 0xff0, 0x2010),
          "range spanning three pages removes blocks from the two populated buckets");
    check(f.cache.find(q0, 0xff0) == nullptr && f.cache.find(q1, 0x800) == nullptr &&
          f.cache.find(q2, 0x000) == nullptr,
          "all blocks inside the range are removed");
    check(page_flag(f.cache, q0 >> 12) == 0 && page_flag(f.cache, q1 >> 12) == 0 &&
          page_flag(f.cache, q2 >> 12) == 0,
          "all three page flags are 0; the middle page was never translated");
    check(f.cache.resident_blocks() == 2 && f.cache.find(p0, 0) == g &&
          f.cache.find(p3, 0) == h && page_flag(f.cache, p0 >> 12) == 1 &&
          page_flag(f.cache, p3 >> 12) == 1,
          "blocks and flags outside the range are untouched");
}

CVMT_CASE(jit_cache_page_flag_capacity_growth_and_failed_operations) {
    fixture f;
    constexpr std::size_t initial = cache_t::default_page_flag_capacity;
    check(f.cache.page_code_flags() != nullptr, "default page flag array is allocated");
    check(f.cache.page_code_flag_count() == initial,
          "initial capacity covers the default page count");
    check(page_flag(f.cache, 0) == 0 && page_flag(f.cache, initial - 1) == 0,
          "initial flags are all zero");

    const auto* initial_pointer = f.cache.page_code_flags();
    f.cache.ensure_page_capacity(1024);
    check(f.cache.page_code_flag_count() == initial &&
          f.cache.page_code_flags() == initial_pointer,
          "ensure below current capacity neither grows nor reallocates");

    // Failed creates must leave the flag at 0 and count no resident block.
    check(f.cache.create(3 << 12, 0, inst(4, unsupported_raw), 0, 8, 16) == nullptr,
          "unsupported instruction is rejected");
    check(page_flag(f.cache, 3) == 0 && f.cache.resident_blocks() == 0,
          "failed create leaves the page flag at 0 and counts no block");
    check(f.cache.create(4 << 12, 4094, inst(4, 0x301), 0, 8, 16) == nullptr,
          "instruction crossing the page boundary is rejected");
    check(page_flag(f.cache, 4) == 0 && f.cache.resident_blocks() == 0,
          "out-of-bounds create leaves the page flag at 0");

    auto* low = f.cache.create(1 << 12, 0, inst(4, 0x302), 0, 8, 16);
    check(low != nullptr && page_flag(f.cache, 1) == 1 &&
          f.cache.resident_blocks() == 1,
          "create on a low page sets its flag");

    // A PPN beyond the default capacity grows the array on create and preserves
    // the flags of pages that already held blocks.
    const std::size_t high = initial + 17;
    auto* far = f.cache.create(high << 12, 0, inst(4, 0x303), 0, 8, 16);
    check(far != nullptr,
          "create on a page beyond the default capacity auto-grows the flags");
    check(f.cache.page_code_flag_count() >= high + 1,
          "grown capacity covers the new page number");
    check(f.cache.page_code_flag_count() == initial * 2,
          "auto-growth doubles the page flag capacity");
    check(page_flag(f.cache, 1) == 1, "existing flag survives auto-growth");
    check(page_flag(f.cache, high) == 1,
          "new page has flag 1 after successful create");
    check(page_flag(f.cache, high - 1) == 0 && page_flag(f.cache, high + 1) == 0 &&
          page_flag(f.cache, 0) == 0,
          "new entries outside the created page are zero");
    check(f.cache.find(1 << 12, 0) == low && f.cache.find(high << 12, 0) == far,
          "blocks remain findable after the flag array grew");
    check(f.cache.resident_blocks() == 2, "two blocks are resident");

    // Explicit ensure_page_capacity just above the current capacity grows the
    // array, preserves flags, zero-initializes new entries and keeps blocks valid.
    const std::size_t request = f.cache.page_code_flag_count() + 100;
    const auto* before_ensure = f.cache.page_code_flags();
    f.cache.ensure_page_capacity(request);
    check(f.cache.page_code_flags() != nullptr,
          "explicit growth leaves a non-null pointer");
    check(f.cache.page_code_flag_count() >= request,
          "explicit growth covers the requested page count");
    check(f.cache.page_code_flags() != before_ensure,
          "explicit growth beyond capacity reallocates");
    check(page_flag(f.cache, 1) == 1 && page_flag(f.cache, high) == 1,
          "explicit growth preserves existing flags");
    check(page_flag(f.cache, request - 1) == 0 && page_flag(f.cache, 0) == 0,
          "explicit growth zero-initializes new entries");
    check(f.cache.find(1 << 12, 0) == low && f.cache.find(high << 12, 0) == far &&
          f.cache.resident_blocks() == 2,
          "blocks and resident count survive explicit growth");

    // A request several doublings ahead jumps straight past it in one growth.
    const std::size_t big = f.cache.page_code_flag_count() * 3 + 5;
    f.cache.ensure_page_capacity(big);
    check(f.cache.page_code_flag_count() >= big,
          "a large ensure jumps to at least the requested size");
    check(page_flag(f.cache, 1) == 1 && page_flag(f.cache, high) == 1,
          "flags survive a multi-doubling growth");
    check(page_flag(f.cache, big - 1) == 0,
          "large growth zero-initializes the new tail");

    // Append never changes the page flag or resident block count, whether it
    // succeeds or fails.
    auto* b5 = f.cache.create(5 << 12, 0, inst(4, 0x304), 0, 8, 16);
    check(b5 != nullptr && page_flag(f.cache, 5) == 1,
          "block on page 5 sets its flag");
    const auto resident_before_append = f.cache.resident_blocks();
    check(!f.cache.append(*b5, 4, inst(4, unsupported_raw), 0, 8, 16),
          "unsupported append is rejected");
    check(f.cache.find(5 << 12, 0) == b5 && f.cache.find(5 << 12, 4) == nullptr &&
          page_flag(f.cache, 5) == 1 &&
          f.cache.resident_blocks() == resident_before_append,
          "failed append leaves the block, page flag and resident count unchanged");
    check(f.cache.append(*b5, 4, inst(4, 0x305), 0, 8, 16), "valid append succeeds");
    check(f.cache.find(5 << 12, 4) == b5 && page_flag(f.cache, 5) == 1 &&
          f.cache.resident_blocks() == resident_before_append &&
          f.allocator.allocated_slots() == 3,
          "append adds an entry without changing page flag, resident blocks or slot count");

    check(f.cache.invalidate_write(5 << 12, 8),
          "write over both page-5 instructions removes the block");
    check(f.cache.find(5 << 12, 0) == nullptr && f.cache.find(5 << 12, 4) == nullptr,
          "all entries of the removed block are gone");
    check(page_flag(f.cache, 5) == 0, "page 5 flag clears with its last block");
    check(f.cache.resident_blocks() == 2 && f.allocator.allocated_slots() == 2,
          "removed block decrements the resident and slot counts exactly once");

    // Invalidation must never grow the flag array, even for pages past capacity,
    // and must handle the top of the address space without wrapping.
    const auto count_after = f.cache.page_code_flag_count();
    const std::size_t uncovered = count_after + 12345;
    check(!f.cache.invalidate_write(uncovered << 12, 4096),
          "write to an uncovered non-code page removes nothing");
    check(f.cache.page_code_flag_count() == count_after,
          "invalidation never grows the flag array");
    check(!f.cache.invalidate_write((std::numeric_limits<std::uint64_t>::max)(), 1),
          "single-byte write at the top of the address space is handled without wrapping");
    check(!f.cache.invalidate_write(0, 4096),
          "write to physical page 0 removes nothing");
    check(page_flag(f.cache, 1) == 1 && page_flag(f.cache, high) == 1 &&
          f.cache.find(1 << 12, 0) == low && f.cache.find(high << 12, 0) == far &&
          f.cache.resident_blocks() == 2,
          "unrelated blocks and flags are unchanged by invalidating other pages");
}

CVMT_CASE(jit_cache_invalidate_write_benchmark_with_20000_resident_blocks) {
    fixture f;
    for (std::size_t ppn = 0; ppn < resident_pages; ++ppn) {
        auto* b = f.cache.create(ppn << 12, 0,
                                 inst(4, 0x400u + static_cast<std::uint32_t>(ppn)),
                                 0, 8, 16);
        check(b != nullptr, "resident benchmark block is created");
    }
    check(f.cache.resident_blocks() == resident_pages,
          "20,000 blocks are resident across 20,000 pages");
    check(page_flag(f.cache, 0) == 1 && page_flag(f.cache, resident_pages - 1) == 1,
          "resident benchmark pages are flagged");
    check(f.cache.find(0, 0) != nullptr &&
          f.cache.find((resident_pages - 1) << 12, 0) != nullptr,
          "resident benchmark blocks are findable");

    using clock = std::chrono::steady_clock;
    const auto elapsed_ms = [](clock::time_point a, clock::time_point b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };

    // 100,000 writes to a non-code data page while 20,000 blocks stay resident on
    // other pages. A global pages_ scan would touch 20,000 buckets on every call.
    constexpr std::size_t data_calls = 100000;
    constexpr std::uint64_t data_page = std::uint64_t{50000} << 12; // PPN 50000: no code
    bool data_hit = false;
    const auto t0 = clock::now();
    for (std::size_t i = 0; i < data_calls; ++i)
        data_hit = f.cache.invalidate_write(data_page + ((i & 0x3f) << 3), 8) || data_hit;
    const auto t1 = clock::now();
    const double data_ms = elapsed_ms(t0, t1);
    check(!data_hit, "non-code data page never reports an invalidated block");
    check(f.cache.resident_blocks() == resident_pages,
          "no resident block is lost by data-page writes");
    check(page_flag(f.cache, 0) == 1 && page_flag(f.cache, resident_pages - 1) == 1,
          "resident page flags are unchanged by data-page writes");

    // 10,000 writes into page 0's populated bucket at offsets that overlap no block.
    constexpr std::size_t bucket_calls = 10000;
    bool bucket_hit = false;
    const auto t2 = clock::now();
    for (std::size_t i = 0; i < bucket_calls; ++i)
        bucket_hit =
            f.cache.invalidate_write(0x800 + ((i & 0x0f) << 3), 8) || bucket_hit;
    const auto t3 = clock::now();
    const double bucket_ms = elapsed_ms(t2, t3);
    check(!bucket_hit, "in-bucket non-overlapping writes remove nothing");
    check(f.cache.resident_blocks() == resident_pages && f.cache.find(0, 0) != nullptr,
          "the page-0 block survives in-bucket non-overlapping writes");
    check(page_flag(f.cache, 0) == 1,
          "page-0 flag survives in-bucket non-overlapping writes");

    // Removal path: one 4-byte write at each resident page removes its single
    // block, exercising bucket lookup + vector erase + flag clear + slot release.
    std::size_t removed = 0;
    const auto t4 = clock::now();
    for (std::size_t ppn = 0; ppn < resident_pages; ++ppn)
        if (f.cache.invalidate_write(ppn << 12, 4)) ++removed;
    const auto t5 = clock::now();
    const double remove_ms = elapsed_ms(t4, t5);
    check(removed == resident_pages,
          "each resident page's block is removed by its one write");
    check(f.cache.resident_blocks() == 0, "all resident blocks are removed");
    check(f.allocator.allocated_slots() == 0,
          "every removed block's code slot was released");
    for (std::size_t ppn = 0; ppn < resident_pages; ++ppn) {
        check(page_flag(f.cache, ppn) == 0,
              "page flag clears after its last block is removed");
        check(f.cache.find(ppn << 12, 0) == nullptr,
              "no block lingers after removal");
    }

    std::printf(
        "[perf] invalidate_write: %zu calls on a non-code data page, %zu resident blocks "
        "on other pages: %.3f ms (%.1f ns/call)\n",
        data_calls, resident_pages, data_ms,
        data_ms * 1.0e6 / static_cast<double>(data_calls));
    std::printf(
        "[perf] invalidate_write: %zu non-overlapping calls into a populated bucket, "
        "%zu resident blocks: %.3f ms (%.1f ns/call)\n",
        bucket_calls, resident_pages, bucket_ms,
        bucket_ms * 1.0e6 / static_cast<double>(bucket_calls));
    std::printf(
        "[perf] invalidate_write: %zu single-block page removals, %zu resident blocks "
        "at start: %.3f ms (%.1f ns/call)\n",
        resident_pages, resident_pages, remove_ms,
        remove_ms * 1.0e6 / static_cast<double>(resident_pages));
    std::printf("[perf] sizeof(cache_t::block) = %zu bytes\n",
                sizeof(cache_t::block));

    // Generous wall-clock sanity bounds: comfortable on a heavily loaded CI host,
    // while a global per-call scan of 20,000 buckets would overshoot them.
    check(data_ms < 5000.0,
          "100,000 non-code-page invalidations finish in under 5 s");
    check(bucket_ms < 5000.0,
          "10,000 populated-bucket non-overlap invalidations finish in under 5 s");
    check(remove_ms < 5000.0,
          "20,000 single-block page removals finish in under 5 s");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
