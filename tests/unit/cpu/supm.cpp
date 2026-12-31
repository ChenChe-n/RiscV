// Supm user data pointer masking integration tests.

#include <cstdint>
#include <cstdio>
#include <variant>

#include "cvm2/cvm2.hpp"
#include "cvm2/cpu/exec/modules/skeleton.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    namespace isa = cvm2::isa;
    namespace reg = cvm2::detail::reg;
    namespace exec = cvm2::detail::exec;

    using bare_vm = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u, isa::supm>;
    using atomic_vm = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u,
                              isa::a, isa::supm>;
    using fp_vm = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u,
                          isa::f, isa::d, isa::supm>;
    using cmo_vm = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u,
                           isa::zicboz, isa::supm>;
    using paged_vm = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u,
                             isa::sv39, isa::supm>;
    using regs32 = cvm2::vcpu<isa::rv32i, isa::zicsr, isa::mode_s, isa::mode_u,
                             isa::supm>::regs_t;

    constexpr std::uint64_t tag = 0xFE00'0000'0000'0000ull;
    constexpr std::uint64_t va = 0x2000;
    constexpr std::uint64_t data = 0x8877'6655'4433'2211ull;
    constexpr std::uint64_t code = 0x1000;

    constexpr std::uint32_t ld(std::uint8_t rd, std::uint8_t rs1) {
        return (static_cast<std::uint32_t>(rs1) << 15) | (3u << 12) |
               (static_cast<std::uint32_t>(rd) << 7) | 0x03u;
    }
    constexpr std::uint32_t amoadd_d(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2) {
        return (static_cast<std::uint32_t>(rs2) << 20) |
               (static_cast<std::uint32_t>(rs1) << 15) | (3u << 12) |
               (static_cast<std::uint32_t>(rd) << 7) | 0x2Fu;
    }
    constexpr std::uint32_t fld(std::uint8_t fd, std::uint8_t rs1) {
        return (static_cast<std::uint32_t>(rs1) << 15) | (3u << 12) |
               (static_cast<std::uint32_t>(fd) << 7) | 0x07u;
    }
    constexpr std::uint32_t cbo_zero(std::uint8_t rs1) {
        return 0x0040200Fu | (static_cast<std::uint32_t>(rs1) << 15);
    }
}

CVMT_CASE(satp_preserves_asid_and_unsupported_mode_write_is_ignored) {
    paged_vm m{0x8000};
    auto& csr = m.regs().csr;
    constexpr std::uint64_t asid = 0xA55Au;
    constexpr std::uint64_t root_ppn = 0x12345u;
    constexpr std::uint64_t sv39 = (std::uint64_t{8} << 60) | (asid << 44) | root_ppn;

    check(csr.write(reg::csr_addr::satp, sv39), "valid Sv39 satp write succeeds");
    check(csr.satp_value() == sv39, "Sv39 satp retains all ASID and PPN bits");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto generation = m.mem().jit_version();

    constexpr std::uint64_t unsupported = (std::uint64_t{9} << 60) |
                                          (std::uint64_t{0x4321} << 44) | 0x54321u;
    check(csr.write(reg::csr_addr::satp, unsupported),
          "unsupported MODE satp write is accepted as WARL");
    check(csr.satp_value() == sv39, "unsupported MODE leaves the entire satp unchanged");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    check(m.mem().ctx().satp == sv39, "unsupported MODE does not change memory context");
    check(m.mem().jit_version() == generation,
          "unsupported MODE does not invalidate translation context");

    check(csr.write(reg::csr_addr::satp, root_ppn), "Bare satp write succeeds");
    check(csr.satp_value() == root_ppn, "Bare satp retains PPN and clears ASID");
}

CVMT_CASE(rv32_satp_preserves_nine_bit_asid) {
    regs32 c{};
    constexpr std::uint64_t asid = 0x155u;
    constexpr std::uint64_t ppn = 0x23456u;
    constexpr std::uint64_t sv32 = (std::uint64_t{1} << 31) | (asid << 22) | ppn;
    check(c.csr.write(reg::csr_addr::satp, sv32), "RV32 Sv32 satp write succeeds");
    check(c.csr.satp_value() == sv32, "RV32 satp retains all nine ASID and PPN bits");

    constexpr std::uint64_t bare = (std::uint64_t{0x1AB} << 22) | ppn;
    check(c.csr.write(reg::csr_addr::satp, bare), "RV32 Bare satp write succeeds");
    check(c.csr.satp_value() == bare, "RV32 Bare satp retains ASID and PPN fields");
}

