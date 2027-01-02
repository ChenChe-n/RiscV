#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/debug/debug.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using vm_t = cvm2::vm<cvm2::isa::rv64i, cvm2::isa::c>;
    using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend,
                                    cvm2::isa::rv64i, cvm2::isa::c>;
    using paged_vm_t = cvm2::vm<cvm2::isa::rv64i, cvm2::isa::c, cvm2::isa::sv39>;
    using paged_jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend,
                                          cvm2::isa::rv64i, cvm2::isa::c,
                                          cvm2::isa::sv39>;

    constexpr std::uint64_t pte_v = 1u << 0;
    constexpr std::uint64_t pte_r = 1u << 1;
    constexpr std::uint64_t pte_w = 1u << 2;
    constexpr std::uint64_t pte_x = 1u << 3;
    constexpr std::uint64_t pte_a = 1u << 6;
    constexpr std::uint64_t pte_d = 1u << 7;
    constexpr std::uint64_t pte_table(std::uint64_t pa) {
        return ((pa >> 12) << 10) | pte_v;
    }
    constexpr std::uint64_t pte_leaf(std::uint64_t pa) {
        return ((pa >> 12) << 10) | pte_v | pte_r | pte_w | pte_x | pte_a | pte_d;
    }

    constexpr std::uint32_t addi(unsigned rd, unsigned rs1, int imm) {
        return ((std::uint32_t(imm) & 0xfff) << 20) | (rs1 << 15) | (rd << 7) | 0x13;
    }
    constexpr std::uint32_t branch(unsigned f3, unsigned rs1, unsigned rs2, int imm) {
        const auto v = static_cast<std::uint32_t>(imm);
        return (((v >> 12) & 1) << 31) | (((v >> 5) & 0x3f) << 25) | (rs2 << 20) |
               (rs1 << 15) | (f3 << 12) | (((v >> 1) & 0xf) << 8) |
               (((v >> 11) & 1) << 7) | 0x63;
    }
    constexpr std::uint32_t jal(unsigned rd, int imm) {
        const auto v = static_cast<std::uint32_t>(imm);
        return (((v >> 20) & 1) << 31) | (((v >> 1) & 0x3ff) << 21) |
               (((v >> 11) & 1) << 20) | (((v >> 12) & 0xff) << 12) |
               (rd << 7) | 0x6f;
    }
    constexpr std::uint32_t jalr(unsigned rd, unsigned rs1, int imm) {
        return ((std::uint32_t(imm) & 0xfff) << 20) | (rs1 << 15) | (rd << 7) | 0x67;
    }
    template <class M>
    void load_program(M& m, std::uint64_t pc, const std::vector<std::uint32_t>& words) {
        for (std::size_t i = 0; i < words.size(); ++i)
            check(!m.mem().store(pc + i * 4, words[i]), "store native control instruction");
    }
    template <class A, class B>
    void same_state(const A& a, const B& b) {
        check(a.pc() == b.pc(), "native control PC matches interpreter");
        for (unsigned i = 0; i < 32; ++i)
            check(a.regs().x.x[i] == b.regs().x.x[i], "native control register matches interpreter");
    }
}

