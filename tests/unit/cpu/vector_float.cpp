// Focused Zvfhmin vector half/single conversion tests.

#include <array>
#include <cstdint>
#include <cstdio>
#include <variant>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {
    namespace isa = cvm2::isa;
    using cvm2test::check;
    using vm = cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::v, isa::zvfhmin>;
    using vm_without_zvfhmin = cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::v>;
    using vm_without_v = cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::zvfhmin>;
    using vm_without_f = cvm2::test_vm<isa::rv64i, isa::v, isa::zvfhmin>;
    using vm_vf = cvm2::test_vm<isa::rv64i, isa::v, isa::f, isa::d>;
    using vm_vf_zvkt = cvm2::test_vm<isa::rv64i, isa::v, isa::f, isa::d, isa::zvkt>;
    using vm_vf_csr = cvm2::test_vm<isa::rv64i, isa::v, isa::f, isa::d, isa::zicsr>;
    using vm_vf_without_d = cvm2::test_vm<isa::rv64i, isa::v, isa::f>;
    using vm_zvfh_without_d = cvm2::test_vm<isa::rv64i, isa::v, isa::f, isa::zvfhmin>;
    using vm_v_only = cvm2::test_vm<isa::rv64i, isa::v>;
    constexpr std::uint64_t code = 0x1000;
    constexpr unsigned vd = 8;
    constexpr unsigned vs2 = 16;

    constexpr std::uint32_t convert_inst(unsigned subop, unsigned d = vd,
                                         unsigned s = vs2, bool vm_unmasked = true) {
        return (0x12u << 26) | (static_cast<std::uint32_t>(vm_unmasked) << 25) |
               ((s & 31u) << 20) | ((subop & 31u) << 15) | (1u << 12) |
               ((d & 31u) << 7) | 0x57u;
    }

    template <class VM>
    auto execute(VM& m, std::uint32_t inst) {
        using cpu_t = typename VM::cpu_t;
        return cvm2::detail::exec::execute(cpu_t::inst_map, m.regs(), m.mem(), m.io(), inst);
    }

    void configure(vm& m, unsigned lmul = 0, unsigned vta = 0, unsigned vma = 0) {
        m.regs().v.csr.vtype = (1u << 3) | lmul | (vta << 6) | (vma << 7); // SEW=16
        m.regs().v.csr.vl = 8;
        m.regs().v.csr.vstart = 0;
        m.regs().f.fcsr = 0;
        m.regs().pc = code;
    }

    template <class VM>
    void put(VM& m, unsigned reg, unsigned lane, unsigned eew, std::uint64_t value) {
        cvm2::detail::exec::vector::set_element(m.regs().v, reg, lane, eew, value);
    }
    template <class VM>
    std::uint64_t get(const VM& m, unsigned reg, unsigned lane, unsigned eew) {
        return cvm2::detail::exec::vector::element(m.regs().v, reg, lane, eew);
    }

    constexpr std::uint32_t vfadd_inst(unsigned funct3, unsigned vd,
                                       unsigned operand, unsigned vs2, bool vm = true) {
        return ((vs2 & 31u) << 20) | ((operand & 31u) << 15) |
               ((funct3 & 7u) << 12) | (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t vfsub_inst(unsigned funct6, unsigned funct3, unsigned vd,
                                       unsigned operand, unsigned vs2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) |
               ((operand & 31u) << 15) | ((funct3 & 7u) << 12) |
               (static_cast<std::uint32_t>(vm) << 25) | ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t vfmul_inst(unsigned funct3, unsigned vd,
                                       unsigned operand, unsigned vs2, bool vm = true,
                                       unsigned funct6 = 0x24u) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) |
               ((operand & 31u) << 15) | ((funct3 & 7u) << 12) |
               (static_cast<std::uint32_t>(vm) << 25) | ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t vfdiv_inst(unsigned funct3, unsigned vd,
                                       unsigned operand, unsigned vs2, bool vm = true,
                                       unsigned funct6 = 0x20u) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) |
               ((operand & 31u) << 15) | ((funct3 & 7u) << 12) |
               (static_cast<std::uint32_t>(vm) << 25) | ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t vfsgnj_inst(unsigned funct6, unsigned funct3, unsigned vd,
                                         unsigned operand, unsigned vs2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) |
               ((operand & 31u) << 15) | ((funct3 & 7u) << 12) |
               (static_cast<std::uint32_t>(vm) << 25) | ((vd & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t vfminmax_inst(unsigned funct6, unsigned funct3, unsigned d,
                                          unsigned operand, unsigned s, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((s & 31u) << 20) |
               ((operand & 31u) << 15) | ((funct3 & 7u) << 12) |
               (static_cast<std::uint32_t>(vm) << 25) | ((d & 31u) << 7) | 0x57u;
    }

    constexpr std::uint32_t vfsqrt_inst(unsigned vd, unsigned vs2, bool vm = true,
                                        unsigned vs1 = 0, unsigned funct6 = 0x13u,
                                        unsigned funct3 = 1u) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) |
               ((vs1 & 31u) << 15) | ((funct3 & 7u) << 12) |
               (static_cast<std::uint32_t>(vm) << 25) | ((vd & 31u) << 7) | 0x57u;
    }

    void configure_add(vm_vf& m, unsigned sew_code, unsigned lmul = 0,
                       unsigned vta = 0, unsigned vma = 0) {
        m.regs().v.csr.vtype = (sew_code << 3) | lmul | (vta << 6) | (vma << 7);
        m.regs().v.csr.vl = 4;
        m.regs().v.csr.vstart = 0;
        m.regs().f.fcsr = 0;
        m.regs().pc = code;
    }
} // namespace

constexpr std::uint32_t vf_fused_inst(unsigned funct6, unsigned funct3, unsigned d,
                                      unsigned s1, unsigned s2, bool vm = true) {
    return ((funct6 & 0x3Fu) << 26) | ((s2 & 31u) << 20) | ((s1 & 31u) << 15) |
           ((funct3 & 7u) << 12) | (static_cast<std::uint32_t>(vm) << 25) |
           ((d & 31u) << 7) | 0x57u;
}

CVMT_CASE(vector_float_dispatch_requires_f_and_d) {
    static_assert(sizeof(vm_vf_without_d::regs_t) == sizeof(vm_vf::regs_t));
    check(sizeof(vm_vf_without_d::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map),
          "full vector floating-point dispatch requires V, F, and D");

    vm_vf_without_d m{0x4000};
    const auto trap = execute(m, vfadd_inst(1, vd, vs2, vs2));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "vector floating-point arithmetic is illegal without D");
    const auto widening_trap = execute(m, vfsub_inst(0x30, 1, vd, vs2, vs2));
    check(widening_trap && std::holds_alternative<cvm2::illegal_instruction>(*widening_trap),
          "widening vector floating-point arithmetic is illegal without D");

    vm_v_only no_f{0x4000};
    vm_without_v no_vector{0x4000};
    check(sizeof(vm_v_only::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map) &&
              sizeof(vm_without_v::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map),
          "widening vector floating dispatch is absent without F or V");
    const auto no_f_trap = execute(no_f, vfsub_inst(0x30, 1, vd, vs2, vs2));
    const auto no_v_trap = execute(no_vector, vfsub_inst(0x30, 1, vd, vs2, vs2));
    check(no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
              no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "widening vector floating arithmetic is illegal without F or V");
}

CVMT_CASE(vector_float_sign_injection_vv_vf_bitwise) {
    vm_vf              m{0x4000};
    constexpr unsigned d = 8, s2 = 12, s1 = 16, fs1 = 3;
    constexpr unsigned funct6[] = {0x08u, 0x09u, 0x0Au};

    for (const unsigned sew_code : {2u, 3u}) {
        const unsigned      sew       = sew_code == 2u ? 32u : 64u;
        const std::uint64_t sign      = sew == 32u ? 0x80000000ull : 0x8000000000000000ull;
        const std::uint64_t lane_mask = sew == 32u ? 0xFFFFFFFFull : ~std::uint64_t{0};
        const std::uint64_t payload   = sew == 32u ? 0x7FA12345ull : 0x7FF0123456789ABCull;

        for (unsigned op = 0; op < 3; ++op) {
            configure_add(m, sew_code);
            m.regs().v.csr.vl = 2;
            put(m, s2, 0, sew, payload);
            put(m, s2, 1, sew, payload | sign);
            put(m, s1, 0, sew, 0);
            put(m, s1, 1, sew, sign);
            check(!execute(m, vfsgnj_inst(funct6[op], 1, d, s1, s2)),
                  "vv sign injection executes");

            const std::uint64_t expected0 = (payload & (lane_mask ^ sign)) |
                                            (op == 0 ? 0 : op == 1 ? sign
                                                                   : 0);
            const std::uint64_t expected1 = (payload & (lane_mask ^ sign)) |
                                            (op == 0 ? sign : 0);
            check(get(m, d, 0, sew) == expected0 && get(m, d, 1, sew) == expected1,
                  "vv operations preserve payload and apply sign rules");

            configure_add(m, sew_code);
            m.regs().v.csr.vl = 1;
            put(m, s2, 0, sew, payload);
            if (sew == 32u) {
                cvm2::detail::exec::f::fp::value<32>::store_bits(
                    m.regs().f,
                    fs1,
                    static_cast<std::uint32_t>(sign));
            } else {
                cvm2::detail::exec::f::fp::value<64>::store_bits(m.regs().f, fs1, sign);
            }
            const std::uint64_t expected_scalar = (payload & (lane_mask ^ sign)) |
                                                  (op == 1 ? 0 : sign);
            const auto flags = m.regs().f.fcsr;
            check(!execute(m, vfsgnj_inst(funct6[op], 5, d, fs1, s2)),
                  "vf sign injection executes");
            check(get(m, d, 0, sew) == expected_scalar && m.regs().f.fcsr == flags,
                  "vf operations preserve payload and leave flags unchanged");
        }
    }

    configure_add(m, 2u);
    m.regs().v.csr.vl     = 4;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0][0]  = 0b1010u;
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(m, s2, lane, 32, 0x7FA12345u);
        put(m, s1, lane, 32, 0x80000000u);
    }
    put(m, d, 0, 32, 0x1234u);
    put(m, d, 1, 32, 0x5678u);
    put(m, d, 2, 32, 0x9ABCDEF0u);
    put(m, d, 3, 32, 0xDEF0u);
    check(!execute(m, vfsgnj_inst(0x08, 1, d, s1, s2, false)),
          "masked sign injection executes");
    check(get(m, d, 0, 32) == 0x1234u,
          "vstart preserves prestart destination lane");
    check(get(m, d, 1, 32) == 0xFFA12345u && get(m, d, 3, 32) == 0xFFA12345u,
          "active masked lanes receive the injected sign");
    check(get(m, d, 2, 32) == 0x9ABCDEF0u && m.regs().v.csr.vstart == 0,
          "masked undisturbed lane retains destination and vstart resets");

    configure_add(m, 2u, 0u, 1u);
    m.regs().v.csr.vl = 1;
    put(m, s2, 0, 32, 0x7FA12345u);
    put(m, s1, 0, 32, 0x80000000u);
    check(!execute(m, vfsgnj_inst(0x08, 1, d, s1, s2)),
          "tail-agnostic sign injection executes");
    check(get(m, d, 0, 32) == 0xFFA12345u && get(m, d, 1, 32) == 0xFFFFFFFFu,
          "tail-agnostic policy fills tail elements");

    configure_add(m, 2u);
    m.regs().v.csr.vl     = 1;
    const auto bad_funct6 = execute(m, vfsgnj_inst(0x0B, 1, d, s1, s2));
    const auto bad_funct3 = execute(m, vfsgnj_inst(0x08, 3, d, s1, s2));
    const auto masked_vd0 = execute(m, vfsgnj_inst(0x08, 1, 0, s1, s2, false));
    vm_v_only  no_f{0x4000};
    const auto gated = execute(no_f, vfsgnj_inst(0x08, 1, d, s1, s2));
    check(bad_funct6 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct6) &&
              bad_funct3 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct3) &&
              masked_vd0 && std::holds_alternative<cvm2::illegal_instruction>(*masked_vd0) &&
              gated && std::holds_alternative<cvm2::illegal_instruction>(*gated),
          "invalid encodings, masked vd=v0, and static F gating");
}

CVMT_CASE(vector_float_widening_add_sub_vv_vf_softfloat) {
    vm_vf m{0x4000};
    constexpr unsigned d = 8, s2 = 12, s1 = 16, fs1 = 3;
    const auto inst = [](unsigned funct6, unsigned funct3, unsigned vd,
                         unsigned operand, unsigned vs2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) |
               ((operand & 31u) << 15) | ((funct3 & 7u) << 12) |
               (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    };

    for (const unsigned op : {0u, 1u}) {
        const unsigned funct6 = op == 0 ? 0x30u : 0x32u;
        for (const unsigned form : {0u, 1u}) {
            configure_add(m, 2u);
            m.regs().v.csr.vl = 1;
            m.regs().f.fcsr = 0x08u; // Existing DZ flag.
            if (form == 1u)
                m.regs().f.f[fs1] = 0xFFFFFFFF3FC00000ull; // NaN-boxed 1.5f.
            put(m, s2, 0, 32, 0x40100000u); // 2.25f.
            if (form == 0u) put(m, s1, 0, 32, 0x3FC00000u);
            check(!execute(m, inst(funct6, form == 0u ? 1u : 5u, d,
                                   form == 0u ? s1 : fs1, s2)),
                  "vfwadd/vfwsub vv/vf execute from raw binary32 operands");
            const std::uint64_t expected = op == 0u ? 0x400E000000000000ull
                                                    : 0x3FE8000000000000ull;
            check(get(m, d, 0, 64) == expected,
                  "widening arithmetic returns exact binary64 result bits");
            check((m.regs().f.fcsr & 0x1Fu) == 0x08u,
                  "exact widening arithmetic preserves flags without adding exceptions");
        }
    }

    // A large exponent gap makes the binary64 result inexact; SoftFloat honors frm.
    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = 3u << 5; // RUP.
    put(m, s2, 0, 32, 0x3F800000u); // 1.0f
    put(m, s1, 0, 32, 0x00000001u); // Minimum positive binary32 subnormal.
    check(!execute(m, inst(0x30, 1, d, s1, s2)), "vfwadd.vv rounds in binary64");
    check(get(m, d, 0, 64) == 0x3FF0000000000001ull &&
              (m.regs().f.fcsr & 0x1Fu) == 1u,
          "RUP produces next binary64 value and accrues NX through SoftFloat");

    // Mask, vstart and tail policy apply to the widened destination group.
    configure_add(m, 2u, 0u, 1u, 1u); // e32,m1 -> e64,m2
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0010u, 0};
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(m, d, lane, 64, 0x4000000000000000ull);
        put(m, s2, lane, 32, 0x3F800000u);
        put(m, s1, lane, 32, 0x40000000u);
    }
    check(!execute(m, inst(0x30, 1, d, s1, s2, false)),
          "masked widening add honors vstart and mask");
    check(get(m, d, 0, 64) == 0x4000000000000000ull &&
              get(m, d, 1, 64) == 0x4008000000000000ull &&
              get(m, d, 2, 64) == 0xFFFFFFFFFFFFFFFFull &&
              get(m, d, 3, 64) == 0xFFFFFFFFFFFFFFFFull &&
              m.regs().v.csr.vstart == 0,
          "widening add preserves prestart, applies vma at lane 2 and vta from lane 3, then clears vstart");

    // For e32,m1 -> e64,m2, source overlap is legal only in vd's high register.
    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    put(m, 9, 0, 32, 0x40000000u);
    put(m, 12, 0, 32, 0x3F800000u);
    check(!execute(m, inst(0x30, 1, 8, 12, 9)),
          "widening destination may overlap the high part of a source group");
    const auto bad_overlap = execute(m, inst(0x30, 1, 8, 12, 8));
    check(bad_overlap && std::holds_alternative<cvm2::illegal_instruction>(*bad_overlap),
          "widening destination rejects overlap outside its high part");
    configure_add(m, 2u, 3u); // e32,m8 would require an illegal e64,m16 destination.
    const auto bad_emul = execute(m, inst(0x30, 1, 8, 12, 9));
    check(bad_emul && std::holds_alternative<cvm2::illegal_instruction>(*bad_emul),
          "widening floating arithmetic rejects destination EMUL greater than eight");

    configure_add(m, 3u);
    const auto bad_sew = execute(m, inst(0x30, 1, 8, 12, 9));
    check(bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew),
          "widening floating add rejects configured SEW=64");
    configure_add(m, 2u);
    const auto bad_encoding = execute(m, inst(0x30, 3, 8, 12, 9));
    check(bad_encoding && std::holds_alternative<cvm2::illegal_instruction>(*bad_encoding),
          "widening floating arithmetic rejects reserved funct3 encoding");
}


constexpr std::uint32_t vfwmul_inst(unsigned funct3, unsigned vd, unsigned operand,
                                     unsigned vs2, bool vm = true, unsigned funct6 = 0x38u) {
    return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) |
           ((operand & 31u) << 15) | ((funct3 & 7u) << 12) |
           (static_cast<std::uint32_t>(vm) << 25) | ((vd & 31u) << 7) | 0x57u;
}

CVMT_CASE(vector_float_vfwmul_exact_products_and_special_values) {
    vm_vf m{0x4000};
    constexpr unsigned vd = 8, vs1 = 12, vs2 = 16, fs1 = 3;
    configure_add(m, 2u);
    m.regs().v.csr.vl = 2;
    put(m, vs2, 0, 32, 0x3FC00000u); // 1.5
    put(m, vs2, 1, 32, 0x7F800000u); // +infinity
    put(m, vs1, 0, 32, 0x40100000u); // 2.25
    put(m, vs1, 1, 32, 0x00000000u); // +zero
    check(!execute(m, vfwmul_inst(1, vd, vs1, vs2)), "vfwmul.vv executes");
    check(get(m, vd, 0, 64) == 0x400B000000000000ull &&
              (get(m, vd, 1, 64) & 0x7FF0000000000000ull) == 0x7FF0000000000000ull &&
              (get(m, vd, 1, 64) & 0x000FFFFFFFFFFFFFull) != 0,
          "vfwmul widens e32 operands and returns the exact binary64 product, including inf*zero NaN");
    check((m.regs().f.fcsr & 0x1Fu) == 0x10u,
          "infinity times zero raises NV without spurious inexact flags");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = 0x08u;
    put(m, vs2, 0, 32, 0x7FC12345u); // qNaN with payload
    put(m, vs1, 0, 32, 0x3F800000u);
    check(!execute(m, vfwmul_inst(1, vd, vs1, vs2)), "vfwmul handles quiet NaN input");
    check((get(m, vd, 0, 64) & 0x7FF8000000000000ull) == 0x7FF8000000000000ull &&
              (m.regs().f.fcsr & 0x1Fu) == 0x08u,
          "quiet NaN propagates without NV and preserves accrued flags");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    put(m, vs2, 0, 32, 0x7F800001u); // sNaN
    put(m, vs1, 0, 32, 0x3F800000u);
    check(!execute(m, vfwmul_inst(1, vd, vs1, vs2)), "vfwmul handles signaling NaN input");
    check((get(m, vd, 0, 64) & 0x7FF8000000000000ull) == 0x7FF8000000000000ull &&
              (m.regs().f.fcsr & 0x1Fu) == 0x10u,
          "signaling NaN is quieted and raises NV");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().f.f[fs1] = 0xFFFFFFFF40000000ull; // boxed 2.0f
    put(m, vs2, 0, 32, 0x3F400000u); // 0.75f
    check(!execute(m, vfwmul_inst(5, vd, fs1, vs2)), "vfwmul.vf executes with a NaN-boxed scalar");
    check(get(m, vd, 0, 64) == 0x3FF8000000000000ull,
          "vfwmul.vf reads the boxed binary32 scalar and widens its exact product");
    m.regs().f.f[fs1] = 0x0000000040000000ull; // Invalid boxing reads as canonical qNaN.
    check(!execute(m, vfwmul_inst(5, vd, fs1, vs2)), "vfwmul.vf accepts an unboxed scalar register");
    check((get(m, vd, 0, 64) & 0x7FF8000000000000ull) == 0x7FF8000000000000ull &&
              (m.regs().f.fcsr & 0x1Fu) == 0,
          "unboxed scalar is interpreted as canonical quiet NaN without NV");
}

CVMT_CASE(vector_float_vfwmul_mask_vstart_tail_and_lmul_layout) {
    vm_vf m{0x4000};
    constexpr unsigned vd = 8, vs1 = 12, vs2 = 16;
    configure_add(m, 2u, 0u, 1u, 1u);
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0010u, 0};
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(m, vd, lane, 64, 0x4000000000000000ull);
        put(m, vs1, lane, 32, 0x40000000u);
        put(m, vs2, lane, 32, 0x3F800000u);
    }
    check(!execute(m, vfwmul_inst(1, vd, vs1, vs2, false)),
          "masked vfwmul starts at vstart");
    check(get(m, vd, 0, 64) == 0x4000000000000000ull &&
              get(m, vd, 1, 64) == 0x4000000000000000ull &&
              get(m, vd, 2, 64) == 0xFFFFFFFFFFFFFFFFull &&
              get(m, vd, 3, 64) == 0xFFFFFFFFFFFFFFFFull && m.regs().v.csr.vstart == 0,
          "vfwmul applies vstart, vma, and vta across the widened destination group");

    configure_add(m, 2u, 1u); // e32,m2 -> e64,m4.
    m.regs().v.csr.vl = 8;
    for (unsigned lane = 0; lane < 8; ++lane) {
        put(m, vs1, lane, 32, 0x3F800000u + lane * 0x00100000u);
        put(m, vs2, lane, 32, 0x3F800000u);
    }
    check(!execute(m, vfwmul_inst(1, vd, vs1, vs2)),
          "vfwmul handles an LMUL=m2 source group and LMUL=m4 destination group");
    check(get(m, vd, 0, 64) == 0x3FF0000000000000ull &&
              get(m, vd, 7, 64) == 0x3FFE000000000000ull,
          "widened elements use contiguous lane layout across the multi-register destination");
}

CVMT_CASE(vector_float_vfwmul_widening_overlap_and_legality) {
    vm_vf m{0x4000};
    constexpr unsigned vd = 8;
    configure_add(m, 2u);
    m.regs().v.csr.vl = 2;
    put(m, vd + 1, 0, 32, 0x40000000u);
    put(m, vd + 1, 1, 32, 0x40400000u);
    check(!execute(m, vfwmul_inst(1, vd, vd + 1, vd + 1)),
          "vfwmul permits narrow source groups to overlap the high half of vd");
    check(get(m, vd, 0, 64) == 0x4010000000000000ull &&
              get(m, vd, 1, 64) == 0x4022000000000000ull,
          "vfwmul snapshots overlapping narrow sources before writing the wide group");

    configure_add(m, 2u);
    const auto low_overlap = execute(m, vfwmul_inst(1, vd, 12, vd));
    check(low_overlap && std::holds_alternative<cvm2::illegal_instruction>(*low_overlap),
          "vfwmul rejects overlap with the low destination portion for e32,m1");

    configure_add(m, 2u, 1u); // e32,m2: narrow groups use two registers; wide group uses four.
    const auto partial_overlap = execute(m, vfwmul_inst(1, vd, 16, vd + 1));
    check(partial_overlap && std::holds_alternative<cvm2::illegal_instruction>(*partial_overlap),
          "vfwmul rejects e32,m2 source at vd+1 overlapping only part of the wide destination group");

    configure_add(m, 2u, 1u); // e32,m2: vd spans v8-v11; v10-v11 are its legal high half.
    m.regs().v.csr.vl = 2;
    put(m, vd + 2, 0, 32, 0x3F800000u); // 1.0f
    put(m, vd + 2, 1, 32, 0x40000000u); // 2.0f
    put(m, 16, 0, 32, 0x40400000u); // 3.0f
    put(m, 16, 1, 32, 0x40800000u); // 4.0f
    check(!execute(m, vfwmul_inst(1, vd, 16, vd + 2)),
          "vfwmul permits an e32,m2 source group to overlap the high half of vd");
    check(get(m, vd, 0, 64) == 0x4008000000000000ull &&
              get(m, vd, 1, 64) == 0x4020000000000000ull,
          "vfwmul reads the high-half source snapshot before writing its e64,m4 destination");

    configure_add(m, 2u, 3u); // e32,m8 would require e64,m16.
    const auto bad_emul = execute(m, vfwmul_inst(1, vd, 12, 16));
    check(bad_emul && std::holds_alternative<cvm2::illegal_instruction>(*bad_emul),
          "vfwmul rejects an e64 destination EMUL greater than eight");
    configure_add(m, 3u);
    const auto bad_sew = execute(m, vfwmul_inst(1, vd, 12, 16));
    check(bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew),
          "vfwmul rejects configured SEW=64");
    configure_add(m, 2u);
    const auto bad_funct6 = execute(m, vfwmul_inst(1, vd, 12, 16, true, 0x39));
    const auto bad_funct3 = execute(m, vfwmul_inst(3, vd, 12, 16));
    check(bad_funct6 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct6) &&
              bad_funct3 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct3),
          "vfwmul rejects unallocated funct6 and funct3 encodings");
}

CVMT_CASE(vector_float_vfwmul_rejects_fractional_emul_widening_overlap) {
    vm_vf m{0x4000};
    configure_add(m, 2u, 7u); // e32,mf2: vfwmul destination EMUL is m1.

    const auto overlap = execute(m, vfwmul_inst(1, 8, 12, 8)); // vd == vs2
    check(overlap && std::holds_alternative<cvm2::illegal_instruction>(*overlap),
          "vfwmul rejects vd=vs2 overlap when the source EMUL is fractional");
}

CVMT_CASE(vector_float_vfwmul_static_gating) {
    vm_vf_without_d no_d{0x4000};
    vm_v_only no_f{0x4000};
    vm_without_v no_v{0x4000};
    check(sizeof(vm_vf_without_d::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map) &&
              sizeof(vm_v_only::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map) &&
              sizeof(vm_without_v::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map),
          "vfwmul dispatch is statically gated on V+F+D");
    const auto no_d_trap = execute(no_d, vfwmul_inst(1, 8, 12, 16));
    const auto no_f_trap = execute(no_f, vfwmul_inst(1, 8, 12, 16));
    const auto no_v_trap = execute(no_v, vfwmul_inst(1, 8, 12, 16));
    check(no_d_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_d_trap) &&
              no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
              no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "vfwmul is illegal when any of V, F, or D is absent");
}

