#include <cstdint>
#include <array>
#include <utility>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "framework/framework.hpp"

namespace cvm2::jit {
    struct jit_vm_test_access {
        template <class VM>
        static std::size_t index(std::uint64_t pc, std::uint64_t context_id) {
            return VM::pc_slot_index(pc, context_id);
        }
        template <class VM>
        static std::array<std::uint64_t, 6> slot(const VM& vm, std::uint64_t pc,
                                                 std::uint64_t context_id) {
            const auto& s = vm.pc_slots_[VM::pc_slot_index(pc, context_id)];
            return {s.pc, s.context_id, s.mapping_epoch, s.code_epoch, s.rx_tag, s.payload};
        }
        template <class VM>
        static std::array<std::uint64_t, 4> scope(const VM& vm, std::uint64_t pc,
                                                  std::uint64_t context_id) {
            const auto& s = vm.pc_slots_[VM::pc_slot_index(pc, context_id)];
            const auto& m = vm.pc_slot_scopes_[VM::pc_slot_index(pc, context_id)];
            return {m.asid, m.leaf_shift, m.pte_global, m.valid && s.rx_tag != 0};
        }
        template <class VM>
        static std::uint8_t va_leaf_shift(const VM& vm, std::uint64_t va,
                                          std::uint64_t context_id) {
            const auto vpn = va >> 12;
            const auto index = static_cast<std::size_t>(vpn + context_id) & vm.va_table_.mask();
            return vm.va_table_.leaf_shift_at(index);
        }
        template <class VM>
        static bool va_lookup(const VM& vm, std::uint64_t va, std::uint64_t context_id) {
            std::uint64_t pa = 0;
            return vm.va_table_.lookup(va, context_id, vm.mem().jit_version(),
                                       cvm2::jit::va_table::execute, pa);
        }
        template <class VM>
        static void forget_leaf_metadata(VM& vm, std::uint64_t va,
                                         std::uint64_t context_id) {
            const auto vpn = va >> 12;
            const auto index = static_cast<std::size_t>(vpn + context_id) & vm.va_table_.mask();
            const auto old = vm.va_table_.data()[index];
            vm.va_table_.insert(va, old.ppn << 12, old.context_id, old.version,
                                old.permissions, old.host_page, old.pte_global, old.asid, 0);
            vm.pc_slot_scopes_[VM::pc_slot_index(va, context_id)].leaf_shift = 0;
        }
        template <class VM>
        static void set_slot(VM& vm, std::uint64_t pc, std::uint64_t context_id,
                             std::uint64_t slot_pc, std::uint64_t slot_context,
                             std::uint64_t epoch, std::uint64_t code_epoch,
                             std::uint64_t rx_tag, std::uint64_t payload) {
            auto& s = vm.pc_slots_[VM::pc_slot_index(pc, context_id)];
            s = {slot_pc, slot_context, epoch, code_epoch, rx_tag, payload};
        }
        template <class VM>
        static std::uint64_t code_epoch(const VM& vm) { return vm.code_epoch_; }
        template <class VM>
        static std::uint8_t page_flags(const VM& vm, std::size_t ppn) {
            return vm.cache_.page_code_flags()[ppn];
        }
    };
}

namespace {
    using cvm2test::check;
    using cvm2test::check_eq;
    using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend,
                                    cvm2::isa::rv64i, cvm2::isa::sv39,
                                    cvm2::isa::dbg_context_diag>;
    constexpr std::uint64_t pte_v = 1;
    constexpr std::uint64_t pte_r = 2;
    constexpr std::uint64_t pte_w = 4;
    constexpr std::uint64_t pte_x = 8;
    constexpr std::uint64_t pte_a = 0x40;
    constexpr std::uint64_t pte_d = 0x80;
    constexpr std::uint64_t pte_table(std::uint64_t pa) {
        return ((pa >> 12) << 10) | pte_v;
    }
    constexpr std::uint64_t pte_leaf(std::uint64_t pa) {
        return ((pa >> 12) << 10) | pte_v | pte_r | pte_w | pte_x | pte_a | pte_d;
    }
    constexpr std::uint32_t jal(unsigned rd, int imm) {
        const auto v = static_cast<std::uint32_t>(imm);
        return (((v >> 20) & 1) << 31) | (((v >> 1) & 0x3ff) << 21) |
               (((v >> 11) & 1) << 20) | (((v >> 12) & 0xff) << 12) |
               (rd << 7) | 0x6f;
    }
    constexpr std::uint32_t ld(unsigned rd, unsigned rs1) {
        return (rs1 << 15) | (3u << 12) | (rd << 7) | 0x03u;
    }
    constexpr std::uint32_t addi(unsigned rd, unsigned rs1, int imm) {
        return ((static_cast<std::uint32_t>(imm) & 0xfff) << 20) |
               (rs1 << 15) | (rd << 7) | 0x13u;
    }
    constexpr std::uint32_t sb(unsigned rs2, unsigned rs1, int imm) {
        const auto value = static_cast<std::uint32_t>(imm) & 0xfff;
        return ((value >> 5) << 25) | (rs2 << 20) | (rs1 << 15) |
               ((value & 0x1f) << 7) | 0x23u;
    }