CVMT_CASE(control_native_branch_loop_links_blocks) {
    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint64_t stop_pc = start + 16;
    const std::vector<std::uint32_t> program = {
        addi(1, 0, 0),
        addi(2, 0, 6),
        addi(1, 1, 1),
        branch(4, 1, 2, -4),
        addi(3, 0, 77),
        0x00000063
    };
    vm_t ref(0x40000);
    jit_t jit(0x40000);
    load_program(ref, start, program);
    load_program(jit, start, program);
    ref.regs().pc = jit.regs().pc = start;

    const auto expected = cvm2::debug::run_until(ref, stop_pc, 1000);
    check(expected.how == cvm2::debug::stop::reached, "interpreter reaches loop stop PC");
    auto cold = cvm2::debug::run_until(jit, stop_pc, 1000);
    check(cold.steps < 1000, "cold native loop did not exhaust its budget");
    check(jit.pc() == stop_pc, "cold native loop leaves PC exactly at its stop label");
    check(cold.how == cvm2::debug::stop::reached, "cold native run reaches loop stop PC");
    same_state(ref, jit);
    check(jit.regs().x.x[1] == 6 && jit.regs().x.x[3] == 0,
          "loop retires branch-controlled iterations and skips stop instruction");

    // Warm loop again. Existing source/target blocks should now use direct links;
    // only the chain boundary bookkeeping runs in C++.
    ref.regs().pc = jit.regs().pc = start;
    const auto expected_warm = cvm2::debug::run_until(ref, stop_pc, 1000);
    check(expected_warm.how == cvm2::debug::stop::reached,
          "interpreter reaches the stop PC on the warm comparison pass");
    const auto fallbacks = jit.jit_fallbacks();
    auto warm = cvm2::debug::run_until(jit, stop_pc, 1000);
    check(warm.how == cvm2::debug::stop::reached, "warm native run reaches loop stop PC");
    check(jit.jit_fallbacks() == fallbacks, "warm branch loop takes native links without fallback");
    same_state(ref, jit);
}

CVMT_CASE(control_native_jal_jalr_link_register_edges) {
    constexpr std::uint64_t start = 0x2000;
    constexpr std::uint64_t stop_pc = start + 20;
    // jal to the routine, then return through jalr x0,x1,0. At the routine,
    // jalr uses rd == rs1 to check that the target is read before the link write.
    const std::vector<std::uint32_t> program = {
        jal(1, 12),                // 0x2000 -> 0x200c, x1 = 0x2004
        addi(4, 0, 99),            // return continuation
        jal(0, 12),                // jump to stop label
        addi(2, 0, 7),             // 0x200c
        jalr(1, 1, 0),             // rd == rs1; jump to return continuation
        addi(3, 0, 55),            // stop label; must not execute
        0x00000063
    };
    vm_t ref(0x40000);
    jit_t jit(0x40000);
    load_program(ref, start, program);
    load_program(jit, start, program);
    ref.regs().pc = jit.regs().pc = start;
    auto expected = cvm2::debug::run_until(ref, stop_pc, 1000);
    auto actual = cvm2::debug::run_until(jit, stop_pc, 1000);
    check(actual.steps < 1000, "jal/jalr run did not exhaust its budget");
    check(jit.pc() == stop_pc, "jal/jalr run leaves PC exactly at its stop label");
    check(expected.how == cvm2::debug::stop::reached &&
          actual.how == cvm2::debug::stop::reached, "jal/jalr control flow reaches stop PC");
    same_state(ref, jit);
    check(jit.regs().x.x[2] == 7 && jit.regs().x.x[3] == 0 &&
          jit.regs().x.x[4] == 99, "jal/jalr links preserve return and stop semantics");
}

CVMT_CASE(control_native_jal_immediate_bits_are_not_funct3) {
    constexpr std::uint64_t start = 0x5000;
    constexpr std::uint64_t routine = start + 0x1000;
    constexpr std::uint64_t stop_pc = start + 20;
    const std::vector<std::uint32_t> program = {
        jal(1, 0x1000),            // imm[14:12] != 0; must still be JIT-translated
        addi(2, 0, 99),            // return continuation
        jal(0, 12),                // jump to stop label
        addi(7, 0, 0),             // padding
        addi(7, 0, 0),             // padding
        addi(3, 0, 55),            // stop label; must not execute
        0x00000063
    };
    vm_t ref(0x40000);
    jit_t jit(0x40000);
    load_program(ref, start, program);
    load_program(jit, start, program);
    load_program(ref, routine, {addi(4, 0, 7), jalr(0, 1, 0)});
    load_program(jit, routine, {addi(4, 0, 7), jalr(0, 1, 0)});
    ref.regs().pc = jit.regs().pc = start;
    auto expected = cvm2::debug::run_until(ref, stop_pc, 1000);
    auto actual = cvm2::debug::run_until(jit, stop_pc, 1000);
    check(actual.steps < 1000, "jal with far immediate did not exhaust budget");
    check(jit.pc() == stop_pc, "jal with far immediate leaves PC at stop");
    check(expected.how == cvm2::debug::stop::reached &&
          actual.how == cvm2::debug::stop::reached,
          "jal with far immediate reaches stop PC");
    same_state(ref, jit);
    check(jit.regs().x.x[1] == start + 4 && jit.regs().x.x[2] == 99 &&
          jit.regs().x.x[3] == 0 && jit.regs().x.x[4] == 7,
          "jal with nonzero funct3-position immediate executes correctly");
}

