#include <cstdint>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/debug/debug.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using vm_t = cvm2::vm<cvm2::isa::rv64i, cvm2::isa::c>;
    using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend,
                                    cvm2::isa::rv64i, cvm2::isa::c>;

    constexpr std::uint32_t addi(unsigned rd, unsigned rs1, int imm) {
        return ((std::uint32_t(imm) & 0xfff) << 20) | (rs1 << 15) | (rd << 7) | 0x13;
    }
    constexpr std::uint32_t jalr(unsigned rd, unsigned rs1, int imm = 0) {
        return ((std::uint32_t(imm) & 0xfff) << 20) | (rs1 << 15) | (rd << 7) | 0x67;
    }
    template <class M>
    void load_half(M& m, std::uint64_t pc, std::uint16_t inst) {
        check(!m.mem().store(pc, inst), "store compressed jump instruction");
    }
    template <class M>
    void load_program(M& m, std::uint64_t pc, const std::vector<std::uint32_t>& words) {
        for (std::size_t i = 0; i < words.size(); ++i)
            check(!m.mem().store(pc + i * 4, words[i]), "store jump-table test instruction");
    }
    template <class A, class B>
    void same_state(const A& a, const B& b) {
        check(a.pc() == b.pc(), "jump-table PC matches interpreter");
        for (unsigned i = 0; i < 32; ++i)
            check(a.regs().x.x[i] == b.regs().x.x[i], "jump-table registers match interpreter");
    }
}

CVMT_CASE(control_jalr_jump_table_resolves_targets_and_preserves_single_step) {
    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint64_t target_a = start + 0x20;
    constexpr std::uint64_t target_b = start + 0x30;
    constexpr std::uint64_t stop_pc = start + 8;
    vm_t ref(0x40000);
    jit_t jit(0x40000);
    load_program(ref, start, {jalr(0, 5), 0x00000013, 0x00000013});
    load_program(jit, start, {jalr(0, 5), 0x00000013, 0x00000013});
    load_program(ref, target_a, {addi(7, 7, 1), jalr(0, 6)});
    load_program(jit, target_a, {addi(7, 7, 1), jalr(0, 6)});
    load_program(ref, target_b, {addi(8, 8, 3), jalr(0, 9)});
    load_program(jit, target_b, {addi(8, 8, 3), jalr(0, 9)});
    for (auto* regs : {&ref.regs(), &jit.regs()}) {
        regs->pc = start;
        regs->x.x[5] = target_a;
        regs->x.x[6] = target_b;
        regs->x.x[9] = stop_pc;
    }
    jit.set_jit_stop_pc(stop_pc);
    const auto ref_result = cvm2::debug::run_until(ref, stop_pc, 200);
    const auto jit_result = cvm2::debug::run_until(jit, stop_pc, 200);
    check(ref_result.how == cvm2::debug::stop::reached &&
          jit_result.how == cvm2::debug::stop::reached, "both machines reach exact stop PC");
    same_state(ref, jit);
    check(jit.regs().x.x[7] != 0 && jit.regs().x.x[8] != 0,
          "indirect targets execute distinct target bodies");

    // The first pass builds the target blocks and table entries; a second pass
    // should execute the same cycle without interpreting the JALR instructions.
    ref.regs().pc = jit.regs().pc = start;
    ref.regs().x.x[7] = jit.regs().x.x[7] = 0;
    ref.regs().x.x[8] = jit.regs().x.x[8] = 0;
    const auto before_fallbacks = jit.jit_fallbacks();
    const auto warm_ref = cvm2::debug::run_until(ref, stop_pc, 200);
    const auto warm_jit = cvm2::debug::run_until(jit, stop_pc, 200);
    check(warm_ref.how == cvm2::debug::stop::reached &&
          warm_jit.how == cvm2::debug::stop::reached, "warm indirect cycle reaches stop PC");
    same_state(ref, jit);
    check(jit.jit_fallbacks() == before_fallbacks, "warm JALR cycle adds no interpreter fallback");

    check(!ref.mem().store(target_a, addi(7, 7, 2)), "replace reference target code");
    check(!jit.mem().store(target_a, addi(7, 7, 2)), "replace JIT target code");
    ref.regs().pc = jit.regs().pc = start;
    ref.regs().x.x[7] = jit.regs().x.x[7] = 0;
    ref.regs().x.x[8] = jit.regs().x.x[8] = 0;
    const auto changed_ref = cvm2::debug::run_until(ref, stop_pc, 200);
    const auto changed_jit = cvm2::debug::run_until(jit, stop_pc, 200);
    check(changed_ref.how == cvm2::debug::stop::reached &&
          changed_jit.how == cvm2::debug::stop::reached, "updated target code reaches stop PC");
    same_state(ref, jit);
    check(jit.regs().x.x[7] == 2, "stale table version cannot execute replaced target code");
}

