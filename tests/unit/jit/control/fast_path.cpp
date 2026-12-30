// Fast cached-block dispatch and inline store continuation for jit_vm.
//
// These cases pin the behavior that makes cached blocks cheap: a valid JIT VA
// translation plus a cached block entry run without another page-table walk,
// instruction fetch or decode, data-page stores continue in-block, and stores
// to a physical page that may contain translated code still leave through the
// conservative store_retired exit. With A enabled, that conservative exit is
// also what keeps an armed LR/SC reservation observable.
//
// The translation-cache cases follow the interpreter TLB contract: a cached
// VA->PA entry stays in use until a fence (memory version bump), even if the
// host changed a PTE through a physical write that does not bump the version.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;

    constexpr std::uint32_t addi(unsigned rd, unsigned rs1, int imm) {
        return ((std::uint32_t(imm) & 0xfff) << 20) | (rs1 << 15) | (rd << 7) | 0x13;
    }
    constexpr std::uint32_t op(unsigned rd, unsigned rs1, unsigned rs2, unsigned f3,
                               unsigned f7 = 0) {
        return (f7 << 25) | (rs2 << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | 0x33;
    }
    constexpr std::uint32_t lui(unsigned rd, std::uint32_t imm20) {
        return (imm20 << 12) | (rd << 7) | 0x37;
    }
    constexpr std::uint32_t load(unsigned rd, unsigned rs1, int imm, unsigned f3 = 3) {
        return ((std::uint32_t(imm) & 0xfff) << 20) | (rs1 << 15) | (f3 << 12) |
               (rd << 7) | 0x03;
    }
    constexpr std::uint32_t store(unsigned rs2, unsigned rs1, int imm, unsigned f3 = 3) {
        const auto v = std::uint32_t(imm) & 0xfff;
        return ((v >> 5) << 25) | (rs2 << 20) | (rs1 << 15) | (f3 << 12) |
               ((v & 31) << 7) | 0x23;
    }
    // A-extension opcode 0x2F: funct5 selects the operation, funct3 the width.
    constexpr std::uint32_t amo(unsigned funct5, unsigned f3, unsigned rd, unsigned rs1,
                                unsigned rs2) {
        return ((funct5 << 2) << 25) | (rs2 << 20) | (rs1 << 15) | (f3 << 12) |
               (rd << 7) | 0x2F;
    }
    constexpr std::uint32_t lr_w(unsigned rd, unsigned rs1) {
        return amo(2, 2, rd, rs1, 0);
    }
    constexpr std::uint32_t sc_w(unsigned rd, unsigned rs2, unsigned rs1) {
        return amo(3, 2, rd, rs1, rs2);
    }

    template <class M>
    void load_program(M& m, std::uint64_t pc, const std::vector<std::uint32_t>& words) {
        for (std::size_t i = 0; i < words.size(); ++i)
            check(!m.mem().store(pc + i * 4, words[i]), "store test instruction");
    }

    template <class M>
    std::uint32_t read_u32(const M& m, std::uint64_t pa) {
        std::uint32_t v = 0;
        check(!m.mem().read(pa, &v, sizeof(v)), "read physical word");
        return v;
    }

    template <class A, class B>
    void same_state(const A& a, const B& b) {
        check(a.pc() == b.pc(), "pc equivalence");
        for (unsigned i = 0; i < 32; ++i)
            check(a.regs().x.x[i] == b.regs().x.x[i], "register equivalence");
    }

    constexpr std::uint64_t pte_v = 1;
    constexpr std::uint64_t pte_r = 2;
    constexpr std::uint64_t pte_w = 4;
    constexpr std::uint64_t pte_x = 8;
    constexpr std::uint64_t pte_a = 0x40;
    constexpr std::uint64_t pte_d = 0x80;

    std::uint64_t leaf_pte(std::uint64_t pa, std::uint64_t flags) {
        return ((pa >> 12) << 10) | flags;
    }
    std::uint64_t table_pte(std::uint64_t pa) {
        return ((pa >> 12) << 10) | pte_v;
    }
}

