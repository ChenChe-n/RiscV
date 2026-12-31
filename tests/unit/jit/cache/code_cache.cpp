#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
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
    constexpr std::size_t fake_exit = 2;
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

    // Verify the whole image: [prologue_dispatch][I0]...[Ik][exit_stub], with no
    // per-entry stubs, entries pointing at body offsets, and old bodies untouched.
    template <class Block>
    void check_fake_layout(const Block& b) {
        check(!b.instructions.empty(), "block has instructions");
        check(b.instructions.size() == b.body_offsets.size(), "one body offset per instruction");
        check(b.code.rw[0] == std::byte{0xA1} && b.code.rw[1] == std::byte{0xDD},
              "block starts with prologue_dispatch");
        std::size_t cursor = fake_prologue;
        for (std::size_t i = 0; i < b.instructions.size(); ++i) {
            const auto& t = b.instructions[i];
            check(b.body_offsets[i] == cursor,
                  "instruction bodies are packed linearly after prologue_dispatch");
            check(b.entry(t.guest_offset) == cursor,
                  "entry table maps the guest offset to the body offset");
            check(b.code.rw[cursor] == static_cast<std::byte>(t.inst.raw & 0xff) &&
                  b.code.rw[cursor + 1] == static_cast<std::byte>((t.inst.raw >> 8) & 0xff) &&
                  b.code.rw[cursor + 2] == static_cast<std::byte>(t.guest_offset & 0xff),
                  "body bytes and baked guest offset are preserved");
            cursor += fake_inst;
        }
        check(b.body_end == cursor, "body_end is where the exit stub begins");
        check(b.trap_offset == b.body_end, "trap_offset mirrors body_end");
        check(b.next_guest_offset ==
                  static_cast<std::uint16_t>(b.last_guest_offset() +
                                             b.instructions.back().inst.length),
              "next_guest_offset follows the last instruction");
        check(b.code.rw[cursor] == static_cast<std::byte>(b.next_guest_offset & 0xff) &&
              b.code.rw[cursor + 1] == std::byte{0xEE},
              "exactly one exit stub follows the last body");
        check(b.code_used == cursor + fake_exit,
              "code ends after the single exit stub (no entry stub section)");
        check(b.entry(b.instructions.front().guest_offset) == b.body_offsets.front() &&
              b.entry(b.instructions.front().guest_offset) != 0,
              "first instruction entry is its body offset, not the prologue");
    }

    struct fixture {
        memory_state state;
        cvm2::jit::jit_code_allocator allocator{fake_memory(state), 4096};
        cache_t cache{allocator};
        fixture() { fake_backend::emits = 0; }
    };
}

CVMT_CASE(jit_cache_page_bounds_and_contiguous_append) {
    fixture f;
    check(f.cache.create(0x1000, 4094, inst(4, 1), 0, 8, 16) == nullptr,
          "instruction crossing a guest page must be rejected");
    auto* b = f.cache.create(0x1000, 4092, inst(4, 2), 0, 8, 16);
    check(b != nullptr, "instruction ending at the page boundary is valid");
    check(b->entry(4092) == b->body_offsets[0] && b->body_offsets[0] == fake_prologue,
          "page-boundary instruction entry points at its body");
    check_fake_layout(*b);
    check(!f.cache.append(*b, 0, inst(2, 3), 0, 8, 16), "append cannot wrap to next page");

    auto* c = f.cache.create(0x2000, 10, inst(2, 4), 0, 8, 16);
    check(c != nullptr, "two-byte instruction can start a block");
    check(f.cache.append(*c, 12, inst(4, 5), 0, 8, 16), "append follows actual guest length");
    check(!f.cache.append(*c, 18, inst(2, 6), 0, 8, 16), "append only accepts contiguous offset");
    check(f.cache.find(0x2000, 10) == c && f.cache.find(0x2000, 12) == c,
          "every instruction start has an entry");
    check(f.cache.find(0x2000, 11) == nullptr, "mid-instruction offsets have no entry");
    check(c->entry(10) != cache_t::block::no_entry &&
          c->entry(12) != cache_t::block::no_entry, "entry table maps guest starts");
    check(c->entry(11) == cache_t::block::no_entry &&
          c->entry(13) == cache_t::block::no_entry, "absent offsets return no_entry");
    check(c->body_offsets.size() == 2 && c->body_offsets[1] == c->body_offsets[0] + fake_inst,
          "appended body immediately follows the previous body");
    check_fake_layout(*c);
    check(f.cache.blocks_created() == 2 && f.cache.instructions_translated() == 3,
          "counters count blocks and translated instructions");
}