CVMT_CASE(bare_user_masks_load_address) {
    bare_vm m{0x4000};
    m.regs().upm.set_pmlen(7);
    m.regs().csr.set_level(cvm2::mode_u);
    m.regs().x.st(1, tag | va);
    m.mem().template store<std::uint64_t>(va, data);
    m.mem().template store<std::uint32_t>(code, ld(2, 1));
    m.regs().pc = code;

    check(!m.step(), "tagged user pointer load executes with PMLEN=7");
    check(m.regs().x.ld(2) == data, "bare-mode pointer mask clears the top seven bits");
}

CVMT_CASE(pmlen_zero_leaves_tagged_load_address_untouched) {
    bare_vm m{0x4000};
    auto& c = m.regs();
    constexpr std::uint64_t tagged = tag | va;
    constexpr std::uint64_t mtvec = 0x3000;

    check(c.upm.pmlen() == 0, "PMLEN defaults to disabled");
    c.x.st(1, tagged);
    m.mem().template store<std::uint32_t>(code, ld(2, 1));
    c.csr.write(reg::csr_addr::mtvec, mtvec);
    c.csr.write(reg::csr_addr::mstatus, reg::status_bits::mprv);
    c.pc = code;

    check(!m.step() && c.csr.level() == cvm2::mode_m && c.pc == mtvec,
          "PMLEN=0 MPRV load faults using the unmodified tagged address");
    std::uint64_t mcause = 0;
    std::uint64_t mtval = 0;
    c.csr.read(reg::csr_addr::mcause, mcause);
    c.csr.read(reg::csr_addr::mtval, mtval);
    check(mcause == 5, "unmasked tagged load records load access fault cause");
    check(mtval == tagged, "PMLEN=0 fault reports the original tagged address");
}

CVMT_CASE(rv64_invalid_pmlen_update_preserves_enabled_masking) {
    bare_vm m{0x4000};
    auto& c = m.regs();
    c.csr.set_level(cvm2::mode_u);
    constexpr std::uint64_t tagged = tag | va;

    check(c.upm.set_pmlen(7) && c.upm.pmlen() == 7,
          "RV64 enables the supported seven-bit pointer mask");
    check(!c.upm.set_pmlen(8), "RV64 rejects an unsupported PMLEN above seven bits");
    check(c.upm.pmlen() == 7 && exec::mask_user_data_pointer(c, tagged) == va,
          "rejected PMLEN update preserves the active mask and tagged-address result");
}

CVMT_CASE(atomic_load_uses_masked_address) {
    atomic_vm m{0x4000};
    m.regs().upm.set_pmlen(7);
    m.regs().csr.write(reg::csr_addr::mstatus, reg::status_bits::mprv);
    m.regs().x.st(1, tag | va);
    m.regs().x.st(2, 5);
    m.mem().template store<std::uint64_t>(va, 7);
    m.mem().template store<std::uint32_t>(code, amoadd_d(3, 1, 2));
    m.regs().pc = code;

    check(!m.step(), "AMOADD.D executes through a tagged user data pointer");
    check(m.regs().x.ld(3) == 7, "AMO returns the old value from the masked address");
    const auto loaded = m.mem().template load<std::uint64_t>(va);
    check(!loaded.err && loaded.value == 12, "AMO writes through the masked address");
}

CVMT_CASE(floating_load_uses_masked_address) {
    fp_vm m{0x4000};
    m.regs().upm.set_pmlen(7);
    m.regs().csr.write(reg::csr_addr::mstatus,
                       reg::status_bits::mprv | reg::status_bits::fs);
    m.regs().x.st(1, tag | va);
    m.mem().template store<std::uint64_t>(va, data);
    m.mem().template store<std::uint32_t>(code, fld(2, 1));
    m.regs().pc = code;

    check(!m.step(), "FLD executes through a tagged user data pointer");
    check(m.regs().f.f[2] == data, "FLD reads the masked physical address");
}

CVMT_CASE(cbo_zero_uses_masked_address) {
    cmo_vm m{0x4000};
    m.regs().upm.set_pmlen(7);
    m.regs().csr.write(reg::csr_addr::mstatus, reg::status_bits::mprv);
    constexpr std::uint64_t block = 0x2040;
    m.regs().x.st(1, tag | block);
    m.mem().template store<std::uint64_t>(block, data);
    m.mem().template store<std::uint32_t>(code, cbo_zero(1));
    m.regs().pc = code;

    check(!m.step(), "CBO.ZERO executes through a tagged user data pointer");
    const auto loaded = m.mem().template load<std::uint64_t>(block);
    check(!loaded.err && loaded.value == 0, "CBO.ZERO clears the masked physical block");
}