CVMT_CASE(vector_float_widening_add_sub_wide_source_forms) {
    vm_vf m{0x4000};
    constexpr unsigned d = 8, wide = 8, narrow = 9, fs1 = 3;
    const auto inst = [](unsigned funct6, unsigned funct3, unsigned vd,
                         unsigned operand, unsigned vs2, bool vm = true) {
        return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) |
               ((operand & 31u) << 15) | ((funct3 & 7u) << 12) |
               (static_cast<std::uint32_t>(vm) << 25) |
               ((vd & 31u) << 7) | 0x57u;
    };

    // .wv/.wf use the binary64 vs2 value as the wide operand; the other
    // vector/scalar input is binary32 and is widened exactly before SoftFloat.
    for (unsigned op = 0; op < 2; ++op) {
        for (unsigned form = 0; form < 2; ++form) {
            configure_add(m, 2u);
            m.regs().v.csr.vl = 1;
            put(m, wide, 0, 64, 0x4014000000000000ull); // 5.0
            if (form == 0) put(m, narrow + 1, 0, 32, 0x40000000u); // 2.0
            else m.regs().f.f[fs1] = 0xFFFFFFFF40000000ull;
            check(!execute(m, inst(op == 0 ? 0x34u : 0x36u, form == 0 ? 1u : 5u,
                                   d, form == 0 ? narrow + 1 : fs1, wide)),
                  ".wv/.wf widening add/sub encoding executes");
            const std::uint64_t expected = op == 0
                ? 0x401C000000000000ull : 0x4008000000000000ull; // 7.0 / 3.0
            check(get(m, d, 0, 64) == expected,
                  "wide vs2 and narrow vector/scalar produce expected raw binary64 bits");
            check((m.regs().f.fcsr & 0x1Fu) == 0,
                  "exact wide-source operation leaves accrued flags clear");
        }
    }

    // The narrow binary32 subnormal is rounded in the binary64 operation.
    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = 3u << 5; // RUP.
    put(m, 12, 0, 64, 0x3FF0000000000000ull); // wide 1.0
    put(m, 16, 0, 32, 0x00000001u); // narrow min subnormal
    check(!execute(m, inst(0x34, 1, d, 16, 12)), "rounded vfwadd.wv executes");
    check(get(m, d, 0, 64) == 0x3FF0000000000001ull &&
              (m.regs().f.fcsr & 0x1Fu) == 1u,
          "wide-source addition honors RUP and accrues NX through SoftFloat");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = 2u << 5; // RDN.
    put(m, 12, 0, 64, 0x3FF0000000000000ull);
    m.regs().f.f[fs1] = 0xFFFFFFFF00000001ull;
    check(!execute(m, inst(0x36, 5, d, fs1, 12)), "rounded vfwsub.wf executes");
    check(get(m, d, 0, 64) == 0x3FEFFFFFFFFFFFFFull &&
              (m.regs().f.fcsr & 0x1Fu) == 1u,
          "wide-source subtraction honors RDN and accrues NX through SoftFloat");

    // Mask, vstart and tail policy on the e32,m1 -> e64,m2 destination.
    configure_add(m, 2u, 0u, 1u, 1u);
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0010u, 0};
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(m, d, lane, 64, 0x4000000000000000ull);
        put(m, 12, lane, 64, 0x4000000000000000ull);
        put(m, 16, lane, 32, 0x3F800000u);
    }
    check(!execute(m, inst(0x34, 1, d, 16, 12, false)),
          "masked vfwadd.wv honors vstart");
    check(get(m, d, 0, 64) == 0x4000000000000000ull &&
              get(m, d, 1, 64) == 0x4008000000000000ull &&
              get(m, d, 2, 64) == 0xFFFFFFFFFFFFFFFFull &&
              get(m, d, 3, 64) == 0xFFFFFFFFFFFFFFFFull && m.regs().v.csr.vstart == 0,
          "wide-source vector form preserves prestart and applies mask/tail agnostic values");

    configure_add(m, 2u, 0u, 1u, 1u);
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0010u, 0};
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(m, 12, lane, 64, 0x4000000000000000ull);
        put(m, d, lane, 64, 0x4000000000000000ull);
    }
    m.regs().f.f[fs1] = 0xFFFFFFFF3F800000ull;
    check(!execute(m, inst(0x36, 5, d, fs1, 12, false)),
          "masked vfwsub.wf honors vstart");
    check(get(m, d, 0, 64) == 0x4000000000000000ull &&
              get(m, d, 1, 64) == 0x3FF0000000000000ull &&
              get(m, d, 2, 64) == 0xFFFFFFFFFFFFFFFFull &&
              get(m, d, 3, 64) == 0xFFFFFFFFFFFFFFFFull && m.regs().v.csr.vstart == 0,
          "wide-source scalar form preserves prestart and applies mask/tail policy");

    configure_add(m, 2u); // e32,m1; v0 is the predicate, not a wide data source.
    const auto masked_v0_wide_source = execute(m, inst(0x34, 1, d, 16, 0, false));
    check(masked_v0_wide_source &&
              std::holds_alternative<cvm2::illegal_instruction>(*masked_v0_wide_source),
          "masked vfwadd.wv rejects v0 as its wide vs2 source");

    // The wide vs2 group may exactly overlap vd. A narrow vs1 overlap is
    // separately legal only in vd's high register, and may not alias vs2.
    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    put(m, d, 0, 64, 0x4000000000000000ull);
    put(m, 12, 0, 64, 0x4000000000000000ull);
    put(m, d + 1, 0, 32, 0x3F800000u);
    check(!execute(m, inst(0x34, 1, d, 16, d)),
          "wide vs2 may alias vd when the narrow source is separate");
    check(!execute(m, inst(0x34, 1, d, d + 1, 12)),
          "narrow source may overlap only vd's high part when separate from wide vs2");
    const auto bad_overlap = execute(m, inst(0x34, 1, d, d + 1, d));
    check(bad_overlap && std::holds_alternative<cvm2::illegal_instruction>(*bad_overlap),
          "wide vs2 and narrow vs1 cannot overlap at different EEWs");
    const auto bad_low_overlap = execute(m, inst(0x34, 1, d, d, 12));
    check(bad_low_overlap && std::holds_alternative<cvm2::illegal_instruction>(*bad_low_overlap),
          "wide-source form rejects narrow source overlap outside destination high part");

    // Equal-EEW vv sources may alias; unlike .wv, the sources have identical
    // group sizes, so there is no cross-EEW source overlap restriction.
    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    put(m, 12, 0, 32, 0x40000000u); // 2.0
    check(!execute(m, inst(0x30, 1, d, 12, 12)) &&
              get(m, d, 0, 64) == 0x4010000000000000ull,
          "widening vv accepts identical overlapping source groups at equal EEW");

    configure_add(m, 2u);
    const auto bad_encoding = execute(m, inst(0x34, 3, d, 16, 12));
    check(bad_encoding && std::holds_alternative<cvm2::illegal_instruction>(*bad_encoding),
          "wide-source form rejects reserved funct3");
    configure_add(m, 2u, 3u); // e32,m8 -> e64,m16 is reserved.
    const auto bad_emul = execute(m, inst(0x34, 1, d, 16, 12));
    check(bad_emul && std::holds_alternative<cvm2::illegal_instruction>(*bad_emul),
          "wide-source form rejects destination/source EMUL greater than eight");
    configure_add(m, 3u);
    const auto bad_sew = execute(m, inst(0x34, 1, d, 16, 12));
    check(bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew),
          "wide-source form rejects configured SEW=64");
}

CVMT_CASE(vector_float_widening_narrow_overlap_is_mask_tail_agnostic) {
    vm_vf m{0x4000};
    constexpr unsigned vd = 8, high_source = 9, other_source = 12;
    configure_add(m, 2u); // e32,m1 -> e64,m2; vma=vta=0
    m.regs().v.csr.vl = 3;
    m.regs().v.reg[0] = {0b0101u, 0}; // Lanes 0 and 2 active.
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(m, high_source, lane, 32, 0x40000000u); // 2.0; legal high-half overlap.
        put(m, other_source, lane, 32, 0x3F800000u); // 1.0
    }
    const auto inst = vf_fused_inst(0x30, 1, vd, high_source, other_source, false);
    check(!execute(m, inst), "narrow widening add with legal high-half source overlap executes");
    check(get(m, vd, 0, 64) == 0x4008000000000000ull &&
              get(m, vd, 1, 64) == 0xFFFFFFFFFFFFFFFFull &&
              get(m, vd, 2, 64) == 0x4008000000000000ull &&
              get(m, vd, 3, 64) == 0xFFFFFFFFFFFFFFFFull,
          "legal narrow-source overlap forces masked-off and tail elements agnostic despite vma=vta=0");
}

CVMT_CASE(vector_float_widening_fused_accumulate_family) {
    vm_vf m{0x4000};
    constexpr unsigned d = 8, s2 = 16, s1 = 20, fs1 = 3;
    constexpr unsigned codes[] = {0x3C, 0x3D, 0x3E, 0x3F};
    constexpr std::uint64_t expected[] = {0x4026000000000000ull, 0xC026000000000000ull,
                                          0x3FF0000000000000ull, 0xBFF0000000000000ull};
    configure_add(m, 2u); m.regs().v.csr.vl = 1;
    put(m, d, 0, 64, 0x4014000000000000ull); // accumulator 5.0
    put(m, s2, 0, 32, 0x40000000u); // x = 2.0
    put(m, s1, 0, 32, 0x40400000u); // y = 3.0
    for (unsigned op = 0; op < 4; ++op) for (unsigned form = 0; form < 2; ++form) {
        configure_add(m, 2u); m.regs().v.csr.vl = 1;
        put(m, d, 0, 64, 0x4014000000000000ull);
        put(m, s2, 0, 32, 0x40000000u);
        put(m, s1, 0, 32, 0x40400000u);
        m.regs().f.f[fs1] = 0xFFFFFFFF40400000ull; // correctly boxed 3.0f
        const auto trap = execute(m, vf_fused_inst(codes[op], form ? 5 : 1, d,
                                                    form ? fs1 : s1, s2));
        check(!trap && get(m, d, 0, 64) == expected[op],
              "widening fused accumulate variant/form uses fused e64 signs and result");
    }

    configure_add(m, 2u); m.regs().v.csr.vl = 1;
    put(m, d, 0, 64, 0x3FF0000000000000ull); put(m, s2, 0, 32, 0x3F800000u);
    m.regs().f.f[fs1] = 0x000000003F800000ull; // Deliberately unboxed.
    check(!execute(m, vf_fused_inst(0x3C, 5, d, fs1, s2)) &&
              get(m, d, 0, 64) == 0x7FF8000000000000ull,
          "vf form treats an unboxed scalar as canonical NaN");

    // A signaling NaN in a narrow source is widened with NV and accrued into fflags.
    configure_add(m, 2u); m.regs().v.csr.vl = 1;
    put(m, d, 0, 64, 0x3FF0000000000000ull);
    put(m, s2, 0, 32, 0x7F800001u); put(m, s1, 0, 32, 0x3F800000u);
    check(!execute(m, vf_fused_inst(0x3C, 1, d, s1, s2)) &&
              (m.regs().f.fcsr & 0x1Fu) == 0x10u,
          "widening fused path accrues SoftFloat invalid from sNaN input");

    constexpr unsigned overlap_d = 8, high = 9, other = 12;
    // The wide accumulator is itself read at EEW=64, so overlap with either
    // EEW=32 multiplicand is reserved even when it is the high half of vd.
    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    put(m, overlap_d, 0, 64, 0x4014000000000000ull);
    put(m, high, 0, 32, 0x40400000u);
    put(m, other, 0, 32, 0x40000000u);
    for (const unsigned funct6 : {0x3Cu, 0x3Du, 0x3Eu, 0x3Fu}) {
        const auto before = m.regs().v.reg;
        const auto vs2_overlap = execute(m, vf_fused_inst(funct6, 1, overlap_d, other, high));
        check(vs2_overlap && std::holds_alternative<cvm2::illegal_instruction>(*vs2_overlap) &&
                  m.regs().v.reg == before,
              std::format("widening fused funct6={} rejects narrow vs2 overlapping the accumulator", funct6));
        const auto vs1_overlap = execute(m, vf_fused_inst(funct6, 1, overlap_d, high, other));
        check(vs1_overlap && std::holds_alternative<cvm2::illegal_instruction>(*vs1_overlap) &&
                  m.regs().v.reg == before,
              std::format("widening fused funct6={} rejects narrow vs1 overlapping the accumulator", funct6));
        const auto scalar_form = execute(m, vf_fused_inst(funct6, 5, overlap_d, 3, high));
        check(scalar_form && std::holds_alternative<cvm2::illegal_instruction>(*scalar_form) &&
                  m.regs().v.reg == before,
              std::format("widening fused scalar funct6={} rejects narrow vs2 overlapping the accumulator", funct6));
    }

    configure_add(m, 2u, 3u);
    const auto bad_emul = execute(m, vf_fused_inst(0x3C, 1, d, s1, s2));
    configure_add(m, 3u);
    const auto bad_sew = execute(m, vf_fused_inst(0x3C, 1, d, s1, s2));
    configure_add(m, 2u);
    const auto bad_form = execute(m, vf_fused_inst(0x3C, 3, d, s1, s2));
    const auto bad_code = execute(m, vf_fused_inst(0x3B, 1, d, s1, s2));
    vm_vf_without_d no_d{0x4000};
    const auto no_d_trap = execute(no_d, vf_fused_inst(0x3C, 1, d, s1, s2));
    check(bad_emul && std::holds_alternative<cvm2::illegal_instruction>(*bad_emul) &&
          bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew) &&
          bad_form && std::holds_alternative<cvm2::illegal_instruction>(*bad_form) &&
          bad_code && std::holds_alternative<cvm2::illegal_instruction>(*bad_code) &&
          no_d_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_d_trap),
          "widening fused rejects reserved EMUL/SEW/encoding and requires D");
}

CVMT_CASE(vector_float_vfwmacc_vv_rejects_mixed_eew_accumulator_overlap) {
    vm_vf m{0x4000};
    constexpr unsigned vd = 8, source = 9;
    configure_add(m, 2u); // e32,m1; wide accumulator group is e64,m2.
    m.regs().v.csr.vl = 4;
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(m, vd, lane, 64, 0x3FF0000000000000ull + lane);
        put(m, source, lane, 32, 0x3F800000u + lane);
    }
    const auto before = m.regs().v.reg;
    const auto trap = execute(m, vf_fused_inst(0x3C, 1, vd, source, source));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
              m.regs().v.reg == before,
          "vfwmacc rejects narrow operands sharing registers with its wide accumulator source");
}

CVMT_CASE(vector_float_vfwmacc_rejects_fractional_emul_accumulator_overlap) {
    vm_vf m{0x4000};
    constexpr unsigned vd = 8;
    configure_add(m, 2u, 7u); // e32,mf2; wide accumulator EMUL is m1.
    m.regs().v.csr.vl = 1;
    put(m, vd, 0, 64, 0x3FF0000000000000ull);
    put(m, 9, 0, 32, 0x40000000u);
    const auto before = m.regs().v.reg;

    const auto trap = execute(m, vf_fused_inst(0x3C, 1, vd, vd, 9));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
              m.regs().v.reg == before,
          "e32,mf2 vfwmacc rejects a fractional narrow source overlapping its wide accumulator");
}

CVMT_CASE(vector_float_vfwmacc_m2_rejects_mixed_eew_accumulator_overlap) {
    vm_vf m{0x4000};
    constexpr unsigned vd = 8, source = 10;
    configure_add(m, 2u, 1u, 1u, 1u); // e32,m2; wide accumulator group is e64,m4.
    m.regs().v.csr.vl = 7;
    m.regs().v.reg[0] = {0b11111011u, 0};
    for (unsigned lane = 0; lane < 8; ++lane) {
        put(m, vd, lane, 64, 0x3FF0000000000000ull + lane);
        put(m, source, lane, 32, 0x3F800000u + lane);
    }
    const auto before = m.regs().v.reg;
    const auto trap = execute(m, vf_fused_inst(0x3C, 1, vd, source, source, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
              m.regs().v.reg == before,
          "e32,m2 vfwmacc rejects both narrow sources overlapping its wide accumulator source");
}

CVMT_CASE(vector_float_fused_multiply_add_family) {
    vm_vf m{0x4000};
    constexpr unsigned vd = 8, vs2 = 12, vs1 = 16, fs1 = 3;
    constexpr unsigned codes[] = {0x2C, 0x2D, 0x2E, 0x2F, 0x28, 0x29, 0x2A, 0x2B};
    for (unsigned sew_code : {2u, 3u}) {
        const unsigned sew = 8u << sew_code;
        const auto bits = [sew](std::uint64_t x) {
            return sew == 32 ? static_cast<std::uint64_t>(0xFFFFFFFF00000000ull | static_cast<std::uint32_t>(x)) : x;
        };
        const std::uint64_t two = sew == 32 ? 0x40000000u : 0x4000000000000000ull;
        const std::uint64_t three = sew == 32 ? 0x40400000u : 0x4008000000000000ull;
        const std::uint64_t five = sew == 32 ? 0x40A00000u : 0x4014000000000000ull;
        const std::uint64_t seven = sew == 32 ? 0x40E00000u : 0x401C000000000000ull;
        for (unsigned op = 0; op < 8; ++op) for (unsigned form = 0; form < 2; ++form) {
            configure_add(m, sew_code);
            m.regs().v.csr.vl = 1;
            put(m, vd, 0, sew, op < 4 ? seven : two);
            put(m, vs2, 0, sew, op < 4 ? five : five);
            put(m, vs1, 0, sew, three);
            m.regs().f.f[fs1] = bits(three);
            const unsigned src1 = form ? fs1 : vs1;
            const auto fused_trap = execute(m, vf_fused_inst(codes[op], form ? 5 : 1, vd, src1, vs2));
            check(!fused_trap, "all fused multiply-add op/form/SEW encodings execute");
            const std::uint64_t expected[] = {
                sew == 32 ? 0x41B00000u : 0x4036000000000000ull, // 3*5+7=22
                sew == 32 ? 0xC1B00000u : 0xC036000000000000ull, // -(3*5)-7=-22
                sew == 32 ? 0x41000000u : 0x4020000000000000ull, // 3*5-7=8
                sew == 32 ? 0xC1000000u : 0xC020000000000000ull, // -(3*5)+7=-8
                sew == 32 ? 0x41300000u : 0x4026000000000000ull, // 2*3+5=11
                sew == 32 ? 0xC1300000u : 0xC026000000000000ull, // -(2*3)-5=-11
                sew == 32 ? 0x3F800000u : 0x3FF0000000000000ull, // 2*3-5=1
                sew == 32 ? 0xBF800000u : 0xBFF0000000000000ull  // -(2*3)+5=-1
            };
            check(get(m, vd, 0, sew) == expected[op], "fused operation uses architectural signs and operand order");
        }
    }

    configure_add(m, 2u); m.regs().v.csr.vl = 1;
    put(m, vs2, 0, 32, 0x3F7FFFFEu); put(m, vs1, 0, 32, 0x3F800001u);
    put(m, vd, 0, 32, 0xBF800000u);
    check(!execute(m, vf_fused_inst(0x2C, 1, vd, vs1, vs2)), "fused rounding sample executes");
    check(get(m, vd, 0, 32) == 0xA8800000u,
          "SoftFloat mul_add preserves a tiny result lost by separate multiply and add");

    configure_add(m, 2u, 0u, 1u, 1u); m.regs().v.csr.vl = 3; m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b010u, 0};
    put(m, vd, 0, 32, 0x3F800000u); put(m, vd, 1, 32, 0x3F800000u); put(m, vd, 2, 32, 0x3F800000u);
    put(m, vs2, 0, 32, 0x40000000u); put(m, vs2, 1, 32, 0x40000000u); put(m, vs2, 2, 32, 0x40000000u);
    put(m, vs1, 0, 32, 0x40400000u); put(m, vs1, 1, 32, 0x40400000u); put(m, vs1, 2, 32, 0x40400000u);
    check(!execute(m, vf_fused_inst(0x2C, 1, vd, vs1, vs2, false)), "fused op allows vd/source overlap with mask and vstart");
    check(get(m, vd, 0, 32) == 0x3F800000u && get(m, vd, 1, 32) == 0x40E00000u &&
          get(m, vd, 2, 32) == 0xFFFFFFFFu && get(m, vd, 3, 32) == 0xFFFFFFFFu &&
          m.regs().v.csr.vstart == 0, "fused op honors prestart, mask and tail policies");
    configure_add(m, 2u); m.regs().v.csr.vl = 1; m.regs().f.fcsr = 0x08u;
    put(m, vd, 0, 32, 0x3F800000u); put(m, vs2, 0, 32, 0x7F800001u);
    put(m, vs1, 0, 32, 0x40000000u);
    check(!execute(m, vf_fused_inst(0x2C, 1, vd, vs1, vs2)), "fused sNaN lane executes");
    check(get(m, vd, 0, 32) == 0x7FC00000u && (m.regs().f.fcsr & 0x1Fu) == 0x18u,
          "fused op canonicalizes NaN, raises NV and accrues existing DZ");

    configure_add(m, 2u); m.regs().v.csr.vl = 1; m.regs().f.fcsr = 5u << 5;
    const auto bad_frm = execute(m, vf_fused_inst(0x2C, 1, vd, vs1, vs2));
    configure_add(m, 1u);
    const auto bad_sew = execute(m, vf_fused_inst(0x2C, 1, vd, vs1, vs2));
    configure_add(m, 2u);
    const auto bad_funct = execute(m, vf_fused_inst(0x3B, 1, vd, vs1, vs2));
    vm_v_only no_f{0x4000}; vm_without_v no_vector{0x4000};
    const auto no_f_trap = execute(no_f, vf_fused_inst(0x2C, 1, vd, vs1, vs2));
    const auto no_v_trap = execute(no_vector, vf_fused_inst(0x2C, 1, vd, vs1, vs2));
    check(bad_frm && std::holds_alternative<cvm2::illegal_instruction>(*bad_frm) &&
          bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew) &&
          bad_funct && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct) &&
          no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
          no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "fused family rejects invalid frm/SEW/form and requires V+F");

}
CVMT_CASE(vfsqrt_softfloat_semantics_masking_and_gating) {
    check(sizeof(vm_v_only::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map),
          "vfsqrt dispatch requires V and F");
    vm_vf m{0x4000};
    constexpr unsigned vd = 4, vs2 = 12;
    for (const unsigned sew_code : {2u, 3u}) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t four = sew == 32u ? 0x40800000u : 0x4010000000000000ull;
        const std::uint64_t two = sew == 32u ? 0x40000000u : 0x4000000000000000ull;
        const std::uint64_t sqrt2_rdn = sew == 32u ? 0x3FB504F3u : 0x3FF6A09E667F3BCCull;
        const std::uint64_t sqrt2_rup = sew == 32u ? 0x3FB504F4u : 0x3FF6A09E667F3BCDull;

        configure_add(m, sew_code);
        m.regs().v.csr.vl = 1;
        m.regs().f.fcsr = 0;
        put(m, vs2, 0, sew, four);
        check(!execute(m, vfsqrt_inst(vd, vs2)), "vfsqrt.v accepts SEW=32/64");
        check(get(m, vd, 0, sew) == two, "vfsqrt computes exact square roots");

        configure_add(m, sew_code);
        m.regs().v.csr.vl = 1;
        m.regs().f.fcsr = (2u << 5) | 0x08u; // RDN plus preexisting DZ.
        put(m, vs2, 0, sew, sew == 32u ? 0x40000000u : 0x4000000000000000ull);
        check(!execute(m, vfsqrt_inst(vd, vs2)), "vfsqrt honors frm=RDN");
        check(get(m, vd, 0, sew) == sqrt2_rdn &&
                  (m.regs().f.fcsr & 0x1Fu) == 0x09u,
              "RDN sqrt(2) rounds down, accrues NX, and preserves prior flags");

        configure_add(m, sew_code);
        m.regs().v.csr.vl = 1;
        m.regs().f.fcsr = 3u << 5; // RUP.
        put(m, vs2, 0, sew, sew == 32u ? 0x40000000u : 0x4000000000000000ull);
        check(!execute(m, vfsqrt_inst(vd, vs2)), "vfsqrt honors frm=RUP");
        check(get(m, vd, 0, sew) == sqrt2_rup && (m.regs().f.fcsr & 1u) != 0,
              "RUP sqrt(2) rounds up and accrues NX");
    }

    configure_add(m, 2u, 1u, 1u, 1u); // e32,m2, agnostic policies.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0010, 0};
    for (unsigned lane = 0; lane < 8; ++lane) put(m, vd, lane, 32, 0x40800000u);
    put(m, vd, 0, 32, 0xBF800000u); // prestart negative value
    put(m, vd, 2, 32, 0xBF800000u); // masked negative value
    check(!execute(m, vfsqrt_inst(vd, vd, false)),
          "vfsqrt supports source/destination overlap with mask and vstart");
    check(get(m, vd, 0, 32) == 0xBF800000u && get(m, vd, 1, 32) == 0x40000000u &&
              get(m, vd, 2, 32) == 0xFFFFFFFFu && get(m, vd, 3, 32) == 0xFFFFFFFFu &&
              m.regs().v.csr.vstart == 0 && (m.regs().f.fcsr & 0x10u) == 0,
          "vfsqrt preserves prestart, masks inactive exceptions, and applies vma/vta");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = 5u << 5;
    const auto bad_frm = execute(m, vfsqrt_inst(vd, vs2));
    configure_add(m, 1u);
    const auto bad_sew = execute(m, vfsqrt_inst(vd, vs2));
    configure_add(m, 2u);
    const auto bad_vs1 = execute(m, vfsqrt_inst(vd, vs2, true, 1));
    const auto bad_funct6 = execute(m, vfsqrt_inst(vd, vs2, true, 0, 0x11));
    const auto bad_funct3 = execute(m, vfsqrt_inst(vd, vs2, true, 0, 0x13, 5));
    const auto masked_v0 = execute(m, vfsqrt_inst(0, vs2, false));
    check(bad_frm && std::holds_alternative<cvm2::illegal_instruction>(*bad_frm) &&
              bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew) &&
              bad_vs1 && std::holds_alternative<cvm2::illegal_instruction>(*bad_vs1) &&
              bad_funct6 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct6) &&
              bad_funct3 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct3) &&
              masked_v0 && std::holds_alternative<cvm2::illegal_instruction>(*masked_v0),
          "vfsqrt rejects reserved frm, SEW, operand and encoding fields");

    vm_v_only no_f{0x4000};
    vm_without_v no_vector{0x4000};
    const auto no_f_trap = execute(no_f, vfsqrt_inst(vd, vs2));
    const auto no_v_trap = execute(no_vector, vfsqrt_inst(vd, vs2));
    check(no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
              no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "vfsqrt is illegal when F or V is disabled");
}

CVMT_CASE(vfunary1_reciprocal_estimates_match_rvv_tables_and_boundaries) {
    vm_vf m{0x4000};
    constexpr unsigned d = 8, s = 16;
    for (const unsigned sew_code : {2u, 3u}) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t one = sew == 32u ? 0x3F800000u : 0x3FF0000000000000ull;
        const std::uint64_t two = sew == 32u ? 0x40000000u : 0x4000000000000000ull;
        const std::uint64_t max_finite = sew == 32u ? 0x7F7FFFFFu : 0x7FEFFFFFFFFFFFFFull;
        const std::uint64_t min_subnormal = 1;
        const std::uint64_t rec_one = sew == 32u ? 0x3F7F0000u : 0x3FEFE00000000000ull;
        const std::uint64_t rec_two = sew == 32u ? 0x3EFF0000u : 0x3FDFE00000000000ull;
        const std::uint64_t rec_max = sew == 32u ? 0x00200000u : 0x0004000000000000ull;
        const std::uint64_t rsqrt_one = rec_one;
        const std::uint64_t rsqrt_two = sew == 32u ? 0x3F340000u : 0x3FE6800000000000ull;
        const std::uint64_t rsqrt_max = sew == 32u ? 0x1F800000u : 0x1FF0000000000000ull;

        configure_add(m, sew_code); m.regs().v.csr.vl = 1;
        put(m, s, 0, sew, one);
        check(!execute(m, vfsqrt_inst(d, s, true, 5)) && get(m, d, 0, sew) == rec_one,
              "vfrec7 uses the spec table entry for 1.0 at SEW=32/64");
        configure_add(m, sew_code); m.regs().v.csr.vl = 1;
        put(m, s, 0, sew, two);
        check(!execute(m, vfsqrt_inst(d, s, true, 5)) && get(m, d, 0, sew) == rec_two,
              "vfrec7 uses the spec table entry for 2.0 at SEW=32/64");
        configure_add(m, sew_code); m.regs().v.csr.vl = 1;
        put(m, s, 0, sew, max_finite);
        check(!execute(m, vfsqrt_inst(d, s, true, 5)) && get(m, d, 0, sew) == rec_max &&
                  (m.regs().f.fcsr & 0x1Fu) == 0,
              "vfrec7 denormalizes the max-finite reciprocal without spurious flags");

        configure_add(m, sew_code); m.regs().v.csr.vl = 1;
        put(m, s, 0, sew, one);
        check(!execute(m, vfsqrt_inst(d, s, true, 4)) && get(m, d, 0, sew) == rsqrt_one,
              "vfrsqrt7 uses the spec table entry for 1.0 at SEW=32/64");
        configure_add(m, sew_code); m.regs().v.csr.vl = 1;
        put(m, s, 0, sew, two);
        check(!execute(m, vfsqrt_inst(d, s, true, 4)) && get(m, d, 0, sew) == rsqrt_two,
              "vfrsqrt7 uses the spec table entry for 2.0 at SEW=32/64");
        configure_add(m, sew_code); m.regs().v.csr.vl = 1;
        put(m, s, 0, sew, max_finite);
        check(!execute(m, vfsqrt_inst(d, s, true, 4)) && get(m, d, 0, sew) == rsqrt_max &&
                  (m.regs().f.fcsr & 0x1Fu) == 0,
              "vfrsqrt7 handles max finite with no ordinary arithmetic flags");
        configure_add(m, sew_code); m.regs().v.csr.vl = 1;
        put(m, s, 0, sew, min_subnormal);
        const std::uint64_t rsqrt_min = sew == 32u ? 0x64B40000u : 0x617FE00000000000ull;
        check(!execute(m, vfsqrt_inst(d, s, true, 4)) && get(m, d, 0, sew) == rsqrt_min &&
                  (m.regs().f.fcsr & 0x1Fu) == 0,
              "vfrsqrt7 normalizes minimum subnormal without ordinary arithmetic flags");

        // The minimum positive subnormal is below 2^-(B+1), so reciprocal
        // overflows. RNE selects infinity; RDN selects the greatest finite value.
        configure_add(m, sew_code); m.regs().v.csr.vl = 1;
        m.regs().f.fcsr = 0x08u;
        put(m, s, 0, sew, min_subnormal);
        check(!execute(m, vfsqrt_inst(d, s, true, 5)) &&
                  get(m, d, 0, sew) == (sew == 32u ? 0x7F800000u : 0x7FF0000000000000ull) &&
                  (m.regs().f.fcsr & 0x1Fu) == 0x0Du,
              "vfrec7 minimum subnormal raises only spec-defined OF|NX and preserves DZ");
        configure_add(m, sew_code); m.regs().v.csr.vl = 1;
        m.regs().f.fcsr = 2u << 5; // RDN
        put(m, s, 0, sew, min_subnormal);
        check(!execute(m, vfsqrt_inst(d, s, true, 5)) && get(m, d, 0, sew) == max_finite &&
                  (m.regs().f.fcsr & 0x1Fu) == 0x05u,
              "vfrec7 overflow result follows frm and raises OF|NX only");

        const std::uint64_t plus_zero = 0;
        const std::uint64_t minus_zero = sew == 32u ? 0x80000000u : 0x8000000000000000ull;
        const std::uint64_t plus_inf = sew == 32u ? 0x7F800000u : 0x7FF0000000000000ull;
        const std::uint64_t minus_inf = sew == 32u ? 0xFF800000u : 0xFFF0000000000000ull;
        const std::uint64_t snan = sew == 32u ? 0x7F800001u : 0x7FF0000000000001ull;
        const std::uint64_t qnan = sew == 32u ? 0x7FC12345u : 0x7FF8123456789ABCull;
        const std::uint64_t canonical_nan = sew == 32u ? 0x7FC00000u : 0x7FF8000000000000ull;
        const std::uint64_t inf = plus_inf;
        const std::uint64_t neg_inf = minus_inf;

        auto unary_case = [&](unsigned subop, std::uint64_t input, std::uint64_t expected,
                              std::uint32_t expected_flags, const char* label) {
            configure_add(m, sew_code); m.regs().v.csr.vl = 1;
            put(m, s, 0, sew, input);
            check(!execute(m, vfsqrt_inst(d, s, true, subop)), label);
            check(get(m, d, 0, sew) == expected && (m.regs().f.fcsr & 0x1Fu) == expected_flags,
                  "VFUNARY1 special value result and flags match RVV");
        };
        unary_case(5, plus_zero, inf, 0x08u, "vfrec7 +0 executes");
        unary_case(5, minus_zero, neg_inf, 0x08u, "vfrec7 -0 executes");
        unary_case(5, plus_inf, plus_zero, 0, "vfrec7 +infinity executes");
        unary_case(5, minus_inf, minus_zero, 0, "vfrec7 -infinity executes");
        unary_case(5, snan, canonical_nan, 0x10u, "vfrec7 sNaN executes");
        unary_case(5, qnan, canonical_nan, 0, "vfrec7 qNaN executes");
        unary_case(4, plus_zero, inf, 0x08u, "vfrsqrt7 +0 executes");
        unary_case(4, minus_zero, neg_inf, 0x08u, "vfrsqrt7 -0 executes");
        unary_case(4, plus_inf, plus_zero, 0, "vfrsqrt7 +infinity executes");
        unary_case(4, minus_inf, canonical_nan, 0x10u, "vfrsqrt7 -infinity executes");
        unary_case(4, sew == 32u ? 0xBF800000u : 0xBFF0000000000000ull,
                   canonical_nan, 0x10u, "vfrsqrt7 negative finite executes");
        unary_case(4, snan, canonical_nan, 0x10u, "vfrsqrt7 sNaN executes");
        unary_case(4, qnan, canonical_nan, 0, "vfrsqrt7 qNaN executes");
    }
}

