#include <cstdint>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "cvm2/jit/memory/write_hook.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using tag = cvm2::isa::rv64i;
    using jvm = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, tag>;
    using vm = cvm2::vm<tag>;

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

    template <class M>
    void write_u32(M& m, std::uint64_t pa, std::uint32_t v) {
        check(!m.mem().write(pa, &v, sizeof(v)), "host physical write");
    }

    struct snapshot {
        std::uint64_t pc = 0;
        std::uint64_t x[32]{};
    };

    /// Run the plain interpreter VM *before* (or entirely separately from) the
    /// JIT VM. The write-hook registry is process-global, so stepping another
    /// memory instance that writes the same PA numbers while the JIT is running
    /// would spuriously invalidate the JIT's blocks; recording interpreter
    /// snapshots first keeps the JIT's block layout deterministic.
    std::vector<snapshot> run_ref(vm& ref, unsigned n) {
        std::vector<snapshot> out;
        out.reserve(n);
        for (unsigned i = 0; i < n; ++i) {
            check(!ref.step(), "interpreter step");
            snapshot s;
            s.pc = ref.pc();
            for (unsigned k = 0; k < 32; ++k)
                s.x[k] = ref.regs().x.x[k];
            out.push_back(s);
        }
        return out;
    }

    void matches(const snapshot& s, const jvm& jit) {
        check(s.pc == jit.pc(), "pc equivalence");
        for (unsigned i = 0; i < 32; ++i)
            check(s.x[i] == jit.regs().x.x[i], "register equivalence");
    }
}

/// Warm-up builds blocks that contain the load/store instructions; the second
/// pass executes them inline from the JIT TLB (no interpreter fallback) and a
/// hit load continues to the following ALU instructions in the same block.
CVMT_CASE(load_store_jit_tlb_fast_path) {
    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint64_t data = 0x10000;
    const std::vector<std::uint32_t> p = {
        lui(5, 0x10),                 // x5 = 0x10000
        addi(6, 0, 0x123),
        addi(7, 0, 0x456),
        store(6, 5, 0, 2),            // sw x6, 0(x5)
        store(7, 5, 4, 2),            // sw x7, 4(x5)
        load(8, 5, 0, 2),             // lw x8, 0(x5)
        load(9, 5, 4, 2),             // lw x9, 4(x5)
        addi(10, 8, 1),
        addi(11, 9, 2),
        op(12, 10, 11, 0),
        addi(13, 12, 3),
        0x00000063,                   // terminating self branch (interpreter)
    };
    constexpr unsigned straight = 11;      // p[0..10] are JIT-translatable
    constexpr std::uint64_t branch_pc = start + straight * 4;

    vm ref(0x40000);
    jvm jit(0x40000);
    check(cvm2::jit::active_write_hooks() >= 1, "jit_vm registers a write hook");
    load_program(ref, start, p);
    load_program(jit, start, p);
    // Touch the data page once so it is resident RAM; jit_query_page (and thus
    // the JIT data TLB) only accepts resident pages. A real first touch on a
    // fresh page is a TLB miss handled by the interpreter fallback path (see the
    // dedicated TLB-miss case below).
    write_u32(jit, data + 0x100, 0);

    // Reference interpreter pass first (see run_ref).
    ref.regs().pc = start;
    const auto expect = run_ref(ref, static_cast<unsigned>(p.size()));

    // Sequential warm-up: every call either translates/appends one instruction
    // and runs it, including the native branch terminator.
    jit.regs().pc = start;
    for (unsigned i = 0; i < p.size(); ++i) {
        check(!jit.step(), "JIT warm-up step");
        matches(expect[i], jit);
    }
    check(jit.jit_fallbacks() == 0, "the terminating branch uses native JIT code");
    check(jit.instructions_translated() >= straight,
          "all straight-line instructions including loads/stores enter blocks");
    check(jit.blocks_created() == 1,
          "stores to a data page with no translated code continue in the same block");
    check(read_u32(jit, data) == 0x123 && read_u32(jit, data + 4) == 0x456,
          "JIT stores wrote RAM");
    check(read_u32(ref, data) == read_u32(jit, data) &&
              read_u32(ref, data + 4) == read_u32(jit, data + 4),
          "store memory matches interpreter");

    // Second pass from the start: one cached block holds all eleven straight-line
    // instructions. Both stores target a data page without code, so the emitter's
    // page_code_flags check lets them continue in-block; the loads and the ALU
    // after them retire in the same JIT entry instead of ending at a store exit.
    const auto fallbacks_before = jit.jit_fallbacks();
    ref.regs().pc = start;
    const auto again = run_ref(ref, straight);

    jit.set_jit_stop_pc(branch_pc);
    jit.regs().pc = start;
    check(!jit.jit_step(), "run the whole straight-line block");
    jit.set_jit_stop_pc(~std::uint64_t{0});
    check(jit.last_steps() == straight + 1,
          "stores continue and the native branch retires after the ALU suffix");
    check(jit.last_total_steps() == straight + 1, "the full block needs no interpreter step");
    check(jit.pc() == branch_pc, "block ends at the branch");
    check(jit.jit_fallbacks() == fallbacks_before, "inline loads/stores never fall back");
    check(jit.blocks_created() == 1, "the second pass reused the cached block");
    matches(again.back(), jit);
    for (std::uint64_t off = 0; off < 8; off += 4)
        check(read_u32(ref, data + off) == read_u32(jit, data + off),
              "data memory equivalence after second pass");
}

