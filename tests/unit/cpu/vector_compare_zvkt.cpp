#include "vector_compare_common.hpp"

CVMT_CASE(vector_compare_zvkt_mask_vstart_and_tail_semantics) {
    constexpr unsigned sew = 8;
    vm64_zvkt m{0x4000};
    configure(m, 0); // e8,m1, vma=0, vta=0
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0][0] = 0b1011; // lanes 1 and 3 active; lane 2 masked off
    m.regs().v.reg[vd][0] = 0b0101; // lane 0 and lane 2 sentinel bits
    put(m.regs().v.reg, vs2, 1, sew, 7);
    put(m.regs().v.reg, vs2, 2, sew, 9);
    put(m.regs().v.reg, vs2, 3, sew, 8);
    m.regs().x.st(3, 7);

    check(!execute(m, compare_inst(0x18, 4, vd, 3, vs2, false)),
          "masked vmseq.vx resumes at vstart");
    const auto mask = m.regs().v.reg[vd][0];
    check((mask & 0xFu) == 0b0111,
          "comparison preserves prestart and masked-off bits and writes active result bits");
    check(((mask >> 4) & 0xFFFu) == 0xFFFu,
          "comparison sets mask-result tail bits agnostic through VLMAX");
    check(m.regs().v.csr.vstart == 0,
          "comparison clears vstart after mask writeback");
}

CVMT_CASE(vector_compare_v0_destination_restarts_with_old_predicate) {
    constexpr unsigned sew = 8;
    constexpr unsigned vd = 0;
    constexpr unsigned rhs = 12;
    vm64_zvkt m{0x4000};
    configure(m, (1u << 6) | (1u << 7)); // e8,m1, vta=1, vma=1
    m.regs().v.csr.vl = 5;
    m.regs().v.csr.vstart = 2;
    m.regs().v.reg[0][0] = (1u << 0) | (1u << 2) | (1u << 4) | (0x55ull << 16);
    put(m.regs().v.reg, rhs, 2, sew, 7); // active and equal
    put(m.regs().v.reg, rhs, 3, sew, 99); // masked by the old v0 bit
    put(m.regs().v.reg, rhs, 4, sew, 9); // active and not equal
    m.regs().x.st(3, 7);

    check(!execute(m, compare_inst(0x18, 4, vd, 3, rhs, false)),
          "vmseq.vx writes v0 while resuming with v0 as its predicate");
    const auto mask = m.regs().v.reg[0][0];
    check((mask & 0x1Fu) == 0b01101,
          "v0 comparison preserves prestart bits, uses the old predicate, and applies vma");
    check(((mask >> 5) & 0x7FFu) == 0x7FFu,
          "v0 comparison sets mask-result tail bits agnostic through VLMAX");
    check(((mask >> 16) & 0xFFu) == 0x55u && m.regs().v.csr.vstart == 0,
          "v0 comparison preserves bits above VLMAX and clears vstart");
}

CVMT_CASE(vector_compare_vstart_at_or_past_vl_preserves_destination) {
    constexpr unsigned sew = 8;
    constexpr unsigned vl = 4;
    vm64_zvkt m{0x4000};
    configure(m, (1u << 6) | (1u << 7)); // e8,m1, vta=1, vma=1
    m.regs().v.csr.vl = vl;
    m.regs().x.st(3, 0);
    for (std::uint64_t lane = 0; lane < vl; ++lane)
        put(m.regs().v.reg, vs2, lane, sew, lane + 1);

    constexpr std::array<std::uint64_t, 2> starts{vl, vl + 2};
    for (const std::uint64_t start : starts) {
        m.regs().v.csr.vstart = start;
        m.regs().v.reg[vd] = {0xA55A'0123'FEDC'BA98ull, 0x1357'9BDF'2468'ACE0ull};
        const auto before = m.regs().v.reg[vd];
        check(!execute(m, compare_inst(0x18, 4, vd, 3, vs2, false)),
              "comparison with vstart at or past vl completes");
        check(m.regs().v.reg[vd] == before,
              "comparison with no body elements preserves the full mask destination");
        check(m.regs().v.csr.vstart == 0,
              "comparison with vstart at or past vl clears vstart");
    }
}