    void set_ctx(jit_t& jit, std::uint64_t root_ppn) {
        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp = (std::uint64_t{8} << 60) | root_ppn;
        ctx.set_level(cvm2::mode_s, cvm2::mode_s);
        jit.mem().set_ctx(ctx);
    }

    void run_to_source(jit_t& jit, std::uint64_t source_va) {
        for (unsigned i = 0; i < 8; ++i) {
            check(!jit.jit_step(), "context loop JIT step succeeds");
            if (jit.pc() == source_va)
                return;
        }
        check(false, "context loop returns to its source PC");
    }
}

CVMT_CASE(jit_context_switch_aba_reuses_physical_code_and_native_link) {
    constexpr std::uint64_t source_va = 0x1000;
    constexpr std::uint64_t source_pa = 0x7000;
    constexpr std::uint64_t target_a_pa = 0x8000;
    constexpr std::uint64_t target_b_pa = 0x9000;
    jit_t jit{0x20000};
    auto& mem = jit.mem();

    // Root A: 0x1000 -> source PA, 0x2000 -> target A PA.
    check(!mem.store_phys<std::uint64_t>(0x1000, pte_table(0x2000)), "A root table");
    check(!mem.store_phys<std::uint64_t>(0x2000, pte_table(0x3000)), "A middle table");
    check(!mem.store_phys<std::uint64_t>(0x3000 + 8, pte_leaf(source_pa)), "A source leaf");
    check(!mem.store_phys<std::uint64_t>(0x3000 + 16, pte_leaf(target_a_pa)), "A target leaf");

    // Root B maps the same source VA to the same PA, but the same target VA to a
    // different physical page. The source block/link site is therefore shared.
    check(!mem.store_phys<std::uint64_t>(0x4000, pte_table(0x5000)), "B root table");
    check(!mem.store_phys<std::uint64_t>(0x5000, pte_table(0x6000)), "B middle table");
    check(!mem.store_phys<std::uint64_t>(0x6000 + 8, pte_leaf(source_pa)), "B source leaf");
    check(!mem.store_phys<std::uint64_t>(0x6000 + 16, pte_leaf(target_b_pa)), "B target leaf");
    check(!mem.store_phys<std::uint32_t>(source_pa, jal(0, 0x1000)), "shared source JAL");
    check(!mem.store_phys<std::uint32_t>(target_a_pa, jal(0, -0x1000)), "A return JAL");
    check(!mem.store_phys<std::uint32_t>(target_b_pa, jal(0, -0x1000)), "B return JAL");

    jit.set_jit_stop_pc(source_va);
    jit.regs().pc = source_va;
    set_ctx(jit, 1);
    run_to_source(jit, source_va);
    run_to_source(jit, source_va); // resolves the first target link
    const auto token_a = mem.jit_context_id();
    const auto epoch_a = mem.jit_version();
    const auto index_a = cvm2::jit::jit_vm_test_access::index<jit_t>(source_va, token_a);
    const auto source_a = cvm2::jit::jit_vm_test_access::slot(jit, source_va, token_a);
    const auto target_a_slot = cvm2::jit::jit_vm_test_access::slot(jit, 0x2000, token_a);
    check(source_a[0] == source_va && source_a[1] == token_a &&
              source_a[2] == epoch_a && source_a[4] != 0,
          "A PC slot stores PC, stable context ID, mapping epoch, and code target");
    check(source_a[3] == cvm2::jit::jit_vm_test_access::code_epoch(jit),
          "A PC slot carries a full-width code epoch");
    const auto a_blocks = jit.blocks_created();
    const auto a_instructions = jit.instructions_translated();
    check_eq(a_blocks, std::uint64_t{2}, "A translates shared source and target A");

    set_ctx(jit, 4);
    const auto token_b = mem.jit_context_id();
    const auto epoch_b = mem.jit_version();
    const auto index_b = cvm2::jit::jit_vm_test_access::index<jit_t>(source_va, token_b);
    check(token_a != token_b && epoch_a == epoch_b && index_a != index_b,
          "A and B keep distinct identity slots at the same mapping epoch");
    jit.regs().pc = source_va;
    run_to_source(jit, source_va);
    run_to_source(jit, source_va); // rotates A to the direct-site secondary record
    const auto b_blocks = jit.blocks_created();
    const auto b_instructions = jit.instructions_translated();
    check_eq(b_blocks, a_blocks + 1, "B adds only its distinct physical target block");
    check(b_instructions > a_instructions, "B translates its new target PA");

    set_ctx(jit, 1);
    jit.regs().pc = source_va;
    run_to_source(jit, source_va);
    const auto retained_a = cvm2::jit::jit_vm_test_access::slot(jit, source_va, token_a);
    const auto retained_b = cvm2::jit::jit_vm_test_access::slot(jit, source_va, token_b);
    check(retained_a[0] == source_va && retained_a[1] == token_a &&
              retained_a[2] == epoch_a && retained_a[4] != 0 &&
              retained_b[0] == source_va && retained_b[1] == token_b &&
              retained_b[2] == epoch_b && retained_b[4] != 0,
          "A/B/A retains both source PC slots at the shared mapping epoch");
    check_eq(jit.blocks_created(), b_blocks,
             "A return reuses resident physical blocks without retranslation");
    check_eq(jit.instructions_translated(), b_instructions,
             "A return reuses its translation and direct-link secondary record");

    // Plant a valid but colliding slot for another PC at A's source index. The
    // PC tag must reject it and execute the source JAL (to 0x2000), not the
    // target A JAL (back to 0x1000).
    std::uint64_t colliding_pc = source_va + 4;
        while (cvm2::jit::jit_vm_test_access::index<jit_t>(colliding_pc, token_a) != index_a)
        colliding_pc += 4;
    check(colliding_pc != source_va, "find a distinct PC with the same direct-map index");
    cvm2::jit::jit_vm_test_access::set_slot(
        jit, source_va, token_a, colliding_pc, token_a, epoch_a, target_a_slot[3],
        target_a_slot[4], target_a_slot[5]);
    jit.set_jit_stop_pc(0x2000);
    jit.regs().pc = source_va;
    check(!jit.jit_step(), "colliding PC slot is rejected and source executes");
    check_eq(jit.pc(), std::uint64_t{0x2000},
             "PC collision misses instead of dispatching the other PC's valid block");

    const auto before_code_write = jit.blocks_created();
    check(!mem.store_phys<std::uint32_t>(source_pa, jal(0, 0x1000)),
          "physical code write touches the shared source PA");
    jit.regs().pc = source_va;
    run_to_source(jit, source_va);
    check(jit.blocks_created() > before_code_write,
          "physical code write invalidates the shared PA block across contexts");
    const auto after_code_write = jit.blocks_created();
    set_ctx(jit, 4);
    jit.regs().pc = source_va;
    run_to_source(jit, source_va);
    check_eq(jit.blocks_created(), after_code_write,
             "the other context reuses the rebuilt shared physical block");

    jit.reset();
    set_ctx(jit, 1);
    jit.set_jit_stop_pc(source_va);
    jit.regs().pc = source_va;
    run_to_source(jit, source_va);
    check_eq(jit.blocks_created(), after_code_write,
             "reset drops VA/PC metadata but preserves valid PA-keyed code blocks");
}