/// Warm a straight-line ALU block, then run it again: the second entry has a
/// valid VA TLB entry and a cached block covering the entry offset, so it must
/// retire the whole block in one call without re-translating or falling back.
CVMT_CASE(fast_path_cached_block_reentry) {
    using vm_t = cvm2::vm<cvm2::isa::rv64i>;
    using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, cvm2::isa::rv64i>;
    constexpr std::uint64_t start = 0x1000;
    const std::vector<std::uint32_t> p = {
        addi(1, 0, 5),          // x1 = 5
        addi(2, 0, 7),          // x2 = 7
        op(3, 1, 2, 0),         // x3 = 12
        op(4, 2, 1, 0, 0x20),   // x4 = 2
        addi(5, 3, 11),         // x5 = 23
        addi(6, 4, 13),         // x6 = 15
        op(7, 5, 6, 0),         // x7 = 38
        addi(8, 0, -1),         // x8 = -1
        addi(9, 8, 2),          // x9 = 1
        op(10, 9, 1, 0),        // x10 = 6
        0x00000063              // terminating self branch (interpreter)
    };
    constexpr unsigned straight = 10;
    constexpr std::uint64_t branch_pc = start + straight * 4;

    vm_t ref(0x40000);
    jit_t jit(0x40000);
    load_program(ref, start, p);
    load_program(jit, start, p);
    ref.regs().pc = jit.regs().pc = start;
    for (unsigned i = 0; i < straight; ++i) {
        check(!ref.step(), "interpreter ALU step");
        check(!jit.step(), "JIT ALU warm-up step");
        same_state(ref, jit);
    }
    check(jit.blocks_created() == 1, "all straight-line ALU shares one block");
    check(jit.instructions_translated() == straight, "every ALU instruction was translated");
    check(jit.jit_fallbacks() == 0, "no fallback while warming the straight-line block");

    // Second pass: the block and its VA translation are cached, so the entry
    // path must not page-walk, fetch or decode. One call retires the suffix.
    const auto fallbacks = jit.jit_fallbacks();
    const auto entries = jit.jit_entries();
    ref.regs().pc = jit.regs().pc = start;
    for (unsigned i = 0; i < straight; ++i)
        check(!ref.step(), "interpreter second ALU pass");
    check(!jit.jit_step(), "cached block executes");
    check(jit.last_steps() == straight, "cached entry retires the whole block");
    check(jit.last_total_steps() == straight, "no interpreter step on the cached entry");
    check(jit.pc() == branch_pc, "cached block exits at the terminating branch");
    check(jit.jit_entries() == entries + 1, "exactly one cached block entry");
    check(jit.jit_fallbacks() == fallbacks, "cached entry is not a fallback");
    check(jit.blocks_created() == 1, "the cached path does not create a second block");
    check(jit.instructions_translated() == straight, "the cached path does not re-translate");
    same_state(ref, jit);
    check(jit.regs().x.x[3] == 12 && jit.regs().x.x[7] == 38 && jit.regs().x.x[10] == 6,
          "second pass produced the expected ALU results");
}

/// Eager mode emits a complete straight-line run and includes its first native
/// control terminator. The terminal branch executes in the same block entry.
CVMT_CASE(fast_path_eager_run_translation) {
    using vm_t = cvm2::vm<cvm2::isa::rv64i>;
    using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, cvm2::isa::rv64i>;
    constexpr std::uint64_t start = 0x1000;
    const std::vector<std::uint32_t> p = {addi(1, 0, 7), addi(2, 1, 9), 0x00000063};
    vm_t ref(0x40000);
    jit_t jit(0x40000);
    jit.set_eager_translation(true);
    load_program(ref, start, p);
    load_program(jit, start, p);
    ref.regs().pc = jit.regs().pc = start;
    for (unsigned i = 0; i < p.size(); ++i) check(!ref.step(), "reference run step");
    check(!jit.step(), "eager block entry");
    same_state(ref, jit);
    check(jit.last_steps() == p.size(), "one eager entry retires the whole run");
    check(jit.blocks_created() == 1, "one complete run creates one block");
    check(jit.instructions_translated() == p.size(), "run bodies are all translated");
}

