#include <array>
#include <cstdint>
#include <sstream>
#include <string>

#include "cvm2/cpu/exec/modules/priv.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/memory/memory.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2test::check_eq;

    struct test_csr {
        cvm2::mode current = cvm2::mode_m;
        std::uint64_t satp = 0;
        cvm2::mode level() const noexcept { return current; }
        bool tvm() const noexcept { return false; }
        std::uint64_t satp_value() const noexcept { return satp; }
    };
    struct test_xreg {
        std::array<std::uint64_t, 32> values{};
        std::uint64_t ld(std::uint8_t id) const noexcept { return values[id]; }
    };
    struct test_regs {
        std::uint64_t pc = 0;
        test_xreg x{};
        test_csr csr{};
    };
    struct test_io {};

    constexpr std::uint32_t sfence(std::uint32_t rs1, std::uint32_t rs2,
                                   std::uint32_t rd = 0) {
        return (0x09u << 25) | (rs2 << 20) | (rs1 << 15) | (rd << 7) | 0x73u;
    }

    using diag_memory = cvm2::memory<cvm2::isa::rv64i, cvm2::isa::sv39,
        cvm2::isa::mode_s, cvm2::isa::mode_u, cvm2::isa::dbg_context_diag>;

    using diag_vm = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend,
        cvm2::isa::rv64i, cvm2::isa::m, cvm2::isa::a, cvm2::isa::c,
        cvm2::isa::zicsr, cvm2::isa::sv39, cvm2::isa::mode_s,
        cvm2::isa::mode_u, cvm2::isa::dbg_context_diag>;

    static_assert(sizeof(cvm2::detail::memory::jit_context_registry) == 6192);
    static_assert(sizeof(cvm2::detail::memory::jit_context_registry_impl<true>) == 6200);
}