/// A memory-version bump clears the JIT VA table. The already translated block
/// refills the cold data entry from its in-block retry stub and continues.
CVMT_CASE(load_store_tlb_miss_refills_and_falls_back) {
    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint64_t data = 0x10000;
    const std::vector<std::uint32_t> p = {
        lui(5, 0x10),          // 0x1000
        addi(6, 0, 0x123),     // 0x1004
        store(6, 5, 0, 2),     // 0x1008  sw x6, 0(x5)
        load(8, 5, 0, 2),      // 0x100c  lw x8, 0(x5)
        addi(9, 8, 0),         // 0x1010  x9 = x8
        0x00000063,            // 0x1014  branch
    };
    constexpr std::uint64_t branch_pc = start + 20;

    vm ref(0x40000);
    jvm jit(0x40000);
    load_program(ref, start, p);
    load_program(jit, start, p);
    // Make the data page resident so the warm-up stores/loads take the JIT TLB
    // fast path; the later host write is what forces the version-bump miss.
    write_u32(jit, data + 0x100, 0);

    ref.regs().pc = start;
    const auto expect = run_ref(ref, static_cast<unsigned>(p.size()));

    // Warm up one block through [lui, addi, sw, lw, addi, native branch].
    jit.regs().pc = start;
    for (unsigned i = 0; i < p.size(); ++i) {
        check(!jit.step(), "JIT warm-up step");
        matches(expect[i], jit);
    }
    check(jit.pc() == branch_pc, "warm-up reached the branch");
    check(jit.regs().x.x[8] == 0x123 && jit.regs().x.x[9] == 0x123,
          "warm-up load produced the expected value");
    const auto fallbacks_before = jit.jit_fallbacks();
    check(fallbacks_before == 0, "native branch warm-up has no interpreter fallback");

    // Host write to a scratch word on the data page: bumps the memory/JIT
    // generation (clearing the VA table on the next entry) and notifies the
    // write hook, which must not invalidate the code blocks on the code page.
    write_u32(jit, data + 0x100, 0);
    const auto blocks_before = jit.blocks_created();

    jit.set_jit_stop_pc(branch_pc);
    jit.regs().pc = start;
    check(!jit.jit_step(), "block refills and retries the store TLB miss");
    jit.set_jit_stop_pc(~std::uint64_t{0});
    check(jit.last_steps() == 6, "all translated instructions including branch retire in JIT after refill");
    check(jit.last_total_steps() == 6, "successful refill and native branch need no interpreter step");
    check(jit.pc() == branch_pc, "retried store continues through the block");
    check(read_u32(jit, data) == 0x123, "the retried inline store wrote RAM");
    check(jit.jit_fallbacks() == fallbacks_before,
          "an internal fallback for an unexecuted JIT instruction is not a pure fallback");
    check(jit.blocks_created() == blocks_before, "the data-page write kept code blocks");

    // Re-enter at the start: the now warm data TLB hits directly.
    jit.set_jit_stop_pc(branch_pc);
    jit.regs().pc = start;
    check(!jit.jit_step(), "store block runs inline after refill");
    jit.set_jit_stop_pc(~std::uint64_t{0});
    check(jit.last_steps() == 6, "store, load, ALU and native branch retire on the warm path");
    check(jit.last_total_steps() == 6, "no interpreter step on the inline rerun");
    check(jit.pc() == branch_pc, "inline store continues through load/ALU to the branch");

    // Compare the complete result with the interpreter from the same start.
    ref.regs().pc = start;
    const auto again = run_ref(ref, 5);
    matches(again.back(), jit);
    check(read_u32(ref, data) == read_u32(jit, data), "data matches interpreter");
}