CVMT_CASE(control_native_branch_misaligned_target_traps_like_interpreter) {
    using no_c_vm = cvm2::vm<cvm2::isa::rv64i>;
    using no_c_jit = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, cvm2::isa::rv64i>;
    constexpr std::uint64_t start = 0x3000;
    no_c_vm ref(0x10000);
    no_c_jit jit(0x10000);
    load_program(ref, start, {branch(0, 0, 0, 2)});
    load_program(jit, start, {branch(0, 0, 0, 2)});
    ref.regs().pc = jit.regs().pc = start;
    auto ref_trap = ref.step();
    auto jit_trap = jit.step();
    check(bool(ref_trap) && bool(jit_trap), "misaligned branch target traps in both machines");
    if (ref_trap && jit_trap) {
        check(ref_trap->index() == jit_trap->index(), "misaligned branch trap kind matches");
        const auto* expected = std::get_if<cvm2::misaligned_fetch>(ref_trap.get());
        const auto* actual = std::get_if<cvm2::misaligned_fetch>(jit_trap.get());
        check(expected != nullptr && actual != nullptr && expected->addr == actual->addr,
              "misaligned branch target address matches");
    }
    check(ref.pc() == jit.pc(), "misaligned branch trap preserves matching PC");
    for (unsigned i = 0; i < 32; ++i)
        check(ref.regs().x.x[i] == jit.regs().x.x[i], "misaligned branch preserves matching registers");
}

CVMT_CASE(control_native_link_rebuilds_invalidated_target) {
    constexpr std::uint64_t start = 0x4000;
    constexpr std::uint64_t target = start + 8;
    constexpr std::uint64_t stop_pc = target + 4; // fence is interpreted after target body
    const std::vector<std::uint32_t> program = {
        jal(0, 8),                // source link to target block
        0x00000063,
        addi(1, 0, 1),            // target body, replaced after warming links
        0x0000000f                // fence ends the target JIT block
    };
    vm_t ref(0x40000);
    jit_t jit(0x40000);
    load_program(ref, start, program);
    load_program(jit, start, program);

    for (unsigned pass = 0; pass < 3; ++pass) {
        ref.regs().pc = jit.regs().pc = start;
        auto expected = cvm2::debug::run_until(ref, stop_pc, 100);
        auto actual = cvm2::debug::run_until(jit, stop_pc, 100);
        check(expected.how == cvm2::debug::stop::reached &&
              actual.how == cvm2::debug::stop::reached, "warm source/target pass reaches fence");
        same_state(ref, jit);
    }

    // The target block's live version must be invalidated before its slot can be
    // reused. The source's old native link must miss and resolve the replacement.
    check(!ref.mem().store(target, addi(1, 0, 7)), "replace reference target instruction");
    check(!jit.mem().store(target, addi(1, 0, 7)), "replace JIT target instruction");
    ref.regs().pc = jit.regs().pc = start;
    auto expected = cvm2::debug::run_until(ref, stop_pc, 100);
    auto stale = cvm2::debug::run_until(jit, stop_pc, 100);
    check(expected.how == cvm2::debug::stop::reached &&
          stale.how == cvm2::debug::stop::reached, "stale native link resolves to replacement code");
    same_state(ref, jit);
    check(jit.regs().x.x[1] == 7,
          "replacement target instruction executed instead of stale code");

    ref.regs().pc = jit.regs().pc = start;
    expected = cvm2::debug::run_until(ref, stop_pc, 100);
    auto relinked = cvm2::debug::run_until(jit, stop_pc, 100);
    check(expected.how == cvm2::debug::stop::reached &&
          relinked.how == cvm2::debug::stop::reached, "relinked target pass reaches fence");
    same_state(ref, jit);
    check(jit.regs().x.x[1] == 7,
          "relinked native slot executes the replacement target");
}