CVMT_CASE(fast_path_eager_nonjit_page_and_cap_boundaries) {
    using vm_t = cvm2::vm<cvm2::isa::rv64i>;
    using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, cvm2::isa::rv64i>;
    constexpr std::uint64_t start = 0x1000;
    {
        const std::vector<std::uint32_t> p = {addi(1, 0, 3), addi(2, 1, 4), 0xffffffff};
        vm_t ref(0x50000);
        jit_t jit(0x50000);
        jit.set_eager_translation(true);
        load_program(ref, start, p);
        load_program(jit, start, p);
        ref.regs().pc = jit.regs().pc = start;
        check(!ref.step() && !ref.step(), "reference non-JIT boundary prefix");
        check(!jit.step(), "eager non-JIT boundary prefix");
        same_state(ref, jit);
        check(jit.last_steps() == 2 && jit.instructions_translated() == 2,
              "eager run ends before non-JIT instruction and executes its exit stub");
    }
    {
        constexpr std::size_t cap = 256;
        std::vector<std::uint32_t> p(cap + 1, addi(1, 1, 1));
        vm_t ref(0x50000);
        jit_t jit(0x50000);
        jit.set_eager_translation(true);
        load_program(ref, start, p);
        load_program(jit, start, p);
        ref.regs().pc = jit.regs().pc = start;
        for (std::size_t i = 0; i < cap; ++i) check(!ref.step(), "reference capped run step");
        check(!jit.step(), "eager capped run entry");
        same_state(ref, jit);
        check(jit.last_steps() == cap && jit.instructions_translated() == cap,
              "eager run stops at the instruction cap and executes the exit stub");
    }
    {
        constexpr std::uint64_t edge = 0x1ffc;
        const std::vector<std::uint32_t> p = {addi(1, 0, 11), addi(2, 0, 12)};
        vm_t ref(0x50000);
        jit_t jit(0x50000);
        jit.set_eager_translation(true);
        load_program(ref, edge, p);
        load_program(jit, edge, p);
        ref.regs().pc = jit.regs().pc = edge;
        check(!ref.step(), "reference page-edge instruction");
        check(!jit.step(), "eager page-edge instruction");
        same_state(ref, jit);
        check(jit.last_steps() == 1 && jit.instructions_translated() == 1,
              "eager run stops before crossing the guest page boundary");
    }
}

/// After a memory-version bump (mapping unchanged), cached code and data TLB
/// entries are rebuilt by re-walking. Plan 12A's refill-and-continue option
/// retries the cold direct-RAM store and executes the cached suffix in one entry.
CVMT_CASE(fast_path_version_bump_rebuilds_tlb_and_reuses_block) {
    using vm_t = cvm2::vm<cvm2::isa::rv64i, cvm2::isa::sv39>;
    using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, cvm2::isa::rv64i,
                                    cvm2::isa::sv39>;
    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint64_t data = 0x10000;
    const std::vector<std::uint32_t> p = {
        lui(5, 0x10),          // x5 = 0x10000
        addi(6, 0, 0x123),     // x6 = 291
        store(6, 5, 0, 3),     // SD
        load(7, 5, 0, 3),      // LD -> x7 = 291
        op(8, 7, 6, 0),        // x8 = 582
        addi(9, 8, 1),         // x9 = 583
        0x00000063
    };
    constexpr unsigned straight = 6;
    constexpr std::uint64_t branch_pc = start + straight * 4;

    vm_t ref(0x40000);
    jit_t jit(0x40000);
    load_program(ref, start, p);
    load_program(jit, start, p);
    // Make the data page resident so the warm-up store TLB-hits and continues.
    check(!jit.mem().store<std::uint32_t>(data + 0x100, 0), "touch JIT data page");
    check(!ref.mem().store<std::uint32_t>(data + 0x100, 0), "touch reference data page");

    ref.regs().pc = jit.regs().pc = start;
    for (unsigned i = 0; i < straight; ++i) {
        check(!ref.step(), "interpreter load/store step");
        check(!jit.step(), "JIT load/store warm-up step");
        same_state(ref, jit);
    }
    check(jit.blocks_created() == 1, "store/load and ALU share one block");
    check(jit.instructions_translated() == straight, "all six straight-line instructions translated");
    check(jit.jit_fallbacks() == 0, "no fallback during warm-up");

    // Version bump = fence/context change with the mapping unchanged. The JIT
    // TLB is cleared; the first entry rebuilds the code mapping, then the
    // store's data-TLB miss refills that entry and resumes the block.
    const auto version_before = jit.mem().jit_version();
    jit.mem().bump_version();
    check(jit.mem().jit_version() != version_before, "bump_version changes the memory version");

    ref.regs().pc = jit.regs().pc = start;
    for (unsigned i = 0; i < straight; ++i)
        check(!ref.step(), "interpreter post-bump step");

    unsigned calls = 0;
    std::uint64_t jit_retired = 0, interpreter_retired = 0;
    while (jit.pc() != branch_pc && calls < 8) {
        check(!jit.step(), "JIT step after version bump");
        jit_retired += jit.last_steps();
        interpreter_retired += jit.last_total_steps() - jit.last_steps();
        ++calls;
    }
    check(calls == 1, "store TLB miss refilled once and continued in the same block");
    check(jit_retired == straight, "the retried store and complete suffix retired in JIT");
    check(interpreter_retired == 0, "successful direct-RAM refill needs no interpreter step");
    check(jit.pc() == branch_pc, "post-bump run reaches the branch");
    check(jit.blocks_created() == 1, "the cached block is reused after the version bump");
    check(jit.instructions_translated() == straight, "the cached block is not translated again");
    same_state(ref, jit);
    check(jit.regs().x.x[7] == 0x123 && jit.regs().x.x[8] == 0x246 &&
              jit.regs().x.x[9] == 0x247,
          "load result is correct after the data-TLB refill");
    check(read_u32(jit, data) == 0x123 && read_u32(ref, data) == 0x123,
          "store reached RAM and matches the interpreter");
}

