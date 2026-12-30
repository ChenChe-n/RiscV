// Zicbom/Zicboz encoding, feature gating and physical block zeroing.

#include <array>
#include <cstdint>
#include <cstdio>
#include <variant>

#include "cvm2/cvm2.hpp"
#include "cvm2/cpu/exec/modules/cmo.hpp"
#include "framework/framework.hpp"

namespace {
    namespace cmo = cvm2::detail::exec::cmo;
    namespace isa = cvm2::isa;
    using cvm2test::check;

    constexpr std::uint32_t op(std::uint32_t base, unsigned rs1 = 0) {
        return base | ((rs1 & 31u) << 15);
    }

    struct cmo_test_window {
        static constexpr std::uint64_t base_addr = 0x3000;
        static constexpr std::uint64_t window_size = 0x1000;
    };
}

CVMT_CASE(cmo_encodings_and_feature_gating) {
    constexpr std::array<std::uint32_t, 4> valid{
        0x0000200Fu, 0x0010200Fu, 0x0020200Fu, 0x0040200Fu,
    };
    for (const auto inst : valid)
        check(cmo::is_encoding(inst), "standard CMO operation encoding is recognized");
    check(cmo::enabled<true, false>(0x0000200Fu), "INVAL requires Zicbom");
    check(!cmo::enabled<false, false>(0x0000200Fu), "INVAL is disabled without Zicbom");
    check(cmo::enabled<false, true>(0x0040200Fu), "ZERO requires Zicboz");
    check(!cmo::enabled<true, false>(0x0040200Fu), "ZERO is disabled without Zicboz");
    check(!cmo::is_encoding(0x0040208Fu), "nonzero rd field is rejected");
    check(!cmo::is_encoding(0x0040300Fu), "non-CBO funct3 is rejected");
}


CVMT_CASE(cmo_isa_gating_has_no_instance_storage) {
    using plain = cvm2::vcpu<isa::rv64i, isa::zicsr>;
    using with_cmo = cvm2::vcpu<isa::rv64i, isa::zicsr, isa::zicbom, isa::zicboz>;
    check(sizeof(typename plain::regs_t) == sizeof(typename with_cmo::regs_t),
          "CMO extensions add no register state beyond the existing CSR block");
    check(sizeof(plain::inst_map) == sizeof(with_cmo::inst_map),
          "CMO extension routing adds no dispatch table storage");
    check(!plain::inst_map.has_zicbom && !plain::inst_map.has_zicboz &&
              with_cmo::inst_map.has_zicbom && with_cmo::inst_map.has_zicboz,
          "CMO dispatch paths are selected at compile time");
}

CVMT_CASE(cbo_zero_clears_physical_aligned_block) {
    constexpr std::uint64_t pc = 0x1000;
    constexpr std::uint64_t target = 0x1087;
    cvm2::test_vm<isa::rv64i, isa::a, isa::zicboz> machine{0x4000};
    machine.regs().pc = pc;
    machine.regs().x.st(5, target);
    machine.mem().resv().arm(target);
    for (std::uint64_t i = 0x1080; i < 0x10C0; ++i)
        machine.mem().template store<std::uint8_t>(i, 0xA5);
    machine.mem().template store<std::uint8_t>(0x107F, 0x5A);
    machine.mem().template store<std::uint8_t>(0x10C0, 0x5A);
    machine.mem().template store<std::uint32_t>(pc, op(0x0040200Fu, 5));

    const auto trap = machine.step();
    check(!trap, "M-mode CBO.ZERO completes with Zicboz");
    check(machine.pc() == pc + 4, "CBO.ZERO advances the PC");
    check(!machine.mem().resv().valid(), "CBO.ZERO invalidates an overlapping LR reservation");
    for (std::uint64_t i = 0x1080; i < 0x10C0; ++i)
        check(machine.mem().template load<std::uint8_t>(i).value == 0,
              "CBO.ZERO clears the entire PA-aligned 64-byte block");
    check(machine.mem().template load<std::uint8_t>(0x107F).value == 0x5A,
          "CBO.ZERO preserves the byte immediately before the aligned 64-byte block");
    check(machine.mem().template load<std::uint8_t>(0x10C0).value == 0x5A,
          "CBO.ZERO preserves the byte immediately after the aligned 64-byte block");
}