CVMT_CASE(jit_pt_observer_mirror_survives_move_and_reset_fails_closed) {
    jit_t source{0x20000};
    auto& mem = source.mem();
    check(source.enable_page_table_write_tracking(), "enable PT tracking for JIT observer");
    check(mem.mark_page_table_page(0x1000), "memory bitmap marks a root page");
    const auto source_flags = cvm2::jit::jit_vm_test_access::page_flags(source, 1);
    check((source_flags & cvm2::jit::code_cache<cvm2::jit::x86_64::backend>::page_flag_pt) != 0,
          "memory PT mark reaches the live JIT cache mirror");

    jit_t moved{std::move(source)};
    const auto moved_flags = cvm2::jit::jit_vm_test_access::page_flags(moved, 1);
    check((moved_flags & cvm2::jit::code_cache<cvm2::jit::x86_64::backend>::page_flag_pt) != 0,
          "moved JIT observer is seeded into its fresh cache");
    check(moved.mem().page_table_tracking_unknown(),
          "JIT move keeps the shared memory fail-closed during observer rebinding");
    moved.reset();
    check(moved.mem().page_table_tracking_unknown(),
          "JIT reset remains fail-closed for every observer on shared memory");
}

CVMT_CASE(jit_inline_store_to_pt_page_reports_once_and_forces_fence) {
    constexpr std::uint64_t root_pa = 0x1000;
    constexpr std::uint64_t middle_pa = 0x2000;
    constexpr std::uint64_t leaf_pa = 0x3000;
    constexpr std::uint64_t code_pa = 0x7000;
    constexpr std::uint64_t code_va = 0x1000;
    jit_t jit{0x20000};
    auto& mem = jit.mem();
    check(!mem.store_phys<std::uint64_t>(root_pa, pte_table(middle_pa)), "root table");
    check(!mem.store_phys<std::uint64_t>(middle_pa, pte_table(leaf_pa)), "middle table");
    check(!mem.store_phys<std::uint64_t>(leaf_pa + 8, pte_leaf(code_pa)), "code leaf");
    check(!mem.store_phys<std::uint64_t>(leaf_pa + 16, pte_leaf(root_pa)), "PT data alias leaf");
    const std::array<std::uint32_t, 6> program{
        0x000020b7u,                         // lui x1, 2 => data_va
        ld(3, 1),                            // prime the JIT data translation
        addi(1, 1, 0x100),                   // address an unused root PTE slot
        addi(2, 0, 42),
        sb(2, 1, 0),
        0x00000063u                          // stop after the store
    };
    for (std::size_t i = 0; i < program.size(); ++i)
        check(!mem.store_phys<std::uint32_t>(code_pa + i * 4, program[i]),
              "write test program into physical code page");
    set_ctx(jit, 1);
    check(jit.enable_page_table_write_tracking(), "enable PT tracking before JIT walk");
    jit.regs().pc = code_va;

    for (unsigned i = 0; i < 8 && jit.pc() < code_va + 20; ++i)
        check(!jit.jit_step(), "JIT resolves and executes the store block");
    check_eq(jit.pc(), code_va + 20, "store retires once and exits at the next guest PC");
    check_eq(mem.load_phys<std::uint8_t>(root_pa + 0x100).value, std::uint8_t{42},
             "inline store changed exactly the requested PT-page byte");
    check(mem.page_table_tracking_dirty(), "inline store completion marks PT tracker dirty");
    check_eq(mem.page_table_tracking_counters().writes_by_source[
                 static_cast<std::size_t>(cvm2::detail::memory::pt_write_source::jit_inline)],
             std::uint64_t{1}, "inline store is reported exactly once by the JIT path");
    const auto before_fence = mem.jit_version();
    mem.invalidate_translation({});
    check(mem.jit_version() != before_fence, "inline PT write forces a global fence");
}