/// A store to a data page with no translated code continues in-block: the
/// following load and ALU instructions retire in the same JIT entry as the
/// store, which is proved by last_steps() covering the whole straight-line
/// suffix on a single call.
CVMT_CASE(fast_path_store_continues_through_load_and_alu) {
    using vm_t = cvm2::vm<cvm2::isa::rv64i>;
    using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, cvm2::isa::rv64i>;
    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint64_t data = 0x10000;
    const std::vector<std::uint32_t> p = {
        lui(5, 0x10),          // x5 = 0x10000
        addi(6, 0, 42),        // x6 = 42
        addi(7, 0, 17),        // x7 = 17
        store(6, 5, 0, 3),     // SD [x5] = 42
        load(8, 5, 0, 3),      // LD x8 = 42
        op(9, 8, 7, 0),        // x9 = 59
        addi(10, 9, 1),        // x10 = 60
        addi(11, 6, 0),        // x11 = 42
        0x00000063
    };
    constexpr unsigned straight = 8;
    constexpr std::uint64_t branch_pc = start + straight * 4;

    vm_t ref(0x40000);
    jit_t jit(0x40000);
    load_program(ref, start, p);
    load_program(jit, start, p);
    check(!jit.mem().store<std::uint32_t>(data + 0x100, 0), "touch JIT data page");
    check(!ref.mem().store<std::uint32_t>(data + 0x100, 0), "touch reference data page");

    ref.regs().pc = jit.regs().pc = start;
    for (unsigned i = 0; i < straight; ++i) {
        check(!ref.step(), "interpreter store-continuation step");
        check(!jit.step(), "JIT store-continuation warm-up step");
        same_state(ref, jit);
    }
    check(jit.blocks_created() == 1, "the store and the following load/ALU share one block");
    check(jit.instructions_translated() == straight, "all straight-line instructions translated");
    check(jit.jit_fallbacks() == 0, "no fallback during warm-up");

    const auto fallbacks = jit.jit_fallbacks();
    ref.regs().pc = jit.regs().pc = start;
    for (unsigned i = 0; i < straight; ++i)
        check(!ref.step(), "interpreter second store-continuation pass");
    check(!jit.jit_step(), "cached block with a continuing store executes");
    check(jit.last_steps() == straight,
          "one JIT entry retires addi/sd/ld/add/ALU: the store did not end the block");
    check(jit.last_total_steps() == straight, "no interpreter fallback on the second pass");
    check(jit.pc() == branch_pc, "block ends at the branch");
    check(jit.jit_fallbacks() == fallbacks, "the continuing store is not a fallback");
    check(jit.blocks_created() == 1 && jit.instructions_translated() == straight,
          "the store-continuation block was reused without re-translation");
    same_state(ref, jit);
    check(jit.regs().x.x[8] == 42 && jit.regs().x.x[9] == 59 &&
              jit.regs().x.x[10] == 60 && jit.regs().x.x[11] == 42,
          "load and ALU after the store see the stored value");
    check(read_u32(jit, data) == 42 && read_u32(ref, data) == 42,
          "store memory matches the interpreter");
}

