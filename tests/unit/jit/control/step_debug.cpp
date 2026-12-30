#include <cstdint>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/debug/debug.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using tag = cvm2::isa::rv64i;
    using jvm = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, tag>;
    using cvm2::debug::stop;

    constexpr std::uint32_t addi(unsigned rd, unsigned rs1, int imm) {
        return ((std::uint32_t(imm) & 0xfff) << 20) | (rs1 << 15) | (rd << 7) | 0x13;
    }
    constexpr std::uint32_t branch(unsigned f3, unsigned rs1, unsigned rs2, int imm) {
        const auto v = static_cast<std::uint32_t>(imm);
        return (((v >> 12) & 1) << 31) | (((v >> 5) & 0x3f) << 25) | (rs2 << 20) |
               (rs1 << 15) | (f3 << 12) | (((v >> 1) & 0xf) << 8) |
               (((v >> 11) & 1) << 7) | 0x63;
    }

    template <class M>
    void load_program(M& m, std::uint64_t pc, const std::vector<std::uint32_t>& words) {
        for (std::size_t i = 0; i < words.size(); ++i)
            check(!m.mem().store(pc + i * 4, words[i]), "store test instruction");
    }
}

/// `run_until` stops at the requested pc at a block boundary and `report.steps`
/// charges every instruction the last block entry retired, not one per call.
CVMT_CASE(step_debug_run_until_straight_line_budget) {
    constexpr std::uint64_t start = 0x1000;
    std::vector<std::uint32_t> p;
    for (unsigned i = 1; i <= 8; ++i)
        p.push_back(addi(i, 0, static_cast<int>(i * 3)));
    p.push_back(0x00000063);
    constexpr std::uint64_t stop_pc = start + 8 * 4;

    jvm jit(0x40000);
    load_program(jit, start, p);
    jit.regs().pc = start;

    // Cold cache: each call translates one instruction, so the stop pc is seen
    // after exactly eight steps.
    auto cold = cvm2::debug::run_until(jit, stop_pc, 1000);
    check(cold.how == stop::reached, "cold run reaches the stop pc");
    check(cold.steps == 8, "cold run retires eight instructions");
    check(jit.pc() == stop_pc, "cold run stopped before executing the branch");
    check(jit.regs().x.x[8] == 24, "the eighth ALU instruction retired");

    // Warm cache: one jit_step executes the whole 8-instruction block. The debug
    // loop must charge 8 steps for that single call.
    jit.regs().pc = start;
    auto warm = cvm2::debug::run_until(jit, stop_pc, 1000);
    check(warm.how == stop::reached, "warm run reaches the stop pc");
    check(warm.steps == 8, "warm run charges all instructions in the block");
    check(jit.last_steps() == 8, "the final call retired the full block in JIT");
    check(jit.last_total_steps() == 8, "no interpreter fallback in the warm run");

    // Budget is checked at block boundaries (plan 19A): one block entry may
    // overshoot max_steps, but report.steps still counts what really retired.
    jit.regs().pc = start;
    auto budget = cvm2::debug::run_until(jit, stop_pc, 3);
    check(budget.how == stop::budget, "a small budget stops at the block boundary");
    check(budget.steps == 8, "budget report reflects the retired block, not the budget");
    check(jit.pc() == stop_pc, "budget run still completed the block");
}

/// A loop whose branch is interpreted and whose ALU body is one JIT block.
/// `report.steps` must count interpreted branch retirements as well.
CVMT_CASE(step_debug_run_until_loop_and_fallback) {
    constexpr std::uint64_t start = 0x1000;
    const std::vector<std::uint32_t> p = {
        addi(2, 0, 5),                  // 0x1000: loop limit
        addi(1, 1, 1),                  // 0x1004: loop body (JIT block entry)
        addi(3, 3, 2),                  // 0x1008
        branch(4, 1, 2, -8),            // 0x100c: blt x1, x2, -8 -> 0x1004
        addi(4, 0, 0x77),               // 0x1010: stop label after the loop
        0x00000063,                     // 0x1014
    };
    constexpr std::uint64_t stop_pc = start + 16;

    jvm jit(0x40000);
    load_program(jit, start, p);
    jit.regs().pc = start;

    auto r = cvm2::debug::run_until(jit, stop_pc, 10000);
    check(r.how == stop::reached, "loop exits and reaches the stop label");
    check(jit.regs().x.x[1] == 5, "loop counter reached the limit");
    check(jit.regs().x.x[3] == 10, "loop body ran five times");
    check(jit.pc() == stop_pc, "stopped before executing the stop label");
    // 1 init + 5 * (2 ALU + 1 interpreted branch).
    check(r.steps == 16, "report counts JIT ALU and interpreted branch retirements");
    check(jit.jit_fallbacks() == 0, "native loop branches do not use interpreter fallback");

    // Budget smaller than the native loop: the chain reaches the stop boundary
    // before returning, so report.steps records all retired instructions.
    jit.reset();
    jit.regs().pc = start;
    auto b = cvm2::debug::run_until(jit, stop_pc, 2);
    check(b.how == stop::budget, "tiny budget stops after the first block");
    check(b.steps > 2 && b.steps <= 2 + cvm2::jit::chain_budget_instructions,
          "tiny-budget overshoot stays within one native chain budget");
    check(jit.pc() == stop_pc, "native chain still stops exactly at the stop PC");
    check(b.steps == 16, "budget report includes the complete native loop to its boundary");
    check(jit.regs().x.x[1] == 5 && jit.regs().x.x[3] == 10,
          "the native loop completed before the budget boundary");
}

/// A trapping instruction is handed back to the caller: the debug loop reports
/// `trap`, keeps the pc on the faulting instruction and does not charge it.
CVMT_CASE(step_debug_trap_and_visitor) {
    constexpr std::uint64_t start = 0x1000;
    const std::vector<std::uint32_t> p = {
        addi(1, 0, 9),        // 0x1000: JIT
        0x00000073,           // 0x1004: ecall -> machine-mode host trap
        addi(2, 0, 1),        // 0x1008
    };
    jvm jit(0x40000);
    load_program(jit, start, p);
    jit.regs().pc = start;

    auto r = cvm2::debug::run_until(jit, 0xdeadbeef, 100);
    check(r.how == stop::trap, "ecall returns a host trap to the debug loop");
    check(r.err != nullptr, "trap payload is present");
    check(jit.regs().x.x[1] == 9, "the JIT instruction before the trap retired");
    check(jit.regs().x.x[2] == 0, "instruction after the trap did not execute");
    check(jit.pc() == start + 4, "pc remains on the trapping instruction");
    check(r.steps == 1, "only the JIT-retired instruction is charged");

    // Visitor stops are also taken at a block boundary; the pending call is not
    // charged extra beyond what it retired.
    jit.reset();
    jit.regs().pc = start;
    unsigned visits = 0;
    auto v = cvm2::debug::for_each_step(jit, [&](std::uint64_t) {
        ++visits;
        return visits < 2;
    }, 100);
    check(v.how == stop::visitor, "visitor stops the loop");
    check(visits == 2, "visitor saw the start pc and the pc after the JIT block");
    check(v.steps == 1, "the single JIT instruction is charged before the visitor stops");
    check(jit.regs().x.x[1] == 9 && jit.pc() == start + 4, "state matches the block boundary");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