/// A JIT store that targets an already-translated instruction of its own block
/// invalidates that block. Re-entering from the start re-translates the modified
/// bytes and executes the new instruction instead of the stale translation.
CVMT_CASE(load_store_self_modifying_store_invalidates_block) {
    constexpr std::uint64_t start = 0x1000;
    // x6 = encoding of "addi x7, x0, 5" = 0x00500393.
    const std::vector<std::uint32_t> p = {
        lui(5, 1),                // 0x1000: x5 = 0x1000 (this code page)
        lui(6, 0x00500),          // 0x1004: x6 = 0x00500000
        addi(7, 0, 1),            // 0x1008: target instruction (initially x7 = 1)
        addi(6, 6, 0x393),        // 0x100c: x6 = 0x00500393
        store(6, 5, 8, 2),        // 0x1010: sw x6, 8(x5) -> overwrite 0x1008
        addi(8, 7, 0),            // 0x1014: x8 = x7
        0x00000063,               // 0x1018: terminating branch
    };
    vm ref(0x40000);
    jvm jit(0x40000);
    load_program(ref, start, p);
    load_program(jit, start, p);

    // First pass: the store overwrites the target instruction 0x1008 that was
    // already translated as part of the store's own block. The block (and the
    // store's translated bytes) is invalidated right after the store retires.
    ref.regs().pc = start;
    const auto expect = run_ref(ref, static_cast<unsigned>(p.size()));
    jit.regs().pc = start;
    for (unsigned i = 0; i < p.size(); ++i) {
        check(!jit.step(), "JIT first pass step");
        matches(expect[i], jit);
    }
    check(jit.regs().x.x[7] == 1 && jit.regs().x.x[8] == 1,
          "first pass executed the original target instruction");
    check(ref.regs().x.x[7] == 1 && ref.regs().x.x[8] == 1,
          "interpreter first pass matches original code");
    check(read_u32(jit, start + 8) == 0x00500393,
          "JIT store patched the target instruction word");
    const auto blocks_after_first = jit.blocks_created();

    // Second pass from the start: the patched word at 0x1008 must be treated as
    // "addi x7, x0, 5", not as the stale translated "addi x7, x0, 1".
    ref.regs().pc = start;
    const auto again = run_ref(ref, static_cast<unsigned>(p.size()));
    jit.regs().pc = start;
    for (unsigned i = 0; i < p.size(); ++i) {
        check(!jit.step(), "JIT second pass step");
        matches(again[i], jit);
    }
    check(jit.regs().x.x[7] == 5, "second pass executed the patched instruction");
    check(jit.regs().x.x[8] == 5, "following instruction observed the patched value");
    check(jit.blocks_created() > blocks_after_first,
          "the self-modifying store forced a fresh translation of the block");
}