CVMT_CASE(jit_context_diag_registry_and_fence_counters) {
    // The extension may be present even when a direct memory user has not
    // attached a machine debug state yet; instrumentation must remain inert.
    diag_memory unbound(0x20000);
    cvm2::detail::memory::mmu_ctx unbound_ctx{};
    unbound_ctx.satp = std::uint64_t{8} << 60;
    unbound.set_ctx(unbound_ctx);
    unbound.bump_version();
    unbound.note_sfence_vma(true, true);

    diag_memory mem(0x20000);
    cvm2::detail::debug::state<cvm2::isa::rv64i, cvm2::isa::sv39,
        cvm2::isa::mode_s, cvm2::isa::mode_u,
        cvm2::isa::dbg_context_diag> debug{};
    mem.set_debug(&debug);

    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.satp = (std::uint64_t{8} << 60) | 1;
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    mem.set_ctx(ctx);
    mem.set_ctx(ctx);
    const auto context_a = mem.jit_context_id();
    const auto epoch_before_satp = mem.jit_version();
    ctx.satp = (std::uint64_t{8} << 60) | 2;
    mem.set_ctx(ctx);
    const auto context_b = mem.jit_context_id();
    ctx.satp = (std::uint64_t{8} << 60) | 1;
    mem.set_ctx(ctx);
    check(mem.jit_context_id() == context_a && context_a != context_b &&
              mem.jit_version() == epoch_before_satp,
          "SATP context reuse is independent of mapping epoch");
    for (std::uint64_t ppn = 3; ppn <= 10; ++ppn) {
        ctx.satp = (std::uint64_t{8} << 60) | ppn;
        mem.set_ctx(ctx);
        (void)mem.jit_version();
    }
    auto& s = debug.context_diag.value;
    check(s.satp_changes == 11 && s.translation_version_bump_satp == 11,
          "SATP counter tracks only actual root changes");
    check(s.registry_active_hits >= 1 && s.registry_key_hits >= 1 &&
              s.registry_misses == 10 && s.registry_evictions == 0 &&
              s.context_ids_issued == 10,
          "256-entry registry retains contexts without eviction");

    test_regs regs{};
    test_io io{};
    regs.csr.current = cvm2::mode_s;
    regs.csr.satp = std::uint64_t{8} << 60;
    const auto context_before_fence = mem.jit_context_id();
    const auto epoch_before_fence = mem.jit_version();
    const auto fence_all = sfence(0, 0);
    check(cvm2::detail::exec::deliver::sfence_vma::exec(regs, mem, io, fence_all) == nullptr,
          "valid SFENCE.VMA executes");
    regs.x.values[3] = 0;
    regs.x.values[4] = 0;
    check(cvm2::detail::exec::deliver::sfence_vma::exec(regs, mem, io, sfence(3, 4)) == nullptr,
          "zero values in nonzero registers execute a scoped fence");
    regs.x.values[3] = 0x4000;
    regs.x.values[4] = 7;
    check(cvm2::detail::exec::deliver::sfence_vma::exec(regs, mem, io, sfence(3, 4)) == nullptr,
          "scoped SFENCE.VMA executes");
    check(cvm2::detail::exec::deliver::sfence_vma::exec(regs, mem, io, sfence(0, 4)) == nullptr,
          "VA wildcard is selected by rs1=x0");
    check(cvm2::detail::exec::deliver::sfence_vma::exec(regs, mem, io, sfence(3, 0)) == nullptr,
          "ASID wildcard is selected by rs2=x0");
    regs.x.values[3] = std::uint64_t{1} << 39;
    check(cvm2::detail::exec::deliver::sfence_vma::exec(regs, mem, io, sfence(3, 0)) == nullptr,
          "legal noncanonical Sv39 SFENCE is a spec no-op");
    check(cvm2::detail::exec::deliver::sfence_vma::exec(regs, mem, io, sfence(0, 0, 1)) != nullptr,
          "invalid SFENCE.VMA traps");
    check(s.sfence_vma == 6, "legal fence count includes one noncanonical no-op");
    check(s.sfence_all_va == 2 && s.sfence_all_asid == 3,
          "wildcard counters use source register indices");
    check(s.translation_version_bump_sfence == 1,
          "only the global fence bumps epoch when no JIT observer is registered");
    check(s.sfence_scoped_invalidations == 4 && s.sfence_observer_fallbacks == 0 &&
              s.sfence_leaf_metadata_fallbacks == 0,
          "scoped TLB invalidations succeed without a JIT observer or global bump");
    (void)mem.jit_version();
    check(mem.jit_context_id() == context_before_fence &&
               mem.jit_version() == epoch_before_fence + 1 &&
              s.context_ids_issued == 10,
          "global SFENCE advances epoch without clearing context registry");

    const auto walk = mem.fetch<std::uint16_t>(0x4000);
    check(walk.err != nullptr && s.va_tlb_misses != 0 && s.va_page_walks != 0,
          "paged fetch miss and failed page walk are counted");
    const auto walks_before_noncanonical = s.va_page_walks;
    const auto noncanonical = mem.fetch<std::uint16_t>(std::uint64_t{1} << 39);
    check(noncanonical.err != nullptr && s.va_page_walks == walks_before_noncanonical + 1,
          "page-walk counter counts translate entries rejected before PTE reads");

    std::array<std::byte, 4096> borrowed{};
    check(mem.map_borrowed(0x10000, borrowed.data(), borrowed.size(), false) == nullptr,
          "map borrowed pages for mapping invalidation counter");
    check(mem.unmap(0x10000, borrowed.size()) == nullptr,
          "unmap borrowed pages for mapping invalidation counter");
    const std::byte mapping_value{0x2a};
    check(mem.write_mapping(0, &mapping_value, sizeof(mapping_value)) == nullptr,
          "write page-table bytes through mapping invalidation path");
    check(s.version_bump_mapping == 3,
          "mapping counter counts map, unmap, and write_mapping invalidations");

    const auto context_before_pmp = mem.jit_context_id();
    const auto epoch_before_pmp = mem.jit_version();
    const auto pmp_before = s.pmp_generation_changes;
    mem.pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r);
    (void)mem.jit_version();
    check(s.pmp_generation_changes == pmp_before + 1 &&
              mem.jit_context_id() == context_before_pmp &&
              mem.jit_version() == epoch_before_pmp + 1,
          "PMP advances mapping epoch without changing context identity");
}

