// Supm per-VM PMLEN configuration state.
// Compile: g++ -std=c++23 -Wall -Wextra -Werror -I include tests/unit/supm_config.cpp -o build-gcc/bin/supm_config.exe

#include <cstdint>
#include <cstdio>
#include <type_traits>

#include "cvm2/cvm2.hpp"
#include "cvm2/cpu/reg/supm.hpp"
#include "../framework/framework.hpp"

namespace {
    using cvm2test::check;
    namespace isa = cvm2::isa;

    using regs_without_supm = cvm2::vcpu<isa::rv64i, isa::zicsr, isa::mode_u>::regs_t;
    using regs_with_supm = cvm2::vcpu<isa::rv64i, isa::zicsr, isa::mode_u, isa::supm>::regs_t;
    using rv32_regs_with_supm = cvm2::vcpu<isa::rv32i, isa::zicsr, isa::mode_u, isa::supm>::regs_t;

    static_assert(!cvm2::detail::reg::has_upm_state<regs_without_supm>::value);
    static_assert(cvm2::detail::reg::has_upm_state<regs_with_supm>::value);
    static_assert(cvm2::detail::reg::has_upm_state<rv32_regs_with_supm>::value);
}

CVMT_CASE(default_and_supported_pmlen_values) {
    cvm2::vm<isa::rv64i, isa::zicsr, isa::mode_u, isa::supm> m{0x1000};
    auto& upm = m.regs().upm;

    check(upm.pmlen() == 0, "PMLEN defaults to disabled");
    check(upm.set_pmlen(7), "execution environment can select PMLEN=7");
    check(upm.pmlen() == 7, "PMLEN getter reports the selected value");
    check(upm.set_pmlen(0), "execution environment can disable pointer masking");
    check(upm.pmlen() == 0, "PMLEN=0 is retained");
}

CVMT_CASE(reject_unsupported_pmlen_without_changing_state) {
    cvm2::vm<isa::rv64i, isa::zicsr, isa::mode_u, isa::supm> m{0x1000};
    auto& upm = m.regs().upm;
    check(upm.set_pmlen(7), "set a supported baseline before invalid values");

    constexpr unsigned invalid_values[] = {1, 6, 8, 255, 256, static_cast<unsigned>(-1)};
    for (const unsigned value : invalid_values) {
        check(!upm.set_pmlen(value), "unsupported PMLEN selection is rejected");
        check(upm.pmlen() == 7, "rejected selection leaves the old PMLEN unchanged");
    }
}


CVMT_CASE(rv32_rejects_pointer_masking_without_changing_state) {
    cvm2::vm<isa::rv32i, isa::zicsr, isa::mode_u, isa::supm> m{0x1000};
    auto& upm = m.regs().upm;

    check(upm.pmlen() == 0, "RV32 PMLEN defaults to disabled");
    check(!upm.set_pmlen(7), "RV32 rejects PMLEN=7");
    check(upm.pmlen() == 0, "rejected RV32 PMLEN leaves configuration unchanged");
    check(!upm.set_pmlen(1), "RV32 rejects other nonzero PMLEN values");
    check(upm.pmlen() == 0, "rejected RV32 selection still leaves configuration unchanged");
}
int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