CVMT_CASE(cbo_zero_range_failure_is_atomic) {
    constexpr std::uint64_t pc = 0x1000;
    cvm2::test_vm<isa::rv64i, isa::zicboz> machine{0x4010};
    machine.regs().pc = pc;
    machine.regs().x.st(5, 0x4008);
    machine.mem().template store<std::uint32_t>(pc, op(0x0040200Fu, 5));
    machine.mem().template store<std::uint64_t>(0x4008, 0xDEADBEEFCAFEBABEull);

    const auto trap = machine.step();
    check(static_cast<bool>(trap), "out-of-range CBO.ZERO block faults");
    check(machine.mem().template load<std::uint64_t>(0x4008).value == 0xDEADBEEFCAFEBABEull,
          "failed CBO.ZERO leaves the in-range tail untouched");
}


CVMT_CASE(cmo_range_validation_checks_windows_and_readonly_pages_by_range) {
    using namespace cvm2::detail::memory;
    using window_mem = storage<no_protect, window_set<cmo_test_window>>;
    window_mem mem{0x10000};

    check(!mem.validate_cmo_range(0x2FF0, 0x10, true, 0x2FF0),
          "CMO range ending at a device window boundary is permitted");
    check(!mem.validate_cmo_range(0x3000, 0, true, 0x3000),
          "empty CMO range inside a device window remains a no-op");
    check(static_cast<bool>(mem.validate_cmo_range(0x3000, 1, true, 0x3000)),
          "single-byte CMO range inside a device window is rejected");
    check(static_cast<bool>(mem.validate_cmo_range(0x2FF0, 0x20, true, 0x2FF0)),
          "CMO range crossing into a device window is rejected");
    check(!mem.validate_cmo_range(0x2FC0, 64, true, 0x2FC0),
          "64-byte CMO range ending at a device window boundary is permitted");
    check(static_cast<bool>(mem.validate_cmo_range(0x2FE0, 64, true, 0x2FE0)),
          "64-byte CMO range crossing into a device window is rejected");
    check(static_cast<bool>(mem.validate_cmo_range(0xFFFF, 2, true, 0xFFFF)),
          "CMO range beyond the physical limit is rejected");

    std::array<std::byte, 4096> readonly{};
    check(!mem.map_borrowed(0x1000, readonly.data(), readonly.size(), true),
          "readonly host page maps for CMO validation");
    check(static_cast<bool>(mem.validate_cmo_range(0x0FF0, 0x20, true, 0x0FF0)),
          "CMO spanning into a readonly page is rejected");
    check(static_cast<bool>(mem.validate_cmo_range(0x1000, 64, true, 0x1000)),
          "CMO starting within the readonly page is rejected");
    check(!mem.validate_cmo_range(0x0FF0, 0x10, true, 0x0FF0),
          "CMO ending at a readonly page boundary is permitted");
    check(!mem.validate_cmo_range(0x1000, 64, true, 0x1000, false),
          "optional readonly validation can be skipped");
}