CVMT_CASE(jit_sfence_invalidates_all_context_va_records_after_pte_change) {
    constexpr std::uint64_t code_va = 0x1000;
    constexpr std::uint64_t data_va = 0x2000;
    constexpr std::uint64_t code_pa = 0x7000;
    constexpr std::uint64_t data_a_pa = 0x8000;
    constexpr std::uint64_t data_b_pa = 0x9000;
    constexpr std::uint64_t data_a_new_pa = 0xa000;
    jit_t jit{0x20000};
    auto& mem = jit.mem();
    check(!mem.store_phys<std::uint64_t>(0x1000, pte_table(0x2000)), "SFENCE A root");
    check(!mem.store_phys<std::uint64_t>(0x2000, pte_table(0x3000)), "SFENCE A middle");
    check(!mem.store_phys<std::uint64_t>(0x3000 + 8, pte_leaf(code_pa)), "SFENCE A code PTE");
    check(!mem.store_phys<std::uint64_t>(0x3000 + 16, pte_leaf(data_a_pa)), "SFENCE A data PTE");
    check(!mem.store_phys<std::uint64_t>(0x4000, pte_table(0x5000)), "SFENCE B root");
    check(!mem.store_phys<std::uint64_t>(0x5000, pte_table(0x6000)), "SFENCE B middle");
    check(!mem.store_phys<std::uint64_t>(0x6000 + 8, pte_leaf(code_pa)), "SFENCE B code PTE");
    check(!mem.store_phys<std::uint64_t>(0x6000 + 16, pte_leaf(data_b_pa)), "SFENCE B data PTE");
    check(!mem.store_phys<std::uint32_t>(code_pa, ld(10, 5)), "load data instruction");
    check(!mem.store_phys<std::uint32_t>(code_pa + 4, jal(0, 0)), "stop-loop instruction");
    constexpr std::uint64_t value_a = 0x1111222233334444ull;
    constexpr std::uint64_t value_b = 0x5555666677778888ull;
    constexpr std::uint64_t value_a_new = 0x9999aaaabbbbccccull;
    check(!mem.store_phys<std::uint64_t>(data_a_pa, value_a), "A data value");
    check(!mem.store_phys<std::uint64_t>(data_b_pa, value_b), "B data value");
    check(!mem.store_phys<std::uint64_t>(data_a_new_pa, value_a_new), "new A data value");

    jit.set_jit_stop_pc(code_va);
    jit.regs().x.x[5] = data_va;
    set_ctx(jit, 1);
    jit.regs().pc = code_va;
    check(!jit.jit_step(), "A load executes");
    check_eq(jit.regs().x.x[10], value_a, "A reads its own data translation");
    const auto blocks_a = jit.blocks_created();
    const auto translated_a = jit.instructions_translated();

    set_ctx(jit, 4);
    jit.regs().pc = code_va;
    check(!jit.jit_step(), "B load executes");
    check_eq(jit.regs().x.x[10], value_b, "B reads its own same-VA translation");
    set_ctx(jit, 1);
    jit.regs().pc = code_va;
    check(!jit.jit_step(), "returning to A load executes");
    check_eq(jit.regs().x.x[10], value_a, "A's resident VA record survives B");
    check_eq(jit.blocks_created(), blocks_a, "A/B/A keeps the shared code block resident");
    check_eq(jit.instructions_translated(), translated_a,
             "A/B/A does not retranslate the shared code PA");

    // Replace A's data leaf and execute a conservative global SFENCE.VMA.
    check(!mem.store_phys<std::uint64_t>(0x3000 + 16, pte_leaf(data_a_new_pa)),
          "modify A data PTE through physical memory");
    const auto context_a_before_fence = mem.jit_context_id();
    const auto epoch_before_fence = mem.jit_version();
    mem.bump_version();
    const auto epoch_after_fence = mem.jit_version();
    check_eq(mem.jit_context_id(), context_a_before_fence,
             "global fence preserves the active stable context ID");
    check(epoch_after_fence != epoch_before_fence,
          "global fence advances the independent mapping epoch");
    jit.regs().pc = code_va;
    check(!jit.jit_step(), "A load executes after global SFENCE");
    check_eq(jit.regs().x.x[10], value_a_new,
             "SFENCE invalidates A and B cached VA records before reuse");
}