CVMT_CASE(jit_cache_invalidation_uses_physical_instruction_ranges) {
    fixture f;
    auto* first = f.cache.create(0x4000, 0x20, inst(2, 1), 0, 8, 16);
    check(first && f.cache.append(*first, 0x22, inst(4, 2), 0, 8, 16),
          "build contiguous translated range");
    auto* other = f.cache.create(0x4000, 0x80, inst(4, 3), 0, 8, 16);
    check(other != nullptr, "create independent block on same physical page");
    check(f.allocator.allocated_slots() == 2, "two live code slots before invalidation");
    const auto released_rw = first->code.rw;
    f.cache.invalidate_write(0x4050, 8);
    check(f.cache.find(0x4000, 0x20) == first, "same-page data write leaves code cached");
    check(f.allocator.allocated_slots() == 2, "non-overlapping write releases no slot");
    f.cache.invalidate_write(0x4024, 1);
    check(f.cache.find(0x4000, 0x20) == nullptr, "overlap removes entire block and all entries");
    check(f.cache.find(0x4000, 0x22) == nullptr, "all entries of invalidated block are removed");
    check(f.cache.find(0x4000, 0x80) == other, "non-overlapping block remains cached");
    check(f.allocator.allocated_slots() == 1, "invalidated block's code slot is released once");
    auto* reused = f.cache.create(0x4000, 0x20, inst(2, 4), 0, 8, 16);
    check(reused && reused->code.rw == released_rw,
          "invalidated code slot is returned for reuse");
    check(f.allocator.allocated_slots() == 2, "reused slot is allocated again");
}

CVMT_CASE(jit_page_flags_preserve_pt_when_code_blocks_are_removed) {
    fixture f;
    f.cache.ensure_page_capacity(16);
    check(f.cache.mark_pt_page(4), "PT mirror mark succeeds for reserved page");
    auto* block = f.cache.create(0x4000, 0x20, inst(2, 1), 0, 8, 16);
    check(block != nullptr, "create code block on a PT page");
    const auto* flags = f.cache.page_code_flags();
    check((flags[4] & cache_t::page_flag_pt) != 0 &&
          (flags[4] & cache_t::page_flag_code) != 0,
          "CODE and PT bits coexist");
    f.cache.invalidate_write(0x4020, 1);
    check((flags[4] & cache_t::page_flag_pt) != 0 &&
          (flags[4] & cache_t::page_flag_code) == 0,
          "last code removal clears CODE without clearing PT");
}

CVMT_CASE(jit_cache_linear_growth_and_single_emission_per_append) {
    fixture f;
    auto* b = f.cache.create(0x8000, 0, inst(4, 1), 0, 8, 16);
    check(b != nullptr, "initial block creation succeeds");
    check(fake_backend::emits == 1, "creating one instruction calls emit_instruction once");
    check_fake_layout(*b);
    const auto old_rw = b->code.rw;

    std::uint16_t off = 4;
    for (; off < 124; off += 4) {
        check(f.cache.append(*b, off, inst(4, off), 0, 8, 16), "block append succeeds");
        check_fake_layout(*b);
    }
    check(b->instructions.size() == 31, "30 appends add 30 instructions");
    check(fake_backend::emits == 31,
          "each append emits only its one new instruction (31 total, not 1+2+...+31=496)");
    check(b->code_used == 3 * 31 + 4,
          "31-instruction block is 97 bytes: prologue + bodies + one exit stub");

    for (; off < 256; off += 4) {
        check(f.cache.append(*b, off, inst(4, off), 0, 8, 16), "block append succeeds");
        check_fake_layout(*b);
    }
    check(b->instructions.size() == 64 && fake_backend::emits == 64,
          "64 instructions created with exactly 64 emit_instruction calls");
    check(b->code_used == 3 * 64 + 4,
          "64-instruction block is 196 bytes: strictly linear, no per-entry suffix or stub");
    check(b->code_used < 64 * (fake_inst + fake_prologue + 20) * 2,
          "code size is far below the old O(N^2) repeated-suffix layout");
    check(b->code.capacity >= b->code_used && b->code.capacity > 64 && b->code.rw != old_rw,
          "growth relocates the code slot to a larger size class");
    check(b->entry(0) == b->body_offsets[0] && b->entry(60) == b->body_offsets[15],
          "entry table keeps mapping guest offsets to body offsets after relocation");
    check(b->code.rw == b->code.rx, "fake memory exposes RW and RX aliases");
    check(std::memcmp(b->code.rw, b->code.rx, b->code_used) == 0,
          "emitted bytes are visible through RX alias");
    check(f.state.flushes == 64, "one flush per successful create/append");
    check(f.cache.blocks_created() == 1 && f.cache.instructions_translated() == 64,
          "one block with 64 translated instructions");
    f.cache.invalidate_write(0x8000, 1);
    check(f.cache.find(0x8000, 0) == nullptr, "write releases the grown block");
    check(f.allocator.allocated_slots() == 0, "invalidated grown slot returns to the allocator");
}