CVMT_CASE(cmo_range_pmp_preserves_per_byte_priority_and_m_mode_rules) {
    using namespace cvm2::detail::memory;
    using pmp_t = pmp_file;
    storage<protect> mem{0x10000};
    auto& pmp = mem.pmp();

    // Adjacent entries split the span: CMO's read-or-write rule applies per
    // byte, so read-only followed by write-only allows management but not ZERO.
    pmp.set_addr(0, 0x2000 >> 2);
    pmp.set_cfg(0, pmp_t::r | pmp_t::a_na4);
    pmp.set_addr(1, 0x2004 >> 2);
    pmp.set_cfg(1, pmp_t::w | pmp_t::a_na4);
    mem.set_priv(cvm2::mode_s, cvm2::mode_s);
    check(!mem.validate_cmo_range(0x2000, 8, false, 0x2000),
          "read-or-write management accepts adjacent read-only and write-only entries");
    check(static_cast<bool>(mem.validate_cmo_range(0x2000, 8, true, 0x2000)),
          "CBO.ZERO requires write permission for every byte");

    // The first entry only partially overlaps and wins those bytes; the later
    // entry grants writes elsewhere. This exercises the exact fallback path.
    pmp.clear();
    pmp.set_addr(0, 0x4000 >> 2);
    pmp.set_cfg(0, pmp_t::r | pmp_t::a_na4);
    pmp.set_addr(1, (0x4000 >> 2) | 31);
    pmp.set_cfg(1, pmp_t::w | pmp_t::a_napot);
    check(!mem.validate_cmo_range(0x4000, 8, false, 0x4000),
          "partial higher-priority overlap keeps per-byte management semantics");
    check(static_cast<bool>(mem.validate_cmo_range(0x4000, 8, true, 0x4000)),
          "partial higher-priority read-only overlap denies ZERO");
    check(!pmp.check_range((~std::uint64_t{0}) - 1, 4, pmp_access::write,
                           cvm2::mode_s),
          "PMP range query rejects arithmetic overflow");

    // Unlocked entries do not constrain M mode, but a locked first entry does.
    pmp.clear();
    pmp.set_addr(0, 0x5000 >> 2);
    pmp.set_cfg(0, pmp_t::r | pmp_t::l | pmp_t::a_na4);
    mem.set_priv(cvm2::mode_m, cvm2::mode_m);
    check(static_cast<bool>(mem.validate_cmo_range(0x5000, 4, true, 0x5000)),
          "locked read-only PMP entry denies M-mode write");
    check(!mem.validate_cmo_range(0x5004, 4, true, 0x5004),
          "unmatched M-mode range remains allowed");
}


CVMT_CASE(cmo_sv39_management_and_zero_permissions) {
    using mem_t = cvm2::memory<isa::rv64i, isa::mode_s, isa::mode_u, isa::sv39>;
    using pmp_t = cvm2::detail::memory::pmp_file;
    constexpr std::uint64_t root = 0x1000, lv1 = 0x2000, lv0 = 0x3000, pa = 0x4000;
    constexpr std::uint64_t va = 0x8000'0000ull;
    constexpr std::uint64_t v = 1, r = 2, w = 4, a = 64, d = 128;
    mem_t mem{0x8000};
    mem.store_phys<std::uint64_t>(root + ((va >> 30) & 0x1FF) * 8, ((lv1 >> 12) << 10) | v);
    mem.store_phys<std::uint64_t>(lv1 + ((va >> 21) & 0x1FF) * 8, ((lv0 >> 12) << 10) | v);
    const auto leaf_addr = lv0 + ((va >> 12) & 0x1FF) * 8;
    mem.store_phys<std::uint64_t>(leaf_addr, ((pa >> 12) << 10) | v | r | a);
    auto& pmp = mem.pmp();
    pmp.set_addr(0, ~std::uint64_t{0});
    pmp.set_cfg(0, pmp_t::r | pmp_t::w | pmp_t::x | pmp_t::a_napot);

    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.satp = (8ull << 60) | (root >> 12);
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    mem.set_ctx(ctx);

    const auto managed = mem.cmo_phys_of(va + 0x20);
    check(!managed.err, "cache management translates through an A-set read-only Sv39 leaf");
    check(managed.pa == pa + 0x20, "CMO Sv39 translation preserves the physical page offset");
    mem.store_phys<std::uint64_t>(pa, 0xDEADBEEFCAFEBABEull);
    const auto denied = mem.cmo_zero(va + 0x20);
    check(denied && std::holds_alternative<cvm2::page_fault>(*denied),
          "CBO.ZERO requires writable leaf permissions and D=1");
    check(mem.load_phys<std::uint64_t>(pa).value == 0xDEADBEEFCAFEBABEull,
          "rejected CBO.ZERO leaves the physical block unchanged");

    mem.store_phys<std::uint64_t>(leaf_addr, ((pa >> 12) << 10) | v | r | w | a | d);
    const auto zeroed = mem.cmo_zero(va + 0x20);
    check(!zeroed, "CBO.ZERO succeeds through a writable Sv39 leaf");
    for (std::uint64_t i = pa; i < pa + 64; ++i)
        check(mem.load_phys<std::uint8_t>(i).value == 0,
              "Sv39 CBO.ZERO clears the PA-aligned cache block");
}