/// Host writes through the memory facade notify the JIT write hook:
///  - overwriting translated instruction bytes invalidates all intersecting
///    blocks, so a re-entry executes the new code;
///  - writing data on the same 4K page outside every block's instruction range
///    keeps the block alive (no re-translation).
CVMT_CASE(load_store_host_write_invalidation) {
    constexpr std::uint64_t start = 0x2000;
    std::vector<std::uint32_t> p;
    for (unsigned i = 1; i <= 8; ++i)
        p.push_back(addi(i, 0, static_cast<int>(i)));
    p.push_back(0x00000063);
    constexpr unsigned straight = 8;
    constexpr std::uint64_t branch_pc = start + straight * 4;

    vm ref(0x40000);
    jvm jit(0x40000);
    load_program(ref, start, p);
    load_program(jit, start, p);

    ref.regs().pc = start;
    const auto expect = run_ref(ref, straight);
    jit.regs().pc = start;
    for (unsigned i = 0; i < straight; ++i) {
        check(!jit.step(), "JIT warm-up step");
        matches(expect[i], jit);
    }
    check(jit.blocks_created() == 1, "straight-line warm-up builds one block");
    check(jit.instructions_translated() == straight, "eight instructions translated");

    // Full block run from the start.
    jit.regs().pc = start;
    check(!jit.jit_step(), "cached block executes");
    check(jit.last_steps() == straight, "full block retires all eight instructions");
    check(jit.pc() == branch_pc, "full block exits at the branch");

    // Host overwrites instruction 0 through the memory facade (guest store
    // path). The write hook must invalidate the block containing it.
    check(!jit.mem().store(start, addi(1, 0, 77)), "host stores new first instruction");
    jit.regs().pc = start;
    check(!jit.jit_step(), "re-translated first instruction executes");
    check(jit.regs().x.x[1] == 77, "host-written instruction is observed");
    check(jit.last_steps() == 1, "the invalidated block is re-created from one instruction");
    check(jit.blocks_created() == 2, "the intersecting host write removed the old block");

    // Rebuild the rest of the block by stepping to the branch again.
    for (unsigned i = 1; i < straight; ++i)
        check(!jit.jit_step(), "append the remaining instructions");
    check(jit.pc() == branch_pc, "rebuilt block exits at the branch");
    jit.regs().pc = start;
    check(!jit.jit_step(), "rebuilt block executes from the start");
    check(jit.last_steps() == straight, "rebuilt block has all eight instructions again");
    check(jit.regs().x.x[1] == 77, "new first instruction remains in the rebuilt block");
    const auto blocks_before_data_write = jit.blocks_created();

    // Data write on the same page, well outside the block's instruction range.
    check(!jit.mem().store(start + 0x800, std::uint32_t{0xdeadbeef}),
          "host writes data on the code page");
    check(read_u32(jit, start + 0x800) == 0xdeadbeef, "data write landed");
    check(jit.blocks_created() == blocks_before_data_write,
          "a non-intersecting data write does not invalidate any block");
    jit.regs().pc = start;
    check(!jit.jit_step(), "block still executes after the data write");
    check(jit.last_steps() == straight, "block was kept (no retranslation)");
    check(jit.pc() == branch_pc, "kept block exits at the branch");

    // Public host data writes and device DMA both preserve the global
    // translation generation while precisely notifying code-page watchers.
    const auto version_before_host_write = jit.mem().jit_version();
    const std::uint32_t host_instruction = addi(1, 0, 91);
    check(!jit.mem().write(start, &host_instruction, sizeof(host_instruction)),
          "public host write overwrites translated instruction bytes");
    check(jit.mem().jit_version() == version_before_host_write,
          "public code write does not advance global JIT generation");
    jit.regs().pc = start;
    check(!jit.jit_step(), "public host write invalidated block translates again");
    check(jit.regs().x.x[1] == 91, "JIT observes instruction written by public host write");
    check(jit.blocks_created() > blocks_before_data_write,
          "public code write invalidated the intersecting block");

    const auto version_before_dma = jit.mem().jit_version();
    const std::uint32_t dma_instruction = addi(1, 0, 77);
    check(!jit.mem().write_dma(start, &dma_instruction, sizeof(dma_instruction)),
          "DMA overwrites translated instruction bytes");
    check(jit.mem().jit_version() == version_before_dma,
          "DMA code write does not advance global JIT generation");
    jit.regs().pc = start;
    check(!jit.jit_step(), "DMA-invalidated block translates again");
    check(jit.regs().x.x[1] == 77, "JIT observes instruction written by DMA");
}

/// The write-hook registration is filtered by memory-instance source id: writes
/// performed through another VM's memory (a reference interpreter running a
/// different program that happens to write the same physical addresses) must
/// not invalidate this JIT VM's cached blocks.
CVMT_CASE(load_store_write_hook_source_filtered) {
    constexpr std::uint64_t start = 0x1000;
    const std::vector<std::uint32_t> jit_prog = {
        addi(1, 0, 1), addi(2, 0, 2), addi(3, 0, 3), addi(4, 0, 4), 0x00000063,
    };
    jvm jit(0x40000);
    load_program(jit, start, jit_prog);
    jit.regs().pc = start;
    for (unsigned i = 0; i < 4; ++i)
        check(!jit.step(), "JIT warm-up step");
    check(jit.blocks_created() == 1 && jit.instructions_translated() == 4,
          "four ALU instructions share one block");

    // A second VM with its own memory: its store writes PA 0x1008, which is an
    // instruction address inside the JIT VM's block.
    vm ref(0x40000);
    load_program(ref, start, {lui(5, 1), addi(6, 0, 5), store(6, 5, 8, 2), 0x00000063});
    check(jit.mem().jit_source_id() != ref.mem().jit_source_id(),
          "different memory instances have different source ids");
    ref.regs().pc = start;
    for (unsigned i = 0; i < 3; ++i)
        check(!ref.step(), "reference interpreter step");
    check(read_u32(ref, start + 8) == 5, "reference store wrote its own memory");

    check(jit.blocks_created() == 1, "the other VM's write did not invalidate JIT blocks");
    jit.regs().pc = start;
    check(!jit.jit_step(), "JIT block still runs");
    check(jit.last_steps() == 4, "JIT block survived another VM's write at the same PA");
    check(jit.regs().x.x[1] == 1 && jit.regs().x.x[4] == 4, "JIT block result is correct");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