CVMT_CASE(jit_context_diag_vm_fallback_and_dispatch_counters) {
    diag_vm jit(0x20000);
    auto& mem = jit.mem();
    check(mem.store_phys<std::uint32_t>(0, 0x00100093u) == nullptr,
          "write translated ADDI instruction");
    check(mem.store_phys<std::uint32_t>(4, 0x00000073u) == nullptr,
          "write SYSTEM instruction");
    jit.regs().pc = 0;
    (void)jit.jit_step();
    jit.regs().pc = 4;
    (void)jit.jit_step();
    const auto& s = jit.debug().context_diag.value;
    check(s.pc_slot_misses >= 2 && s.code_cache_creates >= 1,
          "JIT dispatch misses and cache creation are counted");
    check(s.code_cache_creations_after_version_change == 0,
          "same-version cache creation is not labeled a retranslation");
    check(s.system_csr_fallbacks == 1,
          "SYSTEM/CSR opcode interpreter fallback is counted");
    std::ostringstream output;
    cvm2::detail::debug::write_context_diag(output, jit.debug());
    check(output.str().starts_with("CTXDIAG sfence_vma=") &&
              output.str().find("sfence_leaf_metadata_fallbacks=") != std::string::npos &&
              output.str().find("code_cache_creations_after_version_change=0") != std::string::npos,
          "opt-in dump emits labeled counters including leaf metadata fallback");

    cvm2::detail::debug::state<cvm2::isa::rv64i> no_diag{};
    std::ostringstream empty_output;
    cvm2::detail::debug::write_context_diag(empty_output, no_diag);
    check(empty_output.str().empty(), "disabled counter dump has no output");
}

CVMT_CASE(jit_context_diag_shared_system_semantics_count_once) {
    diag_vm jit(0x20000);
    auto& mem = jit.mem();
    check(mem.store_phys<std::uint32_t>(0, sfence(1, 0)) == nullptr,
          "write scoped SFENCE for JIT observer path");
    check(mem.store_phys<std::uint32_t>(4, sfence(0, 0)) == nullptr,
          "write global SFENCE for JIT fast path");
    check(mem.store_phys<std::uint32_t>(8, sfence(0, 0, 1)) == nullptr,
          "write trapping SFENCE for SYSTEM replay");
    jit.regs().x.x[1] = 0x1234;
    const auto epoch_before = mem.jit_version();

    jit.regs().pc = 0;
    check(jit.jit_step() == nullptr, "scoped SFENCE executes through shared JIT semantics");
    auto& s = jit.debug().context_diag.value;
    check(s.sfence_vma == 1 && s.sfence_all_va == 0 && s.sfence_all_asid == 1 &&
              s.sfence_scoped_invalidations == 1 && s.sfence_observer_callbacks == 1 &&
              s.sfence_observer_fallbacks == 0 && mem.jit_version() == epoch_before,
          "scoped SFENCE notifies observer once without global epoch bump");
    check(jit.jit_fallbacks() == 0, "scoped fast-path SFENCE does not fall back");

    jit.regs().pc = 4;
    check(jit.jit_step() == nullptr, "global SFENCE executes through shared semantics");
    check(s.sfence_vma == 2 && s.sfence_all_va == 1 && s.sfence_all_asid == 2 &&
              s.translation_version_bump_sfence == 1 && mem.jit_version() == epoch_before + 1,
          "global SFENCE advances epoch once and counts x0 wildcards");

    jit.regs().pc = 8;
    (void)jit.jit_step();
    std::uint64_t cause = 0;
    check(jit.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, cause) && cause == 2,
          "illegal SFENCE traps through SYSTEM replay");
    check(s.sfence_vma == 2,
          "trapping shared SFENCE does not increment valid-execution counters");
    check(s.system_csr_fallbacks == 1 && jit.jit_fallbacks() == 1,
          "direct trap replay is counted once as a SYSTEM fallback");
}