CVMT_CASE(cbo_zero_disabled_is_illegal) {
    constexpr std::uint64_t pc = 0x1000;
    cvm2::test_vm<isa::rv64i> machine{0x4000};
    machine.regs().pc = pc;
    machine.mem().template store<std::uint32_t>(pc, 0x0040200Fu);
    const auto trap = machine.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "CBO.ZERO traps when Zicboz is disabled");
}

CVMT_CASE(cbo_management_requires_zicbom) {
    constexpr std::uint64_t pc = 0x1000;
    cvm2::test_vm<isa::rv64i> machine{0x4000};
    machine.regs().pc = pc;
    machine.mem().template store<std::uint32_t>(pc, 0x0010200Fu);
    const auto trap = machine.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "CBO.CLEAN traps when Zicbom is disabled");
}


CVMT_CASE(cbo_permission_is_controlled_by_envcfg) {
    constexpr std::uint64_t pc = 0x1000;
    using privileged_vm = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u, isa::zicbom>;
    privileged_vm machine{0x4000};
    machine.regs().pc = pc;
    machine.regs().x.st(5, 0x1800);
    machine.mem().template store<std::uint32_t>(pc, op(0x0010200Fu, 5)); // CBO.CLEAN
    machine.regs().csr.set_level(cvm2::mode_s);
    check(!machine.regs().csr.cbo_can_clean_flush(), "S-mode CBO.CLEAN permission is initially clear");
    auto trap = cmo::dispatcher::exec<true, false>(machine.regs(), machine.mem(), machine.io(),
                                                    op(0x0010200Fu, 5));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "S-mode CBO.CLEAN is illegal when menvcfg.CBCFE is clear");

    machine.regs().csr.set_level(cvm2::mode_m);
    machine.regs().csr.write(cvm2::detail::reg::csr_addr::menvcfg, 1ull << 6);
    machine.regs().csr.set_level(cvm2::mode_s);
    check(machine.regs().csr.cbo_can_clean_flush(), "S-mode CBO.CLEAN permission follows CBCFE");
    trap = cmo::dispatcher::exec<true, false>(machine.regs(), machine.mem(), machine.io(),
                                               op(0x0010200Fu, 5));
    check(!trap, "permitted M-mode/S-mode CBO.CLEAN reaches physical management validation");
}


CVMT_CASE(cbo_environment_denial_precedes_address_faults) {
    constexpr std::uint64_t pc = 0x1000;
    constexpr std::uint64_t invalid_target = 0x8000;
    using privileged_vm = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u,
                                  isa::zicbom, isa::zicboz>;
    privileged_vm machine{0x4000};
    machine.regs().pc = pc;
    machine.regs().x.st(5, invalid_target);
    machine.regs().csr.set_level(cvm2::mode_s);

    for (const auto inst : {op(0x0010200Fu, 5), op(0x0040200Fu, 5)}) {
        const auto trap = cmo::dispatcher::exec<true, true>(
            machine.regs(), machine.mem(), machine.io(), inst);
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
                  std::get<cvm2::illegal_instruction>(*trap).inst == inst &&
                  machine.regs().pc == pc,
              "denied CBO.CLEAN/ZERO trap as illegal before validating an inaccessible address");
    }
}