CVMT_CASE(vfclass_vector_categories_mask_vstart_and_flags) {
    vm_vf m{0x4000};
    constexpr unsigned d = 8, s = 16;
    for (const unsigned sew_code : {2u, 3u}) {
        const unsigned sew = 8u << sew_code;
        const std::array<std::uint64_t, 10> values = sew == 32u
            ? std::array<std::uint64_t, 10>{0xFF800000u, 0xBF800000u, 0x80000001u,
                0x80000000u, 0u, 1u, 0x3F800000u, 0x7F800000u, 0x7F800001u, 0x7FC12345u}
            : std::array<std::uint64_t, 10>{0xFFF0000000000000ull, 0xBFF0000000000000ull,
                0x8000000000000001ull, 0x8000000000000000ull, 0ull, 1ull,
                0x3FF0000000000000ull, 0x7FF0000000000000ull,
                0x7FF0000000000001ull, 0x7FF8123456789ABCull};
        configure_add(m, sew_code); m.regs().v.csr.vl = values.size();
        m.regs().f.fcsr = (3u << 5) | 0x1Bu;
        for (unsigned i = 0; i < values.size(); ++i) put(m, s, i, sew, values[i]);
        check(!execute(m, vfsqrt_inst(d, s, true, 16)), "vfclass.v accepts SEW=32/64");
        for (unsigned i = 0; i < values.size(); ++i)
            check(get(m, d, i, sew) == (std::uint64_t{1} << i),
                  "vfclass returns exactly one of the ten IEEE class bits");
        check(m.regs().f.fcsr == ((3u << 5) | 0x1Bu),
              "vfclass ignores frm and preserves all fflags, including for sNaN");
    }

    configure_add(m, 2u, 1u, 1u, 1u); // e32,m2, agnostic policies.
    m.regs().v.csr.vl = 3; m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0010u, 0};
    put(m, d, 0, 32, 0xBF800000u); // prestart, also source/destination overlap
    put(m, d, 1, 32, 0x7FC12345u); // active qNaN
    put(m, d, 2, 32, 0x7F800001u); // masked sNaN must not raise NV
    check(!execute(m, vfsqrt_inst(d, d, false, 16)),
          "vfclass supports source overlap, masking, and nonzero vstart");
    check(get(m, d, 0, 32) == 0xBF800000u && get(m, d, 1, 32) == 1u << 9 &&
              get(m, d, 2, 32) == 0xFFFFFFFFu && get(m, d, 3, 32) == 0xFFFFFFFFu &&
              (m.regs().f.fcsr & 0x1Fu) == 0 && m.regs().v.csr.vstart == 0,
          "vfclass obeys vstart/mask/tail policies without raising FP flags");
}

CVMT_CASE(vfunary1_dispatch_encoding_frm_and_static_gating) {
    vm_vf m{0x4000};
    configure_add(m, 2u); m.regs().v.csr.vl = 1;
    put(m, vs2, 0, 32, 0x3F800000u);
    const auto bad_subop = execute(m, vfsqrt_inst(vd, vs2, true, 1));
    const auto bad_conversion_selector = execute(m, vfsqrt_inst(vd, vs2, true, 13, 0x12));
    const auto bad_funct3 = execute(m, vfsqrt_inst(vd, vs2, true, 16, 0x13, 5));
    const std::uint32_t reserved_frm_with_flags = (5u << 5) | 0x15u;
    m.regs().f.fcsr = reserved_frm_with_flags;
    const auto reserved_frm_class = execute(m, vfsqrt_inst(vd, vs2, true, 16));
    const bool class_ignores_frm = !reserved_frm_class && get(m, vd, 0, 32) == (1u << 6) &&
        m.regs().f.fcsr == reserved_frm_with_flags && m.regs().v.csr.vstart == 0 &&
        m.regs().pc == code + 4;
    m.regs().f.fcsr = reserved_frm_with_flags;
    m.regs().pc = code;
    const auto reserved_frm_rsqrt = execute(m, vfsqrt_inst(vd, vs2, true, 4));
    const bool rsqrt_executes = !reserved_frm_rsqrt;
    const bool rsqrt_preserves_fcsr = m.regs().f.fcsr == reserved_frm_with_flags;
    const bool rsqrt_clears_vstart = m.regs().v.csr.vstart == 0;
    const bool rsqrt_advances_pc = m.regs().pc == code + 4;
    const auto destination_before_recip = m.regs().v.reg[vd];
    m.regs().f.fcsr = reserved_frm_with_flags;
    m.regs().pc = code;
    const auto reserved_frm_recip = execute(m, vfsqrt_inst(vd, vs2, true, 5));
    check(bad_subop && std::holds_alternative<cvm2::illegal_instruction>(*bad_subop) &&
              bad_conversion_selector && std::holds_alternative<cvm2::illegal_instruction>(*bad_conversion_selector) &&
              bad_funct3 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct3),
          "VFUNARY1 rejects reserved encodings");
    check(class_ignores_frm,
          "vfclass executes with reserved frm and preserves FCSR");
    check(rsqrt_executes, "vfrsqrt7 executes with reserved frm");
    check(rsqrt_preserves_fcsr, "vfrsqrt7 preserves FCSR with reserved frm");
    check(rsqrt_clears_vstart, "vfrsqrt7 clears vstart with reserved frm");
    check(rsqrt_advances_pc, "vfrsqrt7 advances PC with reserved frm");
    check(reserved_frm_recip && std::holds_alternative<cvm2::illegal_instruction>(*reserved_frm_recip) &&
              m.regs().f.fcsr == reserved_frm_with_flags && m.regs().v.reg[vd] == destination_before_recip &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code,
          "vfrec7 rejects reserved frm without changing state");

    vm_v_only no_f{0x4000}; vm_without_v no_vector{0x4000}; vm_vf_without_d no_d{0x4000};
    const auto no_f_trap = execute(no_f, vfsqrt_inst(vd, vs2, true, 16));
    const auto no_v_trap = execute(no_vector, vfsqrt_inst(vd, vs2, true, 5));
    const auto no_d_trap = execute(no_d, vfsqrt_inst(vd, vs2, true, 4));
    check(no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
              no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap) &&
              no_d_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_d_trap),
          "VFUNARY1 family remains statically gated by V+F+D");
}

CVMT_CASE(vector_fp_reserved_frm_noop_state_matrix) {
    vm_vf m{0x4000};
    constexpr std::array<std::uint32_t, 2> instructions{
        vfadd_inst(1, vd, vs2, vs2),
        vfsqrt_inst(vd, vs2, true),
    };

    for (const unsigned frm : {5u, 6u, 7u}) {
        for (const bool empty_body : {true, false}) {
            configure_add(m, 2u);
            m.regs().v.csr.vl = empty_body ? 0u : 2u;
            m.regs().v.csr.vstart = empty_body ? 0u : 2u;
            m.regs().f.fcsr = (frm << 5) | 0x15u;
            put(m, vd, 0, 32, 0x12345678u);
            put(m, vd, 1, 32, 0x87654321u);
            const auto destination_before = m.regs().v.reg[vd];
            const auto fcsr_before = m.regs().f.fcsr;
            const auto vstart_before = m.regs().v.csr.vstart;
            const auto pc_before = m.regs().pc;

            for (const auto instruction : instructions) {
                const auto trap = execute(m, instruction);
                check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
                          m.regs().pc == pc_before &&
                          m.regs().v.csr.vstart == vstart_before &&
                          m.regs().v.reg[vd] == destination_before &&
                          m.regs().f.fcsr == fcsr_before,
                      "reserved frm traps rounding instructions before empty vector execution");
            }
        }
    }
}

CVMT_CASE(vfdiv_vv_vf_vfrdiv_softfloat_semantics_and_gating) {
    check(sizeof(vm_v_only::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map),
          "vfdiv dispatch requires V and F");
    vm_vf m{0x4000};
    constexpr unsigned vd = 4, vs1 = 8, vs2 = 12, fs1 = 3;
    for (const unsigned sew_code : {2u, 3u}) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t two = sew == 32u ? 0x40000000u : 0x4000000000000000ull;
        const std::uint64_t six = sew == 32u ? 0x40C00000u : 0x4018000000000000ull;
        const std::uint64_t three = sew == 32u ? 0x40400000u : 0x4008000000000000ull;
        for (const unsigned form : {0u, 1u}) {
            configure_add(m, sew_code);
            m.regs().v.csr.vl = 1;
            put(m, vs2, 0, sew, six);
            put(m, vs1, 0, sew, two);
            m.regs().f.f[fs1] = sew == 32u ? (0xFFFFFFFF00000000ull | two) : two;
            const unsigned funct3 = form == 0 ? 1u : 5u;
            const unsigned operand = form == 0 ? vs1 : fs1;
            check(!execute(m, vfdiv_inst(funct3, vd, operand, vs2)),
                  "vfdiv.vv/vf accepts SEW=32/64");
            check(get(m, vd, 0, sew) == three, "vfdiv divides vector source by operand");

            if (form == 1) {
                put(m, vs2, 0, sew, two);
                m.regs().f.f[fs1] = sew == 32u ? (0xFFFFFFFF00000000ull | six) : six;
                check(!execute(m, vfdiv_inst(5, vd, fs1, vs2, true, 0x21u)),
                      "vfrdiv.vf accepts SEW=32/64");
                check(get(m, vd, 0, sew) == three,
                      "vfrdiv divides scalar source by vector source");
            }
        }

        // Inexact 1/3 distinguishes directed rounding and keeps prior flags.
        const std::uint64_t one = sew == 32u ? 0x3F800000u : 0x3FF0000000000000ull;
        const std::uint64_t three_bits = sew == 32u ? 0x40400000u : 0x4008000000000000ull;
        const std::uint64_t down = sew == 32u ? 0x3EAAAAAAu : 0x3FD5555555555555ull;
        const std::uint64_t up = sew == 32u ? 0x3EAAAAABu : 0x3FD5555555555556ull;
        configure_add(m, sew_code);
        m.regs().v.csr.vl = 1;
        m.regs().f.fcsr = (2u << 5) | 0x08u;
        put(m, vs2, 0, sew, one);
        put(m, vs1, 0, sew, three_bits);
        check(!execute(m, vfdiv_inst(1, vd, vs1, vs2)), "vfdiv uses frm=RDN");
        check(get(m, vd, 0, sew) == down && (m.regs().f.fcsr & 0x1Fu) == 0x09u,
              "vfdiv RDN rounds 1/3 down, accrues NX, and preserves flags");
        configure_add(m, sew_code);
        m.regs().v.csr.vl = 1;
        m.regs().f.fcsr = 3u << 5;
        put(m, vs2, 0, sew, one);
        put(m, vs1, 0, sew, three_bits);
        check(!execute(m, vfdiv_inst(1, vd, vs1, vs2)), "vfdiv uses frm=RUP");
        check(get(m, vd, 0, sew) == up && (m.regs().f.fcsr & 1u) != 0,
              "vfdiv RUP rounds 1/3 up and accrues NX");

        configure_add(m, sew_code);
        m.regs().v.csr.vl = 2;
        put(m, vs2, 0, sew, one);
        put(m, vs1, 0, sew, 0);
        put(m, vs2, 1, sew, 0);
        put(m, vs1, 1, sew, 0);
        check(!execute(m, vfdiv_inst(1, vd, vs1, vs2)),
              "vfdiv executes division-by-zero and invalid cases");
        check(get(m, vd, 0, sew) == (sew == 32u ? 0x7F800000u : 0x7FF0000000000000ull) &&
                  (get(m, vd, 1, sew) & (sew == 32u ? 0x7FC00000u : 0x7FF8000000000000ull)) != 0 &&
                  (m.regs().f.fcsr & 0x1Fu) == 0x18u,
              "vfdiv raises DZ and NV for divide-by-zero and 0/0");
    }

    // Masking, vstart, agnostic lanes, and legal vd=vs2 overlap.
    configure_add(m, 2u, 1u, 1u, 1u); // e32,m2; vta=vma=1.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0010, 0};
    for (unsigned lane = 0; lane < 8; ++lane) {
        put(m, vd, lane, 32, 0x40C00000u);
        put(m, vs1, lane, 32, 0x40000000u);
    }
    put(m, vd, 0, 32, 0x7F800001u); // Prestart sNaN.
    put(m, vd, 2, 32, 0x3F800000u); // Masked 1/0 would raise DZ.
    put(m, vs1, 2, 32, 0);
    check(!execute(m, vfdiv_inst(1, vd, vs1, vd, false)),
          "vfdiv honors vstart/mask and permits vd=vs2 overlap");
    check(get(m, vd, 0, 32) == 0x7F800001u && get(m, vd, 1, 32) == 0x40400000u &&
              get(m, vd, 2, 32) == 0xFFFFFFFFu && get(m, vd, 3, 32) == 0xFFFFFFFFu &&
              m.regs().v.csr.vstart == 0,
          "vfdiv preserves prestart and applies vma/vta");
    check((m.regs().f.fcsr & 0x1Fu) == 0,
          "prestart and masked operations accrue no flags");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = 5u << 5;
    const auto bad_frm = execute(m, vfdiv_inst(1, vd, vs1, vs2));
    configure_add(m, 1u);
    const auto bad_sew = execute(m, vfdiv_inst(1, vd, vs1, vs2));
    configure_add(m, 2u);
    const auto bad_funct6 = execute(m, vfdiv_inst(1, vd, vs1, vs2, true, 0x22u));
    const auto bad_funct3 = execute(m, vfdiv_inst(7, vd, vs1, vs2));
    const auto bad_rdiv_form = execute(m, vfdiv_inst(1, vd, vs1, vs2, true, 0x21u));
    check(bad_frm && std::holds_alternative<cvm2::illegal_instruction>(*bad_frm),
          "vfdiv rejects reserved frm");
    check(bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew),
          "vfdiv rejects unsupported SEW");
    check(bad_funct6 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct6),
          "vfdiv rejects reserved funct6");
    check(bad_funct3 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct3),
          "vfdiv rejects reserved funct3");
    check(bad_rdiv_form && std::holds_alternative<cvm2::illegal_instruction>(*bad_rdiv_form),
          "vfrdiv.vv is illegal");
    vm_v_only no_f{0x4000};
    vm_without_v no_vector{0x4000};
    const auto no_f_trap = execute(no_f, vfdiv_inst(1, vd, vs1, vs2));
    const auto no_v_trap = execute(no_vector, vfdiv_inst(1, vd, vs1, vs2));
    check(no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
              no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "vfdiv is illegal when F or V is disabled");
}

CVMT_CASE(vfmul_vv_vf_softfloat_semantics_and_gating) {
    check(sizeof(vm_v_only::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map),
          "vfmul dispatch requires V and F");
    vm_vf m{0x4000};
    constexpr unsigned vd = 4, vs1 = 8, vs2 = 12, fs1 = 3;
    for (const unsigned sew_code : {2u, 3u}) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t two = sew == 32u ? 0x40000000u : 0x4000000000000000ull;
        const std::uint64_t three = sew == 32u ? 0x40400000u : 0x4008000000000000ull;
        const std::uint64_t six = sew == 32u ? 0x40C00000u : 0x4018000000000000ull;
        for (const unsigned form : {0u, 1u}) {
            configure_add(m, sew_code);
            m.regs().v.csr.vl = 1;
            put(m, vs2, 0, sew, two);
            put(m, vs1, 0, sew, three);
            m.regs().f.f[fs1] = sew == 32u ? (0xFFFFFFFF00000000ull | three) : three;
            const unsigned funct3 = form == 0 ? 1u : 5u;
            const unsigned operand = form == 0 ? vs1 : fs1;
            check(!execute(m, vfmul_inst(funct3, vd, operand, vs2)),
                  "vfmul.vv/vf accepts SEW=32/64");
            check(get(m, vd, 0, sew) == six, "vfmul produces the expected product");
        }

        // x*x is 1 + 2 ulps plus a positive remainder.
        const std::uint64_t one = sew == 32u ? 0x3F800000u : 0x3FF0000000000000ull;
        const std::uint64_t x = one + 1u;
        configure_add(m, sew_code);
        m.regs().v.csr.vl = 1;
        m.regs().f.fcsr = (2u << 5) | 0x08u; // RDN plus preexisting DZ.
        put(m, vs2, 0, sew, x);
        put(m, vs1, 0, sew, x);
        check(!execute(m, vfmul_inst(1, vd, vs1, vs2)), "vfmul.vv honors RDN");
        check(get(m, vd, 0, sew) == one + 2u &&
                  (m.regs().f.fcsr & 0x1Fu) == 0x09u,
              "RDN rounds down, accrues NX, and preserves prior fflags");
        configure_add(m, sew_code);
        m.regs().v.csr.vl = 1;
        m.regs().f.fcsr = 3u << 5; // RUP.
        put(m, vs2, 0, sew, x);
        m.regs().f.f[fs1] = sew == 32u ? (0xFFFFFFFF00000000ull | x) : x;
        check(!execute(m, vfmul_inst(5, vd, fs1, vs2)), "vfmul.vf honors RUP");
        check(get(m, vd, 0, sew) == one + 3u && (m.regs().f.fcsr & 1u) != 0,
              "RUP rounds up and accrues NX");
    }

    // Masking, vstart, tail agnostic, and same-width source overlap.
    configure_add(m, 2u, 1u, 1u, 1u); // e32,m2, vta=vma=1.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0010, 0};
    for (unsigned lane = 0; lane < 8; ++lane) {
        put(m, vd, lane, 32, 0x40000000u);
        put(m, vs1, lane, 32, 0x40400000u);
    }
    put(m, vd, 0, 32, 0x7F800001u); // Prestart sNaN.
    put(m, vs1, 0, 32, 0x3F800000u);
    put(m, vd, 2, 32, 0x7F800000u); // Masked inf * zero would raise NV.
    put(m, vs1, 2, 32, 0);
    check(!execute(m, vfmul_inst(1, vd, vs1, vd, false)),
          "vfmul.vv honors vstart/mask and permits vd=vs2 overlap");
    check(get(m, vd, 0, 32) == 0x7F800001u && get(m, vd, 1, 32) == 0x40C00000u &&
              get(m, vd, 2, 32) == 0xFFFFFFFFu && get(m, vd, 3, 32) == 0xFFFFFFFFu &&
              m.regs().v.csr.vstart == 0,
          "vfmul preserves prestart and applies vma/vta");
    check((m.regs().f.fcsr & 0x1Fu) == 0,
          "prestart and masked invalid operations accrue no flags");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = 5u << 5;
    const auto bad_frm = execute(m, vfmul_inst(1, vd, vs1, vs2));
    configure_add(m, 1u); // SEW=16 is unsupported by base V FP arithmetic.
    const auto bad_sew = execute(m, vfmul_inst(1, vd, vs1, vs2));
    configure_add(m, 2u);
    const auto bad_funct6 = execute(m, vfmul_inst(1, vd, vs1, vs2, true, 0x25u));
    const auto bad_funct3 = execute(m, vfmul_inst(0, vd, vs1, vs2));
    const auto masked_v0 = execute(m, vfmul_inst(1, 0, vs1, vs2, false));
    check(bad_frm && std::holds_alternative<cvm2::illegal_instruction>(*bad_frm) &&
              bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew) &&
              bad_funct6 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct6) &&
              bad_funct3 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct3) &&
              masked_v0 && std::holds_alternative<cvm2::illegal_instruction>(*masked_v0),
          "vfmul rejects reserved frm/SEW/encoding and masked vd=v0");
    configure_add(m, 2u, 1u); // m2 groups require even register indices.
    const auto bad_group = execute(m, vfmul_inst(1, 9, 16, 12));
    check(bad_group && std::holds_alternative<cvm2::illegal_instruction>(*bad_group),
          "vfmul rejects misaligned register groups");

    vm_v_only no_f{0x4000};
    vm_without_v no_vector{0x4000};
    const auto no_f_trap = execute(no_f, vfmul_inst(1, vd, vs1, vs2));
    const auto no_v_trap = execute(no_vector, vfmul_inst(1, vd, vs1, vs2));
    check(no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
              no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "vfmul is illegal when F or V is disabled");
}

CVMT_CASE(vfadd_vv_vf_single_double_and_compile_time_gating) {
    static_assert(sizeof(vm_v_only::regs_t) < sizeof(vm_vf::regs_t));
    check(sizeof(vm_v_only::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map),
          "vfadd dispatch is added only when both V and F are enabled");
    check(sizeof(vm_without_zvfhmin::cpu_t::inst_map) == sizeof(vm::cpu_t::inst_map),
          "vfadd remains present without Zvfhmin while half conversions are absent");
    vm_vf m{0x4000};
    constexpr unsigned vd = 4, vs1 = 8, vs2 = 12;
    for (const unsigned sew_code : {2u, 3u}) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t one = sew == 32 ? 0x3F800000u : 0x3FF0000000000000ull;
        const std::uint64_t half_ulp = sew == 32 ? 0x33000000u : 0x3CA0000000000000ull;
        const std::uint64_t next = sew == 32 ? 0x3F800001u : 0x3FF0000000000001ull;

        for (const unsigned form : {0u, 1u}) {
            configure_add(m, sew_code);
            m.regs().v.csr.vl = 2;
            m.regs().f.fcsr = 0x08u; // Preserve an existing DZ accrued flag.
            m.regs().f.f[1] = sew == 32u ? (0xFFFFFFFF00000000ull | half_ulp) : half_ulp;
            for (unsigned lane = 0; lane < 2; ++lane) {
                put(m, vs2, lane, sew, one);
                put(m, vs1, lane, sew, half_ulp);
            }
            const unsigned funct3 = form == 0 ? 1u : 5u;
            const unsigned operand = form == 0 ? vs1 : 1u;
            check(!execute(m, vfadd_inst(funct3, vd, operand, vs2)),
                  "vfadd.vv/vf accepts SEW=32/64 encodings");
            check(get(m, vd, 0, sew) == one && get(m, vd, 1, sew) == one,
                  "vfadd RNE rounds a halfway sum to the even value");
            check((m.regs().f.fcsr & 0x1Fu) == 0x09u,
                  "vfadd accrues NX while preserving prior fflags");

            configure_add(m, sew_code);
            m.regs().v.csr.vl = 1;
            m.regs().f.fcsr = 3u << 5; // RUP
            m.regs().f.f[1] = sew == 32u ? (0xFFFFFFFF00000000ull | half_ulp) : half_ulp;
            put(m, vs2, 0, sew, one);
            put(m, vs1, 0, sew, half_ulp);
            check(!execute(m, vfadd_inst(funct3, vd, operand, vs2)),
                  "vfadd uses frm=RUP for both vector and scalar forms");
            check(get(m, vd, 0, sew) == next && (m.regs().f.fcsr & 1u) != 0,
                  "RUP selects the next representable value and raises NX");
        }
    }

    // Masking, vstart, vma/vta and source overlap use an original register snapshot.
    configure_add(m, 2u, 1u, 1u, 1u); // e32,m2, agnostic policies
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0010, 0}; // lane 1 active, lane 2 masked
    for (unsigned lane = 0; lane < 8; ++lane) {
        put(m, vd, lane, 32, 0x40000000u); // 2.0, also vs1
        put(m, vs2, lane, 32, 0x3F800000u); // 1.0
    }
    check(!execute(m, vfadd_inst(1, vd, vd, vs2, false)),
          "masked vfadd.vv starts at vstart and permits a legal source overlap");
    check(get(m, vd, 0, 32) == 0x40000000u &&
              get(m, vd, 1, 32) == 0x40400000u &&
              get(m, vd, 2, 32) == 0xFFFFFFFFu,
          "vfadd preserves prestart, computes active lane, and applies vma");
    check(get(m, vd, 3, 32) == 0xFFFFFFFFu && m.regs().v.csr.vstart == 0,
          "vfadd applies vta and clears vstart");

    // vma/vta=0 leave masked and tail elements undisturbed; vd==vs2 is legal.
    configure_add(m, 2u, 0u, 0u, 0u);
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().v.reg[0] = {0b0001, 0};
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(m, vd, lane, 32, 0x40000000u);
        put(m, vs1, lane, 32, 0x40000000u);
    }
    check(!execute(m, vfadd_inst(1, vd, vs1, vd, false)),
          "vfadd permits exact vd/vs2 overlap with predication");
    check(get(m, vd, 0, 32) == 0x40800000u &&
              get(m, vd, 1, 32) == 0x40000000u &&
              get(m, vd, 2, 32) == 0x40000000u,
          "vfadd preserves masked and tail elements under undisturbed policies");

    // Signaling NaN raises NV only when its lane is active; quiet NaN remains NaN.
    configure_add(m, 2u);
    m.regs().v.csr.vl = 2;
    m.regs().f.fcsr = 0x02u; // Existing UF flag.
    put(m, vs2, 0, 32, 0x7F800001u); // sNaN
    put(m, vs1, 0, 32, 0x3F800000u);
    put(m, vs2, 1, 32, 0x7FC12345u); // qNaN
    put(m, vs1, 1, 32, 0x3F800000u);
    check(!execute(m, vfadd_inst(1, vd, vs1, vs2)), "vfadd handles NaN operands");
    check((get(m, vd, 0, 32) & 0x7F800000u) == 0x7F800000u &&
              (get(m, vd, 0, 32) & 0x007FFFFFu) != 0 &&
              (get(m, vd, 1, 32) & 0x7F800000u) == 0x7F800000u &&
              (get(m, vd, 1, 32) & 0x007FFFFFu) != 0,
          "vfadd returns NaN results for signaling and quiet NaN inputs");
    check((m.regs().f.fcsr & 0x1Fu) == 0x12u,
          "vfadd raises NV for sNaN and preserves prior UF");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 2;
    m.regs().v.reg[0] = {0b10, 0}; // sNaN lane is masked off
    put(m, vs2, 0, 32, 0x7F800001u);
    put(m, vs1, 0, 32, 0x3F800000u);
    put(m, vs2, 1, 32, 0x3F800000u);
    put(m, vs1, 1, 32, 0x3F800000u);
    check(!execute(m, vfadd_inst(1, vd, vs1, vs2, false)),
          "masked vfadd skips a signaling-NaN lane");
    check((m.regs().f.fcsr & 0x10u) == 0,
          "masked-off sNaN does not accrue NV");

    configure_add(m, 2u);
    m.regs().f.fcsr = 5u << 5; // Reserved dynamic frm.
    const auto bad_frm = execute(m, vfadd_inst(1, vd, vs1, vs2));
    check(bad_frm && std::holds_alternative<cvm2::illegal_instruction>(*bad_frm),
          "vfadd rejects reserved frm values");

    configure_add(m, 1u); // SEW=16 is unsupported by base V FP arithmetic.
    const auto bad_sew = execute(m, vfadd_inst(1, vd, vs1, vs2));
    check(bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew),
          "vfadd rejects SEW=16 without Zvfh arithmetic support");
    const auto bad_form = execute(m, (1u << 26) | vfadd_inst(1, vd, vs1, vs2));
    check(bad_form && std::holds_alternative<cvm2::illegal_instruction>(*bad_form),
          "vfadd rejects non-OPFVV/OPFVF funct3 encodings");

    vm_v_only no_f{0x4000};
    const auto no_f_trap = execute(no_f, vfadd_inst(1, vd, vs1, vs2));
    check(no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap),
          "vfadd is illegal when F is disabled");
    vm_without_v no_vector{0x4000};
    const auto no_v_trap = execute(no_vector, vfadd_inst(1, vd, vs1, vs2));
    check(no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "vfadd is illegal when V is disabled");
}