CVMT_CASE(control_compressed_jump_decode_and_slot_routing) {
    using namespace cvm2::jit;
    using frontend::riscv::guest_op;
    const auto cj = frontend::riscv::decode(0xa021u);       // C.J +8
    const auto cbeqz = frontend::riscv::decode(0xc401u);    // C.BEQZ x8,+8
    const auto cbnez = frontend::riscv::decode(0xe401u);    // C.BNEZ x8,+8
    const auto cjr = frontend::riscv::decode(0x8282u);     // C.JR x5
    const auto cjalr = frontend::riscv::decode(0x9282u);   // C.JALR x5
    check(cj.length == 2 && cj.op == guest_op::jal && cj.rd == 0 && cj.imm == 8,
          "C.J decodes as a two-byte x0 relative jump");
    check(cbeqz.length == 2 && cbeqz.op == guest_op::branch && cbeqz.funct3 == 0 &&
          cbeqz.rs1 == 8 && cbeqz.imm == 8, "C.BEQZ decodes with its relative target");
    check(cbnez.length == 2 && cbnez.op == guest_op::branch && cbnez.funct3 == 1 &&
          cbnez.rs1 == 8 && cbnez.imm == 8, "C.BNEZ decodes with its relative target");
    check(cjr.length == 2 && cjr.op == guest_op::jalr && cjr.rd == 0 && cjr.rs1 == 5,
          "C.JR decodes as a zero-link indirect jump");
    check(cjalr.length == 2 && cjalr.op == guest_op::jalr && cjalr.rd == 1 && cjalr.rs1 == 5,
          "C.JALR decodes with x1 link semantics");

    const native_link_ctx_offsets offsets{
        offsetof(jit_run_context, va_page_base), offsetof(jit_run_context, guest_pc),
        offsetof(jit_run_context, retired), offsetof(jit_run_context, exit_reason),
        offsetof(jit_run_context, indirect_target_va), offsetof(jit_run_context, link_src_pa),
        offsetof(jit_run_context, link_block_id), offsetof(jit_run_context, link_slot_id),
        offsetof(jit_run_context, stop_pc), offsetof(jit_run_context, jalr_align_mask)};
    const auto count_links = [&](frontend::riscv::decoded_instruction d) {
        x86_64::emitter e;
        e.set_native_link_ctx(offsets);
        e.set_native_link_src(0x1000, 1);
        if (!x86_64::backend::emit_instruction(e, d)) return std::size_t{99};
        return e.take_native_links().size();
    };
    const auto c_j_links = count_links(cj);
    const auto c_beqz_links = count_links(cbeqz);
    const auto c_bnez_links = count_links(cbnez);
    check((c_j_links == 1 && c_beqz_links == 2 && c_bnez_links == 2) ||
          (c_j_links == 0 && c_beqz_links == 0 && c_bnez_links == 0),
          "compressed relative jumps use their selected relative or all-table routing");
    check(count_links(cjr) == 0 && count_links(cjalr) == 0,
          "C.JR and C.JALR use table lookups without hardcoded slots");

    constexpr std::uint64_t start = 0x5000;
    constexpr std::uint64_t target = start + 0x20;
    constexpr std::uint64_t target_b = target + 0x20;
    constexpr std::uint64_t stop_pc = target_b + 6;
    vm_t ref(0x40000);
    jit_t jit(0x40000);
    load_half(ref, start, 0x8282u);
    load_half(jit, start, 0x8282u);
    load_program(ref, target, {addi(7, 0, 4)});
    load_program(jit, target, {addi(7, 0, 4)});
    load_half(ref, target + 4, 0x9302u); // C.JALR x6
    load_half(jit, target + 4, 0x9302u);
    load_program(ref, target_b, {addi(8, 8, 3)});
    load_program(jit, target_b, {addi(8, 8, 3)});
    load_half(ref, target_b + 4, 0x8482u); // C.JR x9
    load_half(jit, target_b + 4, 0x8482u);
    ref.regs().pc = jit.regs().pc = start;
    ref.regs().x.x[5] = jit.regs().x.x[5] = target;
    ref.regs().x.x[6] = jit.regs().x.x[6] = target_b;
    ref.regs().x.x[9] = jit.regs().x.x[9] = stop_pc;
    jit.set_jit_stop_pc(stop_pc);
    const auto expected = cvm2::debug::run_until(ref, stop_pc, 100);
    const auto actual = cvm2::debug::run_until(jit, stop_pc, 100);
    check(expected.how == cvm2::debug::stop::reached &&
          actual.how == cvm2::debug::stop::reached, "compressed register jumps reach stop PC");
    same_state(ref, jit);
    check(jit.regs().x.x[7] == 4 && jit.regs().x.x[8] == 3 &&
          jit.regs().x.x[1] == target + 6,
          "C.JR and C.JALR preserve multi-target and two-byte link semantics");

    // Fill the A and B table entries on the next pass, then the following pass
    // must traverse both compressed register jumps in one C++ step call.
    ref.regs().pc = jit.regs().pc = start;
    ref.regs().x.x[7] = jit.regs().x.x[7] = 0;
    ref.regs().x.x[8] = jit.regs().x.x[8] = 0;
    (void)cvm2::debug::run_until(ref, stop_pc, 100);
    (void)cvm2::debug::run_until(jit, stop_pc, 100);
    ref.regs().pc = jit.regs().pc = start;
    ref.regs().x.x[7] = jit.regs().x.x[7] = 0;
    ref.regs().x.x[8] = jit.regs().x.x[8] = 0;
    (void)cvm2::debug::run_until(ref, stop_pc, 100);
    std::uint64_t calls = 0;
    while (jit.pc() != stop_pc && calls < 8) {
        (void)jit.step();
        ++calls;
    }
    check(calls == 1, "warm C.JR/C.JALR table chain takes one C++ step");
    same_state(ref, jit);
}

