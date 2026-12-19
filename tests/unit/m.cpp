// Multiplication high-half regression cases for RV32/RV64 M-extension helpers.

#include <cstdint>

#include "cvm/cvm.hpp"
#include "cvm/cpu/exec/modules/m.hpp"
#include "../framework/framework.hpp"

namespace {
    using cvmtest::check;

    using regs32 = cvm::vcpu<cvm::isa::rv32i>::regs_t;
    using regs64 = cvm::vcpu<cvm::isa::rv64i>::regs_t;
}

CVMT_CASE(rv32_high_multiply) {
    check(cvm::detail::exec::m::mul_hi_ss<regs32>(0xFFFF'FFFFu, 2u) == 0xFFFF'FFFFu,
          "RV32 MULH sign-correction for negative operand");
    check(cvm::detail::exec::m::mul_hi_su<regs32>(0x8000'0000u, 0xFFFF'FFFFu) == 0x8000'0000u,
          "RV32 MULHSU sign-correction for minimum signed operand");
    check(cvm::detail::exec::m::mul_hi_uu<regs32>(0xFFFF'FFFFu, 0xFFFF'FFFFu) == 0xFFFF'FFFEu,
          "RV32 MULHU high half");
}

CVMT_CASE(rv64_high_multiply) {
    check(cvm::detail::exec::m::mul_hi_ss<regs64>(0xFFFF'FFFF'FFFF'FFFFull, 2ull) ==
              0xFFFF'FFFF'FFFF'FFFFull,
          "RV64 MULH sign-correction for negative operand");
    check(cvm::detail::exec::m::mul_hi_ss<regs64>(0x8000'0000'0000'0000ull,
                                                   0x8000'0000'0000'0000ull) ==
              0x4000'0000'0000'0000ull,
          "RV64 MULH minimum times minimum");
    check(cvm::detail::exec::m::mul_hi_su<regs64>(0x8000'0000'0000'0000ull,
                                                   0xFFFF'FFFF'FFFF'FFFFull) ==
              0x8000'0000'0000'0000ull,
          "RV64 MULHSU minimum signed times maximum unsigned");
    check(cvm::detail::exec::m::mul_hi_uu<regs64>(0xFFFF'FFFF'FFFF'FFFFull,
                                                   0xFFFF'FFFF'FFFF'FFFFull) ==
              0xFFFF'FFFF'FFFF'FFFEull,
          "RV64 MULHU high half");
}

int main(int argc, char** argv) {
    return cvmtest::main_all(argc, argv);
}