CVMT_CASE(vfsub_vv_vf_and_vfrsub_softfloat_semantics) {
    static_assert(sizeof(vm_v_only::regs_t) < sizeof(vm_vf::regs_t));
    check(sizeof(vm_v_only::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map),
          "vector floating subtraction dispatch requires both V and F");
    check(sizeof(vm_without_zvfhmin::cpu_t::inst_map) == sizeof(vm::cpu_t::inst_map),
          "single and double subtraction shares the numeric conversion decoder key");

    vm_vf m{0x4000};
    constexpr unsigned vd = 4, vs1 = 8, vs2 = 12, fs1 = 3;
    for (const unsigned sew_code : {2u, 3u}) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t three = sew == 32u ? 0x40400000u : 0x4008000000000000ull;
        const std::uint64_t one = sew == 32u ? 0x3F800000u : 0x3FF0000000000000ull;
        const std::uint64_t two = sew == 32u ? 0x40000000u : 0x4000000000000000ull;
        for (unsigned form = 0; form < 3; ++form) {
            configure_add(m, sew_code);
            m.regs().v.csr.vl = 1;
            put(m, vs2, 0, sew, three);
            put(m, vs1, 0, sew, one);
            m.regs().f.f[fs1] = sew == 32u ? (0xFFFFFFFF00000000ull | one) : one;
            const unsigned funct6 = form == 2 ? 3u : 2u;
            const unsigned funct3 = form == 0 ? 1u : 5u;
            const unsigned operand = form == 0 ? vs1 : fs1;
            check(!execute(m, vfsub_inst(funct6, funct3, vd, operand, vs2)),
                  "vfsub.vv, vfsub.vf and vfrsub.vf accept SEW=32/64");
            const std::uint64_t negative_two = sew == 32u ? 0xC0000000u : 0xC000000000000000ull;
            check(get(m, vd, 0, sew) == (form == 2 ? negative_two : two),
                  "vector subtraction uses vs2-vs1/scalar and reverse form uses scalar-vs2");
        }
    }

    // Rounding mode and accrued flags are supplied by SoftFloat.
    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = (2u << 5) | 0x08u; // RDN plus existing DZ.
    put(m, vs2, 0, 32, 0x3F800000u); // 1.0
    put(m, vs1, 0, 32, 0x33000000u); // 2^-25: halfway below 1.0
    check(!execute(m, vfsub_inst(2, 1, vd, vs1, vs2)),
          "vfsub honors dynamic frm");
    check(get(m, vd, 0, 32) == 0x3F7FFFFFu && (m.regs().f.fcsr & 0x1Fu) == 0x09u,
          "RDN rounds the halfway subtraction down and accrues NX without losing prior flags");

    // Snapshot both vector sources before writing vd, and preserve inactive lanes.
    configure_add(m, 2u, 1u, 1u, 1u); // e32,m2, agnostic policies
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0010, 0};
    for (unsigned lane = 0; lane < 8; ++lane) {
        put(m, vd, lane, 32, 0x40400000u); // also vs1 and vd
        put(m, vs2, lane, 32, 0x40800000u);
    }
    check(!execute(m, vfsub_inst(2, 1, vd, vd, vs2, false)),
          "vfsub.vv permits legal overlap and honors mask/vstart");
    check(get(m, vd, 0, 32) == 0x40400000u && get(m, vd, 1, 32) == 0x3F800000u &&
              get(m, vd, 2, 32) == 0xFFFFFFFFu && get(m, vd, 3, 32) == 0xFFFFFFFFu &&
              m.regs().v.csr.vstart == 0,
          "vfsub preserves prestart, computes from the source snapshot, and applies vma/vta");

    configure_add(m, 2u, 0u, 0u, 0u);
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().v.reg[0] = {0b01, 0};
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(m, vd, lane, 32, 0x40800000u);
        put(m, vs2, lane, 32, 0x40400000u);
    }
    m.regs().f.f[fs1] = 0xFFFFFFFF40400000ull;
    check(!execute(m, vfsub_inst(3, 5, vd, fs1, vs2, false)),
          "vfrsub.vf handles masked lanes and undisturbed policies");
    check(get(m, vd, 0, 32) == 0x00000000u && get(m, vd, 1, 32) == 0x40800000u &&
              get(m, vd, 2, 32) == 0x40800000u,
          "vfrsub computes scalar-vs2 and preserves masked and tail elements");

    // Signaling NaN flags are raised only for active lanes; quiet NaNs propagate.
    configure_add(m, 2u);
    m.regs().v.csr.vl = 2;
    m.regs().f.fcsr = 0x02u; // Existing UF flag.
    put(m, vs2, 0, 32, 0x7F800001u); // sNaN
    put(m, vs1, 0, 32, 0x3F800000u);
    put(m, vs2, 1, 32, 0x7FC12345u); // qNaN
    put(m, vs1, 1, 32, 0x3F800000u);
    check(!execute(m, vfsub_inst(2, 1, vd, vs1, vs2)), "vfsub propagates NaN inputs");
    check((get(m, vd, 0, 32) & 0x7F800000u) == 0x7F800000u &&
              (get(m, vd, 0, 32) & 0x007FFFFFu) != 0 &&
              (get(m, vd, 1, 32) & 0x7F800000u) == 0x7F800000u &&
              (get(m, vd, 1, 32) & 0x007FFFFFu) != 0 &&
              (m.regs().f.fcsr & 0x1Fu) == 0x12u,
          "vfsub propagates NaNs, raises NV for sNaN, and preserves prior fflags");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = 5u << 5; // Reserved dynamic frm.
    const auto bad_frm = execute(m, vfsub_inst(2, 1, vd, vs1, vs2));
    check(bad_frm && std::holds_alternative<cvm2::illegal_instruction>(*bad_frm),
          "vector subtraction rejects reserved frm values");

    configure_add(m, 1u); // SEW=16 is unsupported by base V FP arithmetic.
    const auto bad_sew = execute(m, vfsub_inst(2, 1, vd, vs1, vs2));
    check(bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew),
          "vector subtraction rejects SEW=16 without Zvfh arithmetic");
    configure_add(m, 2u);
    const auto masked_v0 = execute(m, vfsub_inst(2, 1, 0, vs1, vs2, false));
    check(masked_v0 && std::holds_alternative<cvm2::illegal_instruction>(*masked_v0),
          "vfsub rejects the reserved masked destination v0 encoding");
    const auto reserved_rounding = execute(m, vfsub_inst(0x3Bu, 1, vd, vs1, vs2));
    check(reserved_rounding && std::holds_alternative<cvm2::illegal_instruction>(*reserved_rounding),
          "reserved vector floating encoding does not alias vfsub");

    vm_v_only no_f{0x4000};
    const auto no_f_trap = execute(no_f, vfsub_inst(2, 1, vd, vs1, vs2));
    check(no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap),
          "vector subtraction is illegal when F is disabled");
    vm_without_v no_vector{0x4000};
    const auto no_v_trap = execute(no_vector, vfsub_inst(2, 1, vd, vs1, vs2));
    check(no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "vector subtraction is illegal when V is disabled");
}

CVMT_CASE(zvfhmin_vector_conversion_dispatch_and_compile_time_gating) {
    static_assert(sizeof(vm_without_zvfhmin::regs_t) == sizeof(vm::regs_t));
    check(sizeof(vm_without_zvfhmin::cpu_t::inst_map) == sizeof(vm::cpu_t::inst_map),
          "numeric conversion dispatch shares the vector FP decoder key");
    check(sizeof(vm_without_v::cpu_t::inst_map) < sizeof(vm::cpu_t::inst_map),
          "Zvfhmin handlers are absent when V is disabled");
    check(sizeof(vm_without_f::cpu_t::inst_map) < sizeof(vm::cpu_t::inst_map),
          "Zvfhmin handlers are absent when F is disabled");

    vm m{0x4000};
    m.regs().v.csr.vtype = 1u << 3;
    m.regs().v.csr.vl = 1;
    m.regs().v.reg[vs2] = {};
    put(m, vs2, 0, 16, 0x3C00);
    check(!execute(m, convert_inst(0x0C)), "vfwcvt.f.f.v dispatches and widens binary16");
    check(get(m, vd, 0, 32) == 0x3F800000u, "widen conversion returns binary32 1.0");

    vm_without_zvfhmin no_half{0x4000};
    const auto disabled = execute(no_half, convert_inst(0x0C));
    check(disabled && std::holds_alternative<cvm2::illegal_instruction>(*disabled),
          "vector half conversion is illegal without Zvfhmin");
    vm_zvfh_without_d half_without_d{0x4000};
    half_without_d.regs().v.csr.vtype = 1u << 3;
    half_without_d.regs().v.csr.vl = 1;
    put(half_without_d, vs2, 0, 16, 0x3C00);
    check(!execute(half_without_d, convert_inst(0x0C)) &&
              get(half_without_d, vd, 0, 32) == 0x3F800000u,
          "Zvfhmin half conversion remains available without D");
    vm_without_v no_vector{0x4000};
    const auto no_v = execute(no_vector, convert_inst(0x0C));
    check(no_v && std::holds_alternative<cvm2::illegal_instruction>(*no_v),
          "vector half conversion is illegal without V");
}

CVMT_CASE(zvfhmin_half_conversions_reject_sew64_without_side_effects) {
    vm m{code}; // V+F+D+Zvfhmin.
    constexpr unsigned sew64_vtype = 3u << 3;

    for (const unsigned selector : {0x0Cu, 0x14u}) {
        m.regs().v.csr.vtype = sew64_vtype;
        m.regs().v.csr.vl = 2;
        m.regs().v.csr.vstart = 0;
        m.regs().f.fcsr = 0x68u; // Existing DZ flag and RUP.
        m.regs().v.reg[vd] = {0x0123456789ABCDEFull, 0xFEDCBA9876543210ull};
        m.regs().v.reg[vs2] = {0x3FF0000000000000ull, 0x4000000000000000ull};
        const auto vector_before = m.regs().v.reg;
        const auto fcsr_before = m.regs().f.fcsr;
        const auto pc_before = m.regs().pc;

        const auto trap = execute(m, convert_inst(selector));
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              selector == 0x0Cu
                  ? "Zvfhmin vfwcvt.f.f.v encoding is illegal at SEW=64"
                  : "Zvfhmin vfncvt.f.f.w encoding is illegal at SEW=64");
        check(m.regs().v.reg == vector_before && m.regs().f.fcsr == fcsr_before &&
                  m.regs().pc == pc_before,
              "illegal SEW=64 half conversion preserves vector state, flags, and pc");
    }
}

CVMT_CASE(base_vector_float_width_conversions_require_d_and_handle_flags) {
    vm_vf m{0x4000};
    m.regs().v.csr.vtype = 2u << 3; // SEW=32, LMUL=1
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().f.fcsr = 0x08u; // Keep an existing DZ flag.
    put(m, vs2, 0, 32, 0x3FC00000u); // 1.5f
    put(m, vs2, 1, 32, 0x7F800001u); // signaling NaN
    check(!execute(m, convert_inst(0x0C)),
          "base vfwcvt.f.f.v widens binary32 to binary64 without Zvfhmin");
    check(get(m, vd, 0, 64) == 0x3FF8000000000000ull,
          "base widening conversion preserves exact 1.5");
    check((get(m, vd, 1, 64) & 0x7FF0000000000000ull) == 0x7FF0000000000000ull &&
              (get(m, vd, 1, 64) & 0x000FFFFFFFFFFFFFull) != 0,
          "base widening conversion preserves signaling NaN as a NaN");
    check((m.regs().f.fcsr & 0x1Fu) == 0x18u &&
              ((m.regs().f.fcsr >> 5) & 7u) == 0,
          "base widening raises NV, preserves old DZ, and leaves frm unchanged");

    m.regs().v.csr.vstart = 0;
    m.regs().f.fcsr = 0x08u;
    put(m, vs2, 0, 64, 0x3FF8000000000000ull); // 1.5
    put(m, vs2, 1, 64, 0x7FF0000000000001ull); // signaling NaN
    check(!execute(m, convert_inst(0x14)),
          "base vfncvt.f.f.w narrows binary64 to binary32 without Zvfhmin");
    check(get(m, vd, 0, 32) == 0x3FC00000u &&
              (get(m, vd, 1, 32) & 0x7F800000u) == 0x7F800000u &&
              (get(m, vd, 1, 32) & 0x007FFFFFu) != 0,
          "base narrowing conversion returns exact 1.5 and a NaN");
    check((m.regs().f.fcsr & 0x1Fu) == 0x18u &&
              ((m.regs().f.fcsr >> 5) & 7u) == 0,
          "base narrowing raises NV, preserves old DZ, and leaves frm unchanged");

    // Prestart and masked signaling NaNs must not be evaluated by either op.
    m.regs().v.csr.vstart = 1;
    m.regs().v.csr.vl = 3;
    m.regs().v.reg[0] = {0b0010u, 0}; // lane 1 active, lanes 0 and 2 inactive
    put(m, vs2, 0, 32, 0x7F800001u);
    put(m, vs2, 1, 32, 0x3F800000u);
    put(m, vs2, 2, 32, 0x7F800001u);
    m.regs().f.fcsr = 0;
    check(!execute(m, convert_inst(0x0C, vd, vs2, false)),
          "masked base widening starts at vstart");
    check((m.regs().f.fcsr & 0x1Fu) == 0,
          "prestart and masked signaling NaNs do not raise NV in base widening");

    m.regs().v.csr.vstart = 1;
    m.regs().v.csr.vl = 3;
    m.regs().v.reg[0] = {0b0010u, 0};
    put(m, vs2, 0, 64, 0x7FF0000000000001ull);
    put(m, vs2, 1, 64, 0x3FF0000000000000ull);
    put(m, vs2, 2, 64, 0x7FF0000000000001ull);
    m.regs().f.fcsr = 0;
    check(!execute(m, convert_inst(0x14, vd, vs2, false)),
          "masked base narrowing starts at vstart");
    check((m.regs().f.fcsr & 0x1Fu) == 0,
          "prestart and masked signaling NaNs do not raise NV in base narrowing");

    vm_vf_without_d no_d{0x4000};
    no_d.regs().v.csr.vtype = 2u << 3;
    no_d.regs().v.csr.vl = 1;
    auto trap = execute(no_d, convert_inst(0x0C));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "base widening conversions are illegal without D at SEW=32");
    trap = execute(no_d, convert_inst(0x14));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "base narrowing conversions are illegal without D at SEW=32");

    vm_without_zvfhmin no_half{0x4000};
    no_half.regs().v.csr.vtype = 1u << 3;
    no_half.regs().v.csr.vl = 1;
    trap = execute(no_half, convert_inst(0x0C));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "half widening remains illegal without Zvfhmin at SEW=16");
    trap = execute(no_half, convert_inst(0x14));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "half narrowing remains illegal without Zvfhmin at SEW=16");
}

CVMT_CASE(base_vfncvt_fp64_to_fp32_obeys_every_frm_mode) {
    vm_vf m{0x4000};
    constexpr std::array<std::uint32_t, 5> expected{{
        0x3F800000u, // RNE: ties to even
        0x3F800000u, // RTZ
        0x3F800000u, // RDN for a positive value
        0x3F800001u, // RUP
        0x3F800001u  // RMM: ties away from zero
    }};
    for (unsigned frm = 0; frm < expected.size(); ++frm) {
        m.regs().v.csr.vtype = 2u << 3; // SEW=32
        m.regs().v.csr.vl = 1;
        m.regs().v.csr.vstart = 0;
        m.regs().f.fcsr = frm << 5;
        put(m, vs2, 0, 64, 0x3FF0000010000000ull); // exact midpoint above 1.0f
        check(!execute(m, convert_inst(0x14)),
              "base vfncvt.f.f.w executes under each static rounding mode");
        check(get(m, vd, 0, 32) == expected[frm],
              "base vfncvt.f.f.w rounds the binary32 midpoint as requested by frm");
        check((m.regs().f.fcsr & 0x1Fu) == 1u &&
                  ((m.regs().f.fcsr >> 5) & 7u) == frm,
              "inexact base narrowing raises NX and preserves frm");
    }
}

CVMT_CASE(zvfhmin_vfwcvt_nan_subnormal_and_active_lane_flags) {
    vm m{0x4000};
    configure(m);
    m.regs().v.csr.vl = 4;
    put(m, vs2, 0, 16, 0x0001); // minimum positive half subnormal
    put(m, vs2, 1, 16, 0x7E55); // quiet NaN
    put(m, vs2, 2, 16, 0x7C01); // signaling NaN
    put(m, vs2, 3, 16, 0xFC00); // negative infinity
    check(!execute(m, convert_inst(0x0C)), "vfwcvt.f.f.v converts special half values");
    check(get(m, vd, 0, 32) == 0x33800000u,
          "minimum half subnormal widens exactly to binary32");
    check(get(m, vd, 1, 32) == 0x7FC00000u,
          "quiet half NaN widens to the canonical single NaN");
    check(get(m, vd, 2, 32) == 0x7FC00000u && (m.regs().f.fcsr & 0x10u) != 0,
          "signaling half NaN widens to canonical NaN and raises NV");

    configure(m);
    m.regs().v.csr.vl = 2;
    // v0 is only the mask; source data remains in a distinct vector register.
    m.regs().v.reg[0] = {0b01u, 0}; // lane 0 active, lane 1 masked off.
    put(m, vs2, 0, 16, 0x3C01);
    put(m, vs2, 1, 16, 0x7C01);
    check(!execute(m, convert_inst(0x0C, vd, vs2, false)),
          "masked widening conversion uses v0 as its mask");
    check((m.regs().f.fcsr & 0x10u) == 0,
          "masked signaling NaN does not contribute NV");
    check(get(m, vd, 0, 32) == 0x3F802000u,
          "active vector source lane is converted while the signaling NaN lane is masked");

    configure(m);
    m.regs().v.csr.vl = 2;
    m.regs().f.fcsr = 0;
    put(m, vs2, 0, 32, 0xFFC12345u); // negative qNaN with payload
    put(m, vs2, 1, 32, 0xFF812345u); // negative sNaN with payload
    check(!execute(m, convert_inst(0x14)), "vfncvt.f.f.w narrows NaN inputs");
    check(get(m, vd, 0, 16) == 0x7E00u && get(m, vd, 1, 16) == 0x7E00u,
          "quiet and signaling single NaNs narrow to canonical half NaN");
    check((m.regs().f.fcsr & 0x1Fu) == 0x10u,
          "only signaling NaN narrowing raises NV");
}

CVMT_CASE(zvfhmin_float_conversion_preserves_signed_zero_and_infinity) {
    vm m{0x4000};
    configure(m);
    m.regs().v.csr.vl = 4;
    put(m, vs2, 0, 16, 0x0000u); // +0
    put(m, vs2, 1, 16, 0x8000u); // -0
    put(m, vs2, 2, 16, 0x7C00u); // +infinity
    put(m, vs2, 3, 16, 0xFC00u); // -infinity
    check(!execute(m, convert_inst(0x0C)),
          "Zvfhmin widening converts signed zeros and infinities exactly");
    check(get(m, vd, 0, 32) == 0x00000000u &&
              get(m, vd, 1, 32) == 0x80000000u &&
              get(m, vd, 2, 32) == 0x7F800000u &&
              get(m, vd, 3, 32) == 0xFF800000u,
          "vfwcvt.f.f.v preserves zero signs and both infinity signs");
    check((m.regs().f.fcsr & 0x1Fu) == 0,
          "exact half-to-single widening adds no floating-point exception flags");

    configure(m);
    m.regs().v.csr.vl = 4;
    put(m, vs2, 0, 32, 0x00000000u); // +0
    put(m, vs2, 1, 32, 0x80000000u); // -0
    put(m, vs2, 2, 32, 0x7F800000u); // +infinity
    put(m, vs2, 3, 32, 0xFF800000u); // -infinity
    check(!execute(m, convert_inst(0x14)),
          "Zvfhmin narrowing converts signed zeros and infinities exactly");
    check(get(m, vd, 0, 16) == 0x0000u &&
              get(m, vd, 1, 16) == 0x8000u &&
              get(m, vd, 2, 16) == 0x7C00u &&
              get(m, vd, 3, 16) == 0xFC00u,
          "vfncvt.f.f.w preserves zero signs and both infinity signs");
    check((m.regs().f.fcsr & 0x1Fu) == 0,
          "exact single-to-half narrowing adds no floating-point exception flags");
}

CVMT_CASE(zvfhmin_vfncvt_rounding_and_flag_accumulation) {
    vm m{0x4000};
    constexpr std::array<std::uint16_t, 5> positive{{
        0x3C00u, // RNE: tie to even.
        0x3C00u, // RTZ.
        0x3C00u, // RDN for a positive value.
        0x3C01u, // RUP.
        0x3C01u  // RMM: tie away from zero.
    }};
    constexpr std::array<std::uint16_t, 5> negative{{
        0xBC00u, // RNE: tie to even.
        0xBC00u, // RTZ.
        0xBC01u, // RDN.
        0xBC00u, // RUP.
        0xBC01u  // RMM: tie away from zero.
    }};

    for (unsigned frm = 0; frm < positive.size(); ++frm) {
        configure(m);
        m.regs().v.csr.vl = 2;
        m.regs().f.fcsr = (frm << 5) | 0x08u; // Keep an existing DZ flag.
        put(m, vs2, 0, 32, 0x3F801000u); // Midpoint above +1.0h.
        put(m, vs2, 1, 32, 0xBF801000u); // Midpoint below -1.0h.
        check(!execute(m, convert_inst(0x14)),
              "vfncvt.f.f.w executes under every valid frm mode");
        check(get(m, vd, 0, 16) == positive[frm] &&
                  get(m, vd, 1, 16) == negative[frm],
              "Zvfhmin narrowing rounds positive and negative ties according to frm");
        check((m.regs().f.fcsr & 0x1Fu) == 0x09u &&
                  ((m.regs().f.fcsr >> 5) & 7u) == frm,
              "inexact half narrowing accrues NX, preserves prior flags, and leaves frm unchanged");
    }

    configure(m);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = 0x02u; // Keep an existing UF flag.
    put(m, vs2, 0, 32, 0x33800000u); // Exact minimum positive half subnormal.
    check(!execute(m, convert_inst(0x14)) && get(m, vd, 0, 16) == 0x0001u &&
              (m.regs().f.fcsr & 0x1Fu) == 0x02u,
          "exact half-subnormal narrowing preserves existing UF without adding flags");
    configure(m);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = 5u << 5;
    put(m, vs2, 0, 32, 0x3F801000u);
    const auto bad_frm = execute(m, convert_inst(0x14));
    check(bad_frm && std::holds_alternative<cvm2::illegal_instruction>(*bad_frm),
          "reserved frm is rejected for Zvfhmin narrowing");
}

CVMT_CASE(zvfhmin_narrowing_overflow_and_tiny_inexact_flags) {
    vm m{0x4000};
    constexpr std::array<std::uint16_t, 5> positive_overflow{{
        0x7C00u, // RNE -> +infinity.
        0x7BFFu, // RTZ -> max finite.
        0x7BFFu, // RDN -> max finite for a positive value.
        0x7C00u, // RUP -> +infinity.
        0x7C00u  // RMM -> +infinity at the overflow midpoint.
    }};
    constexpr std::array<std::uint16_t, 5> negative_overflow{{
        0xFC00u, // RNE -> -infinity.
        0xFBFFu, // RTZ -> negative max finite.
        0xFC00u, // RDN -> -infinity.
        0xFBFFu, // RUP -> negative max finite.
        0xFC00u  // RMM -> -infinity at the overflow midpoint.
    }};
    constexpr std::array<std::uint16_t, 5> positive_tiny{{
        0x0000u, // RNE: halfway between zero and min subnormal, tie to even.
        0x0000u, // RTZ.
        0x0000u, // RDN for a positive value.
        0x0001u, // RUP.
        0x0001u  // RMM: halfway rounds away from zero.
    }};
    constexpr std::array<std::uint16_t, 5> negative_tiny{{
        0x8000u, // RNE: halfway tie to even zero.
        0x8000u, // RTZ.
        0x8001u, // RDN.
        0x8000u, // RUP.
        0x8001u  // RMM: halfway rounds away from zero.
    }};

    for (unsigned frm = 0; frm < positive_overflow.size(); ++frm) {
        m.regs().v.csr.vtype = 1u << 3; // SEW=16; vfncvt narrows binary32 to binary16.
        m.regs().v.csr.vl = 2;
        m.regs().v.csr.vstart = 0;
        m.regs().f.fcsr = (frm << 5) | 0x08u; // Preserve an accrued DZ flag.
        put(m, vs2, 0, 32, 0x47800000u); // +65536, beyond the binary16 range.
        put(m, vs2, 1, 32, 0xC7800000u); // -65536.
        check(!execute(m, convert_inst(0x14)),
              "Zvfhmin narrowing executes at the binary16 overflow boundary for each frm");
        check(get(m, vd, 0, 16) == positive_overflow[frm] &&
                  get(m, vd, 1, 16) == negative_overflow[frm],
              std::format("overflow result frm={} got={:#06x}/{:#06x} expected={:#06x}/{:#06x}",
                          frm, get(m, vd, 0, 16), get(m, vd, 1, 16),
                          positive_overflow[frm], negative_overflow[frm]));
        check((m.regs().f.fcsr & 0x1Fu) == 0x0Du &&
                  ((m.regs().f.fcsr >> 5) & 7u) == frm,
              std::format("overflow flags frm={} got={:#x} expected_flags=0xd",
                          frm, m.regs().f.fcsr));

        m.regs().v.csr.vtype = 1u << 3; // SEW=16; source elements are binary32.
        m.regs().v.csr.vl = 2;
        m.regs().v.csr.vstart = 0;
        m.regs().f.fcsr = (frm << 5) | 0x08u;
        put(m, vs2, 0, 32, 0x33000000u); // +2^-25, halfway to min half subnormal.
        put(m, vs2, 1, 32, 0xB3000000u); // -2^-25.
        check(!execute(m, convert_inst(0x14)),
              "Zvfhmin narrowing executes at the binary16 subnormal midpoint for each frm");
        check(get(m, vd, 0, 16) == positive_tiny[frm] &&
                  get(m, vd, 1, 16) == negative_tiny[frm],
              "tiny inexact result follows directed and nearest rounding for both signs");
        check((m.regs().f.fcsr & 0x1Fu) == 0x0Bu &&
                  ((m.regs().f.fcsr >> 5) & 7u) == frm,
              "tiny inexact conversion raises UF|NX, preserves accrued DZ, and leaves frm unchanged");
    }
}
CVMT_CASE(zvfhmin_vector_mask_vstart_tail_and_encoding_validation) {
    vm m{0x4000};
    configure(m, 0, 1, 1); // vta=vma=1
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0101, 0};
    for (unsigned i = 0; i < 8; ++i) {
        put(m, vs2, i, 32, 0x3F800000u + (i << 12));
        put(m, vd, i, 16, 0xA000u + i);
    }
    check(!execute(m, convert_inst(0x14, vd, vs2, false)),
          "masked narrowing conversion starts at vstart");
    check(get(m, vd, 0, 16) == 0xA000u,
          "lane below vstart is preserved");
    check(get(m, vd, 1, 16) == 0xFFFFu,
          "masked active-range lane follows vma");
    check(get(m, vd, 2, 16) == 0x3C01u,
          "active lane at vstart is converted");
    check(get(m, vd, 3, 16) == 0xFFFFu,
          "masked final body lane follows vma");
    check(get(m, vd, 4, 16) == 0xFFFFu && m.regs().v.csr.vstart == 0,
          "tail follows vta and successful conversion clears vstart");

    configure(m);
    m.regs().v.csr.vl = 1;
    const auto bad_subop = execute(m, convert_inst(0x0D));
    check(bad_subop && std::holds_alternative<cvm2::illegal_instruction>(*bad_subop),
          "unsupported conversion sub-op is illegal");
    m.regs().v.csr.vtype = 2u << 3; // Base V supports the D-dependent SEW=32 form.
    m.regs().v.csr.vl = 1;
    put(m, vs2, 0, 32, 0x3F800000u);
    check(!execute(m, convert_inst(0x0C)) &&
              get(m, vd, 0, 64) == 0x3FF0000000000000ull,
          "base vfwcvt accepts SEW=32 and widens binary32 to binary64");

    configure(m, 0);
    const auto masked_v0 = execute(m, convert_inst(0x0C, 0, vs2, false));
    check(masked_v0 && std::holds_alternative<cvm2::illegal_instruction>(*masked_v0),
          "masked conversion rejects destination v0");
    const auto bad_overlap = execute(m, convert_inst(0x0C, 8, 8));
    check(bad_overlap && std::holds_alternative<cvm2::illegal_instruction>(*bad_overlap),
          "widen conversion rejects overlap outside the destination group's high part");

    configure(m);
    m.regs().v.csr.vl = 2;
    put(m, 9, 0, 16, 0x3C00);
    put(m, 9, 1, 16, 0x3C01);
    check(!execute(m, convert_inst(0x0C, 8, 9)),
          "widen conversion accepts source overlap in the high destination registers");
    check(get(m, 8, 0, 32) == 0x3F800000u &&
              get(m, 8, 1, 32) == 0x3F802000u,
          "legal widening overlap preserves both source elements");

    configure(m);
    m.regs().v.csr.vl = 2;
    put(m, 8, 0, 32, 0x3F801000u);
    put(m, 8, 1, 32, 0x3F802000u);
    check(!execute(m, convert_inst(0x14, 8, 8)),
          "narrow conversion permits destination/source groups with the same base");
    check(get(m, 8, 0, 16) == 0x3C00u && get(m, 8, 1, 16) == 0x3C01u,
          "narrowing overlap reads the original wide source lanes");

    configure(m);
    m.regs().v.csr.vl = 1;
    put(m, 8, 0, 32, 0x3F800000u);
    const auto bad_narrow_overlap = execute(m, convert_inst(0x14, 9, 8));
    check(bad_narrow_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*bad_narrow_overlap),
          "narrow conversion rejects overlap when destination and source bases differ");

    configure(m, 3); // SEW=16, LMUL=8 would make the 32-bit source EMUL=16.
    m.regs().v.csr.vl = 1;
    const auto bad_emul = execute(m, convert_inst(0x0C));
    check(bad_emul && std::holds_alternative<cvm2::illegal_instruction>(*bad_emul),
          "widen conversion rejects source/destination EMUL greater than eight");
}