CVMT_CASE(control_native_cross_page_link_rechecks_mapping_token) {
    constexpr std::uint64_t a_va = 0x1ffc;
    constexpr std::uint64_t b_va = 0x2000;
    constexpr std::uint64_t root_pa = 0x1000;
    constexpr std::uint64_t l1_pa = 0x2000;
    constexpr std::uint64_t l0_pa = 0x3000;
    constexpr std::uint64_t a_pa = 0x5000;
    constexpr std::uint64_t old_b_pa = 0x6000;
    constexpr std::uint64_t new_b_pa = 0x7000;
    constexpr std::uint64_t b_pte_pa = l0_pa + 2 * sizeof(std::uint64_t);
    constexpr std::uint64_t root2_pa = 0x8000;
    constexpr std::uint64_t l1_2_pa = 0x9000;
    constexpr std::uint64_t l0_2_pa = 0xa000;
    constexpr std::uint64_t alias_a_va = 0x4ffc;
    constexpr std::uint64_t alias_b_va = 0x5000;
    constexpr std::uint64_t iterations = 100'000;

    paged_vm_t ref(0x20000);
    paged_jit_t jit(0x20000);
    const auto init_pages = [&](auto& m) {
        check(!m.mem().template store_phys<std::uint64_t>(root_pa, pte_table(l1_pa)),
              "install Sv39 root PTE");
        check(!m.mem().template store_phys<std::uint64_t>(l1_pa, pte_table(l0_pa)),
              "install Sv39 middle PTE");
        check(!m.mem().template store_phys<std::uint64_t>(l0_pa + sizeof(std::uint64_t),
                                                           pte_leaf(a_pa)),
              "map A virtual page to its physical code page");
        check(!m.mem().template store_phys<std::uint64_t>(b_pte_pa, pte_leaf(old_b_pa)),
              "map B virtual page to the original physical page");
        check(!m.mem().template store_phys<std::uint64_t>(root2_pa, pte_table(l1_2_pa)),
              "install alternate Sv39 root PTE");
        check(!m.mem().template store_phys<std::uint64_t>(l1_2_pa, pte_table(l0_2_pa)),
              "install alternate Sv39 middle PTE");
        check(!m.mem().template store_phys<std::uint64_t>(l0_2_pa + 1 * sizeof(std::uint64_t),
                                                           pte_leaf(a_pa)),
              "alternate root maps A to the same physical code page");
        check(!m.mem().template store_phys<std::uint64_t>(l0_2_pa + 2 * sizeof(std::uint64_t),
                                                           pte_leaf(old_b_pa)),
              "alternate root maps B back to the unchanged old physical page");
        check(!m.mem().template store_phys<std::uint64_t>(l0_2_pa + 4 * sizeof(std::uint64_t),
                                                           pte_leaf(a_pa)),
              "alternate root maps the A alias to the same physical code page");
        check(!m.mem().template store_phys<std::uint64_t>(l0_2_pa + 5 * sizeof(std::uint64_t),
                                                           pte_leaf(old_b_pa)),
              "alternate root maps the B alias to the same physical page as B");
        check(!m.mem().template store_phys<std::uint32_t>(a_pa + 0xffc, jal(0, 4)),
              "A page jumps across the boundary to B");
        check(!m.mem().template store_phys<std::uint32_t>(old_b_pa, addi(1, 1, 1)),
              "old B page increments x1");
        check(!m.mem().template store_phys<std::uint32_t>(old_b_pa + 4, jal(0, -8)),
              "old B page jumps back across the page boundary");
        check(!m.mem().template store_phys<std::uint32_t>(new_b_pa, addi(2, 2, 1)),
              "new B page increments x2");
        check(!m.mem().template store_phys<std::uint32_t>(new_b_pa + 4, jal(0, -8)),
              "new B page jumps back across the page boundary");
        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp = (std::uint64_t{8} << 60) | (root_pa >> 12);
        ctx.set_level(cvm2::mode_s, cvm2::mode_s);
        m.mem().set_ctx(ctx);
    };
    init_pages(ref);
    init_pages(jit);

    // Compile both old-page targets and establish an A -> B cross-page link.
    jit.set_jit_stop_pc(a_va);
    jit.regs().pc = a_va;
    check(!jit.jit_step() && jit.pc() == b_va,
          "cold A link resolves B without executing its target in the same step");
    bool returned_to_a = false;
    for (unsigned i = 0; i < 4 && !returned_to_a; ++i) {
        check(!jit.jit_step(), "cold B dispatch does not trap");
        returned_to_a = jit.pc() == a_va;
    }
    check(returned_to_a && jit.regs().x.x[1] == 1,
          "old B block returns to A after translation");
    for (unsigned i = 0; i < 4 && jit.regs().x.x[1] < 2; ++i)
        check(!jit.jit_step(), "warm original-page link does not trap");
    check(jit.pc() == a_va && jit.regs().x.x[1] == 2,
          "warm cross-page links execute the original B page");

    // Keep old_b_pa bytes intact while changing only B's PTE and fencing. The
    // stale native block remains allocated, so link_version alone cannot detect it.
    check(!ref.mem().template store_phys<std::uint64_t>(b_pte_pa, pte_leaf(new_b_pa)),
          "reference remaps B to the new physical page");
    check(!jit.mem().template store_phys<std::uint64_t>(b_pte_pa, pte_leaf(new_b_pa)),
          "JIT remaps B to the new physical page");
    ref.mem().bump_version();
    jit.mem().bump_version();

    ref.regs().x.x[1] = ref.regs().x.x[2] = 0;
    ref.regs().pc = a_va;
    bool ref_trapped = false;
    for (std::uint64_t i = 0; i < iterations * 3; ++i) {
        if (ref.step()) { ref_trapped = true; break; }
    }
    check(!ref_trapped && ref.pc() == a_va && ref.regs().x.x[2] == iterations,
          "interpreter executes 100000 iterations from the remapped B page");

    jit.regs().x.x[1] = jit.regs().x.x[2] = 0;
    jit.regs().pc = a_va;
    bool jit_trapped = false;
    std::uint64_t calls = 0;
    for (; calls < iterations * 2 + 16 && jit.regs().x.x[2] < iterations; ++calls) {
        if (jit.jit_step()) { jit_trapped = true; break; }
    }
    check(!jit_trapped && jit.pc() == a_va && jit.regs().x.x[2] == iterations,
          "JIT re-resolves and executes 100000 iterations from the remapped B page");
    check(jit.regs().x.x[1] == 0,
          "unchanged old physical B page is never executed after remapping");
    check(calls <= iterations * 2 + 1,
          "cross-page link miss returns through C++ without a stale-link retry loop");

    // Switch SATP to a second root that maps B back to the unchanged old PA.
    // Then execute the same physical A block and target page through a second
    // pair of VAs, exercising the exact target-VA guard for PA aliases.
    cvm2::detail::memory::mmu_ctx ctx2{};
    ctx2.satp = (std::uint64_t{8} << 60) | (root2_pa >> 12);
    ctx2.set_level(cvm2::mode_s, cvm2::mode_s);
    ref.mem().set_ctx(ctx2);
    jit.mem().set_ctx(ctx2);
    ref.regs().x.x[1] = ref.regs().x.x[2] = 0;
    jit.regs().x.x[1] = jit.regs().x.x[2] = 0;
    ref.regs().pc = jit.regs().pc = a_va;
    check(!ref.step() && !ref.step() && !ref.step(),
          "interpreter runs one loop after SATP changes");
    check(!jit.jit_step() && !jit.jit_step(),
          "JIT re-resolves the cross-page link after SATP changes");
    check(ref.pc() == a_va && jit.pc() == a_va &&
          ref.regs().x.x[1] == 1 && jit.regs().x.x[1] == 1 &&
          ref.regs().x.x[2] == 0 && jit.regs().x.x[2] == 0,
          "SATP switch selects the old physical B page without stale execution");

    ref.regs().pc = alias_a_va;
    jit.regs().pc = alias_a_va;
    check(!ref.step() && !ref.step() && !ref.step(),
          "interpreter runs through the second virtual alias pair");
    check(!jit.jit_step() && jit.pc() == alias_b_va,
          "JIT resolves the alias VA to the same physical target page");
    check(!jit.jit_step(), "JIT executes through the second virtual alias pair");
    check(ref.pc() == alias_a_va && jit.pc() == alias_a_va &&
          ref.regs().x.x[1] == 2 && jit.regs().x.x[1] == 2,
          "same-PA aliases retain correct virtual target semantics");

    // Removing the currently mapped code page must make the still-allocated
    // target block unreachable; after remapping it with borrowed storage, the
    // link must resolve and execute the replacement contents.
    check(!ref.mem().unmap(old_b_pa, 4096) && !jit.mem().unmap(old_b_pa, 4096),
          "unmap the physical page retained by the SATP alias links");
    ref.regs().pc = jit.regs().pc = a_va;
    check(!ref.step(), "interpreter executes A before the unmapped B fetch");
    const auto ref_unmapped_fault = ref.step();
    check(!jit.jit_step() && jit.pc() == b_va,
          "JIT link token miss returns to C++ at the unmapped B VA");
    const auto jit_unmapped_fault = jit.jit_step();
    check(bool(ref_unmapped_fault) && bool(jit_unmapped_fault) &&
          ref_unmapped_fault->index() == jit_unmapped_fault->index(),
          "unmapped target faults consistently after the native link miss");

    alignas(4096) std::array<std::byte, 4096> borrowed_page{};
    const auto borrowed_addi = addi(3, 3, 1);
    const auto borrowed_jal = jal(0, -8);
    std::memcpy(borrowed_page.data(), &borrowed_addi, sizeof(borrowed_addi));
    std::memcpy(borrowed_page.data() + 4, &borrowed_jal, sizeof(borrowed_jal));
    check(!ref.mem().map_borrowed(old_b_pa, borrowed_page.data(), borrowed_page.size(), false) &&
          !jit.mem().map_borrowed(old_b_pa, borrowed_page.data(), borrowed_page.size(), false),
          "map borrowed replacement code at the old physical page");
    ref.regs().x.x[3] = jit.regs().x.x[3] = 0;
    ref.regs().pc = jit.regs().pc = a_va;
    bool ref_borrowed_trap = false;
    for (unsigned i = 0; i < 15; ++i)
        if (ref.step()) { ref_borrowed_trap = true; break; }
    bool jit_borrowed_trap = false;
    for (unsigned i = 0; i < 32 && jit.regs().x.x[3] < 5; ++i)
        if (jit.jit_step()) { jit_borrowed_trap = true; break; }
    check(!ref_borrowed_trap && !jit_borrowed_trap &&
          ref.regs().x.x[3] == 5 && jit.regs().x.x[3] == 5,
          "map_borrowed advances the token and native links execute the replacement page");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