CVMT_CASE(jit_pt_tracking_public_opt_in_elides_only_clean_global_sfence) {
    diag_vm jit(0x20000);
    auto& mem = jit.mem();
    check(mem.store_phys<std::uint32_t>(0, sfence(0, 0)) == nullptr,
          "write clean global SFENCE for JIT execution");
    check(mem.store_phys<std::uint32_t>(4, sfence(1, 0)) == nullptr,
          "write scoped SFENCE for dirty-tracker fallback");
    check(mem.store_phys<std::uint32_t>(8, sfence(0, 0)) == nullptr,
          "write disabled-tracking global SFENCE");

    const auto before_enable = mem.jit_version();
    check(jit.enable_page_table_write_tracking(), "public JIT opt-in enables PTE tracking");
    check(mem.jit_version() != before_enable,
          "enabling through the JIT API first performs a full translation invalidation");
    auto& stats = jit.debug().context_diag.value;
    const auto clean_epoch = mem.jit_version();
    jit.regs().pc = 0;
    check(jit.jit_step() == nullptr, "clean global SFENCE executes through the JIT");
    check(mem.jit_version() == clean_epoch,
          "clean global SFENCE elides its translation-version bump");
    check(stats.sfence_vma == 1 && stats.translation_version_bump_sfence == 0,
          "T0 records the legal SFENCE but no translation-version bump");
    check_eq(mem.page_table_tracking_counters().clean_elided, std::uint64_t{1},
             "T4 records the clean global elision");
    check_eq(mem.page_table_tracking_counters().global_bumps_avoided, std::uint64_t{1},
             "T4 records one avoided global bump");

    check(mem.mark_page_table_page(0x1000), "classify one PT page for scoped fallback");
    check(mem.note_page_table_write(0x1000, 8), "dirty the classified PT page");
    jit.regs().x.x[1] = 0x4000;
    jit.regs().pc = 4;
    const auto dirty_epoch = mem.jit_version();
    check(jit.jit_step() == nullptr, "dirty scoped SFENCE executes through the JIT");
    check(mem.jit_version() != dirty_epoch,
          "dirty scoped SFENCE falls back to one global translation bump");
    check(stats.sfence_vma == 2 && stats.translation_version_bump_sfence == 1 &&
              stats.sfence_scoped_invalidations == 0 &&
              stats.sfence_observer_callbacks == 0 &&
              stats.sfence_observer_fallbacks == 0,
          "T0 records the global bump while the dirty path bypasses scoped observers");
    check_eq(mem.page_table_tracking_counters().dirty_forced_global, std::uint64_t{1},
             "T4 identifies the dirty cause of the global fallback");
    check_eq(mem.page_table_tracking_counters().scope_forced_global, std::uint64_t{0},
             "dirty fallback is counted by cause, before scoped observer dispatch");

    check(jit.enable_page_table_write_tracking(false), "public JIT API disables tracking");
    const auto disabled_epoch = mem.jit_version();
    jit.regs().pc = 8;
    check(jit.jit_step() == nullptr, "disabled-tracking global SFENCE executes through the JIT");
    check(mem.jit_version() != disabled_epoch,
          "a global SFENCE keeps its bump when tracking is disabled");
    check(stats.translation_version_bump_sfence == 2,
          "T0 counts the disabled-tracking global bump");
    check(mem.page_table_tracking_unknown(),
          "disabling an active interval makes the tracker sticky-unknown");
    check(!jit.enable_page_table_write_tracking(),
          "public JIT API refuses to re-enable after an unobserved interval");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