constexpr std::uint32_t vfcmp_inst(unsigned funct6, unsigned vd, unsigned vs1,
                                  unsigned vs2, bool vm = true, unsigned funct3 = 1u) {
    return ((funct6 & 0x3Fu) << 26) | ((vs2 & 31u) << 20) |
           ((vs1 & 31u) << 15) | ((funct3 & 7u) << 12) |
           (static_cast<std::uint32_t>(vm) << 25) | ((vd & 31u) << 7) | 0x57u;
}

CVMT_CASE(vector_float_widening_conversion_rejects_fractional_emul_overlap) {
    vm m{0x4000};
    configure(m, 7u); // SEW=16, LMUL=mf2; widening destination EMUL=m1.
    const auto overlap = execute(m, convert_inst(0x0C, 8, 8)); // vfwcvt.f.f.v vd=v8, vs2=v8
    check(overlap && std::holds_alternative<cvm2::illegal_instruction>(*overlap),
          "widening FP conversion rejects same-register overlap when source EMUL is fractional");
}

CVMT_CASE(vector_float_narrowing_wide_source_emul_boundaries) {
    vm_vf m{code};
    configure_add(m, 2u, 2u); // e32,m4 -> wide source EMUL=8.
    const std::array<unsigned, 2> narrowing_ops{{0x14u, 16u}}; // vfncvt.f.f.w, vfncvt.xu.f.w
    for (const unsigned op : narrowing_ops) {
        const auto misaligned = execute(m, convert_inst(op, 8, 12));
        check(misaligned && std::holds_alternative<cvm2::illegal_instruction>(*misaligned),
              "floating narrowing rejects misaligned wide-source EMUL=8");
        check(!execute(m, convert_inst(op, 8, 16)),
              "floating narrowing accepts aligned wide-source EMUL=8");
    }

    configure_add(m, 2u, 3u); // e32,m8 would make wide-source EMUL=16.
    for (const unsigned op : narrowing_ops) {
        const auto oversized = execute(m, convert_inst(op, 8, 16));
        check(oversized && std::holds_alternative<cvm2::illegal_instruction>(*oversized),
              "floating narrowing rejects wide-source EMUL greater than eight");
    }
}

CVMT_CASE(vector_float_narrowing_overlap_forces_masked_and_tail_agnostic) {
    vm m{0x4000};
    configure(m, 0, 0, 0); // e16,m1; source is e32,m2. Neither vma nor vta is set.
    m.regs().v.csr.vl = 3;
    m.regs().v.reg[0] = {0b101, 0}; // lanes 0 and 2 active; lane 1 masked.
    put(m, 8, 0, 32, 0x3F800000u); // 1.0f -> 1.0h
    put(m, 8, 1, 32, 0x40000000u); // 2.0f, masked destination lane
    put(m, 8, 2, 32, 0x40400000u); // 3.0f -> 3.0h
    put(m, 8, 3, 32, 0x40800000u); // 4.0f, tail destination lane

    check(!execute(m, convert_inst(0x14, 8, 8, false)),
          "same-base floating narrowing executes with masked and tail lanes");
    check(get(m, 8, 0, 16) == 0x3C00u && get(m, 8, 2, 16) == 0x4200u,
          "narrowing overlap converts active lanes from the saved wide source");
    check(get(m, 8, 1, 16) == 0xFFFFu && get(m, 8, 3, 16) == 0xFFFFu,
          "narrowing overlap forces masked and tail destination lanes agnostic");
}
CVMT_CASE(vector_float_compare_vv_vf_semantics_and_masking) {
    check(sizeof(vm_v_only::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map),
          "vector floating comparisons require V and F");
    vm_vf m{0x4000};
    constexpr unsigned vd = 4, vs1 = 8, vs2 = 12;
    for (const unsigned sew_code : {2u, 3u}) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t one = sew == 32u ? 0x3F800000u : 0x3FF0000000000000ull;
        const std::uint64_t two = sew == 32u ? 0x40000000u : 0x4000000000000000ull;
        const std::uint64_t negzero = sew == 32u ? 0x80000000u : 0x8000000000000000ull;
        const std::uint64_t poszero = 0;
        configure_add(m, sew_code);
        m.regs().v.csr.vl = 3;
        put(m, vs2, 0, sew, one); put(m, vs1, 0, sew, one);
        put(m, vs2, 1, sew, negzero); put(m, vs1, 1, sew, poszero);
        put(m, vs2, 2, sew, one); put(m, vs1, 2, sew, two);
        check(!execute(m, vfcmp_inst(0x18, vd, vs1, vs2)), "vmfeq.vv executes at SEW=32/64");
        check((m.regs().v.reg[vd][0] & 7u) == 3u, "vmfeq treats signed zeros equal");
        check(!execute(m, vfcmp_inst(0x1C, vd, vs1, vs2)), "vmfne.vv executes");
        check((m.regs().v.reg[vd][0] & 7u) == 4u, "vmfne complements equality for ordered numbers");
        check(!execute(m, vfcmp_inst(0x1B, vd, vs1, vs2)), "vmflt.vv executes");
        check((m.regs().v.reg[vd][0] & 7u) == 4u, "vmflt compares vs2 < vs1");
        check(!execute(m, vfcmp_inst(0x19, vd, vs1, vs2)), "vmfle.vv executes");
        check((m.regs().v.reg[vd][0] & 7u) == 7u, "vmfle compares vs2 <= vs1");

        m.regs().f.f[3] = sew == 32u
            ? (0xFFFFFFFF00000000ull | one) : one;
        check(!execute(m, vfcmp_inst(0x18, vd, 3, vs2, true, 5u)),
              "vmfeq.vf reads a correctly boxed scalar at SEW=32/64");
        check((m.regs().v.reg[vd][0] & 7u) == 5u,
              "vmfeq.vf compares each vs2 element against the scalar");
        check(!execute(m, vfcmp_inst(0x1C, vd, 3, vs2, true, 5u)) &&
                  (m.regs().v.reg[vd][0] & 7u) == 2u,
              "vmfne.vf compares against the scalar");
        check(!execute(m, vfcmp_inst(0x1B, vd, 3, vs2, true, 5u)) &&
                  (m.regs().v.reg[vd][0] & 7u) == 2u,
              "vmflt.vf compares vs2 < scalar");
        check(!execute(m, vfcmp_inst(0x19, vd, 3, vs2, true, 5u)) &&
                  (m.regs().v.reg[vd][0] & 7u) == 7u,
              "vmfle.vf compares vs2 <= scalar");
        if (sew == 32u) {
            m.regs().f.f[3] = one; // Invalid NaN-boxing reads as canonical qNaN.
            m.regs().f.fcsr = 0;
            check(!execute(m, vfcmp_inst(0x1C, vd, 3, vs2, true, 5u)) &&
                      (m.regs().v.reg[vd][0] & 7u) == 7u &&
                      (m.regs().f.fcsr & 0x10u) == 0,
                  "vmfne.vf applies NaN-boxing and quiet-NaN semantics");
        }

        // qNaN: equality/inequality are quiet, ordered comparisons raise NV.
        const std::uint64_t qnan = sew == 32u ? 0x7FC12345u : 0x7FF8123456789ABCull;
        const std::uint64_t snan = sew == 32u ? 0x7F800001u : 0x7FF0000000000001ull;
        configure_add(m, sew_code);
        m.regs().v.csr.vl = 2;
        m.regs().f.fcsr = 0;
        put(m, vs2, 0, sew, qnan); put(m, vs1, 0, sew, one);
        put(m, vs2, 1, sew, snan); put(m, vs1, 1, sew, one);
        check(!execute(m, vfcmp_inst(0x18, vd, vs1, vs2)), "vmfeq handles qNaN and sNaN");
        check((m.regs().v.reg[vd][0] & 3u) == 0 && (m.regs().f.fcsr & 0x10u),
              "vmfeq raises NV for sNaN but not qNaN");
        configure_add(m, sew_code); m.regs().v.csr.vl = 1;
        put(m, vs2, 0, sew, qnan); put(m, vs1, 0, sew, one);
        check(!execute(m, vfcmp_inst(0x1C, vd, vs1, vs2)), "vmfne handles quiet NaN");
        check((m.regs().v.reg[vd][0] & 1u) && (m.regs().f.fcsr & 0x10u) == 0,
              "vmfne returns true for qNaN without NV");
        for (unsigned funct6 : {0x1Bu, 0x19u}) {
            configure_add(m, sew_code); m.regs().v.csr.vl = 1;
            put(m, vs2, 0, sew, qnan); put(m, vs1, 0, sew, one);
            check(!execute(m, vfcmp_inst(funct6, vd, vs1, vs2)), "ordered comparison accepts NaN");
            check((m.regs().v.reg[vd][0] & 1u) == 0 && (m.regs().f.fcsr & 0x10u),
                  "ordered comparison returns false and raises NV for qNaN");
        }
    }

    configure_add(m, 2u, 0, 1u, 1u);
    m.regs().v.csr.vl = 3; m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0101, 0}; // lane 1 masked, lane 2 active, lane 3 masked
    m.regs().v.reg[vd] = {0b0001, 0};
    put(m, vs2, 0, 32, 0x7F800001u); // prestart sNaN
    put(m, vs1, 0, 32, 0x3F800000u);
    put(m, vs2, 1, 32, 0x7F800001u); put(m, vs1, 1, 32, 0x3F800000u);
    put(m, vs2, 2, 32, 0x40000000u); put(m, vs1, 2, 32, 0x3F800000u);
    put(m, vs2, 3, 32, 0x7F800001u); put(m, vs1, 3, 32, 0x3F800000u);
    check(!execute(m, vfcmp_inst(0x18, vd, vs1, vs2, false)),
          "masked vmfeq honors vstart and vma/vta");
    check((m.regs().v.reg[vd][0] & 0x0Fu) == 0x0Bu &&
              (m.regs().f.fcsr & 0x10u) == 0 && m.regs().v.csr.vstart == 0,
          "comparison preserves prestart, agnostic lanes/tail, and suppresses masked sNaN flags");

    configure_add(m, 2u, 0u, 1u, 0u);
    m.regs().v.csr.vl = 2;
    m.regs().v.reg[0] = {0b01u, 0};
    put(m, vs2, 0, 32, 0x3F800000u); put(m, vs1, 0, 32, 0x3F800000u);
    put(m, vs2, 1, 32, 0x7F800001u); put(m, vs1, 1, 32, 0x3F800000u);
    check(!execute(m, vfcmp_inst(0x18, 0, vs1, vs2, false)) &&
              (m.regs().v.reg[0][0] & 0x0Fu) == 0x0Du &&
              (m.regs().f.fcsr & 0x10u) == 0,
          "vd=v0 uses the original mask, skips masked sNaN, and writes mask tail ones");

    configure_add(m, 2u, 1u); m.regs().v.csr.vl = 1;
    const auto bad_subop = execute(m, vfcmp_inst(0x1A, vd, vs1, vs2));
    const auto bad_sew = [&] { configure_add(m, 1u); return execute(m, vfcmp_inst(0x18, vd, vs1, vs2)); }();
    configure_add(m, 2u, 1u);
    const auto bad_overlap = execute(m, vfcmp_inst(0x18, 9, 8, 12));
    check(bad_subop && std::holds_alternative<cvm2::illegal_instruction>(*bad_subop), "reject bad comparison funct6");
    check(bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew), "reject comparison SEW=16");
    check(bad_overlap && std::holds_alternative<cvm2::illegal_instruction>(*bad_overlap), "reject mask destination inside wide source group");

    // A mask result has EEW=1, so it may overlap the lowest-numbered
    // register of a wider source group. Stage the mask result while reading
    // source lanes from both registers of the m2 group.
    configure_add(m, 2u, 1u); // e32,m2
    m.regs().v.csr.vl = 5;
    m.regs().v.reg[8] = {};
    m.regs().v.reg[9] = {};
    put(m, 8, 0, 32, 1); put(m, 12, 0, 32, 2);
    put(m, 8, 1, 32, 5); put(m, 12, 1, 32, 4);
    put(m, 8, 2, 32, 2); put(m, 12, 2, 32, 3);
    put(m, 8, 3, 32, 7); put(m, 12, 3, 32, 6);
    put(m, 8, 4, 32, 3); put(m, 12, 4, 32, 4);
    const auto legal_low_overlap = execute(m, vfcmp_inst(0x1B, 8, 12, 8));
    check(!legal_low_overlap && (m.regs().v.reg[8][0] & 0x1Fu) == 0x15u,
          "floating compare permits mask destination overlap at the low end of an m2 source and reads every lane before writeback");
    vm_v_only no_f{0x4000}; vm_without_v no_vector{0x4000};
    const auto no_f_trap = execute(no_f, vfcmp_inst(0x18, vd, vs1, vs2));
    const auto no_v_trap = execute(no_vector, vfcmp_inst(0x18, vd, vs1, vs2));
    check(no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
              no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "floating comparisons are gated by F and V");
}
CVMT_CASE(vector_float_compare_nan_exception_matrix_vv_vf_sd) {
    struct compare_case {
        unsigned funct6;
        bool ordered;
        bool result_for_nan;
    };
    constexpr std::array operations{
        compare_case{0x18u, false, false},
        compare_case{0x1Cu, false, true},
        compare_case{0x1Bu, true,  false},
        compare_case{0x19u, true,  false},
    };

    vm_vf m{0x4000};
    constexpr unsigned d = 4, lhs = 12, rhs = 16, scalar = 3;
    for (const unsigned sew : {32u, 64u}) {
        const unsigned sew_code = sew == 32u ? 2u : 3u;
        const std::uint64_t one = sew == 32u ? 0x3F800000u : 0x3FF0000000000000ull;
        const std::uint64_t qnan = sew == 32u ? 0x7FC12345u : 0x7FF8123456789ABCull;
        const std::uint64_t snan = sew == 32u ? 0x7F800001u : 0x7FF0000000000001ull;
        const std::uint64_t boxed_one = sew == 32u ? (0xFFFFFFFF00000000ull | one) : one;
        const std::uint64_t boxed_qnan = sew == 32u ? (0xFFFFFFFF00000000ull | qnan) : qnan;
        const std::uint64_t boxed_snan = sew == 32u ? (0xFFFFFFFF00000000ull | snan) : snan;

        for (const auto& op : operations) {
            for (const bool scalar_form : {false, true}) {
                for (const bool nan_is_signaling : {false, true}) {
                    for (const bool nan_on_rhs : {false, true}) {
                        configure_add(m, sew_code);
                        m.regs().v.csr.vl = 1;
                        const std::uint64_t nan = nan_is_signaling ? snan : qnan;
                        put(m, lhs, 0, sew, nan_on_rhs ? one : nan);
                        put(m, rhs, 0, sew, nan_on_rhs ? nan : one);
                        const unsigned funct3 = scalar_form ? 5u : 1u;
                        if (scalar_form) {
                            m.regs().f.f[scalar] = nan_on_rhs
                                ? (nan_is_signaling ? boxed_snan : boxed_qnan)
                                : boxed_one;
                        }

                        // Preserve accrued DZ and dynamic RUP while checking NV independently.
                        m.regs().f.fcsr = (3u << 5) | 0x08u;
                        const auto trap = execute(m, vfcmp_inst(
                            op.funct6, d, scalar_form ? scalar : rhs, lhs, true, funct3));
                        const bool expected_nv = nan_is_signaling || op.ordered;
                        check(!trap, "floating compare NaN matrix executes");
                        check((m.regs().v.reg[d][0] & 1u) == op.result_for_nan,
                              "floating compare returns the specified Boolean for NaN");
                        check((m.regs().f.fcsr & 0x1Fu) == (0x08u | (expected_nv ? 0x10u : 0u)) &&
                                  ((m.regs().f.fcsr >> 5) & 7u) == 3u,
                              "floating compare NaN exception matrix accrues NV and preserves DZ/frm");
                    }
                }
            }
        }
    }
}

CVMT_CASE(vfmin_vfmax_semantics_masking_and_gating) {
    check(sizeof(vm_v_only::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map),
          "vector min/max dispatch requires both V and F");
    vm_vf m{0x4000};
    constexpr unsigned vd = 4, vs2 = 12, vs1 = 20;
    for (unsigned sew : {32u, 64u}) {
        const unsigned sew_code = sew == 32u ? 2u : 3u;
        const std::uint64_t one = sew == 32u ? 0x3F800000u : 0x3FF0000000000000ull;
        const std::uint64_t pzero = 0;
        const std::uint64_t nzero = sew == 32u ? 0x80000000u : 0x8000000000000000ull;
        const std::uint64_t qnan = sew == 32u ? 0x7FC12345u : 0x7FF8123456789ABCull;
        const std::uint64_t snan = sew == 32u ? 0x7F800001u : 0x7FF0000000000001ull;
        const std::uint64_t cnan = sew == 32u ? 0x7FC00000u : 0x7FF8000000000000ull;
        for (unsigned funct6 : {4u, 6u}) {
            const bool is_max = funct6 == 6u;
            configure_add(m, sew_code); m.regs().v.csr.vl = 5;
            put(m, vs2, 0, sew, nzero); put(m, vs1, 0, sew, pzero);
            put(m, vs2, 1, sew, qnan); put(m, vs1, 1, sew, one);
            put(m, vs2, 2, sew, snan); put(m, vs1, 2, sew, one);
            put(m, vs2, 3, sew, qnan); put(m, vs1, 3, sew, snan);
            put(m, vs2, 4, sew, one); put(m, vs1, 4, sew, qnan);
            check(!execute(m, vfminmax_inst(funct6, 1, vd, vs1, vs2)), "vv min/max executes");
            check(get(m, vd, 0, sew) == (is_max ? pzero : nzero), "vv min/max selects signed zero");
            check(get(m, vd, 1, sew) == one && get(m, vd, 2, sew) == one &&
                      get(m, vd, 3, sew) == cnan && get(m, vd, 4, sew) == one,
                  "vv min/max selects numbers over NaNs and canonicalizes two NaNs");
            check((m.regs().f.fcsr & 0x10u) != 0, "vv min/max raises NV for signaling NaN");
            configure_add(m, sew_code); m.regs().v.csr.vl = 1;
            put(m, vs2, 0, sew, snan); put(m, vs1, 0, sew, one);
            check(!execute(m, vfminmax_inst(funct6, 1, vd, vs1, vs2)) &&
                      get(m, vd, 0, sew) == one && (m.regs().f.fcsr & 0x10u),
                  "vv min/max raises NV for sNaN-only input");

            configure_add(m, sew_code); m.regs().v.csr.vl = 4;
            m.regs().f.f[3] = sew == 32u ? (0xFFFFFFFF00000000ull | one) : one;
            put(m, vs2, 0, sew, nzero); put(m, vs2, 1, sew, qnan);
            put(m, vs2, 2, sew, snan); put(m, vs2, 3, sew, one);
            check(!execute(m, vfminmax_inst(funct6, 5, vd, 3, vs2)), "vf min/max executes");
            check(get(m, vd, 0, sew) == (is_max ? one : nzero) &&
                      get(m, vd, 1, sew) == one && get(m, vd, 2, sew) == one &&
                      get(m, vd, 3, sew) == one && (m.regs().f.fcsr & 0x10u),
                  "vf min/max handles zeros, NaNs, and scalar operand");
            configure_add(m, sew_code); m.regs().v.csr.vl = 1;
            m.regs().f.f[3] = sew == 32u ? (0xFFFFFFFF00000000ull | one) : one;
            put(m, vs2, 0, sew, snan);
            check(!execute(m, vfminmax_inst(funct6, 5, vd, 3, vs2)) &&
                      get(m, vd, 0, sew) == one && (m.regs().f.fcsr & 0x10u),
                  "vf min/max raises NV for sNaN-only input");
        }
    }

    configure_add(m, 2u, 0, 1u, 1u); m.regs().v.csr.vl = 4; m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0101, 0};
    m.regs().v.reg[vd] = {0xA5u, 0};
    put(m, vs2, 0, 32, 0x7F800001u); put(m, vs1, 0, 32, 0x3F800000u);
    put(m, vs2, 1, 32, 0x7F800001u); put(m, vs1, 1, 32, 0x3F800000u);
    put(m, vs2, 2, 32, 0x40000000u); put(m, vs1, 2, 32, 0x3F800000u);
    put(m, vs2, 3, 32, 0x7F800001u); put(m, vs1, 3, 32, 0x3F800000u);
    check(!execute(m, vfminmax_inst(4, 1, vd, vs1, vs2, false)), "masked min honors vstart");
    check((m.regs().f.fcsr & 0x10u) == 0 && m.regs().v.csr.vstart == 0 &&
              get(m, vd, 0, 32) == 0xA5u && get(m, vd, 1, 32) == 0xFFFFFFFFu &&
              get(m, vd, 2, 32) == 0x3F800000u && get(m, vd, 3, 32) == 0xFFFFFFFFu,
          "masked and prestart sNaNs do not raise NV; vma/vta apply");

    configure_add(m, 2u); m.regs().v.csr.vl = 1;
    bool rejected_invalid_encoding = false;
    for (unsigned funct6 = 0; funct6 < 64 && !rejected_invalid_encoding; ++funct6) {
        configure_add(m, 2u); m.regs().v.csr.vl = 0;
        const auto trap = execute(m, vfminmax_inst(funct6, 1, vd, vs1, vs2));
        rejected_invalid_encoding = trap &&
            std::holds_alternative<cvm2::illegal_instruction>(*trap);
    }
    configure_add(m, 1u);
    const auto bad_sew = execute(m, vfminmax_inst(4, 1, vd, vs1, vs2));
    check(rejected_invalid_encoding, "unallocated funct6 encoding is illegal");
    check(bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew),
          "min/max rejects SEW=16");
    vm_v_only no_f{0x4000}; vm_without_v no_vector{0x4000};
    const auto no_f_trap = execute(no_f, vfminmax_inst(4, 1, vd, vs1, vs2));
    const auto no_v_trap = execute(no_vector, vfminmax_inst(4, 1, vd, vs1, vs2));
    check(no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
              no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "vector min/max is statically gated by V and F");
}