CVMT_CASE(jit_cache_failed_append_leaves_block_unchanged) {
    fixture f;
    auto* b = f.cache.create(0x9000, 0, inst(4, 1), 0, 8, 16);
    check(b != nullptr, "baseline block created");
    const std::vector<std::byte> saved_bytes(b->code.rw, b->code.rw + b->code_used);
    const auto saved_rw = b->code.rw;
    const auto saved_capacity = b->code.capacity;
    const auto saved_used = b->code_used;
    const auto saved_body_end = b->body_end;
    const auto saved_bodies = b->body_offsets;
    const auto saved_entry = b->entry(0);
    const auto saved_emits = fake_backend::emits;
    const auto saved_flushes = f.state.flushes;
    const auto saved_translated = f.cache.instructions_translated();

    check(!f.cache.append(*b, 4, inst(4, unsupported_raw), 0, 8, 16),
          "unsupported instruction is rejected");
    check(fake_backend::emits == saved_emits + 1,
          "the failed append attempted to emit only the new instruction");
    check(b->code.rw == saved_rw && b->code.capacity == saved_capacity &&
          b->code_used == saved_used,
          "failed append leaves the code slot untouched");
    check(b->body_end == saved_body_end && b->body_offsets == saved_bodies &&
          b->entry(0) == saved_entry,
          "failed append leaves layout metadata untouched");
    check(b->instructions.size() == 1 && f.cache.instructions_translated() == saved_translated,
          "failed append does not add instruction metadata");
    check(f.state.flushes == saved_flushes, "failed append performs no flush");
    check(std::memcmp(b->code.rw, saved_bytes.data(), saved_bytes.size()) == 0,
          "failed append keeps emitted bytes");

    check(!f.cache.append(*b, 8, inst(4, 2), 0, 8, 16), "append must be contiguous");
    check(fake_backend::emits == saved_emits + 1,
          "rejected contiguity does not start an emission");
    check(b->instructions.size() == 1, "rejected contiguity adds no metadata");

    check(f.cache.append(*b, 4, inst(4, 2), 0, 8, 16), "valid append after failures succeeds");
    check(fake_backend::emits == saved_emits + 2 && b->instructions.size() == 2,
          "successful append emits exactly the new instruction");
    check(f.cache.instructions_translated() == saved_translated + 1,
          "only successful append increments the translated counter");
    check_fake_layout(*b);
}

CVMT_CASE(jit_cache_failed_creation_allocates_nothing) {
    fixture f;
    check(f.cache.create(0xA000, 0, inst(4, unsupported_raw), 0, 8, 16) == nullptr,
          "unsupported instruction cannot create a block");
    check(fake_backend::emits == 1, "creation attempted exactly one emission");
    check(f.allocator.allocated_slots() == 0 && f.state.flushes == 0,
          "failed creation allocates no code slot and does not flush");
    check(f.cache.blocks_created() == 0 && f.cache.instructions_translated() == 0,
          "failed creation updates no counters");
    check(f.cache.find(0xA000, 0) == nullptr, "failed creation leaves no page entry");
    check(f.cache.create(0xA000, 4094, inst(4, 1), 0, 8, 16) == nullptr,
          "instruction crossing the page is rejected");
    check(fake_backend::emits == 1, "invalid bounds are rejected before emission");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
