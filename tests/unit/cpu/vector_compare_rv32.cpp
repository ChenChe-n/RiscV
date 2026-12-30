#include "vector_compare_common.hpp"

CVMT_CASE(vector_compare_rv32_scalar_sign_extends_to_sew64) {
    vm32_v m{0x4000};
    m.regs().x.st(1, ~std::uint32_t{0});
    check(!execute(m, vsetvli(2, 1, 3u << 3)),
          "RV32 configures SEW=64 for scalar comparison");
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0x8000'0000u);
    put(m.regs().v.reg, vs2, 0, 64, 0xFFFF'FFFF'7FFF'FFFFull);
    put(m.regs().v.reg, vs2, 1, 64, 0xFFFF'FFFF'8000'0000ull);

    check(!execute(m, compare_inst(0x1B, 4, vd, 3, vs2)),
          "RV32 vmslt.vx sign-extends its scalar to SEW=64");
    check((m.regs().v.reg[vd][0] & 0x3u) == 0x1u,
          "SEW=64 comparison distinguishes below from equal after scalar sign extension");
}
