#include <cstdint>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using jvm = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, cvm2::isa::rv64i, cvm2::isa::c>;
    using vm = cvm2::vm<cvm2::isa::rv64i, cvm2::isa::c>;

    constexpr std::uint32_t addi(unsigned rd, unsigned rs1, int imm) {
        return ((std::uint32_t(imm) & 0xfff) << 20) | (rs1 << 15) | (rd << 7) | 0x13;
    }
    // RV64C integer-ALU encodings (see frontend/riscv/decode.hpp).
    constexpr std::uint32_t c_li(unsigned rd, int imm) {
        const auto v = static_cast<std::uint32_t>(imm) & 0x3f;
        return (2u << 13) | (((v >> 5) & 1) << 12) | (rd << 7) | ((v & 0x1f) << 2) | 1u;
    }
    constexpr std::uint32_t c_addi(unsigned rd, int imm) {
        const auto v = static_cast<std::uint32_t>(imm) & 0x3f;
        return (((v >> 5) & 1) << 12) | (rd << 7) | ((v & 0x1f) << 2) | 1u;
    }
    constexpr std::uint32_t c_add(unsigned rd, unsigned rs2) {
        return (4u << 13) | (1u << 12) | (rd << 7) | (rs2 << 2) | 2u;
    }
    constexpr std::uint32_t c_mv(unsigned rd, unsigned rs2) {
        return (4u << 13) | (rd << 7) | (rs2 << 2) | 2u;
    }
    constexpr std::uint32_t c_slli(unsigned rd, unsigned shamt) {
        return (((shamt >> 5) & 1) << 12) | (rd << 7) | ((shamt & 0x1f) << 2) | 2u;
    }
    constexpr std::uint32_t c_andi(unsigned rd_compact, int imm) {
        const auto v = static_cast<std::uint32_t>(imm) & 0x3f;
        return (4u << 13) | (((v >> 5) & 1) << 12) | (2u << 10) |
               (((rd_compact - 8) & 7) << 7) | ((v & 0x1f) << 2) | 1u;
    }
    constexpr std::uint32_t c_sub(unsigned rd_compact, unsigned rs2_compact) {
        return (4u << 13) | (3u << 10) | (((rd_compact - 8) & 7) << 7) |
               (((rs2_compact - 8) & 7) << 2) | 1u;
    }
    // RV64C C.LW / C.SW: funct3 = 010 / 110, imm[5:3] at 12:10, rs1' at 9:7,
    // imm[2] at 6, imm[6] at 5, rd'/rs2' at 4:2, quadrant 00.
    constexpr std::uint32_t c_lw(unsigned rd, unsigned rs1, unsigned imm) {
        return (2u << 13) | (((imm >> 3) & 7u) << 10) |
               (((rs1 - 8) & 7u) << 7) | (((imm >> 2) & 1u) << 6) |
               (((imm >> 6) & 1u) << 5) | (((rd - 8) & 7u) << 2);
    }
    constexpr std::uint32_t c_sw(unsigned rs2, unsigned rs1, unsigned imm) {
        return (6u << 13) | (((imm >> 3) & 7u) << 10) |
               (((rs1 - 8) & 7u) << 7) | (((imm >> 2) & 1u) << 6) |
               (((imm >> 6) & 1u) << 5) | (((rs2 - 8) & 7u) << 2);
    }

    template <class M>
    void put32(M& m, std::uint64_t pc, std::uint32_t word) {
        check(!m.mem().store(pc, word), "store test instruction word");
    }
    template <class M>
    void put16(M& m, std::uint64_t pc, std::uint16_t half) {
        check(!m.mem().store(pc, half), "store test instruction halfword");
    }

    struct snapshot {
        std::uint64_t pc = 0;
        std::uint64_t x[32]{};
    };
    std::vector<snapshot> run_ref(vm& ref, unsigned n) {
        std::vector<snapshot> out;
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

/// A mixed 32-bit/16-bit program: C.LI, C.ADDI, C.ADD, C.SUB, C.MV, C.SLLI and
/// C.ANDI all translate into one block, execution continues past them (the block
/// ends at the 32-bit branch), and interior entries at both 4-byte and 2-byte
/// aligned guest offsets work through prologue_dispatch.
CVMT_CASE(compressed_mixed_block_and_interior_entries) {
    constexpr std::uint64_t start = 0x1000;
    vm ref(0x10000);
    jvm jit(0x10000);
    auto both = [&](std::uint64_t pc, std::uint32_t word) {
        put32(ref, pc, word);
        put32(jit, pc, word);
    };
    auto both16 = [&](std::uint64_t pc, std::uint16_t half) {
        put16(ref, pc, half);
        put16(jit, pc, half);
    };
    both(start + 0, addi(8, 0, 9));          // x8 = 9
    both16(start + 4, static_cast<std::uint16_t>(c_li(9, 5)));   // x9 = 5
    both16(start + 6, static_cast<std::uint16_t>(c_add(9, 8)));  // x9 = 14
    both16(start + 8, static_cast<std::uint16_t>(c_addi(9, -4))); // x9 = 10
    both16(start + 10, static_cast<std::uint16_t>(c_sub(9, 8))); // x9 = 1
    both16(start + 12, static_cast<std::uint16_t>(c_mv(10, 9))); // x10 = 1
    both16(start + 14, static_cast<std::uint16_t>(c_slli(10, 3))); // x10 = 8
    both16(start + 16, static_cast<std::uint16_t>(c_andi(10, 10))); // x10 = 8
    both(start + 18, addi(11, 10, 1));       // x11 = 9
    both(start + 22, 0x00000063);            // terminating branch
    constexpr unsigned straight = 9;

    ref.regs().pc = start;
    const auto expect = run_ref(ref, static_cast<unsigned>(straight) + 1);
    jit.regs().pc = start;
    for (unsigned i = 0; i <= straight; ++i) {
        check(!jit.step(), "JIT compressed warm-up step");
        matches(expect[i], jit);
    }
    check(jit.regs().x.x[8] == 9 && jit.regs().x.x[9] == 1 &&
              jit.regs().x.x[10] == 8 && jit.regs().x.x[11] == 9,
          "compressed ALU semantics match the interpreter");
    check(jit.blocks_created() == 1, "32-bit and 16-bit instructions share one block");
    check(jit.instructions_translated() == straight,
          "all compressed ALU instructions were translated");
    check(jit.jit_fallbacks() == 1, "only the 32-bit branch falls back");

    // Whole block from the start retires the nine translated instructions.
    jit.regs().pc = start;
    check(!jit.jit_step(), "cached mixed-length block runs");
    check(jit.last_steps() == straight, "block retires all nine instructions across 2/4-byte lengths");
    check(jit.last_total_steps() == straight, "no interpreter fallback on the fast path");
    check(jit.pc() == start + 22, "block exit pc uses the last instruction length");

    // Interior entry at a 2-byte aligned offset (0x100a, C.SUB).
    const auto before = expect.back();
    ref.regs().pc = start + 10;
    const auto tail = run_ref(ref, 5);
    jit.regs().pc = start + 10;
    check(!jit.jit_step(), "interior entry at a 2-byte aligned guest offset");
    check(jit.last_steps() == 5, "suffix from C.SUB retires five instructions");
    matches(tail.back(), jit);
    check(before.pc == start + 22, "warm-up ended at the branch");

    // Interior entry at a 2-byte aligned offset that is not 4-byte aligned.
    ref.regs().pc = start + 14;   // C.SLLI (offset 14)
    const auto tail2 = run_ref(ref, 3);   // C.SLLI, C.ANDI, ADDI
    jit.regs().pc = start + 14;
    check(!jit.jit_step(), "interior entry at offset 14");
    check(jit.last_steps() == 3, "suffix from C.SLLI retires three instructions");
    matches(tail2.back(), jit);
}

/// A block made exclusively of 16-bit instructions: append contiguity advances
/// by each instruction's real length (2), not by a hardcoded 4.
CVMT_CASE(compressed_only_block) {
    constexpr std::uint64_t start = 0x2000;
    vm ref(0x10000);
    jvm jit(0x10000);
    auto both16 = [&](std::uint64_t pc, std::uint16_t half) {
        put16(ref, pc, half);
        put16(jit, pc, half);
    };
    both16(start + 0, static_cast<std::uint16_t>(c_li(8, 3)));   // x8 = 3
    both16(start + 2, static_cast<std::uint16_t>(c_addi(8, 4))); // x8 = 7
    both16(start + 4, static_cast<std::uint16_t>(c_add(8, 8)));  // x8 = 14
    both16(start + 6, static_cast<std::uint16_t>(c_addi(8, 1))); // x8 = 15
    put32(ref, start + 8, 0x00000063);
    put32(jit, start + 8, 0x00000063);
    constexpr unsigned straight = 4;

    ref.regs().pc = start;
    const auto expect = run_ref(ref, straight + 1);
    jit.regs().pc = start;
    for (unsigned i = 0; i <= straight; ++i) {
        check(!jit.step(), "JIT compressed-only warm-up step");
        matches(expect[i], jit);
    }
    check(jit.regs().x.x[8] == 15, "compressed-only block computed the expected value");
    check(jit.blocks_created() == 1 && jit.instructions_translated() == straight,
          "the compressed-only block is appended one 2-byte instruction at a time");
    jit.regs().pc = start;
    check(!jit.jit_step(), "cached compressed-only block runs");
    check(jit.last_steps() == straight, "four compressed instructions retire in one block");
    check(jit.pc() == start + 8, "pc after the compressed block is start+8");
}

/// Page-boundary instruction fetches:
///  - a 16-bit instruction at page offset 4094 is translated and executed in
///    JIT (no cross-page 32-bit fetch), and exits into the next page;
///  - a 32-bit instruction at offset 4092 still fits and is translated;
///  - a 32-bit instruction starting at offset 4094 crosses the page and falls
///    back to the interpreter.
CVMT_CASE(compressed_page_boundary_fetches) {
    constexpr std::uint64_t page1 = 0x2000;
    vm ref(0x10000);
    jvm jit(0x10000);

    // 16-bit C.LI at the very end of the page 0x2000, followed by a 32-bit
    // instruction on the next page.
    put16(ref, page1 + 0x0ffe, static_cast<std::uint16_t>(c_li(12, 7)));
    put16(jit, page1 + 0x0ffe, static_cast<std::uint16_t>(c_li(12, 7)));
    put32(ref, page1 + 0x1000, addi(13, 12, 1));
    put32(jit, page1 + 0x1000, addi(13, 12, 1));

    ref.regs().pc = page1 + 0x0ffe;
    jit.regs().pc = page1 + 0x0ffe;
    check(!ref.step(), "interpreter executes the page-end compressed instruction");
    check(!jit.jit_step(), "JIT translates a 16-bit instruction at offset 4094");
    check(jit.last_steps() == 1, "page-end compressed instruction retired in JIT");
    check(jit.jit_fallbacks() == 0, "no interpreter fallback for the page-end 16-bit fetch");
    check(jit.regs().x.x[12] == 7, "page-end compressed instruction executed");
    check(ref.pc() == jit.pc() && jit.pc() == page1 + 0x1000,
          "block exit crosses the page boundary to 0x3000");
    check(!jit.jit_step(), "next page instruction is translated in a new block");
    check(!ref.step(), "interpreter executes the next-page instruction");
    check(jit.regs().x.x[13] == 8 && ref.regs().x.x[13] == 8,
          "cross-page block chain matches interpreter");
    check(jit.last_steps() == 1, "next-page instruction retired in JIT");

    // A 32-bit instruction at offset 4092 fits entirely in the page.
    put32(ref, 0x4ffc, addi(14, 0, 6));
    put32(jit, 0x4ffc, addi(14, 0, 6));
    jit.regs().pc = 0x4ffc;
    check(!jit.jit_step(), "32-bit instruction at offset 4092 is translated");
    check(jit.last_steps() == 1 && jit.regs().x.x[14] == 6,
          "page-end 32-bit instruction executed in JIT");

    // A 32-bit instruction whose two halves straddle 0x3ffe/0x4000 must fall
    // back rather than issuing a cross-page 32-bit host fetch.
    constexpr std::uint32_t word = addi(15, 0, 5);   // low 16 bits end in 0b11
    put16(ref, 0x3ffe, static_cast<std::uint16_t>(word & 0xffff));
    put16(ref, 0x4000, static_cast<std::uint16_t>(word >> 16));
    put16(jit, 0x3ffe, static_cast<std::uint16_t>(word & 0xffff));
    put16(jit, 0x4000, static_cast<std::uint16_t>(word >> 16));
    ref.regs().pc = 0x3ffe;
    jit.regs().pc = 0x3ffe;
    check(!ref.step(), "interpreter fetches the cross-page 32-bit instruction");
    check(!jit.jit_step(), "JIT falls back for a cross-page 32-bit instruction");
    check(jit.last_steps() == 0, "cross-page fallback reports no JIT retirement");
    check(jit.last_total_steps() == 1, "interpreter fallback retired one instruction");
    check(ref.pc() == jit.pc() && jit.pc() == 0x4002,
          "cross-page fallback leaves pc after the 4-byte instruction");
    check(ref.regs().x.x[15] == jit.regs().x.x[15] && jit.regs().x.x[15] == 5,
          "cross-page fallback executed the instruction");
}

/// A translated compressed load whose data page is not yet in the JIT VA table
/// must take the exit_tlb_miss path, run once in the interpreter, and have the
/// data page refilled so the next pass executes the compressed load in JIT code.
/// `is_memory_instruction` used to require length == 4, which left C.LW/C.SW
/// permanently on the interpreter fallback path for cold data pages.
CVMT_CASE(compressed_load_cold_data_page_is_refilled) {
    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint64_t data_a = 0x10000;
    constexpr std::uint64_t data_b = 0x12000;
    jvm jit(0x40000);
    // addi x10,x10,1 ; c.lw x9,0(x8) ; addi x11,x9,5 ; addi x12,x10,1 ; self-branch
    put32(jit, start + 0, addi(10, 10, 1));
    put16(jit, start + 4, static_cast<std::uint16_t>(c_lw(9, 8, 0)));
    put32(jit, start + 6, addi(11, 9, 5));
    put32(jit, start + 10, addi(12, 10, 1));
    put32(jit, start + 14, 0x00000063u);
    check(!jit.mem().store<std::uint32_t>(data_a, 0x11), "seed data page A");
    check(!jit.mem().store<std::uint32_t>(data_b, 0x22), "seed data page B");
    for (unsigned i = 0; i < 32; ++i)
        jit.regs().x.x[i] = 0;
    jit.regs().x.x[8] = data_a; // C.LW address register
    jit.regs().pc = start;

    // Build the single block incrementally while x8 points at data page A.
    for (unsigned i = 0; i < 4; ++i)
        check(!jit.step(), "warm-up step translates one more instruction");
    check(jit.pc() == start + 14, "warm-up reached the self-branch");
    check(jit.blocks_created() == 1 && jit.instructions_translated() == 4,
          "one block contains addi/C.LW/addi/addi");
    check(jit.regs().x.x[9] == 0x11 && jit.regs().x.x[11] == 0x16,
          "C.LW loaded from data page A during warm-up");

    // Point x8 at a brand-new, never-resolved data page and re-enter the block
    // at its first instruction: C.LW deterministically misses the JIT TLB.
    jit.regs().x.x[8] = data_b;
    jit.regs().pc = start;
    const auto entries_before = jit.jit_entries();
    check(!jit.jit_step(), "first pass over the cold compressed load");
    check(jit.last_steps() == 1,
          "addi before C.LW retired in JIT, the load did not");
    check(jit.last_total_steps() == 2,
          "the faulting C.LW ran once in the interpreter");
    check(jit.pc() == start + 6, "pc advanced past the compressed load");
    check(jit.regs().x.x[9] == 0x22, "C.LW loaded from data page B");
    check(jit.jit_entries() == entries_before + 1, "one JIT block entry");
    check(jit.blocks_created() == 1 && jit.instructions_translated() == 4,
          "the cold miss did not translate a duplicate block");

    // The refill done by refill_faulting_memory_instruction must now let the
    // compressed load execute inside the block on the very next full pass.
    jit.regs().pc = start;
    check(!jit.jit_step(), "second pass over the refilled compressed load");
    check(jit.last_steps() == 4,
          "addi/C.LW/addi/addi all retired in JIT after the data-TLB refill");
    check(jit.last_total_steps() == 4, "no interpreter fallback on the second pass");
    check(jit.pc() == start + 14, "second pass reaches the self-branch");
    check(jit.regs().x.x[9] == 0x22 && jit.regs().x.x[11] == 0x27 &&
              jit.regs().x.x[12] == 4,
          "compressed load and following ALU saw data page B");
}

/// C.SW on a cold data page follows the same exit_tlb_miss refill path; the
/// store must still be performed exactly once by the interpreter fallback and
/// then execute in JIT code on the next pass.
CVMT_CASE(compressed_store_cold_data_page_is_refilled) {
    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint64_t data = 0x14000;
    jvm jit(0x40000);
    // addi x10,x10,1 ; c.sw x9,0(x8) ; addi x11,x10,1 ; self-branch
    put32(jit, start + 0, addi(10, 10, 1));
    put16(jit, start + 4, static_cast<std::uint16_t>(c_sw(9, 8, 0)));
    put32(jit, start + 6, addi(11, 10, 1));
    put32(jit, start + 10, 0x00000063u);
    // Make both data pages resident in guest RAM (but absent from the JIT VA
    // table): jit_query_page only resolves resident RAM pages.
    check(!jit.mem().store<std::uint32_t>(data, 0), "touch data page A");
    check(!jit.mem().store<std::uint32_t>(0x16000, 0), "touch data page B");
    for (unsigned i = 0; i < 32; ++i)
        jit.regs().x.x[i] = 0;
    jit.regs().x.x[8] = data;
    jit.regs().x.x[9] = 0xabcd1234u;
    jit.regs().pc = start;
    for (unsigned i = 0; i < 3; ++i)
        check(!jit.step(), "warm-up step translates one more instruction");
    check(jit.pc() == start + 10, "warm-up reached the self-branch");

    // A second cold page, used for the first executed store.
    constexpr std::uint64_t data_b = 0x16000;
    jit.regs().x.x[8] = data_b;
    jit.regs().pc = start;
    check(!jit.jit_step(), "first pass over the cold compressed store");
    check(jit.last_steps() == 1 && jit.last_total_steps() == 2,
          "C.SW exited before retiring and ran once in the interpreter");
    check(jit.pc() == start + 6, "pc advanced past the compressed store");
    std::uint32_t word = 0;
    check(!jit.mem().read(data_b, &word, sizeof(word)) && word == 0xabcd1234u,
          "the interpreter fallback wrote data page B once");

    jit.regs().pc = start;
    check(!jit.jit_step(), "second pass over the refilled compressed store");
    check(jit.last_steps() == 3 && jit.last_total_steps() == 3,
          "C.SW and the following ALU now retire in JIT");
    check(jit.pc() == start + 10, "second pass reaches the self-branch");
    check(jit.regs().x.x[11] == 4, "following ALU observed the store's retirement");
    check(!jit.mem().read(data_b, &word, sizeof(word)) && word == 0xabcd1234u,
          "the JIT-executed compressed store wrote the same value");
}

/// A compressed load sitting at the very end of a guest page (offset 4094) can
/// still be re-decoded from the cached code page when its data page misses: the
/// refill helper fetches the 16-bit encoding instead of giving up on the
/// cross-page 32-bit case.
CVMT_CASE(compressed_load_at_page_end_cold_data_page_is_refilled) {
    constexpr std::uint64_t start = 0x1ffe; // last halfword of the 0x1000 page
    constexpr std::uint64_t next = 0x2000;
    constexpr std::uint64_t data_a = 0x10000;
    constexpr std::uint64_t data_b = 0x12000;
    jvm jit(0x40000);
    // c.lw x9,0(x8) at 0x1ffe ; addi x11,x9,5 at 0x2000 ; self-branch at 0x2004
    put16(jit, start, static_cast<std::uint16_t>(c_lw(9, 8, 0)));
    put32(jit, 0x2000, addi(11, 9, 5));
    put32(jit, 0x2004, 0x00000063u);
    check(!jit.mem().store<std::uint32_t>(data_a, 0x11), "seed data page A");
    check(!jit.mem().store<std::uint32_t>(data_b, 0x22), "seed data page B");
    for (unsigned i = 0; i < 32; ++i)
        jit.regs().x.x[i] = 0;
    jit.regs().x.x[8] = data_a;
    jit.regs().pc = start;

    check(!jit.step(), "warm-up page-end C.LW");
    check(jit.pc() == next && jit.last_steps() == 1 && jit.regs().x.x[9] == 0x11,
          "page-end C.LW retired in JIT during warm-up");
    check(!jit.step(), "warm-up following addi");
    check(jit.pc() == 0x2004 && jit.last_steps() == 1 && jit.regs().x.x[11] == 0x16,
          "instruction on the next page retired in JIT");

    jit.regs().x.x[8] = data_b; // brand-new, never-resolved data page
    jit.regs().pc = start;
    check(!jit.jit_step(), "first pass over the cold page-end C.LW");
    check(jit.last_steps() == 0 && jit.last_total_steps() == 1,
          "the page-end C.LW did not retire in JIT and ran once in the interpreter");
    check(jit.pc() == next && jit.regs().x.x[9] == 0x22,
          "interpreter fallback loaded from data page B and advanced past the page");

    jit.regs().pc = start;
    check(!jit.jit_step(), "second pass over the refilled page-end C.LW");
    check(jit.last_steps() == 1 && jit.last_total_steps() == 1,
          "page-end C.LW now retires in JIT after the two-byte refill");
    check(jit.pc() == next, "page-end C.LW advances to the next page");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