/// A data store to the physical page that holds translated code (page flag 1)
/// must still take the conservative exit_store_retired path even when the data
/// address is outside the block's instruction range. The block survives the
/// non-overlapping invalidation, and the instruction after the store starts a
/// new block instead of continuing in this entry.
CVMT_CASE(fast_path_store_to_code_page_exits_conservatively) {
    using vm_t = cvm2::vm<cvm2::isa::rv64i>;
    using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, cvm2::isa::rv64i>;
    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint64_t data = 0x1400;   // same 4K page as the code block
    constexpr std::uint64_t store_pc = start + 12;
    const std::vector<std::uint32_t> p = {
        lui(5, 1),             // x5 = 0x1000
        addi(5, 5, 0x400),     // x5 = 0x1400 (data outside the block's code range)
        addi(6, 0, 0x5a),      // x6 = 0x5a
        store(6, 5, 0, 3),     // SD [0x1400] = 0x5a, on the code page
        addi(7, 6, 1),         // x7 = 0x5b
        0x00000063
    };

    vm_t ref(0x40000);
    jit_t jit(0x40000);
    load_program(ref, start, p);
    load_program(jit, start, p);
    ref.regs().pc = jit.regs().pc = start;
    while (jit.pc() != store_pc) {
        check(!ref.step(), "interpreter prefix step");
        check(!jit.step(), "JIT prefix step");
        same_state(ref, jit);
    }
    check(jit.blocks_created() == 1 && jit.instructions_translated() == 3,
          "prefix is translated into one block on the code page");
    check(jit.regs().x.x[5] == data && jit.regs().x.x[6] == 0x5a, "store address and value prepared");

    check(!ref.step(), "interpreter code-page data store");
    check(!jit.jit_step(), "JIT code-page data store retires");
    check(jit.last_steps() == 1, "the store retires at its conservative store_retired exit");
    check(jit.last_total_steps() == 1, "no interpreter fallback for a retired store");
    check(jit.pc() == store_pc + 4, "store exit advances past the store");
    check(jit.regs().x.x[7] == 0, "the following ALU instruction did not run in the same entry");
    same_state(ref, jit);
    const auto blocks_after_store = jit.blocks_created();

    check(!ref.step(), "interpreter ALU after the store");
    check(!jit.jit_step(), "JIT ALU after the store is a separate block");
    check(jit.last_steps() == 1, "the instruction after the store starts its own block");
    check(jit.regs().x.x[7] == 0x5b, "following ALU executed after the store exit");
    check(jit.blocks_created() == blocks_after_store + 1,
          "the store exit broke append contiguity");
    same_state(ref, jit);
    check(read_u32(jit, data) == 0x5a, "data on the code page was written");

    // The data store did not overlap the block's instruction range, so
    // invalidate_write kept the block. Re-entering from the start retires the
    // three-instruction prefix and the store, then exits at the store again.
    jit.regs().pc = start;
    check(!jit.jit_step(), "cached block with a code-page store re-enters");
    check(jit.last_steps() == 4,
          "block stops at the store: no in-block continuation on a code page");
    check(jit.pc() == store_pc + 4, "the exit lands after the store");
    check(jit.blocks_created() == blocks_after_store + 1,
          "the non-overlapping data store kept the original block alive");
}