CVMT_CASE(mask_obeys_effective_privilege_and_mxr) {
    bare_vm m{0x4000};
    auto& c = m.regs();
    c.upm.set_pmlen(7);

    c.csr.set_level(cvm2::mode_u);
    check(exec::mask_user_data_pointer(c, tag | va) == va,
          "U data access masks the pointer in bare mode");

    c.csr.set_level(cvm2::mode_m);
    check(exec::mask_user_data_pointer(c, tag | va) == (tag | va),
          "M data access is not masked");

    c.csr.write(reg::csr_addr::mstatus,
                reg::status_bits::mprv);
    check(c.csr.data_level() == cvm2::mode_u,
          "MPRV with MPP=U selects U as the effective data privilege");
    check(exec::mask_user_data_pointer(c, tag | va) == va,
          "MPRV user data access is masked");

    c.csr.write(reg::csr_addr::mstatus,
                reg::status_bits::mprv | reg::status_bits::mxr);
    check(exec::mask_user_data_pointer(c, tag | va) == (tag | va),
          "MXR disables user pointer masking");
}

CVMT_CASE(mprv_mxr_controls_tagged_load_address_on_the_real_access_path) {
    bare_vm m{0x4000};
    auto& c = m.regs();
    c.upm.set_pmlen(7);
    c.x.st(1, tag | va);
    m.mem().template store<std::uint64_t>(va, data);
    m.mem().template store<std::uint32_t>(code, ld(2, 1));
    c.csr.write(reg::csr_addr::mtvec, 0x3000);

    // MPRV with the default MPP=U masks the tag before a real load.
    c.csr.write(reg::csr_addr::mstatus, reg::status_bits::mprv);
    c.pc = code;
    check(!m.step() && c.x.ld(2) == data,
          "MPRV load reaches the low address when MXR is clear");

    // MXR disables the mask. The same tagged address now reaches physical RAM
    // unchanged and the actual load must report that address in mtval.
    c.csr.write(reg::csr_addr::mstatus,
                reg::status_bits::mprv | reg::status_bits::mxr);
    c.x.st(2, 0);
    c.pc = code;
    check(!m.step() && c.csr.level() == cvm2::mode_m && c.pc == 0x3000,
          "MXR-enabled MPRV load fault is delivered to machine mode");
    std::uint64_t mcause = 0;
    std::uint64_t mtval = 0;
    c.csr.read(reg::csr_addr::mcause, mcause);
    c.csr.read(reg::csr_addr::mtval, mtval);
    check(mcause == 5, "unmasked tagged load records load access fault cause");
    check(mtval == (tag | va), "MXR-enabled fault reports the unmasked tagged address");
}

CVMT_CASE(mprv_with_mpp_machine_does_not_mask_tagged_load_address) {
    bare_vm m{0x4000};
    auto& c = m.regs();
    constexpr std::uint64_t tagged = tag | va;
    constexpr std::uint64_t mtvec = 0x3000;

    c.upm.set_pmlen(7);
    c.x.st(1, tagged);
    m.mem().template store<std::uint32_t>(code, ld(2, 1));
    c.csr.write(reg::csr_addr::mtvec, mtvec);
    c.csr.write(reg::csr_addr::mstatus,
                reg::status_bits::mprv | reg::status_bits::mpp);
    c.pc = code;

    check(c.csr.data_level() == cvm2::mode_m,
          "MPRV with MPP=M retains machine effective data privilege");
    check(!m.step() && c.csr.level() == cvm2::mode_m && c.pc == mtvec,
          "MPRV machine data access faults at the unmasked tagged address");
    std::uint64_t mtval = 0;
    c.csr.read(reg::csr_addr::mtval, mtval);
    check(mtval == tagged, "MPRV with MPP=M reports the original tagged address");
}

CVMT_CASE(rv32_disables_seven_bit_pointer_masking) {
    regs32 c{};
    check(!c.upm.set_pmlen(7), "RV32 rejects PMLEN=7");
    check(c.upm.pmlen() == 0, "rejected RV32 PMLEN leaves masking disabled");
    c.csr.write(reg::csr_addr::mstatus, reg::status_bits::mprv);
    const std::uint64_t address = 0x01FF'FFFFull;
    check(exec::mask_user_data_pointer(c, address) == address,
          "RV32 user data pointers are not masked by the RV64-only Supm mode");
}