CVMT_CASE(cbo_clean_flush_u_mode_requires_both_environment_permissions) {
    constexpr std::uint64_t pc = 0x1000;
    constexpr std::uint64_t target = 0x1807;
    constexpr std::uint64_t cbcfe = 1ull << 6;
    using privileged_vm = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u, isa::zicbom>;
    privileged_vm machine{0x4000};
    machine.regs().pc = pc;
    machine.regs().x.st(5, target);

    machine.regs().csr.set_level(cvm2::mode_m);
    machine.regs().csr.write(cvm2::detail::reg::csr_addr::menvcfg, cbcfe);
    machine.regs().csr.set_level(cvm2::mode_u);
    for (const auto inst : {op(0x0010200Fu, 5), op(0x0020200Fu, 5)}) {
        const auto trap = cmo::dispatcher::exec<true, false>(
            machine.regs(), machine.mem(), machine.io(), inst);
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
                  machine.regs().pc == pc,
              "U-mode CBO.CLEAN/FLUSH traps when senvcfg.CBCFE is clear");
    }

    machine.regs().csr.set_level(cvm2::mode_m);
    machine.regs().csr.write(cvm2::detail::reg::csr_addr::senvcfg, cbcfe);
    machine.regs().csr.set_level(cvm2::mode_u);
    for (const auto inst : {op(0x0010200Fu, 5), op(0x0020200Fu, 5)}) {
        const auto trap = cmo::dispatcher::exec<true, false>(
            machine.regs(), machine.mem(), machine.io(), inst);
        check(!trap, "U-mode CBO.CLEAN/FLUSH executes when both CBCFE gates are set");
    }
    check(machine.regs().pc == pc + 8,
          "permitted U-mode CBO.CLEAN and CBO.FLUSH each retire once");
}

CVMT_CASE(cbo_zero_u_mode_requires_both_environment_permissions) {
    constexpr std::uint64_t pc = 0x1000;
    constexpr std::uint64_t target = 0x1807;
    constexpr std::uint64_t cbze = 1ull << 7;
    using privileged_vm = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u, isa::zicboz>;
    privileged_vm machine{0x4000};
    machine.regs().pc = pc;
    machine.regs().x.st(5, target);
    machine.mem().template store<std::uint32_t>(pc, op(0x0040200Fu, 5));
    machine.mem().template store<std::uint64_t>(0x1800, 0xDEADBEEFCAFEBABEull);

    machine.regs().csr.set_level(cvm2::mode_m);
    machine.regs().csr.write(cvm2::detail::reg::csr_addr::menvcfg, cbze);
    machine.regs().csr.set_level(cvm2::mode_u);
    check(!machine.regs().csr.cbo_can_zero(), "U-mode CBO.ZERO also requires senvcfg.CBZE");
    auto trap = cmo::dispatcher::exec<false, true>(machine.regs(), machine.mem(), machine.io(),
                                                    op(0x0040200Fu, 5));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "U-mode CBO.ZERO is illegal when senvcfg.CBZE is clear");
    check(machine.mem().template load<std::uint64_t>(0x1800).value == 0xDEADBEEFCAFEBABEull,
          "denied U-mode CBO.ZERO leaves its target block unchanged");

    machine.regs().csr.set_level(cvm2::mode_m);
    machine.regs().csr.write(cvm2::detail::reg::csr_addr::senvcfg, cbze);
    machine.regs().csr.set_level(cvm2::mode_u);
    check(machine.regs().csr.cbo_can_zero(), "U-mode CBO.ZERO is permitted when both CBZE gates are set");
    trap = cmo::dispatcher::exec<false, true>(machine.regs(), machine.mem(), machine.io(),
                                               op(0x0040200Fu, 5));
    check(!trap, "permitted U-mode CBO.ZERO completes on an unaligned address within its block");
    check(machine.mem().template load<std::uint64_t>(0x1800).value == 0,
          "permitted U-mode CBO.ZERO clears the aligned physical block");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