CVMT_CASE(jit_scoped_sfence_keeps_pc_and_va_sidecars_for_unrelated_4k_leaf) {
    constexpr std::uint64_t selected_va = 0x1000, unrelated_va = 0x2000;
    constexpr std::uint64_t old_selected_pa = 0x7000, new_selected_pa = 0x8000;
    constexpr std::uint64_t old_unrelated_pa = 0x9000, new_unrelated_pa = 0xA000;
    jit_t jit{0x20000};
    auto& mem = jit.mem();
    check(!mem.store_phys<std::uint64_t>(0x1000, pte_table(0x2000)), "precision root");
    check(!mem.store_phys<std::uint64_t>(0x2000, pte_table(0x3000)), "precision middle");
    check(!mem.store_phys<std::uint64_t>(0x3000 + 8, pte_leaf(old_selected_pa)),
          "selected 4K leaf");
    check(!mem.store_phys<std::uint64_t>(0x3000 + 16, pte_leaf(old_unrelated_pa)),
          "unrelated 4K leaf in the same 1G region");
    check(!mem.store_phys<std::uint32_t>(old_selected_pa, jal(0, 0)), "selected old code");
    check(!mem.store_phys<std::uint32_t>(new_selected_pa, jal(0, 0)), "selected new code");
    check(!mem.store_phys<std::uint32_t>(old_unrelated_pa, jal(0, 0)), "unrelated old code");
    check(!mem.store_phys<std::uint32_t>(new_unrelated_pa, jal(0, 0)), "unrelated new code");
    set_ctx(jit, 1);
    jit.set_jit_stop_pc(selected_va);
    jit.regs().pc = selected_va;
    run_to_source(jit, selected_va);
    jit.regs().pc = unrelated_va;
    jit.set_jit_stop_pc(unrelated_va);
    run_to_source(jit, unrelated_va);
    const auto context = mem.jit_context_id();
    const auto selected_scope = cvm2::jit::jit_vm_test_access::scope(jit, selected_va, context);
    const auto unrelated_scope = cvm2::jit::jit_vm_test_access::scope(jit, unrelated_va, context);
    check(selected_scope[3] != 0 && selected_scope[1] == 12 &&
              unrelated_scope[3] != 0 && unrelated_scope[1] == 12,
          "real JIT PC sidecar records 4K leaf metadata for both PCs");
    check(cvm2::jit::jit_vm_test_access::va_leaf_shift(jit, selected_va, context) == 12 &&
              cvm2::jit::jit_vm_test_access::va_leaf_shift(jit, unrelated_va, context) == 12,
          "real JIT VA sidecar records 4K leaf metadata for both translations");

    check(!mem.store_phys<std::uint64_t>(0x3000 + 8, pte_leaf(new_selected_pa)),
          "remap selected 4K leaf");
    check(!mem.store_phys<std::uint64_t>(0x3000 + 16, pte_leaf(new_unrelated_pa)),
          "remap unrelated 4K leaf");
    mem.invalidate_translation({selected_va, std::uint16_t{0}, false});
    check(!cvm2::jit::jit_vm_test_access::va_lookup(jit, selected_va, context),
          "matching VA-table entry is invalidated");
    check(cvm2::jit::jit_vm_test_access::va_lookup(jit, unrelated_va, context),
          "unrelated VA-table entry in the same 1G range remains valid");
    check(cvm2::jit::jit_vm_test_access::scope(jit, selected_va, context)[3] == 0,
          "matching PC slot is invalidated");
    check(cvm2::jit::jit_vm_test_access::scope(jit, unrelated_va, context)[3] != 0,
          "unrelated PC slot in the same 1G range remains valid");
    cvm2::jit::jit_vm_test_access::forget_leaf_metadata(jit, unrelated_va, context);
    const auto version_before_unknown = mem.jit_version();
    const auto bumps_before_unknown = jit.debug().context_diag.value.translation_version_bump_sfence;
    const auto fallback_before_unknown = jit.debug().context_diag.value.sfence_leaf_metadata_fallbacks;
    mem.invalidate_translation({unrelated_va, std::uint16_t{0}, false});
    check(mem.jit_version() != version_before_unknown,
          "unknown JIT sidecar leaf metadata forces a memory-level global bump");
    check(jit.debug().context_diag.value.translation_version_bump_sfence ==
              bumps_before_unknown + 1 &&
              jit.debug().context_diag.value.sfence_leaf_metadata_fallbacks ==
                  fallback_before_unknown + 1,
          "unknown PC/VA sidecars trigger exactly one counted global bump");
}