CVMT_CASE(translated_mask_sign_extends_and_fault_reports_masked_va) {
    paged_vm m{0x8000};
    auto& c = m.regs();
    c.upm.set_pmlen(7);
    m.mem().pmp().set_addr(0, 0x8000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);
    c.csr.write(reg::csr_addr::satp, (std::uint64_t{8} << 60) | 1);
    c.csr.write(reg::csr_addr::mstatus, reg::status_bits::mprv);

    const std::uint64_t negative_tagged = 0x7F00'0000'0000'0000ull;
    check(exec::mask_user_data_pointer(c, negative_tagged) == 0xFF00'0000'0000'0000ull,
          "translated pointer masking sign-extends from the retained address width");

    const std::uint64_t masked = exec::mask_user_data_pointer(c, tag | va);
    check(masked == va, "translated user pointer drops its tag before translation");
    check(exec::mask_user_data_pointer(c, va) == masked,
          "tagged and untagged aliases reach the same translation-cache key");
    check(c.csr.data_level() == cvm2::mode_u, "MPRV selects U for the test translation");
    check(c.csr.satp_value() == ((std::uint64_t{8} << 60) | 1), "Sv39 satp configuration is retained");
    cvm2::detail::deliver::sync(c, m.mem());
    cvm2::detail::deliver::sync(c, m.mem());
    const auto result = m.mem().template load<std::uint64_t>(masked);
    check(result.err && std::holds_alternative<cvm2::page_fault>(*result.err),
          "unmapped masked pointer raises a page fault");
    if (result.err && std::holds_alternative<cvm2::page_fault>(*result.err))
        check(std::get<cvm2::page_fault>(*result.err).vaddr == va,
              "page-fault address reports the masked virtual address");

}

CVMT_CASE(mprv_tagged_load_trap_reports_masked_va) {
    paged_vm m{0x8000};
    auto& c = m.regs();
    constexpr std::uint64_t root = 0x4000;
    constexpr std::uint64_t mtvec = 0x3000;

    c.upm.set_pmlen(7);
    c.x.st(1, tag | va);
    m.mem().template store<std::uint32_t>(code, ld(2, 1));
    // Permit page-table walks and instruction fetch in the test RAM.
    m.mem().pmp().set_addr(0, 0x8000 >> 2);
    m.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                cvm2::detail::memory::pmp_file::w |
                                cvm2::detail::memory::pmp_file::x |
                                cvm2::detail::memory::pmp_file::a_tor);

    // An empty Sv39 root makes the masked user VA fault during the actual LD.
    c.csr.write(reg::csr_addr::satp, (std::uint64_t{8} << 60) | (root >> 12));
    c.csr.write(reg::csr_addr::mtvec, mtvec);
    // MPRV=1 and the default MPP=U: instruction fetch stays in M, data uses U.
    c.csr.write(reg::csr_addr::mstatus, reg::status_bits::mprv);
    cvm2::detail::deliver::sync(c, m.mem());
    m.regs().pc = code;

    const auto trap = m.step();
    check(!trap, "machine mode delivers the MPRV load page fault internally");
    check(c.csr.level() == cvm2::mode_m, "load page fault is delivered to machine mode");
    check(m.pc() == mtvec, "load page fault redirects execution to mtvec");

    std::uint64_t mcause = 0;
    std::uint64_t mtval = 0;
    std::uint64_t mepc = 0;
    c.csr.read(reg::csr_addr::mcause, mcause);
    c.csr.read(reg::csr_addr::mtval, mtval);
    c.csr.read(reg::csr_addr::mepc, mepc);
    check(mcause == 13, "tagged MPRV load records load page fault cause");
    check(mtval == va, "mtval reports the masked virtual address");
    check(mepc == code, "mepc records the faulting load instruction");
}

CVMT_CASE(mprv_tagged_misaligned_load_uses_masked_address) {
    bare_vm m{0x4000};
    auto& c = m.regs();
    constexpr std::uint64_t misaligned_va = va + 1;
    constexpr std::uint64_t expected = 0xA1B2'C3D4'E5F6'0718ull;

    c.upm.set_pmlen(7);
    c.x.st(1, tag | misaligned_va);
    m.mem().template store<std::uint64_t>(misaligned_va, expected);
    m.mem().template store<std::uint32_t>(code, ld(2, 1));
    // MPRV with MPP=U applies pointer masking before the supported unaligned LD.
    c.csr.write(reg::csr_addr::mstatus, reg::status_bits::mprv);
    c.pc = code;

    check(!m.step(), "MPRV executes a tagged unaligned load through pointer masking");
    check(c.x.ld(2) == expected && m.pc() == code + 4,
          "MPRV load reads the masked unaligned address and retires");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
