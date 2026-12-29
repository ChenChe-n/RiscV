#include <cstdint>

#include "cvm2/cvm2.hpp"
#include "cvm2/debug/debug.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "framework/framework.hpp"

namespace {
using cvm2test::check;
using vm_t = cvm2::vm<cvm2::isa::rv64i, cvm2::isa::sv39>;
using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend,
                                cvm2::isa::rv64i, cvm2::isa::sv39>;

constexpr std::uint64_t source_va = 0x4000;
constexpr std::uint64_t target_va = 0x8000;
constexpr std::uint64_t branch_target_va = 0x3000;
constexpr std::uint64_t stop_va = 0x9000;
constexpr std::uint64_t root1_pa = 0x1000;
constexpr std::uint64_t l1_1_pa = 0x2000;
constexpr std::uint64_t l0_1_pa = 0x3000;
constexpr std::uint64_t root2_pa = 0x8000;
constexpr std::uint64_t l1_2_pa = 0x9000;
constexpr std::uint64_t l0_2_pa = 0xa000;
constexpr std::uint64_t source_pa = 0x5000;
constexpr std::uint64_t p1_pa = 0x6000;
constexpr std::uint64_t p2_pa = 0x7000;
constexpr std::uint64_t pte_flags = 0x4b; // V|R|X|A

constexpr std::uint64_t table_pte(std::uint64_t pa) { return ((pa >> 12) << 10) | 1; }
constexpr std::uint64_t leaf_pte(std::uint64_t pa) { return ((pa >> 12) << 10) | pte_flags; }
constexpr std::uint32_t addi(unsigned rd, unsigned rs1, int imm) {
    return ((std::uint32_t(imm) & 0xfff) << 20) | (rs1 << 15) | (rd << 7) | 0x13;
}
constexpr std::uint32_t jalr(unsigned rd, unsigned rs1, int imm) {
    return ((std::uint32_t(imm) & 0xfff) << 20) | (rs1 << 15) | (rd << 7) | 0x67;
}
constexpr std::uint32_t beq(unsigned rs1, unsigned rs2, int imm) {
    const auto v = static_cast<std::uint32_t>(imm);
    return (((v >> 12) & 1) << 31) | (((v >> 5) & 0x3f) << 25) | (rs2 << 20) |
           (rs1 << 15) | (((v >> 1) & 0xf) << 8) | (((v >> 11) & 1) << 7) | 0x63;
}

template <class M>
void put(M& m, std::uint64_t pa, std::uint64_t value) {
    check(!m.mem().template store_phys<std::uint64_t>(pa, value), "store page table entry");
}
template <class M>
void put_insn(M& m, std::uint64_t pa, std::uint32_t value) {
    check(!m.mem().template store_phys<std::uint32_t>(pa, value), "store mapped instruction");
}

template <class M>
void setup(M& m, bool branch_source) {
    put(m, root1_pa, table_pte(l1_1_pa));
    put(m, l1_1_pa, table_pte(l0_1_pa));
    put(m, l0_1_pa + 4 * 8, leaf_pte(source_pa));
    put(m, l0_1_pa + 3 * 8, leaf_pte(p1_pa));
    put(m, l0_1_pa + 8 * 8, leaf_pte(p1_pa));
    put(m, root2_pa, table_pte(l1_2_pa));
    put(m, l1_2_pa, table_pte(l0_2_pa));
    put(m, l0_2_pa + 4 * 8, leaf_pte(source_pa));
    put(m, l0_2_pa + 3 * 8, leaf_pte(p2_pa));
    put(m, l0_2_pa + 8 * 8, leaf_pte(p2_pa));

    // jalr variant starts with LUI x5,8; branch variant takes BEQ x0,x0 to target_va.
    const auto branch_disp = static_cast<int>(
        static_cast<std::int64_t>(branch_target_va) - static_cast<std::int64_t>(source_va));
    put_insn(m, source_pa, branch_source ? beq(0, 0, branch_disp) : 0x000082b7u);
    put_insn(m, source_pa + 4, branch_source ? 0x00000063u : jalr(0, 5, 0));
    put_insn(m, p1_pa, addi(10, 0, 111));
    put_insn(m, p1_pa + 4, jalr(0, 6, 0));
    put_insn(m, p2_pa, addi(10, 0, 222));
    put_insn(m, p2_pa + 4, jalr(0, 6, 0));
    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.satp = (std::uint64_t{8} << 60) | (root1_pa >> 12);
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    m.mem().set_ctx(ctx);
    m.regs().x.x[6] = stop_va;
    m.regs().pc = source_va;
}

template <class M>
void set_root(M& m, std::uint64_t root_pa) {
    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.satp = (std::uint64_t{8} << 60) | (root_pa >> 12);
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    m.mem().set_ctx(ctx);
}

template <class A, class B>
void same_state(const A& expected, const B& actual) {
    check(expected.pc() == actual.pc(), "PC matches interpreter");
    for (unsigned i = 0; i < 32; ++i)
        check(expected.regs().x.x[i] == actual.regs().x.x[i], "integer register matches interpreter");
}

template <class M>
void run_to_stop(M& m) {
    const auto result = cvm2::debug::run_until(m, stop_va, 30);
    check(result.how == cvm2::debug::stop::reached, "run reaches stop PC");
    check(m.pc() == stop_va, "run leaves PC at stop address");
}

void exercise_remap(bool branch_source) {
    vm_t ref(0x20000);
    jit_t jit(0x20000);
    setup(ref, branch_source);
    setup(jit, branch_source);
    jit.set_jit_stop_pc(stop_va);

    for (unsigned pass = 0; pass < 2; ++pass) {
        ref.regs().pc = jit.regs().pc = source_va;
        ref.regs().x.x[10] = jit.regs().x.x[10] = 0;
        run_to_stop(ref);
        run_to_stop(jit);
        same_state(ref, jit);
        check(jit.regs().x.x[10] == 111, "warm native target uses root one mapping");
    }

    set_root(ref, root2_pa);
    set_root(jit, root2_pa);
    ref.regs().pc = jit.regs().pc = source_va;
    ref.regs().x.x[10] = jit.regs().x.x[10] = 0;
    run_to_stop(ref);
    run_to_stop(jit);
    same_state(ref, jit);
    check(ref.regs().x.x[10] == 222, "interpreter follows root two mapping");
    check(jit.regs().x.x[10] == 222, "native link guard follows root two mapping");
}
} // namespace

CVMT_CASE(control_link_satp_guard_jalr_remap) { exercise_remap(false); }
CVMT_CASE(control_link_satp_guard_branch_remap) { exercise_remap(true); }

CVMT_CASE(control_link_satp_guard_warm_link) {
    vm_t ref(0x20000);
    jit_t jit(0x20000);
    setup(ref, false);
    setup(jit, false);
    jit.set_jit_stop_pc(stop_va);
    for (unsigned pass = 0; pass < 4; ++pass) {
        ref.regs().pc = jit.regs().pc = source_va;
        ref.regs().x.x[10] = jit.regs().x.x[10] = 0;
        run_to_stop(ref);
        run_to_stop(jit);
        same_state(ref, jit);
        check(jit.regs().x.x[10] == 111, "warm same-root native link remains correct");
    }
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
