#include "vector_carry_common.hpp"

CVMT_CASE(vector_carry_chain_rv32_scalar_sign_extends_to_sew64) {
    vm32 m{0x4000};
    configure(m, (3u << 3) | 1u); // e64,m2; VLMAX=4 with VLEN=128.
    m.regs().v.csr.vl = 2;
    m.regs().x.st(3, std::uint32_t{0x8000'0000u}); // RV32 sign bit is set.
    constexpr unsigned vd = 16, vs2 = 8;
    m.regs().v.reg[0][0] = 0b10; // Carry/borrow input is set only for lane 1.
    put(m.regs().v.reg, vs2, 0, 64, 0);
    put(m.regs().v.reg, vs2, 1, 64, 0x7FFF'FFFFull);
    cvm2test::check_eq(m.regs().x.ld(3), std::uint32_t{0x8000'0000u},
                      "RV32 scalar source retains its sign bit");
    cvm2test::check_eq(cvm2::detail::exec::vector::sign_extend_scalar<decltype(m.regs())>(
                          m.regs().x.ld(3), 64), 0xFFFF'FFFF'8000'0000ull,
                      "RV32 scalar helper sign-extends to SEW64");
    cvm2test::check_eq(get(m.regs().v.reg, vs2, 0, 64), 0ull,
                      "SEW64 vector source lane 0 is initialized");

    check(!execute(m, carry_inst(0x10, 4, vd, 3, vs2, false)),
          "RV32 vadc.vx accepts an e64,m2 vector type");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 0, 64), 0xFFFF'FFFF'8000'0000ull,
                      "vadc.vx sign-extends RV32 scalar at lane 0");
    cvm2test::check_eq(get(m.regs().v.reg, vd, 1, 64), 0ull,
                      "vadc.vx adds lane 1 carry-in after sign extension");

    put(m.regs().v.reg, vs2, 0, 64, 0x8000'0000ull);
    check(!execute(m, carry_inst(0x12, 4, vd, 3, vs2, false)),
          "RV32 vsbc.vx executes with SEW64 borrow-in");
    check(get(m.regs().v.reg, vd, 0, 64) == 0x0000'0001'0000'0000ull &&
              get(m.regs().v.reg, vd, 1, 64) == 0x0000'0000'FFFF'FFFEull,
          "vsbc.vx sign-extends the RV32 scalar and subtracts per-lane borrow-in");

    put(m.regs().v.reg, vs2, 0, 64, 0);
    cvm2test::check_eq(m.regs().v.reg[0][0] & 3u, 2ull,
                      "vmadc input carry mask has only lane 1 set");
    check(!execute(m, carry_inst(0x11, 4, 20, 3, vs2, false)),
          "RV32 vmadc.vx executes with carry-in");
    cvm2test::check_eq(m.regs().v.reg[20][0] & 3u, 2ull,
                      "vmadc.vx reports carry from the sign-extended scalar");
    check(!execute(m, carry_inst(0x11, 4, 20, 3, vs2, true)),
          "RV32 vmadc.vx executes without carry-in");
    check((m.regs().v.reg[20][0] & 3u) == 0,
          "vmadc.vx vm=1 omits carry-in while retaining RV32 scalar sign extension");

    put(m.regs().v.reg, vs2, 0, 64, 0x8000'0000ull);
    put(m.regs().v.reg, vs2, 1, 64, 0xFFFF'FFFF'8000'0000ull); // Equal to extended scalar.
    check(!execute(m, carry_inst(0x13, 4, 20, 3, vs2, false)),
          "RV32 vmsbc.vx executes with borrow-in");
    check((m.regs().v.reg[20][0] & 3u) == 0b11,
          "vmsbc.vx detects sign-extended scalar borrow and equal-value borrow-in");
    check(!execute(m, carry_inst(0x13, 4, 20, 3, vs2, true)),
          "RV32 vmsbc.vx executes without borrow-in");
    check((m.regs().v.reg[20][0] & 3u) == 0b01,
          "vmsbc.vx vm=1 omits borrow-in on the equal-value lane");
}