CVMT_CASE(vector_float_vfminmax_scalar_snan_flags_and_sew) {
    vm_vf m{0x4000};
    constexpr unsigned vd = 8, fs1 = 3, vs2 = 12;
    for (const auto [sew_code, sew, number, snan] : {
             std::array<std::uint64_t, 4>{2, 32, 0x40000000u, 0x7F800001u},
             std::array<std::uint64_t, 4>{3, 64, 0x4000000000000000ull,
                                          0x7FF0000000000001ull}}) {
        for (const unsigned funct6 : {4u, 6u}) {
            configure_add(m, static_cast<unsigned>(sew_code));
            m.regs().v.csr.vl = 1;
            m.regs().f.f[fs1] = sew == 32u
                ? (0xFFFF'FFFF'0000'0000ull | snan) : snan;
            m.regs().f.fcsr = (3u << 5) | 0x08u; // RUP plus sticky DZ.
            put(m, vs2, 0, static_cast<unsigned>(sew), number);

            check(!execute(m, vfminmax_inst(funct6, 5, vd, fs1, vs2)),
                  "vfmin/vfmax.vf accepts signaling-NaN scalar at SEW=32/64");
            check(get(m, vd, 0, static_cast<unsigned>(sew)) == number &&
                      (m.regs().f.fcsr & 0x1Fu) == 0x18u &&
                      ((m.regs().f.fcsr >> 5) & 7u) == 3u,
                  "minimumNumber/maximumNumber selects numeric operand, raises NV, and preserves flags/frm");
        }
    }
}

CVMT_CASE(rv_vfcvt_single_width_rounding_saturation_and_flags) {
    vm_vf m{0x4000};
    constexpr unsigned d = 8, s = 16;
    for (unsigned sew : {32u, 64u}) {
        const unsigned sew_code = sew == 32u ? 2u : 3u;
        const std::uint64_t one_half = sew == 32u ? 0x3FC00000u : 0x3FF8000000000000ull;
        const std::uint64_t neg_one_half = sew == 32u ? 0xBFC00000u : 0xBFF8000000000000ull;
        const std::uint64_t qnan = sew == 32u ? 0x7FC12345u : 0x7FF8123456789ABCull;
        const std::uint64_t snan = sew == 32u ? 0x7F800001u : 0x7FF0000000000001ull;
        const std::uint64_t pinf = sew == 32u ? 0x7F800000u : 0x7FF0000000000000ull;
        const std::uint64_t ninf = sew == 32u ? 0xFF800000u : 0xFFF0000000000000ull;
        const std::uint64_t imax = sew == 32u ? 0x7FFFFFFFu : 0x7FFFFFFFFFFFFFFFull;
        const std::uint64_t imin = sew == 32u ? 0x80000000u : 0x8000000000000000ull;
        const std::uint64_t umax = sew == 32u ? 0xFFFFFFFFu : 0xFFFFFFFFFFFFFFFFull;
        configure_add(m, sew_code);
        m.regs().v.csr.vl = sew == 32u ? 6 : 2;
        m.regs().f.fcsr = 0;
        put(m, s, 0, sew, one_half);
        put(m, s, 1, sew, neg_one_half);
        if (sew == 32u) {
            put(m, s, 2, sew, pinf); put(m, s, 3, sew, ninf);
            put(m, s, 4, sew, qnan); put(m, s, 5, sew, snan);
        }
        check(!execute(m, convert_inst(1, d, s)), "vfcvt.x.f.v executes at SEW 32/64");
        check(get(m, d, 0, sew) == 2 && get(m, d, 1, sew) == (sew == 32u ? 0xFFFFFFFEu : 0xFFFFFFFFFFFFFFFEull),
              "RNE signed conversion rounds and saturates negative values");
        check((m.regs().f.fcsr & 0x1Fu) == (sew == 32u ? 0x11u : 0x01u),
              "valid fractional lane raises NX and invalid lane raises NV");
        if (sew == 32u) {
            check(get(m, d, 2, sew) == imax && get(m, d, 3, sew) == imin &&
                      get(m, d, 4, sew) == imax && get(m, d, 5, sew) == imax,
                  "infinities and both NaN classes saturate signed results");
        }

        configure_add(m, sew_code); m.regs().v.csr.vl = 1;
        m.regs().f.fcsr = (2u << 5); // RDN
        put(m, s, 0, sew, one_half);
        check(!execute(m, convert_inst(0, d, s)) && get(m, d, 0, sew) == 1 &&
                  (m.regs().f.fcsr & 1u),
              "unsigned conversion uses dynamic RDN and accrues NX");
        configure_add(m, sew_code); m.regs().v.csr.vl = 1;
        m.regs().f.fcsr = (3u << 5); // RUP, ignored by RTZ
        put(m, s, 0, sew, one_half);
        check(!execute(m, convert_inst(6, d, s)) && get(m, d, 0, sew) == 1 &&
                  ((m.regs().f.fcsr >> 5) & 7u) == 3u && (m.regs().f.fcsr & 1u),
              "RTZ form ignores frm, leaves frm intact, and raises NX");

        configure_add(m, sew_code); m.regs().v.csr.vl = 1;
        m.regs().f.fcsr = (3u << 5);
        put(m, s, 0, sew, one_half);
        check(!execute(m, convert_inst(7, d, s)) && get(m, d, 0, sew) == 1 &&
                  (m.regs().f.fcsr & 1u),
              "signed RTZ conversion truncates toward zero");
        configure_add(m, sew_code); m.regs().v.csr.vl = sew == 32u ? 1 : 2;
        const std::uint64_t int_inexact = sew == 32u ? 16777217u : 0x0020000000000001ull;
        put(m, s, 0, sew, int_inexact);
        put(m, s, 1, sew, umax);
        check(!execute(m, convert_inst(2, d, s)), "vfcvt.f.xu.v executes at SEW 32/64");
        check((get(m, d, 0, sew) & (sew == 32u ? 0xFFFFFFFFull : umax)) != int_inexact &&
                  (m.regs().f.fcsr & 1u),
              "unsigned integer-to-float rounds inexact wide integers and raises NX");

        configure_add(m, sew_code); m.regs().v.csr.vl = 1;
        m.regs().f.fcsr = (3u << 5);
        put(m, s, 0, sew, int_inexact);
        check(!execute(m, convert_inst(2, d, s)) && (m.regs().f.fcsr & 1u),
              "integer-to-float honors dynamic RUP and flags inexactness");
        configure_add(m, sew_code); m.regs().v.csr.vl = 1;
        const std::uint64_t signed_inexact = (std::uint64_t{1} << (sew - 1u)) | 1u;
        put(m, s, 0, sew, signed_inexact);
        check(!execute(m, convert_inst(3, d, s)) &&
                  get(m, d, 0, sew) == (sew == 32u ? 0xCF000000u : 0xC3E0000000000000ull) &&
                  (m.regs().f.fcsr & 1u),
              "signed integer-to-float preserves sign and accrues NX");
    }

    configure_add(m, 2u); m.regs().v.csr.vl = 3; m.regs().v.csr.vstart = 1;
    m.regs().v.csr.vtype |= (1u << 6) | (1u << 7);
    m.regs().v.csr.vxrm = 3; m.regs().v.csr.vxsat = 1;
    m.regs().v.reg[0] = {0b1010u, 0};
    m.regs().v.reg[d] = {0xA5A5A5A5A5A5A5A5ull, 0};
    m.regs().f.fcsr = 0x08u;
    put(m, s, 0, 32, 0x7F800001u); // prestart sNaN
    put(m, s, 1, 32, 0x3FC00000u); // active 1.5
    put(m, s, 2, 32, 0x7F800001u); // masked sNaN
    put(m, s, 3, 32, 0x7F800000u); // active +infinity
    check(!execute(m, convert_inst(0, d, s, false)),
          "masked conversion honors vstart and agnostic policies");
    check(get(m, d, 0, 32) == 0xA5A5A5A5u, std::format("prestart {:08x}", get(m, d, 0, 32)));
    check(get(m, d, 1, 32) == 2, std::format("active {:08x}", get(m, d, 1, 32)));
    check(get(m, d, 2, 32) == 0xFFFFFFFFu, std::format("mask {:08x}", get(m, d, 2, 32)));
    check(get(m, d, 3, 32) == 0xFFFFFFFFu, std::format("tail {:08x}", get(m, d, 3, 32)));
    check((m.regs().f.fcsr & 0x1Fu) == 0x09u && m.regs().v.csr.vxrm == 3 &&
              m.regs().v.csr.vxsat == 1 && m.regs().v.csr.vstart == 0,
          "only active conversions accrue flags; vxrm/vxsat are untouched");

    configure_add(m, 2u); m.regs().v.csr.vl = 2;
    put(m, d, 0, 32, 0x3FC00000u); put(m, d, 1, 32, 0x40200000u);
    check(!execute(m, convert_inst(6, d, d)) && get(m, d, 0, 32) == 1 &&
              get(m, d, 1, 32) == 2,
          "same-register conversion overlap reads the original source lanes");

    configure_add(m, 2u); m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = 5u << 5;
    put(m, s, 0, 32, 0x3F800000u);
    const auto bad_frm = execute(m, convert_inst(0, d, s));
    check(bad_frm && std::holds_alternative<cvm2::illegal_instruction>(*bad_frm),
          "normal conversion rejects reserved dynamic frm");
    m.regs().f.fcsr = 5u << 5;
    check(!execute(m, convert_inst(7, d, s)),
          "fixed-RTZ conversion ignores reserved dynamic frm");

    vm_v_only no_f{0x4000};
    const auto no_f_trap = execute(no_f, convert_inst(0, d, s));
    vm_without_v no_vector{0x4000};
    const auto no_v_trap = execute(no_vector, convert_inst(0, d, s));
    vm_vf_without_d no_d{0x4000};
    const auto no_d_trap = execute(no_d, convert_inst(0, d, s));
    vm_zvfh_without_d zvfh_only{0x4000};
    const auto no_d_with_zvfh = execute(zvfh_only, convert_inst(0, d, s));
    check(no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
              no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap) &&
              no_d_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_d_trap) &&
              no_d_with_zvfh && std::holds_alternative<cvm2::illegal_instruction>(*no_d_with_zvfh),
          "numeric conversion requires V+F+D even when Zvfhmin has a dispatcher");
}

constexpr std::uint32_t vfslide1_inst(unsigned funct6, unsigned funct3, unsigned d,
                                        unsigned fs1, unsigned s, bool vm = true) {
    return ((funct6 & 0x3Fu) << 26) | ((s & 31u) << 20) | ((fs1 & 31u) << 15) |
           ((funct3 & 7u) << 12) | (static_cast<std::uint32_t>(vm) << 25) |
           ((d & 31u) << 7) | 0x57u;
}

CVMT_CASE(vector_float_slide1_vf_bit_moves_and_sew) {
    vm_vf m{0x4000};
    constexpr unsigned d = 8, s = 16, fs1 = 3;
    for (unsigned sew_code : {2u, 3u}) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t scalar = sew == 32u ? 0x7FC12345u : 0x7FF8123456789ABCull;
        const std::uint64_t a = sew == 32u ? 0x80000000u : 0x8000000000000000ull;
        const std::uint64_t b = sew == 32u ? 0x7F800001u : 0x7FF0000000000001ull;
        const std::uint64_t c = sew == 32u ? 0x01234567u : 0x0123456789ABCDEFull;
        configure_add(m, sew_code); m.regs().v.csr.vl = 4;
        m.regs().f.f[fs1] = sew == 32u ? (0xFFFFFFFF00000000ull | scalar) : scalar;
        put(m, s, 0, sew, a); put(m, s, 1, sew, b); put(m, s, 2, sew, c);
        check(!execute(m, vfslide1_inst(0x0E, 5, d, fs1, s)), "vfslide1up.vf executes");
        check(get(m, d, 0, sew) == scalar && get(m, d, 1, sew) == a &&
                  get(m, d, 2, sew) == b && get(m, d, 3, sew) == c,
              "vfslide1up moves raw bits and inserts the scalar at lane zero");

        configure_add(m, sew_code); m.regs().v.csr.vl = 4;
        m.regs().f.f[fs1] = sew == 32u ? (0xFFFFFFFF00000000ull | scalar) : scalar;
        put(m, s, 0, sew, a); put(m, s, 1, sew, b); put(m, s, 2, sew, c);
        check(!execute(m, vfslide1_inst(0x0F, 5, d, fs1, s)), "vfslide1down.vf executes");
        check(get(m, d, 0, sew) == b && get(m, d, 1, sew) == c &&
                  get(m, d, 2, sew) == 0 && get(m, d, 3, sew) == scalar,
              "vfslide1down moves raw bits and inserts the scalar at vl minus one");
    }
}

CVMT_CASE(vector_float_zvkt_slide1_vf_data_operands_all_widths) {
    vm_vf_zvkt m{0x4000};
    constexpr unsigned d = 8, s = 16, fs1 = 3;
    for (unsigned sew_code : {2u, 3u}) {
        const unsigned sew = 8u << sew_code;
        const unsigned vlmax = 128u / sew;
        const std::uint64_t mask = sew == 32u ? 0xFFFFFFFFull : ~std::uint64_t{0};
        const std::uint64_t sign = std::uint64_t{1} << (sew - 1u);
        const std::array<std::uint64_t, 4> values{{0, sign, mask,
                                                   0x123456789ABCDEF0ull & mask}};
        const unsigned vl = vlmax < 4 ? vlmax : 4;
        for (const std::uint64_t scalar : values) {
            m.regs().v.csr.vtype = sew_code << 3;
            m.regs().v.csr.vl = vl;
            m.regs().v.csr.vstart = 0;
            m.regs().f.fcsr = 0;
            m.regs().pc = code;
            m.regs().f.f[fs1] = sew == 32u
                ? 0xFFFFFFFF00000000ull | scalar : scalar;
            for (unsigned lane = 0; lane < vl; ++lane)
                put(m, s, lane, sew, values[(lane + 1u) % values.size()]);

            check(!execute(m, vfslide1_inst(0x0E, 5, d, fs1, s)),
                  "Zvkt vfslide1up.vf executes at each supported SEW");
            check(get(m, d, 0, sew) == scalar,
                  "Zvkt vfslide1up.vf inserts the unmodified scalar data bits");
            for (unsigned lane = 1; lane < vl; ++lane)
                check(get(m, d, lane, sew) == values[lane % values.size()],
                      "Zvkt vfslide1up.vf copies vector data bits independently of scalar bits");

            m.regs().v.csr.vtype = sew_code << 3;
            m.regs().v.csr.vl = vl;
            m.regs().v.csr.vstart = 0;
            m.regs().pc = code;
            m.regs().f.f[fs1] = sew == 32u
                ? 0xFFFFFFFF00000000ull | scalar : scalar;
            for (unsigned lane = 0; lane < vl; ++lane)
                put(m, s, lane, sew, values[(lane + 1u) % values.size()]);
            check(!execute(m, vfslide1_inst(0x0F, 5, d, fs1, s)),
                  "Zvkt vfslide1down.vf executes at each supported SEW");
            for (unsigned lane = 0; lane + 1 < vl; ++lane)
                check(get(m, d, lane, sew) == values[(lane + 2u) % values.size()],
                      "Zvkt vfslide1down.vf copies vector data bits independently of scalar bits");
            check(get(m, d, vl - 1, sew) == scalar,
                  "Zvkt vfslide1down.vf inserts the unmodified scalar data bits");
            check(m.regs().f.fcsr == 0,
                  "Zvkt vfslide1 bit moves do not perform floating-point arithmetic");
        }
    }
}

CVMT_CASE(vector_float_slide1_vf_mask_vstart_overlap_and_legality) {
    vm_vf m{0x4000};
    constexpr unsigned d = 8, s = 16, fs1 = 2;
    configure_add(m, 2u, 0, 1u, 1u); m.regs().v.csr.vl = 3; m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0][0] = 0b1011u;
    m.regs().f.f[fs1] = 0xFFFFFFFF3F800000ull;
    for (unsigned i=0; i<4; ++i) { put(m, d, i, 32, 0xA5A5A5A5u); put(m, s, i, 32, 0x3F800000u+i); }
    check(!execute(m, vfslide1_inst(0x0E, 5, d, fs1, s, false)), "masked vfslide1up honors vstart");
    check(get(m,d,0,32)==0xA5A5A5A5u && get(m,d,1,32)==0x3F800000u &&
              get(m,d,2,32)==0xFFFFFFFFu && get(m,d,3,32)==0xFFFFFFFFu &&
              m.regs().v.csr.vstart==0,
          "slide-up preserves prestart, applies vma/vta, and clears vstart");

    configure_add(m, 2u); m.regs().v.csr.vl = 4;
    m.regs().f.f[fs1] = 0xFFFFFFFF41200000ull;
    for(unsigned i=0;i<4;++i) put(m, 8, i, 32, 0x3F800000u+i);
    check(!execute(m, vfslide1_inst(0x0F, 5, 8, fs1, 8)), "slide-down permits overlapping groups");
    check(get(m,8,0,32)==0x3F800001u && get(m,8,1,32)==0x3F800002u &&
              get(m,8,2,32)==0x3F800003u && get(m,8,3,32)==0x41200000u,
          "overlapping slide-down reads each higher source lane before overwrite");

    configure_add(m, 2u); m.regs().v.csr.vl = 2;
    const auto up_overlap = execute(m, vfslide1_inst(0x0E, 5, 8, fs1, 8));
    m.regs().v.csr.vtype = 1u << 3;
    const auto bad_sew = execute(m, vfslide1_inst(0x0F, 5, 8, fs1, 16));
    const auto bad_form = execute(m, vfslide1_inst(0x0F, 1, 8, fs1, 16));
    const auto masked_v0 = execute(m, vfslide1_inst(0x0F, 5, 0, fs1, 16, false));
    vm_vf_without_d no_d{0x4000};
    const auto no_d_trap = execute(no_d, vfslide1_inst(0x0F, 5, 8, fs1, 16));
    vm_v_only no_f{0x4000};
    const auto no_f_trap = execute(no_f, vfslide1_inst(0x0F, 5, 8, fs1, 16));
    check(up_overlap && std::holds_alternative<cvm2::illegal_instruction>(*up_overlap) &&
              bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew) &&
              bad_form && std::holds_alternative<cvm2::illegal_instruction>(*bad_form) &&
              masked_v0 && std::holds_alternative<cvm2::illegal_instruction>(*masked_v0) &&
              no_d_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_d_trap) &&
              no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap),
          "slide-one rejects illegal overlap, encoding, SEW, masked v0, and missing F/D gating");
}

constexpr std::uint32_t vfscalar_move_inst(bool to_scalar, unsigned d,
                                                unsigned scalar_or_vector,
                                                bool vm = true) {
    const unsigned funct3 = to_scalar ? 1u : 5u;
    const unsigned vs2 = to_scalar ? scalar_or_vector : 0u;
    const unsigned rs1 = to_scalar ? 0u : scalar_or_vector;
    return (0x10u << 26) | (static_cast<std::uint32_t>(vm) << 25) |
           ((vs2 & 31u) << 20) | ((rs1 & 31u) << 15) | (funct3 << 12) |
           ((d & 31u) << 7) | 0x57u;
}

constexpr std::uint32_t vfmv_v_f_inst(unsigned vd, unsigned fs1, bool vm = true,
                                        unsigned vs2 = 0, unsigned funct3 = 5) {
    return (0x17u << 26) | (static_cast<std::uint32_t>(vm) << 25) |
           ((vs2 & 31u) << 20) | ((fs1 & 31u) << 15) |
           ((funct3 & 7u) << 12) | ((vd & 31u) << 7) | 0x57u;
}

CVMT_CASE(vector_float_vfmv_v_f_broadcast_and_tail_semantics) {
    vm_vf m{0x4000};
    constexpr unsigned vd = 8, fs1 = 3;
    for (const auto [sew_code, lmul_code, vl, vstart] : {
             std::array<unsigned, 4>{2, 0, 3, 1},
             std::array<unsigned, 4>{3, 1, 3, 1}}) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t payload = sew == 32u ? 0x7FC12345u : 0x7FF8123456789ABCull;
        configure_add(m, sew_code, lmul_code, 1u); // tail agnostic
        m.regs().v.csr.vl = vl;
        m.regs().v.csr.vstart = vstart;
        m.regs().f.f[fs1] = sew == 32u
            ? 0xFFFFFFFF00000000ull | payload : payload;
        for (unsigned lane = 0; lane < 4; ++lane)
            put(m, vd, lane, sew, 0x1234u + lane);
        check(!execute(m, vfmv_v_f_inst(vd, fs1)),
              "vfmv.v.f broadcasts an S/D scalar at the active SEW");
        bool expected = get(m, vd, 0, sew) == 0x1234u;
        for (unsigned lane = vstart; lane < vl; ++lane)
            expected = expected && get(m, vd, lane, sew) == payload;
        for (unsigned lane = vl; lane < 4; ++lane)
            expected = expected && get(m, vd, lane, sew) == cvm2::detail::exec::vector::element_mask(sew);
        check(expected && m.regs().v.csr.vstart == 0,
              "vfmv.v.f preserves prestart lanes, broadcasts active lanes, applies tail-agnostic, and clears vstart");
    }

    configure_add(m, 2u);
    m.regs().v.csr.vl = 0;
    m.regs().v.csr.vstart = 3;
    m.regs().f.f[fs1] = 0xFFFFFFFF3F800000ull;
    for (unsigned lane = 0; lane < 4; ++lane) put(m, vd, lane, 32, 0xA500u + lane);
    check(!execute(m, vfmv_v_f_inst(vd, fs1)) && m.regs().v.csr.vstart == 0 &&
              get(m, vd, 0, 32) == 0xA500u && get(m, vd, 3, 32) == 0xA503u,
          "vfmv.v.f with vl=0 leaves vd unchanged and resets vstart");
}

CVMT_CASE(vector_float_vfmv_v_f_encoding_and_gating) {
    vm_vf m{0x4000};
    configure_add(m, 2u);
    const auto bad_vm = execute(m, vfmv_v_f_inst(8, 3, false));
    const auto bad_vs2 = execute(m, vfmv_v_f_inst(8, 3, true, 1));
    const auto bad_sew = [&] {
        m.regs().v.csr.vtype = 1u << 3;
        return execute(m, vfmv_v_f_inst(8, 3));
    }();
    const auto bad_form = execute(m, vfmv_v_f_inst(8, 3, true, 0, 1));
    vm_v_only no_f{0x4000};
    vm_vf_without_d no_d{0x4000};
    vm_without_v no_v{0x4000};
    const auto no_f_trap = execute(no_f, vfmv_v_f_inst(8, 3));
    const auto no_d_trap = execute(no_d, vfmv_v_f_inst(8, 3));
    const auto no_v_trap = execute(no_v, vfmv_v_f_inst(8, 3));
    check(bad_vm && std::holds_alternative<cvm2::illegal_instruction>(*bad_vm) &&
              bad_vs2 && std::holds_alternative<cvm2::illegal_instruction>(*bad_vs2) &&
              bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew) &&
              bad_form && std::holds_alternative<cvm2::illegal_instruction>(*bad_form),
          "vfmv.v.f rejects reserved vm/vs2, unsupported SEW, and wrong funct3");
    check(no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
              no_d_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_d_trap) &&
              no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "vfmv.v.f remains compile-time gated by V, F, and D");
}

CVMT_CASE(vector_float_scalar_moves_preserve_bits_and_nan_boxing) {
    vm_vf m{0x4000};
    constexpr unsigned reg = 7;
    for (unsigned sew_code : {2u, 3u}) {
        const unsigned sew = 8u << sew_code;
        const std::uint64_t payload = sew == 32u ? 0x7F812345u : 0x7FF0123456789ABCull;
        configure_add(m, sew_code);
        m.regs().v.csr.vl = 0;
        m.regs().v.csr.vstart = 5;
        put(m, reg, 0, sew, payload);
        m.regs().f.f[reg] = 0x0123456789ABCDEFull;
        check(!execute(m, vfscalar_move_inst(true, reg, reg)), "vfmv.f.s executes regardless of vl and vstart");
        const std::uint64_t expected_f = sew == 32u
            ? (0xFFFFFFFF00000000ull | static_cast<std::uint32_t>(payload)) : payload;
        check(m.regs().f.f[reg] == expected_f,
              "vfmv.f.s transfers raw element bits and NaN-boxes SEW=32");
        check(m.regs().v.csr.vstart == 0,
              "vfmv.f.s clears vstart after its unconditional element-zero read");

        configure_add(m, sew_code);
        m.regs().v.csr.vl = 1;
        // A same-numbered vector and FP register is legal; these are separate files.
        m.regs().f.f[reg] = sew == 32u
            ? (0xFFFFFFFF00000000ull | static_cast<std::uint32_t>(payload)) : payload;
        put(m, reg, 0, sew, 0);
        check(!execute(m, vfscalar_move_inst(false, reg, reg)), "vfmv.s.f executes with equal register indices");
        check(get(m, reg, 0, sew) == payload,
              "vfmv.s.f preserves boxed SEW=32 NaN payload and SEW=64 raw bits");
    }

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().f.f[reg] = 0x000000003F800000ull; // Invalid NaN-boxing reads as canonical qNaN.
    check(!execute(m, vfscalar_move_inst(false, reg, reg)), "vfmv.s.f handles an unboxed SEW=32 scalar");
    check(get(m, reg, 0, 32) == 0x7FC00000u,
          "vfmv.s.f canonicalizes an invalidly boxed SEW=32 scalar through the FP helper");
}

CVMT_CASE(vector_float_scalar_move_vstart_and_tail_semantics) {
    vm_vf m{0x4000};
    constexpr unsigned d = 8;
    constexpr unsigned fs1 = 8;

    configure_add(m, 2u, 0, 0u);
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    m.regs().f.f[fs1] = 0xFFFFFFFF40200000ull;
    for (unsigned i = 0; i < 4; ++i) put(m, d, i, 32, 0xA5A50000u + i);
    check(!execute(m, vfscalar_move_inst(false, d, fs1)), "vfmv.s.f completes with vstart=1");
    check(get(m, d, 0, 32) == 0xA5A50000u && get(m, d, 1, 32) == 0xA5A50001u &&
              get(m, d, 2, 32) == 0xA5A50002u && get(m, d, 3, 32) == 0xA5A50003u &&
              m.regs().v.csr.vstart == 0,
          "vfmv.s.f preserves prestart element zero and undisturbed tail when vstart is nonzero");

    configure_add(m, 2u, 0, 1u);
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 1;
    m.regs().f.f[fs1] = 0xFFFFFFFF40400000ull;
    for (unsigned i = 0; i < 8; ++i) put(m, d, i, 32, 0xA5A50000u + i);
    check(!execute(m, vfscalar_move_inst(false, d, fs1)),
          "vfmv.s.f completes with nonzero vstart and tail-agnostic policy");
    bool prestart_and_tail = get(m, d, 0, 32) == 0xA5A50000u;
    for (unsigned i = 1; i < 4; ++i)
        prestart_and_tail = prestart_and_tail && get(m, d, i, 32) == 0xFFFFFFFFu;
    for (unsigned i = 4; i < 8; ++i)
        prestart_and_tail = prestart_and_tail && get(m, d, i, 32) == 0xA5A50000u + i;
    check(prestart_and_tail,
          "vfmv.s.f preserves prestart lane zero, applies tail policy in vd, and leaves vd+1 unchanged");

    configure_add(m, 2u, 0, 1u);
    m.regs().v.csr.vl = 1;
    m.regs().f.f[fs1] = 0xFFFFFFFF40400000ull;
    for (unsigned i = 0; i < 4; ++i) put(m, d, i, 32, 0xA5A50000u + i);
    check(!execute(m, vfscalar_move_inst(false, d, fs1)), "vfmv.s.f executes at vstart=0 and vl=1");
    check(get(m, d, 0, 32) == 0x40400000u && get(m, d, 1, 32) == 0xFFFFFFFFu &&
              get(m, d, 2, 32) == 0xFFFFFFFFu && get(m, d, 3, 32) == 0xFFFFFFFFu,
          "vfmv.s.f writes lane zero and applies tail-agnostic policy through the physical VLEN");

    configure_add(m, 2u, 1u, 1u);
    m.regs().v.csr.vl = 1;
    m.regs().f.f[fs1] = 0xFFFFFFFF40A00000ull;
    for (unsigned i = 0; i < 8; ++i) put(m, d, i, 32, 0x5A5A0000u + i);
    check(!execute(m, vfscalar_move_inst(false, d, fs1)), "vfmv.s.f executes with LMUL=2");
    bool lmul2_tail_agnostic = get(m, d, 0, 32) == 0x40A00000u;
    for (unsigned i = 1; i < 4; ++i)
        lmul2_tail_agnostic = lmul2_tail_agnostic && get(m, d, i, 32) == 0xFFFFFFFFu;
    for (unsigned i = 4; i < 8; ++i)
        lmul2_tail_agnostic = lmul2_tail_agnostic && get(m, d, i, 32) == 0x5A5A0000u + i;
    check(lmul2_tail_agnostic,
          "vfmv.s.f applies tail policy only in vd and leaves the LMUL=2 neighbor register unchanged");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 0;
    m.regs().f.f[fs1] = 0xFFFFFFFF40800000ull;
    for (unsigned i = 0; i < 4; ++i) put(m, d, i, 32, 0x5A5A0000u + i);
    check(!execute(m, vfscalar_move_inst(false, d, fs1)), "vfmv.s.f completes with vl=0");
    check(get(m, d, 0, 32) == 0x5A5A0000u && get(m, d, 1, 32) == 0x5A5A0001u &&
              get(m, d, 2, 32) == 0x5A5A0002u && get(m, d, 3, 32) == 0x5A5A0003u,
          "vfmv.s.f leaves the destination unchanged when vl=0");
}

CVMT_CASE(vector_float_scalar_moves_encoding_and_static_gating) {
    vm_vf m{0x4000};
    configure_add(m, 2u);
    const auto bad_up_reserved = execute(m, vfscalar_move_inst(true, 8, 16) | (1u << 15));
    const auto bad_down_reserved = execute(m, vfscalar_move_inst(false, 8, 3) | (1u << 20));
    const auto bad_vm = execute(m, vfscalar_move_inst(true, 8, 16, false));
    const auto bad_sew = [&] {
        m.regs().v.csr.vtype = 1u << 3; // SEW=16
        return execute(m, vfscalar_move_inst(false, 8, 3));
    }();
    const auto bad_form = execute(m, vfscalar_move_inst(true, 8, 16) ^ (1u << 12));

    vm_vf_without_d no_d{0x4000};
    vm_v_only no_f{0x4000};
    vm_without_v no_v{0x4000};
    const auto no_d_trap = execute(no_d, vfscalar_move_inst(true, 8, 16));
    const auto no_f_trap = execute(no_f, vfscalar_move_inst(true, 8, 16));
    const auto no_v_trap = execute(no_v, vfscalar_move_inst(true, 8, 16));
    check(bad_up_reserved && std::holds_alternative<cvm2::illegal_instruction>(*bad_up_reserved) &&
              bad_down_reserved && std::holds_alternative<cvm2::illegal_instruction>(*bad_down_reserved) &&
              bad_vm && std::holds_alternative<cvm2::illegal_instruction>(*bad_vm) &&
              bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew) &&
              bad_form && std::holds_alternative<cvm2::illegal_instruction>(*bad_form),
          "scalar moves reject reserved fields, vm=0, unsupported SEW, and wrong funct3");
    check(no_d_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_d_trap) &&
              no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
              no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "vfmv scalar moves are statically gated on V+F+D");
    static_assert(sizeof(vm_vf_without_d::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map));
    static_assert(sizeof(vm_v_only::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map));
    static_assert(sizeof(vm_without_v::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map));
}

constexpr std::uint32_t vfredosum_inst(unsigned d, unsigned s1, unsigned s2, bool vm = true,
                                       unsigned funct6 = 0x03u, unsigned funct3 = 1u) {
    return ((funct6 & 0x3Fu) << 26) | ((s2 & 31u) << 20) | ((s1 & 31u) << 15) |
           ((funct3 & 7u) << 12) | (static_cast<std::uint32_t>(vm) << 25) |
           ((d & 31u) << 7) | 0x57u;
}

constexpr std::uint32_t fp_csr_inst(unsigned funct3, unsigned rd, unsigned csr, unsigned rs1) {
    return ((csr & 0xFFFu) << 20) | ((rs1 & 31u) << 15) | ((funct3 & 7u) << 12) |
           ((rd & 31u) << 7) | 0x73u;
}

CVMT_CASE(vector_float_reduction_rmm_has_independent_tie_expectations) {
    vm_vf m{code};
    for (const auto [sew_code, sew, one, half, next, negative_one, negative_half, negative_next] : {
             std::array<std::uint64_t, 8>{2, 32, 0x3F800000u, 0x33800000u, 0x3F800001u,
                                          0xBF800000u, 0xB3800000u, 0xBF800001u},
             std::array<std::uint64_t, 8>{3, 64, 0x3FF0000000000000ull, 0x3CA0000000000000ull,
                                          0x3FF0000000000001ull, 0xBFF0000000000000ull,
                                          0xBCA0000000000000ull, 0xBFF0000000000001ull}}) {
        configure_add(m, static_cast<unsigned>(sew_code));
        m.regs().v.csr.vl = 1;
        put(m, 9, 0, static_cast<unsigned>(sew), one);
        put(m, 16, 0, static_cast<unsigned>(sew), half);
        m.regs().f.fcsr = 0;
        check(!execute(m, vfredosum_inst(8, 9, 16)) &&
                  get(m, 8, 0, static_cast<unsigned>(sew)) == one,
              "RNE resolves a positive half-ULP tie to even");
        m.regs().f.fcsr = 4u << 5;
        put(m, 9, 0, static_cast<unsigned>(sew), one);
        check(!execute(m, vfredosum_inst(8, 9, 16)) &&
                  get(m, 8, 0, static_cast<unsigned>(sew)) == next,
              "RMM resolves a positive half-ULP tie away from zero");
        put(m, 9, 0, static_cast<unsigned>(sew), negative_one);
        put(m, 16, 0, static_cast<unsigned>(sew), negative_half);
        check(!execute(m, vfredosum_inst(8, 9, 16)) &&
                  get(m, 8, 0, static_cast<unsigned>(sew)) == negative_next,
              "RMM resolves a negative half-ULP tie away from zero");
    }
}