/// With A enabled an inline JIT store must retire an armed LR/SC reservation
/// exactly like an interpreted store. LR arms a reservation on the data page;
/// the following JIT store overlaps it, so the block entry must withhold
/// page_code_flags, take the conservative store_retired exit and let the JIT
/// control layer call resv().note_store(). The subsequent SC must then fail
/// (rd = 1) and leave memory unchanged, matching the interpreter VM.
CVMT_CASE(fast_path_lr_sc_reservation_invalidated_by_jit_store) {
    using vm_t = cvm2::vm<cvm2::isa::rv64i, cvm2::isa::a>;
    using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, cvm2::isa::rv64i, cvm2::isa::a>;
    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint64_t data = 0x10000;
    constexpr std::uint64_t sw_pc = start + 16;
    constexpr std::uint64_t sc_pc = start + 20;
    constexpr std::uint32_t initial = 0x22;
    constexpr std::uint32_t fresh = 0x11;
    const std::vector<std::uint32_t> p = {
        lui(5, 0x10),          // x5 = 0x10000
        addi(6, 0, 0x11),      // x6 = 17 (value for the JIT store)
        addi(7, 0, 0x22),      // x7 = 34 (initial data value)
        lr_w(8, 5),            // x8 = old value, arms the reservation
        store(6, 5, 0, 2),     // SW [x5] = 0x11: overlaps the reservation, JIT-able
        sc_w(10, 6, 5),        // SC.W x10, x6, (x5): must fail (x10 = 1)
        addi(11, 0, 0x33),     // marker after the SC
        0x00000063
    };
    constexpr std::uint64_t branch_pc = start + 7 * 4;
    static_assert(sw_pc == start + 4 * 4 && sc_pc == start + 5 * 4);

    vm_t ref(0x40000);
    jit_t jit(0x40000);
    load_program(ref, start, p);
    load_program(jit, start, p);
    check(!ref.mem().store<std::uint32_t>(data, initial), "initialize reference data word");
    check(!jit.mem().store<std::uint32_t>(data, initial), "initialize JIT data word");
    ref.regs().pc = jit.regs().pc = start;

    // Run up to and including LR. Each step retires one instruction in both
    // VMs, so the lockstep comparison stays valid while blocks are built.
    unsigned guard = 0;
    while (jit.pc() != sw_pc && guard++ < 8) {
        check(!ref.step(), "reference step before the LR");
        check(!jit.step(), "JIT step before the LR");
        same_state(ref, jit);
    }
    check(jit.pc() == sw_pc, "reached the JIT store");
    check(!jit.mem().resv().idle() && !ref.mem().resv().idle(),
          "LR armed the reservation in both VMs");
    check(jit.regs().x.x[8] == initial && ref.regs().x.x[8] == initial,
          "LR loaded the initial data value");

    check(!ref.step(), "reference overlapping store");
    check(!jit.jit_step(), "JIT overlapping store");
    check(jit.pc() == sc_pc, "JIT store retired and advanced to the SC");
    check(jit.last_steps() == 1, "the JIT store retired in one conservative entry");
    check(jit.last_total_steps() == 1, "the JIT store needed no interpreter fallback");
    check(jit.mem().resv().idle(), "JIT store invalidated the armed LR reservation");
    check(ref.mem().resv().idle(), "interpreted store invalidated its reservation");
    check(read_u32(jit, data) == fresh && read_u32(ref, data) == fresh,
          "the JIT store wrote the new value");
    same_state(ref, jit);

    check(!ref.step(), "reference SC");
    check(!jit.step(), "JIT SC falls back to the interpreter");
    check(jit.pc() == sc_pc + 4, "SC retires");
    check(jit.regs().x.x[10] == 1 && ref.regs().x.x[10] == 1,
          "SC fails (rd = 1) after the JIT store retired the reservation");
    check(read_u32(jit, data) == fresh && read_u32(ref, data) == fresh,
          "a failed SC leaves memory unchanged");
    same_state(ref, jit);

    // The interpreter VM reaches the same marker with the same state.
    ref.regs().pc = jit.regs().pc = sc_pc + 4;
    while (jit.pc() != branch_pc) {
        check(!ref.step(), "reference tail step");
        check(!jit.step(), "JIT tail step");
        same_state(ref, jit);
    }
    check(jit.regs().x.x[11] == 0x33, "tail marker executed in both VMs");
}

