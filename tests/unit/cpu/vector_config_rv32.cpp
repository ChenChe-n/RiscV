#include "vector_config_common.hpp"

CVMT_CASE(rv32_and_v_gating) {
    vm32 m{0x4000};
    m.regs().x.st(1, 9);
    m.regs().v.csr.vstart = 0x1'0000'0001ull;
    check(!execute(m, vsetvli(4, 1, 0)), "RV32 vsetvli executes");
    check(m.regs().v.csr.vl == 9 && m.regs().x.ld(4) == 9,
          "RV32 computes and writes vl at XLEN width");
    check(m.regs().v.csr.vstart == 0, "RV32 vset instruction resets vstart");

    m.regs().x.st(1, 1);
    m.regs().x.st(2, 0x8000'0000ull);
    check(!execute(m, vsetvl(4, 1, 2)), "RV32 vsetvl rejects vtype XLEN sign bit");
    check(m.regs().v.csr.vtype == 0x8000'0000ull && m.regs().v.csr.vl == 0,
          "RV32 vsetvl XLEN sign bit sets vill and clears vl");
    check(!execute(m, vsetvli(4, 1, 0x100)), "RV32 unsupported vtype sets vill");
    check(m.regs().v.csr.vtype == 0x8000'0000ull,
          "RV32 vill is bit 31 only");
    check(m.regs().v.csr.vl == 0 && m.regs().x.ld(4) == 0,
          "RV32 vill path clears vl and writes zero");

    vm_no_v plain{0x4000};
    const auto trap = execute(plain, vsetvli(1, 0, 0));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "vset instruction is absent when V is disabled");
}