CVMT_CASE(vector_float_fcsr_csr_aliases_control_vector_reduction) {
    vm_vf_csr m{0x4000};
    m.regs().v.csr.vtype = 2u << 3; // e32,m1
    m.regs().v.csr.vl = 1;
    m.regs().v.csr.vstart = 0;
    put(m, 9, 0, 32, 0x3F800000u);
    put(m, 16, 0, 32, 0x33800000u); // half ULP at 1.0
    m.regs().x.st(5, 3); // RUP
    check(!execute(m, fp_csr_inst(1, 0, 0x002, 5)), "csrrw writes frm=RUP");
    check(!execute(m, vfredosum_inst(8, 9, 16)) && get(m, 8, 0, 32) == 0x3F800001u,
          "vector reduction observes frm written through the CSR instruction");
    check(!execute(m, fp_csr_inst(2, 6, 0x001, 0)) && m.regs().x.ld(6) == 1,
          "fflags CSR alias reads vector accrued NX");
    check(!execute(m, fp_csr_inst(2, 7, 0x002, 0)) && m.regs().x.ld(7) == 3,
          "frm CSR alias preserves the rounding mode");
    check(!execute(m, fp_csr_inst(2, 8, 0x003, 0)) && m.regs().x.ld(8) == 0x61,
          "fcsr CSR alias combines frm and fflags");

    m.regs().x.st(9, 0x08);
    check(!execute(m, fp_csr_inst(1, 0, 0x001, 9)), "csrrw writes fflags without changing frm");
    check(!execute(m, fp_csr_inst(2, 7, 0x002, 0)) && m.regs().x.ld(7) == 3,
          "writing fflags preserves frm");
    m.regs().x.st(10, 0);
    check(!execute(m, fp_csr_inst(1, 0, 0x002, 10)), "csrrw writes frm without changing fflags");
    check(!execute(m, fp_csr_inst(2, 6, 0x001, 0)) && m.regs().x.ld(6) == 0x08,
          "writing frm preserves accrued fflags");
}

CVMT_CASE(vector_float_vfredosum_ordered_softfloat_and_overlap) {
    vm_vf m{code};
    const unsigned d = 8, seed = 9, src = 16;
    for (const auto [sew_code, sew, seed_bits, a, b, c, expected] : {
             std::array<std::uint64_t, 7>{2, 32, 0x00000000u, 0x60AD78ECu,
                                          0xE0AD78ECu, 0x3F800000u, 0x3F800000u},
             std::array<std::uint64_t, 7>{3, 64, 0x0000000000000000ull,
                                          0x4415AF1D78B58C40ull, 0xC415AF1D78B58C40ull,
                                          0x3FF0000000000000ull, 0x3FF0000000000000ull}}) {
        configure_add(m, static_cast<unsigned>(sew_code));
        m.regs().v.csr.vl = 3;
        put(m, seed, 0, static_cast<unsigned>(sew), seed_bits);
        put(m, src, 0, static_cast<unsigned>(sew), a);
        put(m, src, 1, static_cast<unsigned>(sew), b);
        put(m, src, 2, static_cast<unsigned>(sew), c);
        check(!execute(m, vfredosum_inst(d, seed, src)), "vfredosum executes for SEW=32/64");
        check(get(m, d, 0, static_cast<unsigned>(sew)) == expected,
              "vfredosum performs seed-first sequential lane-order additions");
    }

    configure_add(m, 2);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = (3u << 5) | 0x08u; // RUP and pre-existing DZ.
    put(m, d, 0, 32, 0x3F800000u); // Seed is 1.0.
    put(m, d, 1, 32, 0x3F800000u);
    put(m, d, 2, 32, 0x3F800000u);
    put(m, src, 0, 32, 0x33800000u); // Half ULP at 1.0.
    check(!execute(m, vfredosum_inst(d, d, src)), "vfredosum permits vd=vs1 overlap");
    check(get(m, d, 0, 32) == 0x3F800001u && (m.regs().f.fcsr & 0x1Fu) == 0x09u,
          "vfredosum uses dynamic frm and accrues flags while preserving prior flags");
}

CVMT_CASE(vector_float_vfredosum_mask_seed_tail_and_vl_zero) {
    vm_vf m{code};
    constexpr unsigned d = 8, seed = 10, src = 16;
    configure_add(m, 2, 2, 1); // e32,m4, vta=1
    m.regs().v.csr.vl = 4;
    m.regs().f.fcsr = (0x13u) | (2u << 5); // Sticky flags plus RDN.
    const std::uint32_t payload_snan = 0x7F812345u;
    put(m, seed, 0, 32, payload_snan);
    m.regs().v.reg[0] = {0, 0}; // Every lane masked off.
    for (unsigned lane = 0; lane < 4; ++lane) put(m, src, lane, 32, 0x3F800000u);
    put(m, d, 1, 32, 0x12345678u);
    put(m, d, 4, 32, 0x87654321u); // Next register in LMUL=m4 must be untouched.
    check(!execute(m, vfredosum_inst(d, seed, src, false)), "masked vfredosum executes");
    check(get(m, d, 0, 32) == payload_snan && (m.regs().f.fcsr & 0x1Fu) == 0x13u,
          "empty active set bit-copies seed and leaves fflags unchanged");
    check(get(m, d, 1, 32) == 0xFFFFFFFFu && get(m, d, 3, 32) == 0xFFFFFFFFu &&
              get(m, d, 4, 32) == 0x87654321u,
          "vta fills only physical register lanes 1..VLEN/SEW-1 regardless of LMUL");

    configure_add(m, 2, 2, 1);
    m.regs().v.csr.vl = 0;
    m.regs().f.fcsr = (0x09u) | (1u << 5);
    for (unsigned lane = 0; lane < 4; ++lane) put(m, d, lane, 32, 0xA5000000u + lane);
    const auto before = m.regs().v;
    check(!execute(m, vfredosum_inst(d, seed, src)), "vfredosum vl=0 executes as a no-op");
    check(m.regs().v.reg == before.reg && m.regs().f.fcsr == ((0x09u) | (1u << 5)),
          "vl=0 preserves the complete vector register file and fflags");
}

CVMT_CASE(vector_float_vfredosum_overlap_vstart_legality_and_gating) {
    vm_vf m{code};
    configure_add(m, 2);
    m.regs().v.csr.vl = 4;
    m.regs().v.reg[0] = {0b0101u, 0}; // Also destination v0: lanes 0 and 2 active.
    put(m, 4, 0, 32, 0x3F800000u);
    put(m, 12, 0, 32, 0x3F800000u);
    put(m, 12, 1, 32, 0x40000000u);
    put(m, 12, 2, 32, 0x40400000u);
    put(m, 12, 3, 32, 0x40800000u);
    check(!execute(m, vfredosum_inst(0, 4, 12, false)), "vfredosum permits vd=v0 overlap");
    check(get(m, 0, 0, 32) == 0x40A00000u,
          "vfredosum consumes snapshotted mask before writing overlapping vd");

    configure_add(m, 2);
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 1;
    const auto bad_vstart = execute(m, vfredosum_inst(8, 9, 16));
    check(bad_vstart && std::holds_alternative<cvm2::illegal_instruction>(*bad_vstart) &&
              m.regs().pc == code && m.regs().v.csr.vstart == 0,
          "vfredosum traps with vstart reset to zero");

    configure_add(m, 2);
    m.regs().v.csr.vtype = 0; // Unsupported SEW=8 for FP reduction.
    const auto bad_sew = execute(m, vfredosum_inst(8, 9, 16));
    configure_add(m, 2);
    const auto bad_funct = execute(m, vfredosum_inst(8, 9, 16, true, 0x3B, 1));
    check(bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew),
          "vfredosum rejects unsupported SEW");
    check(bad_funct && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct),
          "vfredosum rejects unallocated funct6");

    vm_v_only no_f{code};
    vm_vf_without_d no_d{code};
    vm_without_v no_v{code};
    const auto no_f_trap = execute(no_f, vfredosum_inst(8, 9, 16));
    const auto no_d_trap = execute(no_d, vfredosum_inst(8, 9, 16));
    const auto no_v_trap = execute(no_v, vfredosum_inst(8, 9, 16));
    check(no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
              no_d_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_d_trap) &&
              no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "vfredosum dispatch is statically gated on V+F+D");
}
constexpr std::uint32_t vfredusum_inst(unsigned d, unsigned s1, unsigned s2, bool vm = true,
                                       unsigned funct6 = 0x01u, unsigned funct3 = 1u) {
    return vfredosum_inst(d, s1, s2, vm, funct6, funct3);
}

CVMT_CASE(vector_float_vfredusum_matches_ordered_results_flags_and_rounding) {
    constexpr unsigned d = 8, seed = 9, src = 16;
    for (const auto [sew_code, sew, one, half_ulp, snan] : {
             std::array<std::uint64_t, 5>{2, 32, 0x3F800000u, 0x33800000u, 0x7F812345u},
             std::array<std::uint64_t, 5>{3, 64, 0x3FF0000000000000ull,
                                          0x3CA0000000000000ull, 0x7FF0000000000123ull}}) {
        for (unsigned rm = 0; rm <= 4; ++rm) {
            vm_vf ordered{code}, unordered{code};
            configure_add(ordered, static_cast<unsigned>(sew_code));
            configure_add(unordered, static_cast<unsigned>(sew_code));
            ordered.regs().v.csr.vl = unordered.regs().v.csr.vl = 3;
            ordered.regs().f.fcsr = unordered.regs().f.fcsr = (rm << 5) | 0x08u;
            put(ordered, seed, 0, static_cast<unsigned>(sew), one);
            put(unordered, seed, 0, static_cast<unsigned>(sew), one);
            put(ordered, src, 0, static_cast<unsigned>(sew), half_ulp);
            put(unordered, src, 0, static_cast<unsigned>(sew), half_ulp);
            put(ordered, src, 1, static_cast<unsigned>(sew), snan);
            put(unordered, src, 1, static_cast<unsigned>(sew), snan);
            put(ordered, src, 2, static_cast<unsigned>(sew), one);
            put(unordered, src, 2, static_cast<unsigned>(sew), one);
            check(!execute(ordered, vfredosum_inst(d, seed, src)) &&
                      !execute(unordered, vfredusum_inst(d, seed, src)),
                  "vfredusum and vfredosum execute for both SEW values and every static rounding mode");
            check(get(ordered, d, 0, static_cast<unsigned>(sew)) ==
                      get(unordered, d, 0, static_cast<unsigned>(sew)) &&
                      ordered.regs().f.fcsr == unordered.regs().f.fcsr &&
                      (unordered.regs().f.fcsr & 0x1Fu) == 0x19u,
                  "unordered sum matches ordered result and preserves sticky flags while accruing NV/NX");
        }
    }
}

CVMT_CASE(vector_float_vfredusum_masks_seed_overlap_tail_and_vl_zero) {
    constexpr unsigned d = 8, seed = 10, src = 16;
    for (const auto [sew_code, sew, snan] : {
             std::array<std::uint64_t, 3>{2, 32, 0x7F812345u},
             std::array<std::uint64_t, 3>{3, 64, 0x7FF0000000000123ull}}) {
        for (const auto [mask_bits, vm] : {std::array<unsigned, 2>{0xFu, 1u},
                                           std::array<unsigned, 2>{0x5u, 0u},
                                           std::array<unsigned, 2>{0u, 0u}}) {
            vm_vf ordered{code}, unordered{code};
            configure_add(ordered, static_cast<unsigned>(sew_code), 2, 1);
            configure_add(unordered, static_cast<unsigned>(sew_code), 2, 1);
            ordered.regs().v.csr.vl = unordered.regs().v.csr.vl = 4;
            ordered.regs().v.reg[0] = unordered.regs().v.reg[0] = {mask_bits, 0};
            ordered.regs().f.fcsr = unordered.regs().f.fcsr = (0x12u) | (2u << 5);
            put(ordered, seed, 0, static_cast<unsigned>(sew), snan);
            put(unordered, seed, 0, static_cast<unsigned>(sew), snan);
            for (unsigned lane = 0; lane < 4; ++lane) {
                put(ordered, src, lane, static_cast<unsigned>(sew), 0x3F800000u);
                put(unordered, src, lane, static_cast<unsigned>(sew), 0x3F800000u);
            }
            put(ordered, d, 1, static_cast<unsigned>(sew), 0x12345678u);
            put(unordered, d, 1, static_cast<unsigned>(sew), 0x12345678u);
            check(!execute(ordered, vfredosum_inst(d, seed, src, vm != 0)) &&
                      !execute(unordered, vfredusum_inst(d, seed, src, vm != 0)),
                  "vfredusum masked, partially active, and unmasked reductions execute");
            check(get(ordered, d, 0, static_cast<unsigned>(sew)) ==
                      get(unordered, d, 0, static_cast<unsigned>(sew)) &&
                      ordered.regs().f.fcsr == unordered.regs().f.fcsr &&
                      ordered.regs().v.reg == unordered.regs().v.reg,
                  "mask state, seed behavior, tail policy, and flags match ordered sum");
        }
    }

    vm_vf ordered{code}, unordered{code};
    configure_add(ordered, 2);
    configure_add(unordered, 2);
    ordered.regs().v.csr.vl = unordered.regs().v.csr.vl = 0;
    for (unsigned lane = 0; lane < 4; ++lane) {
        put(ordered, d, lane, 32, 0xA5000000u + lane);
        put(unordered, d, lane, 32, 0xA5000000u + lane);
    }
    const auto before = ordered.regs().v;
    check(!execute(ordered, vfredosum_inst(d, seed, src)) &&
              !execute(unordered, vfredusum_inst(d, seed, src)) &&
              ordered.regs().v.reg == before.reg && ordered.regs().v.reg == unordered.regs().v.reg,
          "vfredusum vl=0 is a complete vector-register no-op like vfredosum");

    configure_add(ordered, 2);
    configure_add(unordered, 2);
    ordered.regs().v.csr.vl = unordered.regs().v.csr.vl = 4;
    ordered.regs().v.reg[0] = unordered.regs().v.reg[0] = {0b0101u, 0};
    put(ordered, 4, 0, 32, 0x3F800000u);
    put(unordered, 4, 0, 32, 0x3F800000u);
    put(ordered, 12, 0, 32, 0x3F800000u);
    put(unordered, 12, 0, 32, 0x3F800000u);
    put(ordered, 12, 2, 32, 0x40400000u);
    put(unordered, 12, 2, 32, 0x40400000u);
    check(!execute(ordered, vfredosum_inst(0, 4, 12, false)) &&
              !execute(unordered, vfredusum_inst(0, 4, 12, false)) &&
              get(ordered, 0, 0, 32) == get(unordered, 0, 0, 32) &&
              ordered.regs().v.reg == unordered.regs().v.reg,
          "vfredusum snapshots v0 mask before overlapping destination write");
}

CVMT_CASE(vector_float_vfredusum_legality_vstart_and_static_gating) {
    vm_vf m{code};
    configure_add(m, 2);
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 1;
    const auto bad_vstart = execute(m, vfredusum_inst(8, 9, 16));
    check(bad_vstart && std::holds_alternative<cvm2::illegal_instruction>(*bad_vstart) &&
              m.regs().v.csr.vstart == 0,
          "vfredusum traps with vstart reset to zero");

    configure_add(m, 2);
    m.regs().v.csr.vtype = 0;
    const auto bad_sew = execute(m, vfredusum_inst(8, 9, 16));
    configure_add(m, 2);
    const auto bad_funct = execute(m, vfredusum_inst(8, 9, 16, true, 0x3Bu, 1));
    // funct6=1/funct3=0 has no vector.hpp registration; funct3=7 is covered by vset decode.
    const auto bad_funct3 = execute(m, vfredusum_inst(8, 9, 16, true, 0x01u, 0));
    check(bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew),
          "vfredusum rejects unsupported SEW");
    check(bad_funct && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct),
          "vfredusum rejects an unallocated funct6");
    check(bad_funct3 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct3),
          "vfredusum rejects an unregistered funct3 encoding");

    vm_v_only no_f{code};
    vm_vf_without_d no_d{code};
    vm_without_v no_v{code};
    const auto no_f_trap = execute(no_f, vfredusum_inst(8, 9, 16));
    const auto no_d_trap = execute(no_d, vfredusum_inst(8, 9, 16));
    const auto no_v_trap = execute(no_v, vfredusum_inst(8, 9, 16));
    check(no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
              no_d_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_d_trap) &&
              no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "vfredusum dispatch is statically gated on V+F+D");
    static_assert(sizeof(vm_v_only::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map));
    static_assert(sizeof(vm_vf_without_d::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map));
    static_assert(sizeof(vm_without_v::cpu_t::inst_map) < sizeof(vm_vf::cpu_t::inst_map));
}

constexpr std::uint32_t vfredminmax_inst(bool is_max, unsigned d, unsigned seed, unsigned src,
                                        bool vm = true, unsigned funct6_override = 0xFFu,
                                        unsigned funct3 = 1u) {
    const unsigned funct6 = funct6_override == 0xFFu ? (is_max ? 0x07u : 0x05u) : funct6_override;
    return ((funct6 & 0x3Fu) << 26) | ((src & 31u) << 20) | ((seed & 31u) << 15) |
           ((funct3 & 7u) << 12) | (static_cast<std::uint32_t>(vm) << 25) |
           ((d & 31u) << 7) | 0x57u;
}

CVMT_CASE(vector_float_vfredminmax_numbers_and_signed_zero) {
    vm_vf m{code};
    for (const auto [sew_code, sew, one, two, three, expected_min, expected_max] : {
             std::array<std::uint64_t, 7>{2, 32, 0x3F800000u, 0xC0000000u, 0x40400000u,
                                          0xC0000000u, 0x40400000u},
             std::array<std::uint64_t, 7>{3, 64, 0x3FF0000000000000ull, 0xC000000000000000ull,
                                          0x4008000000000000ull, 0xC000000000000000ull,
                                          0x4008000000000000ull}}) {
        configure_add(m, static_cast<unsigned>(sew_code));
        m.regs().v.csr.vl = 3;
        put(m, 9, 0, static_cast<unsigned>(sew), one);
        put(m, 16, 0, static_cast<unsigned>(sew), two);
        put(m, 16, 1, static_cast<unsigned>(sew), three);
        check(!execute(m, vfredminmax_inst(false, 8, 9, 16)) &&
                  get(m, 8, 0, static_cast<unsigned>(sew)) == expected_min,
              "vfredmin returns minimum over seed and lanes for SEW=32/64");
        check(!execute(m, vfredminmax_inst(true, 8, 9, 16)) &&
                  get(m, 8, 0, static_cast<unsigned>(sew)) == expected_max,
              "vfredmax returns maximum over seed and lanes for SEW=32/64");
    }

    configure_add(m, 2);
    m.regs().v.csr.vl = 1;
    put(m, 9, 0, 32, 0x80000000u); // -0 seed, +0 lane
    put(m, 16, 0, 32, 0x00000000u);
    check(!execute(m, vfredminmax_inst(false, 8, 9, 16)) && get(m, 8, 0, 32) == 0x80000000u,
          "vfredmin selects negative zero");
    configure_add(m, 2);
    m.regs().v.csr.vl = 1;
    put(m, 9, 0, 32, 0x80000000u);
    put(m, 16, 0, 32, 0x00000000u);
    check(!execute(m, vfredminmax_inst(true, 8, 9, 16)) && get(m, 8, 0, 32) == 0x00000000u,
          "vfredmax selects positive zero");

    configure_add(m, 2);
    m.regs().v.csr.vl = 2;
    put(m, 9, 0, 32, 0x7F812345u); // sNaN seed, then numeric operands
    put(m, 16, 0, 32, 0x40000000u);
    put(m, 16, 1, 32, 0x40400000u);
    m.regs().f.fcsr = 0x08u;
    check(!execute(m, vfredminmax_inst(false, 8, 9, 16)) &&
              get(m, 8, 0, 32) == 0x40000000u && (m.regs().f.fcsr & 0x1Fu) == 0x18u,
          "vfredmin uses Number behavior, raises NV for sNaN, and preserves sticky flags");
    configure_add(m, 2);
    m.regs().v.csr.vl = 1;
    put(m, 9, 0, 32, 0x7FC12345u); // qNaN seed and qNaN operand
    put(m, 16, 0, 32, 0x7FC54321u);
    check(!execute(m, vfredminmax_inst(true, 8, 9, 16)) &&
              get(m, 8, 0, 32) == 0x7FC00000u && (m.regs().f.fcsr & 0x1Fu) == 0,
          "vfredmax canonicalizes two NaNs without raising NV for qNaN");
}

CVMT_CASE(vector_float_vfredminmax_ignores_reserved_frm) {
    constexpr std::uint32_t reserved_frm_with_flags = (5u << 5) | 0x13u;
    for (const bool is_max : {false, true}) {
        vm_vf m{code};
        configure_add(m, 2); // e32,m1.
        m.regs().v.csr.vl = 2;
        put(m, 9, 0, 32, 0x40400000u); // Seed = 3.0.
        put(m, 16, 0, 32, 0x40000000u); // Lane 0 = 2.0.
        put(m, 16, 1, 32, 0x40800000u); // Lane 1 = 4.0.
        m.regs().f.fcsr = reserved_frm_with_flags;

        const auto trap = execute(m, vfredminmax_inst(is_max, 8, 9, 16));
        const std::uint32_t expected = is_max ? 0x40800000u : 0x40000000u;
        check(!trap && get(m, 8, 0, 32) == expected,
              is_max ? "vfredmax executes with reserved frm and returns maximum"
                     : "vfredmin executes with reserved frm and returns minimum");
        check(m.regs().f.fcsr == reserved_frm_with_flags,
              is_max ? "vfredmax preserves frm and sticky flags"
                     : "vfredmin preserves frm and sticky flags");
    }
}

CVMT_CASE(vector_float_vfredminmax_mask_empty_overlap_and_tail) {
    vm_vf m{code};
    configure_add(m, 2, 2, 1); // e32,m4,vta=1
    m.regs().v.csr.vl = 4;
    m.regs().v.reg[0] = {0b0101u, 0};
    put(m, 4, 0, 32, 0x40A00000u); // seed 5
    put(m, 12, 0, 32, 0x40000000u); // active lane 0 = 2
    put(m, 12, 1, 32, 0x3F800000u); // masked lane = 1
    put(m, 12, 2, 32, 0x40400000u); // active lane 2 = 3
    put(m, 12, 3, 32, 0x3F000000u); // masked lane = 0.5
    check(!execute(m, vfredminmax_inst(false, 0, 4, 12, false)) && get(m, 0, 0, 32) == 0x40000000u,
          "vd=v0 is legal and reduction reads the snapshotted mask before writeback");
    check(get(m, 0, 1, 32) == 0xFFFFFFFFu && get(m, 0, 3, 32) == 0xFFFFFFFFu,
          "vta marks reduction destination tail elements agnostic");

    configure_add(m, 2);
    m.regs().v.csr.vl = 2;
    m.regs().v.reg[0] = {0, 0};
    put(m, 9, 0, 32, 0x7F812345u);
    put(m, 16, 0, 32, 0x3F800000u);
    put(m, 16, 1, 32, 0x40000000u);
    m.regs().f.fcsr = 0x13u;
    check(!execute(m, vfredminmax_inst(true, 8, 9, 16, false)) &&
              get(m, 8, 0, 32) == 0x7F812345u && (m.regs().f.fcsr & 0x1Fu) == 0x13u,
          "empty active set returns seed bits unchanged and raises no flags");

    configure_add(m, 2, 0, 1);
    m.regs().v.csr.vl = 0;
    put(m, 8, 0, 32, 0x12345678u);
    const auto before = m.regs().v.reg;
    check(!execute(m, vfredminmax_inst(false, 8, 9, 16)) && m.regs().v.reg == before,
          "vl=0 leaves vector registers untouched");
}

CVMT_CASE(vector_float_vfredminmax_legality_and_static_gating) {
    vm_vf m{code};
    configure_add(m, 2);
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 1;
    const auto bad_vstart = execute(m, vfredminmax_inst(false, 8, 9, 16));
    check(bad_vstart && std::holds_alternative<cvm2::illegal_instruction>(*bad_vstart) &&
              m.regs().v.csr.vstart == 0,
          "vfredmin/max trap with vstart reset to zero");
    configure_add(m, 1);
    const auto bad_sew = execute(m, vfredminmax_inst(false, 8, 9, 16));
    configure_add(m, 2);
    const auto bad_funct = execute(m, vfredminmax_inst(false, 8, 9, 16, true, 0x3B));
    check(bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew) &&
              bad_funct && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct),
          "vfredmin/max reject unsupported SEW and reserved funct6");
    vm_v_only no_f{code};
    vm_vf_without_d no_d{code};
    vm_without_v no_v{code};
    const auto no_f_trap = execute(no_f, vfredminmax_inst(false, 8, 9, 16));
    const auto no_d_trap = execute(no_d, vfredminmax_inst(true, 8, 9, 16));
    const auto no_v_trap = execute(no_v, vfredminmax_inst(false, 8, 9, 16));
    check(no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
              no_d_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_d_trap) &&
              no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "vfredmin/max dispatch is statically gated on V+F+D");
}
constexpr std::uint32_t vfwredsum_inst(unsigned funct6, unsigned d, unsigned seed, unsigned src,
                                       bool vm = true, unsigned funct3 = 1u) {
    return ((funct6 & 0x3Fu) << 26) | ((src & 31u) << 20) | ((seed & 31u) << 15) |
           ((funct3 & 7u) << 12) | (static_cast<std::uint32_t>(vm) << 25) |
           ((d & 31u) << 7) | 0x57u;
}

CVMT_CASE(vector_float_vfredosum_rejects_reserved_frm_when_vl_zero) {
    for (const unsigned frm : {5u, 6u}) {
        vm_vf m{code};
        configure_add(m, 2u);
        m.regs().v.csr.vl = 0;
        m.regs().f.fcsr = frm << 5;
        const auto trap = execute(m, vfredosum_inst(8, 9, 16));
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              "vfredosum rejects frm=5/6 when vl=0");
    }
}

CVMT_CASE(vector_float_vfredusum_rejects_reserved_frm_when_vl_zero) {
    for (const unsigned frm : {5u, 6u}) {
        vm_vf m{code};
        configure_add(m, 2u);
        m.regs().v.csr.vl = 0;
        m.regs().f.fcsr = frm << 5;
        const auto trap = execute(m, vfredusum_inst(8, 9, 16));
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              "vfredusum rejects frm=5/6 when vl=0");
    }
}

CVMT_CASE(vector_float_vfwredosum_rejects_reserved_frm_when_vl_zero) {
    for (const unsigned frm : {5u, 6u}) {
        vm_vf m{code};
        configure_add(m, 2u);
        m.regs().v.csr.vl = 0;
        m.regs().f.fcsr = frm << 5;
        const auto trap = execute(m, vfwredsum_inst(0x33, 8, 9, 16));
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              "vfwredosum rejects frm=5/6 when vl=0");
    }
}

CVMT_CASE(vector_float_vfwredusum_rejects_reserved_frm_when_vl_zero) {
    for (const unsigned frm : {5u, 6u}) {
        vm_vf m{code};
        configure_add(m, 2u);
        m.regs().v.csr.vl = 0;
        m.regs().f.fcsr = frm << 5;
        const auto trap = execute(m, vfwredsum_inst(0x31, 8, 9, 16));
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              "vfwredusum rejects frm=5/6 when vl=0");
    }
}
CVMT_CASE(vector_float_vfwredsum_widens_then_accumulates_in_e64) {
    constexpr unsigned d = 8, seed = 9, src = 16;
    for (const unsigned funct6 : {0x33u, 0x31u}) {
        for (unsigned rm = 0; rm <= 4; ++rm) {
            vm_vf m{code};
            configure_add(m, 2);
            m.regs().v.csr.vl = 3;
            m.regs().f.fcsr = (rm << 5) | 0x08u;
            put(m, seed, 0, 64, 0x3FF0000000000000ull);
            put(m, src, 0, 32, 0x2B800000u); // +2^-40
            put(m, src, 1, 32, 0xAB800000u); // -2^-40
            put(m, src, 2, 32, 0x3F800000u);
            check(!execute(m, vfwredsum_inst(funct6, d, seed, src)),
                  "widening reduction executes for either funct6 and dynamic frm");
            check(get(m, d, 0, 64) == 0x4000000000000000ull &&
                      (m.regs().f.fcsr & 0x1Fu) == 0x08u,
                  "e32 operands widen exactly before ordered e64 additions");
        }
    }
    for (const auto [rm, expected] : {std::array<std::uint64_t, 2>{0, 0x3FF0000000000000ull},
                                      std::array<std::uint64_t, 2>{1, 0x3FF0000000000000ull},
                                      std::array<std::uint64_t, 2>{2, 0x3FF0000000000000ull},
                                      std::array<std::uint64_t, 2>{3, 0x3FF0000000000001ull},
                                      std::array<std::uint64_t, 2>{4, 0x3FF0000000000001ull}}) {
        vm_vf m{code};
        configure_add(m, 2);
        m.regs().v.csr.vl = 1;
        m.regs().f.fcsr = rm << 5;
        put(m, seed, 0, 64, 0x3FF0000000000000ull);
        put(m, src, 0, 32, 0x25000000u); // 2^-53, half an e64 ULP at 1.0
        check(!execute(m, vfwredsum_inst(0x33, d, seed, src)), "vfwredosum executes for each frm");
        check(get(m, d, 0, 64) == expected, "e64 addition observes the dynamic rounding mode");
    }
}