CVMT_CASE(control_compressed_relative_jumps_match_interpreter) {
    const auto run_case = [](std::uint16_t instruction, std::uint64_t x8,
                             const char* label) {
        constexpr std::uint64_t start = 0x6000;
        constexpr std::uint64_t stop_pc = start + 8;
        vm_t ref(0x40000);
        jit_t jit(0x40000);
        load_half(ref, start, instruction);
        load_half(jit, start, instruction);
        ref.regs().pc = jit.regs().pc = start;
        ref.regs().x.x[8] = jit.regs().x.x[8] = x8;
        ref.regs().x.x[1] = jit.regs().x.x[1] = 0x1234;
        jit.set_jit_stop_pc(stop_pc);
        const auto expected = cvm2::debug::run_until(ref, stop_pc, 100);
        const auto actual = cvm2::debug::run_until(jit, stop_pc, 100);
        check(expected.how == cvm2::debug::stop::reached &&
              actual.how == cvm2::debug::stop::reached, label);
        same_state(ref, jit);
        check(jit.pc() == stop_pc && jit.regs().x.x[1] == 0x1234,
              "compressed relative jump preserves exact target and link state");
    };
    run_case(0xa021u, 0, "C.J reaches its PC-relative target");
    run_case(0xc401u, 0, "taken C.BEQZ reaches its PC-relative target");
    run_case(0xe401u, 1, "taken C.BNEZ reaches its PC-relative target");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
