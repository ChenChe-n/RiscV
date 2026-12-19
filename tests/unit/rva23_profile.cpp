// Compile-time and runtime integration smoke test for the RVA23U64 user profile.
#include <cstdint>
#include <cstdio>

#include "cvm/cvm.hpp"
#include "../framework/framework.hpp"

namespace {
    namespace isa = cvm::isa;
    using profile_vm = cvm::vm<
        isa::rv64i, isa::mode_u, isa::m, isa::a, isa::f, isa::d, isa::c, isa::v,
        isa::zicsr, isa::zicntr, isa::zihpm,
        isa::zba, isa::zbb, isa::zbs, isa::zihintpause, isa::zihintntl,
        isa::zicond, isa::zimop, isa::zcmop, isa::zcb, isa::zfa, isa::zfhmin,
        isa::zkt, isa::zawrs, isa::zicbom, isa::zicbop, isa::zicboz, isa::zic64b,
        isa::za64rs, isa::ziccif, isa::ziccrse, isa::ziccamoa, isa::zicclsm,
        isa::zvfhmin, isa::zvbb, isa::zvkt, isa::supm>;

    static_assert(!isa::has<isa::mode_s, isa::rv64i, isa::mode_u, isa::m, isa::a,
        isa::f, isa::d, isa::c, isa::v, isa::zicsr, isa::zicntr, isa::zihpm,
        isa::zba, isa::zbb, isa::zbs, isa::zihintpause, isa::zihintntl, isa::zicond,
        isa::zimop, isa::zcmop, isa::zcb, isa::zfa, isa::zfhmin, isa::zkt,
        isa::zawrs, isa::zicbom, isa::zicbop, isa::zicboz, isa::zic64b, isa::za64rs,
        isa::ziccif, isa::ziccrse, isa::ziccamoa, isa::zicclsm, isa::zvfhmin,
        isa::zvbb, isa::zvkt, isa::supm>, "RVA23U64 does not require supervisor mode");

    constexpr std::uint64_t machine_code = 0x1000;
    constexpr std::uint64_t user_code = 0x2000;
    constexpr std::uint32_t mret = 0x30200073u;
    constexpr std::uint32_t addi_x3_5 = 0x00500193u;
}

CVMT_CASE(rva23u64_extension_bundle_builds_and_runs_vector_and_umode) {
    profile_vm m{0x4000};
    auto& c = m.regs();
    cvmtest::check(c.upm.pmlen() == 0, "profile Supm defaults to PMLEN=0");
    cvmtest::check(c.upm.set_pmlen(7) && c.upm.pmlen() == 7,
                   "profile execution environment can select PMLEN=7");
    cvmtest::check(c.upm.set_pmlen(0) && c.upm.pmlen() == 0,
                   "profile execution environment can select PMLEN=0");
    m.mem().pmp().set_addr(0, 0x4000 >> 2);
    m.mem().pmp().set_cfg(0, cvm::detail::vram::pmp_file::r |
                                cvm::detail::vram::pmp_file::w |
                                cvm::detail::vram::pmp_file::x |
                                cvm::detail::vram::pmp_file::a_tor);

    // The complete profile dispatch table must accept the vector configuration
    // encoding alongside every scalar extension handler.
    m.mem().template store<std::uint32_t>(machine_code, 0x0000F157u); // vsetvli x2, x1, e8,m1 (x1 resets to zero)
    c.pc = machine_code;
    const auto vector_trap = m.step();
    cvmtest::check(!vector_trap, "profile dispatch executes a V configuration instruction");
    cvmtest::check(c.v.csr.vtype == 0 && c.v.csr.vl == 0,
                   "profile vector state is present and configured");

    // Enter U mode and execute an ordinary user instruction with the full
    // RVA23U64 extension bundle enabled.
    c.csr.write(cvm::detail::reg::csr_addr::mepc, user_code);
    c.csr.write(cvm::detail::reg::csr_addr::mstatus, 0);
    m.mem().template store<std::uint32_t>(machine_code, mret);
    m.mem().template store<std::uint32_t>(user_code, addi_x3_5);
    c.pc = machine_code;
    cvmtest::check(!m.step(), "machine-mode MRET executes in the profile VM");
    cvmtest::check(c.csr.level() == cvm::mode_u, "profile VM transitions into U mode");
    cvmtest::check(!m.step(), "U mode executes a base integer instruction");
    cvmtest::check(c.x.ld(3) == 5, "profile user instruction updates its destination");
}

int main(int argc, char** argv) {
    return cvmtest::main_all(argc, argv);
}