CVMT_CASE(jit_vm_move_rebinds_context_token_and_runtime_pointers) {
    constexpr std::uint64_t code_va = 0x1000;
    constexpr std::uint64_t code_pa = 0x7000;
    jit_t source{0x20000};
    check(!source.mem().store_phys<std::uint64_t>(0x1000, pte_table(0x2000)), "move root");
    check(!source.mem().store_phys<std::uint64_t>(0x2000, pte_table(0x3000)), "move middle");
    check(!source.mem().store_phys<std::uint64_t>(0x3000 + 8, pte_leaf(code_pa)), "move code leaf");
    check(!source.mem().store_phys<std::uint32_t>(code_pa, jal(0, 0)), "move loop instruction");
    set_ctx(source, 1);
    const auto token = source.mem().jit_context_id();
    const auto epoch = source.mem().jit_version();
    source.set_jit_stop_pc(code_va);
    source.regs().pc = code_va;
    jit_t moved{std::move(source)};
    check_eq(moved.mem().jit_context_id(), token,
             "jit_vm move preserves the active stable context ID");
    check_eq(moved.mem().jit_version(), epoch,
             "jit_vm move preserves the current mapping epoch");
    moved.set_jit_stop_pc(code_va);
    check(!moved.jit_step(), "moved JIT VM refreshes its new runtime context pointers");
    check(moved.blocks_created() != 0, "moved JIT VM safely creates its fresh PA code cache");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