/// A cached VA translation must remain in use until the memory version changes
/// (sfence.vma / context change), for instruction fetch and data loads alike.
/// Host physical writes to a PTE deliberately do not bump the version; the JIT
/// must observe the old mapping before the fence and the new one after it.
CVMT_CASE(fast_path_stale_translation_survives_until_version_bump) {
    using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, cvm2::isa::rv64i,
                                    cvm2::isa::sv39>;
    constexpr std::uint64_t code_va = 0x1000;
    constexpr std::uint64_t code_pa = 0x5000;
    constexpr std::uint64_t data_va = 0x2000;
    constexpr std::uint64_t old_pa = 0x6000;
    constexpr std::uint64_t new_pa = 0x7000;
    constexpr std::uint64_t pte_slot = 0x3000 + 2 * 8; // VA 0x2000 is L0 index 2
    constexpr std::uint64_t old_value = 0x1122334455667788ull;
    constexpr std::uint64_t new_value = 0x99aabbccddeeff00ull;
    constexpr std::uint64_t data_leaf_flags = pte_v | pte_r | pte_w | pte_a | pte_d;

    jit_t jit(0x20000);
    check(!jit.mem().template store_phys<std::uint64_t>(0x1000, table_pte(0x2000)), "root PTE");
    check(!jit.mem().template store_phys<std::uint64_t>(0x2000, table_pte(0x3000)), "L1 PTE");
    check(!jit.mem().template store_phys<std::uint64_t>(0x3000 + 1 * 8,
              leaf_pte(code_pa, pte_v | pte_r | pte_w | pte_x | pte_a | pte_d)),
          "code leaf PTE (VA 0x1000 -> PA 0x5000)");
    check(!jit.mem().template store_phys<std::uint64_t>(pte_slot,
              leaf_pte(old_pa, data_leaf_flags)),
          "data leaf PTE initially maps VA 0x2000 to PA 0x6000");

    const std::vector<std::uint32_t> p = {
        load(9, 7, 0, 3),      // LD x9  = [x7] (old mapping)
        load(10, 7, 0, 3),     // LD x10 = [x7] (must still use old mapping)
        load(11, 7, 0, 3),     // LD x11 = [x7] (new mapping after the fence)
        0x00000063
    };
    for (std::size_t i = 0; i < p.size(); ++i)
        check(!jit.mem().template store_phys<std::uint32_t>(code_pa + i * 4, p[i]),
              "program word at physical code page");
    check(!jit.mem().template store_phys<std::uint64_t>(old_pa, old_value), "old data value");
    check(!jit.mem().template store_phys<std::uint64_t>(new_pa, new_value), "new data value");

    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.satp = (std::uint64_t{8} << 60) | 1; // Sv39, root PPN 1 -> PA 0x1000
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    jit.mem().set_ctx(ctx);
    jit.regs().x.x[7] = data_va;
    jit.regs().pc = code_va;

    check(!jit.jit_step(), "first load through the old PTE");
    check(jit.regs().x.x[9] == old_value, "first load reads the old mapping");
    check(jit.pc() == code_va + 4, "first load retires");

    // Host-physical PTE write: no write hook, no version bump (only a fence
    // would bump it). Code fetch, the cached block lookup and the data load
    // must all keep using the cached translation.
    check(!jit.mem().template store_phys<std::uint64_t>(pte_slot,
              leaf_pte(new_pa, data_leaf_flags)),
          "replace the data leaf PTE");
    const auto version_before = jit.mem().jit_version();
    check(!jit.jit_step(), "second load before the fence");
    check(jit.regs().x.x[10] == old_value,
          "second load still sees the cached old mapping (no page-table walk)");
    check(jit.pc() == code_va + 8, "second load retires from the cached translation");
    check(jit.mem().jit_version() == version_before,
          "the physical PTE write itself did not change the memory version");

    jit.mem().bump_version(); // sfence.vma equivalent
    check(jit.mem().jit_version() != version_before, "fence version bump");
    check(!jit.jit_step(), "third load after the fence");
    check(jit.regs().x.x[11] == new_value,
          "third load sees the new mapping after the version bump");
    check(jit.pc() == code_va + 12, "third load retires");
    // The host physical write notifies the JIT write hook (it just does not
    // change the memory version), which ends append contiguity. Every load
    // therefore starts its own block, while the cached VA translations stay in
    // use until the version bump below.
    check(jit.blocks_created() == 3,
          "each translated load starts its own block after the write-hook notification");
    check(jit.instructions_translated() == 3, "three loads were translated in total");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