CVMT_CASE(vector_float_vfwredsum_mask_nan_tail_and_overlap) {
    constexpr unsigned d = 8, seed = 9, src = 16;
    for (const unsigned funct6 : {0x33u, 0x31u}) {
        vm_vf m{code};
        configure_add(m, 2, 1, 1); // e32,m2,vta=1
        m.regs().v.csr.vl = 5;
        m.regs().v.reg[0] = {0b10001u, 0};
        put(m, seed, 0, 64, 0x3FF0000000000000ull);
        put(m, src, 0, 32, 0x40000000u); // active lane 0 = 2
        put(m, src, 1, 32, 0x41200000u); // masked lane 1 = 10
        put(m, src, 4, 32, 0x40400000u); // active lane 4 = 3, in next register
        m.regs().f.fcsr = 0x08u | (3u << 5);
        check(!execute(m, vfwredsum_inst(funct6, d, seed, src, false)),
              "masked reduction reads cross-register LMUL source lanes");
        check(get(m, d, 0, 64) == 0x4018000000000000ull &&
                  get(m, d, 1, 64) == ~std::uint64_t{0} &&
                  (m.regs().f.fcsr & 0x1Fu) == 0x08u,
              "mask, e64 tail policy, and sticky flags are respected");
    }

    vm_vf m{code};
    configure_add(m, 2);
    m.regs().v.csr.vl = 1;
    put(m, seed, 0, 64, 0x3FF0000000000000ull);
    put(m, src, 0, 32, 0x7F812345u); // sNaN conversion raises NV
    check(!execute(m, vfwredsum_inst(0x33, d, seed, src)) &&
              (m.regs().f.fcsr & 0x1Fu) == 0x10u &&
              (get(m, d, 0, 64) & 0x7FF8000000000000ull) == 0x7FF8000000000000ull,
          "sNaN widens to quiet NaN and accrues NV");

    configure_add(m, 2, 1, 1);
    m.regs().v.csr.vl = 4;
    m.regs().v.reg[0] = {0, 0};
    const std::uint64_t seed_snan = 0x7FF0000000000123ull;
    put(m, seed, 0, 64, seed_snan);
    m.regs().f.fcsr = 0x13u | (2u << 5);
    check(!execute(m, vfwredsum_inst(0x31, 0, seed, src, false)) &&
              get(m, 0, 0, 64) == seed_snan && (m.regs().f.fcsr & 0x1Fu) == 0x13u,
          "empty active set preserves seed bits and permits vd=v0");

    vm_vf overlap{code};
    configure_add(overlap, 2, 1);
    overlap.regs().v.csr.vl = 2;
    put(overlap, 9, 0, 64, 0x3FF0000000000000ull);
    put(overlap, 12, 0, 32, 0x3F800000u);
    put(overlap, 12, 1, 32, 0x40000000u);
    check(!execute(overlap, vfwredsum_inst(0x33, 12, 9, 12)) &&
              get(overlap, 12, 0, 64) == 0x4010000000000000ull,
          "vd may overlap vs2 because source lanes are snapshotted");
    configure_add(overlap, 2);
    overlap.regs().v.csr.vl = 1;
    put(overlap, 12, 0, 64, 0);
    check(!execute(overlap, vfwredsum_inst(0x31, 8, 12, 12)) &&
              get(overlap, 8, 0, 64) == 0,
          "read-only seed and vector source may share a register");

    configure_add(m, 2);
    m.regs().v.csr.vl = 0;
    put(m, d, 0, 64, 0x123456789ABCDEF0ull);
    const auto before = m.regs().v.reg;
    check(!execute(m, vfwredsum_inst(0x33, d, seed, src)) && m.regs().v.reg == before,
          "vl=0 leaves the vector register file unchanged");
}

CVMT_CASE(vector_float_reductions_canonicalize_nan_after_active_addition) {
    vm_vf m{code};
    constexpr unsigned d = 8, seed = 9, src = 16;
    for (const auto [sew_code, sew, one, qnan, snan, canonical] : {
             std::array<std::uint64_t, 6>{2, 32, 0x3F800000u, 0xFFC12345u, 0xFF812345u, 0x7FC00000u},
             std::array<std::uint64_t, 6>{3, 64, 0x3FF0000000000000ull,
                 0xFFF8123456789ABCull, 0xFFF0000000000001ull, 0x7FF8000000000000ull}}) {
        for (const unsigned funct6 : {0x03u, 0x01u}) { // ordered and unordered sums
            configure_add(m, static_cast<unsigned>(sew_code));
            m.regs().v.csr.vl = 1;
            put(m, seed, 0, static_cast<unsigned>(sew), one);
            put(m, src, 0, static_cast<unsigned>(sew), qnan);
            m.regs().f.fcsr = 0x08u;
            check(!execute(m, vfredosum_inst(d, seed, src, true, funct6)) &&
                      get(m, d, 0, static_cast<unsigned>(sew)) == canonical &&
                      (m.regs().f.fcsr & 0x1Fu) == 0x08u,
                  "active qNaN sum returns canonical NaN without NV and preserves sticky flags");

            configure_add(m, static_cast<unsigned>(sew_code));
            m.regs().v.csr.vl = 1;
            put(m, seed, 0, static_cast<unsigned>(sew), one);
            put(m, src, 0, static_cast<unsigned>(sew), snan);
            m.regs().f.fcsr = 0x08u;
            check(!execute(m, vfredosum_inst(d, seed, src, true, funct6)) &&
                      get(m, d, 0, static_cast<unsigned>(sew)) == canonical &&
                      (m.regs().f.fcsr & 0x1Fu) == 0x18u,
                  "active sNaN sum returns canonical NaN and accrues NV");
        }
    }

    for (const unsigned funct6 : {0x33u, 0x31u}) {
        configure_add(m, 2u);
        m.regs().v.csr.vl = 1;
        put(m, seed, 0, 64, 0x3FF0000000000000ull);
        put(m, src, 0, 32, 0xFFC12345u);
        m.regs().f.fcsr = 0x08u;
        check(!execute(m, vfwredsum_inst(funct6, d, seed, src)) &&
                  get(m, d, 0, 64) == 0x7FF8000000000000ull &&
                  (m.regs().f.fcsr & 0x1Fu) == 0x08u,
              "widening active qNaN sum returns canonical binary64 NaN");

        configure_add(m, 2u);
        m.regs().v.csr.vl = 1;
        put(m, seed, 0, 64, 0x3FF0000000000000ull);
        put(m, src, 0, 32, 0xFF812345u);
        m.regs().f.fcsr = 0x08u;
        check(!execute(m, vfwredsum_inst(funct6, d, seed, src)) &&
                  get(m, d, 0, 64) == 0x7FF8000000000000ull &&
                  (m.regs().f.fcsr & 0x1Fu) == 0x18u,
              "widening active sNaN sum returns canonical NaN and accrues NV");
    }
}

CVMT_CASE(vector_float_vfwredsum_legality_and_static_gating) {
    vm_vf m{code};
    configure_add(m, 3);
    const auto bad_sew = execute(m, vfwredsum_inst(0x33, 8, 9, 16));
    configure_add(m, 2);
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 1;
    const auto bad_vstart = execute(m, vfwredsum_inst(0x33, 8, 9, 16));
    configure_add(m, 2);
    m.regs().v.csr.vl = 1;
    const auto bad_funct = execute(m, vfwredsum_inst(0x3B, 8, 9, 16));
    const auto bad_funct3 = execute(m, vfwredsum_inst(0x33, 8, 9, 16, true, 0));
    check(bad_sew && std::holds_alternative<cvm2::illegal_instruction>(*bad_sew),
          "widening reductions reject SEW=64");
    check(bad_vstart && std::holds_alternative<cvm2::illegal_instruction>(*bad_vstart) &&
              m.regs().v.csr.vstart == 0,
          "widening reductions trap with vstart reset to zero");
    check(bad_funct && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct),
          "widening reductions reject unallocated funct6");
    check(bad_funct3 && std::holds_alternative<cvm2::illegal_instruction>(*bad_funct3),
          "widening reductions reject unregistered funct3");

    vm_v_only no_f{code};
    vm_vf_without_d no_d{code};
    vm_without_v no_v{code};
    const auto no_f_trap = execute(no_f, vfwredsum_inst(0x33, 8, 9, 16));
    const auto no_d_trap = execute(no_d, vfwredsum_inst(0x31, 8, 9, 16));
    const auto no_v_trap = execute(no_v, vfwredsum_inst(0x33, 8, 9, 16));
    check(no_f_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_f_trap) &&
              no_d_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_d_trap) &&
              no_v_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_v_trap),
          "widening reduction is statically gated on V+F+D");
}
CVMT_CASE(vector_float_generated_overflow_underflow_flags_preserve_frm) {
    vm_vf m{code};
    constexpr unsigned d = 8, a = 12, b = 16;
    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = (2u << 5) | 0x08u; // RDN and preexisting DZ.
    put(m, a, 0, 32, 0x7F7FFFFFu);
    put(m, b, 0, 32, 0x7F7FFFFFu);
    check(!execute(m, vfadd_inst(1, d, a, b)), "vector add overflows binary32");
    check(get(m, d, 0, 32) == 0x7F7FFFFFu && (m.regs().f.fcsr & 0x1Fu) == 0x0Du &&
              ((m.regs().f.fcsr >> 5) & 7u) == 2u,
          "overflow raises OF|NX, preserves old DZ, and leaves frm unchanged");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = 0x10u; // RNE and preexisting NV.
    put(m, a, 0, 32, 0x00000001u); // Smallest positive subnormal.
    put(m, b, 0, 32, 0x3F000000u); // 0.5.
    check(!execute(m, vfmul_inst(1, d, a, b)), "vector multiply underflows inexactly");
    check(get(m, d, 0, 32) == 0 && (m.regs().f.fcsr & 0x1Fu) == 0x13u &&
              ((m.regs().f.fcsr >> 5) & 7u) == 0u,
          "tiny inexact result raises UF|NX, preserves old NV, and leaves frm unchanged");
}


CVMT_CASE(vector_float_masked_v0_source_conflicts) {
    vm_vf m{code};
    auto illegal = [](const auto& trap) {
        return trap && std::holds_alternative<cvm2::illegal_instruction>(*trap);
    };

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().v.reg[0] = {0, 0}; // Real v0 mask with the lane turned off.
    check(!execute(m, vfadd_inst(1, 8, 12, 16, false)),
          "masked arithmetic accepts a separate source when the v0 lane is off");
    check(illegal(execute(m, vfadd_inst(1, 8, 12, 0, false))) &&
              illegal(execute(m, vfadd_inst(1, 8, 0, 16, false))),
          "masked vv arithmetic rejects either vector source in v0 even when masked off");
    check(!execute(m, vfadd_inst(1, 8, 12, 0, true)),
          "unmasked arithmetic permits v0 as a vector source");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().v.reg[0] = {0, 0};
    check(illegal(execute(m, vf_fused_inst(0x2C, 1, 8, 12, 0, false))) &&
              !execute(m, vf_fused_inst(0x2C, 1, 8, 12, 0, true)),
          "fused operations reject masked v0 data and accept the same unmasked source");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().v.reg[0] = {0, 0};
    check(illegal(execute(m, vfwmul_inst(1, 8, 12, 0, false))) &&
              !execute(m, vfwmul_inst(1, 8, 12, 0, true)),
          "widening multiply rejects a masked v0 source and accepts it with vm=1");
    const auto wide_add = [](unsigned operand, unsigned vs2, bool vm) {
        return (0x30u << 26) | ((vs2 & 31u) << 20) | ((operand & 31u) << 15) |
               (1u << 12) | (static_cast<std::uint32_t>(vm) << 25) | (8u << 7) | 0x57u;
    };
    check(illegal(execute(m, wide_add(12, 0, false))) &&
              illegal(execute(m, wide_add(0, 16, false))) &&
              !execute(m, wide_add(0, 16, true)),
          "widening arithmetic checks both vector sources while scalar wide forms remain distinct");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().v.reg[0] = {0, 0};
    check(illegal(execute(m, vfredosum_inst(8, 9, 0, false))) &&
              illegal(execute(m, vfredosum_inst(8, 0, 12, false))) &&
              !execute(m, vfredosum_inst(8, 9, 0, true)),
          "masked reductions reject v0 as either vector source and unmasked reductions allow it");

    vm half{code};
    configure(half);
    half.regs().v.csr.vl = 1;
    half.regs().v.reg[0] = {0, 0};
    put(half, 12, 0, 16, 0x3C00);
    check(illegal(execute(half, convert_inst(0x0C, 8, 0, false))) &&
              !execute(half, convert_inst(0x0C, 8, 0, true)),
          "Zvfhmin widening conversion rejects masked v0 data and permits vm=1");

    configure(half);
    half.regs().v.csr.vtype = (2u << 3); // SEW=32 for narrowing conversion.
    half.regs().v.csr.vl = 1;
    half.regs().v.reg[0] = {0, 0};
    check(illegal(execute(half, convert_inst(0x14, 8, 0, false))) &&
              !execute(half, convert_inst(0x14, 8, 0, true)),
          "narrowing conversion rejects masked v0 source and permits vm=1");
}

// Covers the 12 integer<->FP widening/narrowing selectors: 8-11, 14-19, and 22-23.
CVMT_CASE(vector_float_integer_fp_conversion_selectors_8_11_14_19_22_23) {
    vm_vf m{code};

    // Widening: e32 integer/FP source to e64 FP/integer destination.
    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    put(m, vs2, 0, 32, 0x3FC00000u); // 1.5f
    check(!execute(m, convert_inst(8)), "vfwcvt.xu.f.v executes");
    check(get(m, vd, 0, 64) == 2 && (m.regs().f.fcsr & 0x1Fu) == 1u,
          "unsigned widening FP-to-integer rounds by frm and raises NX");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    put(m, vs2, 0, 32, 0xC0200000u); // -2.5f
    check(!execute(m, convert_inst(9)), "vfwcvt.x.f.v executes");
    check(get(m, vd, 0, 64) == ~std::uint64_t{1} &&
              (m.regs().f.fcsr & 0x1Fu) == 1u,
          "signed widening FP-to-integer rounds -2.5 to -2 and raises NX");

    for (const unsigned selector : {10u, 11u}) {
        configure_add(m, 2u);
        m.regs().v.csr.vl = 1;
        put(m, vs2, 0, 32, 0x01000001u); // 16,777,217
        check(!execute(m, convert_inst(selector)), "widening integer-to-FP conversion executes");
        check(get(m, vd, 0, 64) == 0x4170000010000000ull &&
                  (m.regs().f.fcsr & 0x1Fu) == 0,
              "signed and unsigned 32-to-64 conversion preserves the exact integer");
    }
    for (const unsigned selector : {14u, 15u}) {
        configure_add(m, 2u);
        m.regs().v.csr.vl = 1;
        put(m, vs2, 0, 32, 0x40700000u); // 3.75f
        check(!execute(m, convert_inst(selector)), "widening RTZ FP-to-integer conversion executes");
        check(get(m, vd, 0, 64) == 3 && (m.regs().f.fcsr & 0x1Fu) == 1u,
              "widening RTZ selectors truncate to 3 and accrue NX");
    }

    // Narrowing from e64 to e32, including the RTZ-only selectors.
    for (const unsigned selector : {16u, 17u, 22u, 23u}) {
        configure_add(m, 2u);
        m.regs().v.csr.vl = 1;
        put(m, vs2, 0, 64, 0x400E000000000000ull); // 3.75
        check(!execute(m, convert_inst(selector)), "narrowing FP-to-integer conversion executes");
        const auto expected = selector >= 22u ? 3u : 4u;
        check(get(m, vd, 0, 32) == expected &&
                  (m.regs().f.fcsr & 0x1Fu) == 1u,
              "signed/unsigned narrowing and RTZ selectors produce correct result and NX");
    }

    for (const unsigned selector : {18u, 19u}) {
        configure_add(m, 2u);
        m.regs().v.csr.vl = 1;
        put(m, vs2, 0, 64, 0x0000000100000001ull); // 2^32 + 1
        check(!execute(m, convert_inst(selector)), "narrowing integer-to-FP conversion executes");
        check(get(m, vd, 0, 32) == 0x4F800000u &&
                  (m.regs().f.fcsr & 0x1Fu) == 1u,
              "64-to-32 conversion uses the full integer source and rounds exactly");
    }
}

CVMT_CASE(vector_float_narrow_fp_integer_signed_unsigned_saturation_boundaries) {
    vm_vf m{code};
    struct boundary_case {
        unsigned selector;
        std::uint32_t input;
        std::uint16_t expected;
        bool reserved_frm;
    };
    constexpr std::array<boundary_case, 4> cases{{
        {16u, 0x47800000u, 0xFFFFu, false}, // unsigned RNE: +65536 -> UINT16_MAX
        {17u, 0xC7800000u, 0x8000u, false}, // signed RNE: -65536 -> INT16_MIN
        {22u, 0xC7800000u, 0x0000u, true},  // unsigned RTZ: negative -> zero
        {23u, 0x47800000u, 0x7FFFu, true},  // signed RTZ: +65536 -> INT16_MAX
    }};

    for (const auto& test : cases) {
        configure_add(m, 1u); // e16 destination, binary32 source
        m.regs().v.csr.vl = 1;
        m.regs().f.fcsr = test.reserved_frm ? (5u << 5) : 0u;
        put(m, vs2, 0, 32, test.input);

        check(!execute(m, convert_inst(test.selector)),
              std::format("narrow FP-to-integer selector {} saturates an out-of-range input", test.selector));
        check(get(m, vd, 0, 16) == test.expected && (m.regs().f.fcsr & 0x1Fu) == 0x10u,
              std::format("selector {} returns signedness-correct saturation and raises NV", test.selector));
        if (test.reserved_frm)
            check(((m.regs().f.fcsr >> 5) & 7u) == 5u,
                  std::format("fixed-RTZ selector {} preserves reserved frm", test.selector));
    }
}

CVMT_CASE(vector_float_vfncvt_round_to_odd_ignores_frm) {
    vm_vf m{code};
    configure_add(m, 2u); // e32 destination, e64 source
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = (2u << 5) | 0x08u; // RDN plus a sticky DZ flag
    put(m, vs2, 0, 64, 0x3FF0000010000000ull); // exact midpoint above 1.0f
    check(!execute(m, convert_inst(21)), "vfncvt.rod.f.f.w executes");
    check(get(m, vd, 0, 32) == 0x3F800001u,
          "round-to-odd sets the low bit for an inexact narrowed result");
    check((m.regs().f.fcsr & 0x1Fu) == 0x09u && ((m.regs().f.fcsr >> 5) & 7u) == 2u,
          "round-to-odd accrues NX while preserving frm and prior sticky flags");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = 5u << 5; // reserved frm is ignored by ROD
    put(m, vs2, 0, 64, 0x3FF0000010000000ull);
    check(!execute(m, convert_inst(21)) && get(m, vd, 0, 32) == 0x3F800001u &&
              ((m.regs().f.fcsr >> 5) & 7u) == 5u,
          "round-to-odd ignores reserved frm and leaves the frm field unchanged");
}
CVMT_CASE(vector_float_vfncvt_round_to_odd_overflow_saturates_and_accrues_flags) {
    vm_vf m{code};
    configure_add(m, 2u); // e32 destination, e64 source.
    m.regs().v.csr.vl = 2;
    m.regs().f.fcsr = (6u << 5) | 0x08u; // Reserved frm is ignored; preserve sticky DZ.
    put(m, vs2, 0, 64, 0x7E37E43C8800759Cull); // Positive finite value above f32 range.
    put(m, vs2, 1, 64, 0xFE37E43C8800759Cull); // Negative finite value above f32 range.

    check(!execute(m, convert_inst(21)),
          "round-to-odd narrows finite values outside the destination range");
    check(get(m, vd, 0, 32) == 0x7F7FFFFFu && get(m, vd, 1, 32) == 0xFF7FFFFFu,
          "round-to-odd overflow returns the largest finite result with the input sign");
    check((m.regs().f.fcsr & 0x1Fu) == 0x0Du &&
              ((m.regs().f.fcsr >> 5) & 7u) == 6u,
          "round-to-odd overflow accrues OF|NX, preserves sticky DZ, and leaves reserved frm unchanged");
}
CVMT_CASE(vector_float_zvfhmin_narrowing_conversion_subset) {
    vm m{code};
    configure(m); // SEW=16 selects Zvfhmin binary16 narrowing.
    m.regs().v.csr.vl = 1;
    put(m, vs2, 0, 32, 0x3F801000u); // 1 + 2^-11, an inexact half-precision midpoint.

    check(!execute(m, convert_inst(0x14)),
          "Zvfhmin enables the specified vfncvt.f.f.w binary32-to-binary16 conversion");
    check(get(m, vd, 0, 16) == 0x3C00u && (m.regs().f.fcsr & 0x1Fu) == 1u,
          "ordinary narrowing uses RNE at the midpoint and accrues NX");

    const auto round_to_odd = execute(m, convert_inst(0x15));
    check(round_to_odd && std::holds_alternative<cvm2::illegal_instruction>(*round_to_odd),
          "Zvfhmin alone does not enable the separately encoded vfncvt.rod.f.f.w form");
}

CVMT_CASE(vector_float_integer_fp_rounding_mask_vstart_tail_and_frm) {
    vm_vf m{code};
    configure_add(m, 2u, 0u, 1u, 1u); // e32, vta=1, vma=1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0010u, 0}; // lane 1 active; lane 2 masked
    put(m, vs2, 0, 32, 0x7F800001u); // prestart sNaN must not raise NV
    put(m, vs2, 1, 32, 0x3FC00000u); // active 1.5 -> 2, NX
    put(m, vs2, 2, 32, 0x7F800001u); // masked sNaN must not raise NV
    put(m, vd, 0, 64, 0x1122334455667788ull);
    check(!execute(m, convert_inst(8, vd, vs2, false)),
          "widening integer conversion obeys mask and vstart");
    check(get(m, vd, 0, 64) == 0x1122334455667788ull && get(m, vd, 1, 64) == 2 &&
              get(m, vd, 2, 64) == ~std::uint64_t{0} && get(m, vd, 3, 64) == ~std::uint64_t{0},
          "prestart is preserved, active lane converts, masked lane and tail are agnostic");
    check((m.regs().f.fcsr & 0x1Fu) == 1u && m.regs().v.csr.vstart == 0,
          "only the active inexact lane raises NX and successful execution clears vstart");

    configure_add(m, 2u);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = 5u << 5;
    put(m, vs2, 0, 32, 0x40700000u); // 3.75f
    const auto bad_frm = execute(m, convert_inst(10));
    check(bad_frm && std::holds_alternative<cvm2::illegal_instruction>(*bad_frm),
          "dynamic-rounding integer-to-FP conversion rejects reserved frm");
    check(!execute(m, convert_inst(14)) && get(m, vd, 0, 64) == 3 &&
              ((m.regs().f.fcsr >> 5) & 7u) == 5u,
          "fixed-RTZ conversion ignores reserved frm and preserves it");
}
CVMT_CASE(vector_float_integer_narrow_overlap_forces_masked_and_tail_agnostic) {
    vm_vf m{code};
    configure_add(m, 1u, 0u, 0u, 0u); // e16, vma=vta=0; source EEW is 32.
    m.regs().v.csr.vl = 3;
    m.regs().v.reg[0] = {0b101u, 0}; // lanes 0 and 2 active.
    put(m, 8, 0, 32, 0x3FC00000u); // 1.5 -> 1 under RTZ.
    put(m, 8, 1, 32, 0x40000000u); // masked lane.
    put(m, 8, 2, 32, 0x40700000u); // 3.75 -> 3 under RTZ.
    put(m, 8, 3, 32, 0x40800000u); // tail lane.

    check(!execute(m, convert_inst(22, 8, 8, false)),
          "same-base integer narrowing executes with predication");
    check(get(m, 8, 0, 16) == 1u && get(m, 8, 2, 16) == 3u,
          "integer narrowing overlap converts active lanes from the saved source");
    check(get(m, 8, 1, 16) == 0xFFFFu && get(m, 8, 3, 16) == 0xFFFFu,
          "integer narrowing overlap forces masked and tail destination lanes agnostic");
}
CVMT_CASE(vector_float_narrow_integer_invalid_flags_accumulate_across_lanes) {
    vm_vf m{code};
    configure_add(m, 1u); // SEW=16: f32 source narrows to a 16-bit integer.
    m.regs().v.csr.vl = 2;
    put(m, vs2, 0, 32, 0x3FC00000u); // 1.5 -> NX
    put(m, vs2, 1, 32, 0x47C35000u); // 100,000 -> signed 16-bit overflow
    check(!execute(m, convert_inst(17)), "vfncvt.x.f.w executes over multiple lanes");
    check(get(m, vd, 0, 16) == 2 && get(m, vd, 1, 16) == 0x7FFFu,
          "narrow signed conversion rounds then saturates out-of-range values");
    check((m.regs().f.fcsr & 0x1Fu) == 0x11u,
          "NV from an invalid lane preserves NX accrued by an earlier lane");
}

CVMT_CASE(vector_float_int_fp_widening_overlap_snapshots_source) {
    vm_vf m{code};
    configure_add(m, 2u, 1u); // e32,m2 -> e64,m4
    m.regs().v.csr.vl = 5;
    // Legal widening overlap: source group v10-v11 occupies the high part of v8-v11.
    for (unsigned lane = 0; lane < 5; ++lane)
        put(m, 10, lane, 32, 0x3F800000u + (lane << 23));
    check(!execute(m, convert_inst(8, 8, 10)),
          "widening conversion accepts overlap in the destination high registers");
    check(get(m, 8, 0, 64) == 1 && get(m, 8, 1, 64) == 2 &&
              get(m, 9, 0, 64) == 4 && get(m, 9, 1, 64) == 8 &&
              get(m, 10, 0, 64) == 16,
          "widening conversion reads the original source through legal overlap");
}

CVMT_CASE(vector_float_integer_fp_e16_signedness_and_rtz_forms) {
    vm_vf m{code};

    configure_add(m, 1u); // e16 integer source widens to binary32.
    m.regs().v.csr.vl = 1;
    put(m, vs2, 0, 16, 0xFFF9u); // signed -7
    check(!execute(m, convert_inst(11)), "signed e16 integer-to-FP32 conversion executes");
    check(get(m, vd, 0, 32) == 0xC0E00000u && (m.regs().f.fcsr & 0x1Fu) == 0,
          "signed widening preserves the negative int16 value exactly");

    configure_add(m, 1u); // e16 integer destination narrows from binary32.
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = 0x08u; // Preserve accrued DZ.
    put(m, vs2, 0, 32, 0x40700000u); // 3.75 -> 4 under RNE.
    check(!execute(m, convert_inst(16)), "unsigned FP32-to-e16 conversion executes");
    check(get(m, vd, 0, 16) == 4u && (m.regs().f.fcsr & 0x1Fu) == 0x09u,
          "unsigned narrowing rounds with frm, accrues NX, and preserves DZ");

    configure_add(m, 1u);
    m.regs().v.csr.vl = 1;
    m.regs().f.fcsr = (5u << 5) | 0x08u; // Reserved frm is ignored by RTZ.
    put(m, vs2, 0, 32, 0xC0700000u); // -3.75 -> -3.
    check(!execute(m, convert_inst(23)), "signed e16 RTZ FP-to-integer conversion executes");
    check(get(m, vd, 0, 16) == 0xFFFDu && (m.regs().f.fcsr & 0x1Fu) == 0x09u &&
              ((m.regs().f.fcsr >> 5) & 7u) == 5u,
          "signed RTZ narrowing truncates toward zero, accrues NX, and preserves frm and DZ");
}
CVMT_CASE(vector_float_integer_fp_half_conversions_require_full_zvfh) {
    vm m{code}; // V+F+D+Zvfhmin, without full Zvfh.
    configure(m);
    m.regs().v.csr.vl = 1;
    put(m, vs2, 0, 16, 0x3C00u);
    const auto half_to_int = execute(m, convert_inst(8));
    check(half_to_int && std::holds_alternative<cvm2::illegal_instruction>(*half_to_int),
          "FP16-to-integer conversion is unavailable with Zvfhmin alone");

    configure(m);
    m.regs().v.csr.vtype = 1u << 3; // e16 integer source, e32 FP destination.
    m.regs().v.csr.vl = 1;
    put(m, vs2, 0, 16, 7);
    check(!execute(m, convert_inst(10)) && get(m, vd, 0, 32) == 0x40E00000u,
          "integer-to-FP32 widening remains available with Zvfhmin alone");
}
int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
