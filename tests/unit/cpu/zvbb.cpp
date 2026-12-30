// Zvbb vector bitmanip: encoding gates, element semantics, and vector policies.
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <format>
#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {
    namespace isa = cvm2::isa;
    using cvm2test::check;
    constexpr std::uint64_t pc0 = 0x1000;

    constexpr std::uint32_t opv(unsigned vd, unsigned vs1, unsigned vs2,
                                unsigned funct3, unsigned funct6, bool vm = true) {
        return (funct6 << 26) | (static_cast<unsigned>(vm) << 25) |
               (vs2 << 20) | (vs1 << 15) | (funct3 << 12) | (vd << 7) | 0x57u;
    }

    template <class... Ext>
    auto start(std::uint32_t inst, unsigned sew_code, unsigned lmul_code,
               std::uint64_t vl, std::uint64_t vtype_extra = 0) {
        cvm2::test_vm<Ext...> m{0x4000};
        m.regs().pc = static_cast<decltype(m.regs().pc)>(pc0);
        if constexpr (cvm2::detail::reg::has_vreg<typename cvm2::test_vm<Ext...>::regs_t>::value) {
            m.regs().v.csr.vtype = lmul_code | (sew_code << 3) | vtype_extra;
            m.regs().v.csr.vl = vl;
        }
        m.mem().template store<std::uint32_t>(pc0, inst);
        return m;
    }

    template <class M>
    bool step_ok(M& m) { return !m.step(); }
}

CVMT_CASE(zvbb_static_gating) {
    using plain = cvm2::vcpu<isa::rv64i>;
    using v_only = cvm2::vcpu<isa::rv64i, isa::v>;
    using enabled = cvm2::vcpu<isa::rv64i, isa::v, isa::zvbb>;
    const auto vandn = opv(2, 3, 4, 0, 0x01);
    check(sizeof(typename v_only::regs_t) == sizeof(typename enabled::regs_t),
          "Zvbb 不增加独立寄存器状态");
    check(sizeof(enabled::inst_map) > sizeof(v_only::inst_map),
          "Zvbb 仅在 V+Zvbb 同时开启时增加静态分派表");
    check(sizeof(v_only::regs_t) == sizeof(enabled::regs_t),
          "Zvbb 不增加寄存器状态");
    check(sizeof(v_only::inst_map) > sizeof(plain::inst_map),
          "V-only 增加 V 分派表项");
    check(sizeof(enabled::inst_map) > sizeof(v_only::inst_map),
          "只有 V+Zvbb 增加 Zvbb 分派表项");
    check(cvm2::detail::exec::lookup(v_only::inst_map, vandn) == nullptr,
          "V-only 不注册 Zvbb");
    check(cvm2::detail::exec::lookup(enabled::inst_map, vandn) != nullptr,
          "V+Zvbb 注册 vandn");
}

CVMT_CASE(zvbb_logic_rotate_and_unary) {
    auto m = start<isa::rv64i, isa::v, isa::zvbb>(opv(4, 3, 2, 0, 0x01), 0, 0, 4);
    auto& v = m.regs().v;
    for (unsigned i = 0; i < 4; ++i) {
        cvm2::detail::exec::vector::set_element(v, 2, i, 8, 0xF0u | i);
        cvm2::detail::exec::vector::set_element(v, 3, i, 8, 0x0Fu | (i << 4));
    }
    check(step_ok(m), "vandn.vv executes");
    check(cvm2::detail::exec::vector::element(v, 4, 0, 8) == 0xF0,
          "vandn.vv computes vs2 & ~vs1");

    auto r = start<isa::rv64i, isa::v, isa::zvbb>(opv(5, 1, 6, 4, 0x14), 0, 0, 1);
    r.regs().x.st(1, 4);
    cvm2::detail::exec::vector::set_element(r.regs().v, 6, 0, 8, 0x81);
    check(step_ok(r), "vror.vx executes");
    check(cvm2::detail::exec::vector::element(r.regs().v, 5, 0, 8) == 0x18,
          "vror uses SEW-masked amount and rotates across the element");

    auto unary = start<isa::rv64i, isa::v, isa::zvbb>(opv(7, 10, 6, 2, 0x12), 3, 0, 1);
    cvm2::detail::exec::vector::set_element(unary.regs().v, 6, 0, 64, 1ull << 63);
    check(step_ok(unary), "vbrev.v executes at e64");
    check(cvm2::detail::exec::vector::element(unary.regs().v, 7, 0, 64) == 1,
          "vbrev.v preserves all 64 result bits");

    auto invalid = start<isa::rv64i, isa::v, isa::zvbb>(opv(5, 11, 6, 2, 0x12), 0, 0, 0);
    const auto trap = invalid.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "reserved unary selector traps even when VL=0");
}


CVMT_CASE(zvbb_masked_sources_cannot_alias_v0_at_different_eew) {
    auto vs2_v0 = start<isa::rv64i, isa::v, isa::zvbb>(
        opv(8, 12, 0, 0, 0x01, false), 0, 0, 1);
    auto trap = vs2_v0.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked vandn rejects v0 as vs2 because mask and data reads use different EEWs");

    auto vs1_v0 = start<isa::rv64i, isa::v, isa::zvbb>(
        opv(8, 0, 12, 0, 0x01, false), 0, 0, 1);
    trap = vs1_v0.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked vandn rejects v0 as vs1 because mask and data reads use different EEWs");

    auto unmasked_v0 = start<isa::rv64i, isa::v, isa::zvbb>(
        opv(8, 12, 0, 0, 0x01), 0, 0, 1);
    cvm2::detail::exec::vector::set_element(unmasked_v0.regs().v, 0, 0, 8, 0xF0);
    cvm2::detail::exec::vector::set_element(unmasked_v0.regs().v, 12, 0, 8, 0x0F);
    check(step_ok(unmasked_v0), "unmasked vandn permits v0 as a data source");
    check(cvm2::detail::exec::vector::element(unmasked_v0.regs().v, 8, 0, 8) == 0xF0,
          "unmasked vandn reads the v0 data element normally");
}

CVMT_CASE(zvbb_count_operations_cover_zero_and_element_boundaries) {
    for (const unsigned sew : {8u, 16u, 32u, 64u}) {
        const unsigned sew_code = sew == 8 ? 0u : sew == 16 ? 1u : sew == 32 ? 2u : 3u;
        const std::uint64_t mask = sew == 64 ? ~std::uint64_t{0}
                                               : (std::uint64_t{1} << sew) - 1u;
        for (const std::uint64_t source : std::array<std::uint64_t, 5>{
                                           std::uint64_t{0}, std::uint64_t{1},
                                           std::uint64_t{1} << (sew - 1u), mask,
                                           mask & 0x5555'5555'5555'5555ull}) {
            auto run = [&](unsigned selector) {
                auto m = start<isa::rv64i, isa::v, isa::zvbb>(
                    opv(5, selector, 6, 2, 0x12), sew_code, 0, 1);
                cvm2::detail::exec::vector::set_element(m.regs().v, 6, 0, sew, source);
                check(step_ok(m), "Zvbb count operation executes on zero and boundary values");
                return cvm2::detail::exec::vector::element(m.regs().v, 5, 0, sew);
            };
            const unsigned expected_clz = source == 0 ? sew :
                static_cast<unsigned>(std::countl_zero(source) - (64u - sew));
            const unsigned expected_ctz = source == 0 ? sew :
                static_cast<unsigned>(std::countr_zero(source));
            check(run(12) == expected_clz, "vclz matches width-limited leading-zero count");
            check(run(13) == expected_ctz, "vctz matches width-limited trailing-zero count");
            check(run(14) == static_cast<std::uint64_t>(std::popcount(source)),
                  "vcpop matches population count");
        }
    }
}

CVMT_CASE(zvkt_zvbb_ctz_and_popcount_boundaries_all_widths) {
    for (const unsigned sew : {8u, 16u, 32u, 64u}) {
        const unsigned sew_code = sew == 8 ? 0u : sew == 16 ? 1u : sew == 32 ? 2u : 3u;
        const std::uint64_t mask = sew == 64 ? ~std::uint64_t{0}
                                               : (std::uint64_t{1} << sew) - 1u;
        const std::array<std::uint64_t, 5> sources{{
            0, 1, std::uint64_t{1} << (sew - 1u), mask,
            mask & 0x5555'5555'5555'5555ull}};
        for (const unsigned selector : {13u, 14u}) { // vctz.v, vcpop.v
            auto m = start<isa::rv64i, isa::v, isa::zvbb, isa::zvkt>(
                opv(5, selector, 6, 2, 0x12), sew_code, 0,
                static_cast<unsigned>(sources.size()));
            for (unsigned lane = 0; lane < sources.size(); ++lane)
                cvm2::detail::exec::vector::set_element(m.regs().v, 6, lane, sew, sources[lane]);
            check(step_ok(m), "Zvkt count-leading-independent unary handler executes");
            for (unsigned lane = 0; lane < sources.size(); ++lane) {
                const auto source = sources[lane];
                const auto expected = selector == 13
                    ? static_cast<std::uint64_t>(source == 0 ? sew : std::countr_zero(source))
                    : static_cast<std::uint64_t>(std::popcount(source));
                check(cvm2::detail::exec::vector::element(m.regs().v, 5, lane, sew) == expected,
                      std::format("Zvkt unary count selector={} SEW={} lane={}", selector, sew, lane));
            }
        }
    }
}

CVMT_CASE(zvkt_zvbb_bit_reverse_boundaries_all_widths) {
    constexpr unsigned vd = 5, vs2 = 6;
    for (const unsigned sew : {8u, 16u, 32u, 64u}) {
        const unsigned sew_code = sew == 8 ? 0u : sew == 16 ? 1u : sew == 32 ? 2u : 3u;
        const std::uint64_t mask = sew == 64 ? ~std::uint64_t{0}
                                               : (std::uint64_t{1} << sew) - 1u;
        const std::array<std::uint64_t, 4> sources{{
            0, mask, std::uint64_t{1} << (sew - 1u),
            mask & 0x96A5'3CC3'6996'5AA5ull}};

        const auto reverse_bits = [sew](std::uint64_t value) {
            std::uint64_t result = 0;
            for (unsigned bit = 0; bit < sew; ++bit)
                result |= ((value >> bit) & 1u) << (sew - 1u - bit);
            return result;
        };
        const auto reverse_byte_bits = [](std::uint64_t value) {
            std::uint64_t result = 0;
            for (unsigned byte = 0; byte < 8; ++byte) {
                const auto input = static_cast<std::uint8_t>(value >> (byte * 8u));
                std::uint8_t reversed = 0;
                for (unsigned bit = 0; bit < 8; ++bit)
                    reversed |= static_cast<std::uint8_t>(((input >> bit) & 1u) << (7u - bit));
                result |= static_cast<std::uint64_t>(reversed) << (byte * 8u);
            }
            return result;
        };
        const auto reverse_bytes = [sew](std::uint64_t value) {
            std::uint64_t result = 0;
            for (unsigned byte = 0; byte < sew / 8u; ++byte)
                result |= ((value >> (byte * 8u)) & 0xffu) << (sew - 8u - byte * 8u);
            return result;
        };

        for (const unsigned selector : {10u, 8u, 9u}) { // vbrev, vbrev8, vrev8
            auto m = start<isa::rv64i, isa::v, isa::zvbb, isa::zvkt>(
                opv(vd, selector, vs2, 2, 0x12), sew_code, 0,
                static_cast<std::uint64_t>(sources.size()));
            for (unsigned lane = 0; lane < sources.size(); ++lane)
                cvm2::detail::exec::vector::set_element(m.regs().v, vs2, lane, sew, sources[lane]);
            check(step_ok(m), "Zvkt bit-reverse unary operation executes at each SEW");
            for (unsigned lane = 0; lane < sources.size(); ++lane) {
                const auto source = sources[lane] & mask;
                const auto expected = selector == 10 ? reverse_bits(source)
                    : selector == 8 ? reverse_byte_bits(source) & mask
                                    : reverse_bytes(source);
                check(cvm2::detail::exec::vector::element(m.regs().v, vd, lane, sew) == expected,
                      std::format("Zvkt bit-reverse selector={} SEW={} lane={}", selector, sew, lane));
            }
        }
    }
}

CVMT_CASE(zvkt_zvbb_count_mask_vstart_inplace) {
    auto m = start<isa::rv64i, isa::v, isa::zvbb, isa::zvkt>(
        opv(6, 12, 6, 2, 0x12, false), 0, 0, 4);
    auto& v = m.regs().v;
    v.csr.vstart = 1;
    v.reg[0][0] = 0b1100;
    constexpr std::array<std::uint8_t, 4> initial{0xA5, 0xB6, 0x01, 0x80};
    for (unsigned lane = 0; lane < initial.size(); ++lane)
        cvm2::detail::exec::vector::set_element(v, 6, lane, 8, initial[lane]);

    check(step_ok(m), "Zvkt-enabled vclz.v resumes with a mask and in-place overlap");
    check(cvm2::detail::exec::vector::element(v, 6, 0, 8) == 0xA5 &&
              cvm2::detail::exec::vector::element(v, 6, 1, 8) == 0xB6 &&
              cvm2::detail::exec::vector::element(v, 6, 2, 8) == 7 &&
              cvm2::detail::exec::vector::element(v, 6, 3, 8) == 0 &&
              v.csr.vstart == 0,
          "vclz preserves prestart/masked lanes, counts active lanes from the snapshot, and clears vstart");
}

CVMT_CASE(zvkt_zvbb_bit_reverse_mask_vstart_inplace) {
    constexpr unsigned vd_vs2 = 6;
    auto m = start<isa::rv64i, isa::v, isa::zvbb, isa::zvkt>(
        opv(vd_vs2, 8, vd_vs2, 2, 0x12, false), 0, 0, 4, 1u << 7); // vbrev8.v, e8, vma=1
    auto& v = m.regs().v;
    constexpr std::array<std::uint8_t, 4> initial{0xA5, 0x96, 0x3C, 0x81};
    for (unsigned lane = 0; lane < initial.size(); ++lane)
        cvm2::detail::exec::vector::set_element(v, vd_vs2, lane, 8, initial[lane]);
    v.reg[0][0] = 0b1011; // lane 2 masked off; lanes 1 and 3 active after vstart
    v.csr.vstart = 1;

    check(step_ok(m), "Zvkt vbrev8 resumes in place with mixed mask lanes");
    check(cvm2::detail::exec::vector::element(v, vd_vs2, 0, 8) == initial[0] &&
              cvm2::detail::exec::vector::element(v, vd_vs2, 1, 8) == 0x69 &&
              cvm2::detail::exec::vector::element(v, vd_vs2, 2, 8) == 0xFF &&
              cvm2::detail::exec::vector::element(v, vd_vs2, 3, 8) == 0x81 &&
              v.csr.vstart == 0,
          "vbrev8 snapshots aliased data, preserves prestart, applies vma to masked lanes, and clears vstart");
}

CVMT_CASE(zvbb_all_instruction_forms) {
    auto scalar_case = [](std::uint32_t inst, std::uint64_t src, std::uint64_t scalar,
                          std::uint64_t expected, unsigned sew_code = 0) {
        auto m = start<isa::rv64i, isa::v, isa::zvbb>(inst, sew_code, 0, 1);
        m.regs().x.st(9, scalar);
        cvm2::detail::exec::vector::set_element(m.regs().v, 6, 0, 8u << sew_code, src);
        check(step_ok(m), "Zvbb scalar/immediate form executes");
        const auto got = cvm2::detail::exec::vector::element(m.regs().v, 5, 0, 8u << sew_code);
        check(got == expected, std::format("Zvbb scalar/immediate form result: inst={:#010x}, got={:#x}, expected={:#x}", inst, got, expected));
    };
    scalar_case(opv(5, 9, 6, 4, 0x01), 0xF3, 0x0F, 0xF0); // vandn.vx
    scalar_case(opv(5, 9, 6, 4, 0x15), 0x81, 9, 0x03); // vrol.vx, amount wraps modulo SEW

    const auto unary = [&](unsigned selector, std::uint64_t source, std::uint64_t expected,
                           unsigned sew_code) {
        auto m = start<isa::rv64i, isa::v, isa::zvbb>(
            opv(5, selector, 6, 2, 0x12), sew_code, 0, 1);
        cvm2::detail::exec::vector::set_element(m.regs().v, 6, 0, 8u << sew_code, source);
        check(step_ok(m), "Zvbb unary instruction executes");
        check(cvm2::detail::exec::vector::element(m.regs().v, 5, 0, 8u << sew_code) == expected,
              "Zvbb unary instruction result");
    };
    unary(10, 0x01, 0x80, 0);  // vbrev.v
    unary(8, 0x01, 0x80, 1);   // vbrev8.v on e16
    unary(9, 0x1234, 0x3412, 1); // vrev8.v
    unary(12, 0x01, 7, 0);     // vclz.v
    unary(14, 0xF3, 6, 0);     // vcpop.v
    unary(13, 0x10, 4, 0);     // vctz.v

    auto vv = start<isa::rv64i, isa::v, isa::zvbb>(opv(5, 7, 6, 0, 0x14), 0, 0, 1);
    cvm2::detail::exec::vector::set_element(vv.regs().v, 6, 0, 8, 0x81);
    cvm2::detail::exec::vector::set_element(vv.regs().v, 7, 0, 8, 1);
    check(step_ok(vv) && cvm2::detail::exec::vector::element(vv.regs().v, 5, 0, 8) == 0xC0,
          "vror.vv executes with per-element shift amounts");

    scalar_case(opv(5, 4, 6, 3, 0x14), 0x81, 4, 0x18); // vror.vi
    scalar_case(opv(5, 9, 6, 4, 0x14), 0x81, 4, 0x18); // vror.vx

    auto left = start<isa::rv64i, isa::v, isa::zvbb>(opv(5, 7, 6, 0, 0x15), 0, 0, 1);
    cvm2::detail::exec::vector::set_element(left.regs().v, 6, 0, 8, 0x81);
    cvm2::detail::exec::vector::set_element(left.regs().v, 7, 0, 8, 1);
    check(step_ok(left) && cvm2::detail::exec::vector::element(left.regs().v, 5, 0, 8) == 0x03,
          "vrol.vv executes with per-element shift amounts");

    auto wx = start<isa::rv64i, isa::v, isa::zvbb>(opv(8, 9, 4, 4, 0x35), 1, 0, 1);
    cvm2::detail::exec::vector::set_element(wx.regs().v, 4, 0, 16, 0x1234);
    wx.regs().x.st(9, 4);
    check(step_ok(wx), "vwsll.vx executes");
    check(cvm2::detail::exec::vector::element(wx.regs().v, 8, 0, 32) == 0x12340,
          "vwsll.vx shifts into 2*SEW destination");
    auto wi = start<isa::rv64i, isa::v, isa::zvbb>(opv(8, 4, 4, 3, 0x35), 1, 0, 1);
    cvm2::detail::exec::vector::set_element(wi.regs().v, 4, 0, 16, 0x1234);
    check(step_ok(wi) && cvm2::detail::exec::vector::element(wi.regs().v, 8, 0, 32) == 0x12340,
          "vwsll.vi uses an unsigned immediate shift amount");
}

CVMT_CASE(zvkt_zvbb_rotate_and_widening_shift_boundaries) {
    constexpr std::array<unsigned, 4> sew_codes{{0, 1, 2, 3}};
    constexpr std::array<std::uint64_t, 4> values{{0, 1, 0xAAAAAAAAAAAAAAAAull,
                                                    0xFFFFFFFFFFFFFFFFull}};
    constexpr unsigned vd = 8, vs1 = 12, vs2 = 16;
    const auto mask_for = [](unsigned width) {
        return width == 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << width) - 1u;
    };

    for (unsigned sew_code : sew_codes) {
        const unsigned sew = 8u << sew_code;
        const unsigned lmul = sew == 64 ? 1u : 0u;
        const unsigned width_mask = sew - 1u;
        const std::uint64_t source_mask = mask_for(sew);
        const std::array<std::uint64_t, 5> counts{{0, 1, sew - 1u, sew, sew + 1u}};
        for (unsigned form = 0; form < 3; ++form) {
            for (unsigned direction = 0; direction < 2; ++direction) {
                if (direction == 0 && form == 2) continue; // vrol has no .vi encoding.
                const unsigned funct6 = direction == 0 ? 0x15u : 0x14u;
                for (std::uint64_t raw_count : counts) {
                    if (form == 2 && raw_count > 31u) continue;
                    const unsigned funct3 = form == 0 ? 0u : form == 1 ? 4u : 3u;
                    const unsigned operand = form == 0 ? vs1 : form == 1 ? 9u :
                                             static_cast<unsigned>(raw_count);
                    auto m = start<isa::rv64i, isa::v, isa::zvbb, isa::zvkt>(
                        opv(vd, operand, vs2, funct3, funct6), sew_code, lmul, 1);
                    if (form == 1) m.regs().x.st(9, raw_count);
                    const std::uint64_t amount = raw_count & width_mask;
                    for (std::uint64_t raw_value : values) {
                        const std::uint64_t value = raw_value & source_mask;
                        cvm2::detail::exec::vector::set_element(m.regs().v, vs2, 0, sew, value);
                        if (form == 0)
                            cvm2::detail::exec::vector::set_element(m.regs().v, vs1, 0, sew, raw_count);
                        m.regs().pc = static_cast<decltype(m.regs().pc)>(pc0);
                        check(step_ok(m), std::format("Zvkt-enabled rotate boundary executes direction={} form={} SEW={} raw={}", direction, form, sew, raw_count));
                        const std::uint64_t reverse = (sew - amount) & width_mask;
                        const std::uint64_t expected = direction == 0
                            ? ((value << amount) | (value >> reverse)) & source_mask
                            : ((value >> amount) | (value << reverse)) & source_mask;
                        check(cvm2::detail::exec::vector::element(m.regs().v, vd, 0, sew) == expected,
                              std::format("Zvkt rotate direction={} form={} SEW={} amount={}",
                                          direction, form, sew, raw_count));
                    }
                }
            }
        }
    }

    for (unsigned sew_code = 0; sew_code < 3; ++sew_code) {
        const unsigned sew = 8u << sew_code;
        const unsigned out_sew = sew * 2u;
        const unsigned lmul = sew_code == 2 ? 1u : 0u;
        const std::uint64_t source_mask = mask_for(sew);
        const std::uint64_t output_mask = mask_for(out_sew);
        const std::array<std::uint64_t, 5> counts{{0, 1, out_sew - 1u, out_sew, out_sew + 1u}};
        for (unsigned form = 0; form < 3; ++form) {
            for (std::uint64_t raw_count : counts) {
                if (form == 2 && raw_count > 31u) continue;
                const unsigned funct3 = form == 0 ? 0u : form == 1 ? 4u : 3u;
                const unsigned operand = form == 0 ? vs1 : form == 1 ? 9u :
                                         static_cast<unsigned>(raw_count);
                auto m = start<isa::rv64i, isa::v, isa::zvbb, isa::zvkt>(
                    opv(vd, operand, vs2, funct3, 0x35), sew_code, lmul, 1);
                if (form == 1) m.regs().x.st(9, raw_count);
                const std::uint64_t amount = raw_count & (out_sew - 1u);
                for (std::uint64_t raw_value : values) {
                    const std::uint64_t value = raw_value & source_mask;
                    cvm2::detail::exec::vector::set_element(m.regs().v, vs2, 0, sew, value);
                    if (form == 0)
                        cvm2::detail::exec::vector::set_element(m.regs().v, vs1, 0, sew, raw_count);
                    m.regs().pc = static_cast<decltype(m.regs().pc)>(pc0);
                    check(step_ok(m), std::format("Zvkt-enabled widening shift boundary executes form={} SEW={} raw={}", form, sew, raw_count));
                    check(cvm2::detail::exec::vector::element(m.regs().v, vd, 0, out_sew) ==
                              ((value << amount) & output_mask),
                          std::format("Zvkt vwsll form={} SEW={} amount={}", form, sew, raw_count));
                }
            }
        }
    }
}

CVMT_CASE(zvbb_mask_vstart_tail_and_widen) {
    auto m = start<isa::rv64i, isa::v, isa::zvbb>(opv(4, 3, 2, 0, 0x15, false), 0, 0, 4, (1ull << 6) | (1ull << 7));
    auto& v = m.regs().v;
    v.csr.vstart = 1;
    v.reg[0][0] = 0b1010;
    for (unsigned i = 0; i < 4; ++i) {
        cvm2::detail::exec::vector::set_element(v, 2, i, 8, 0x81);
        cvm2::detail::exec::vector::set_element(v, 3, i, 8, 1);
        cvm2::detail::exec::vector::set_element(v, 4, i, 8, 0x55);
    }
    check(step_ok(m), "masked vrol.vv executes from vstart");
    check(cvm2::detail::exec::vector::element(v, 4, 0, 8) == 0x55,
          "vstart preserves prestart element");
    check(cvm2::detail::exec::vector::element(v, 4, 1, 8) == 0x03,
          "active masked element rotates");
    check(cvm2::detail::exec::vector::element(v, 4, 2, 8) == 0xFF,
          "vma makes masked-off element agnostic");
    check(cvm2::detail::exec::vector::element(v, 4, 4, 8) == 0xFF,
          "vta makes tail elements agnostic");
    check(v.csr.vstart == 0, "completed Zvbb operation clears vstart");

    auto w = start<isa::rv64i, isa::v, isa::zvbb>(opv(8, 3, 4, 0, 0x35), 1, 0, 2);
    cvm2::detail::exec::vector::set_element(w.regs().v, 4, 0, 16, 0x8001);
    cvm2::detail::exec::vector::set_element(w.regs().v, 4, 1, 16, 0x1234);
    cvm2::detail::exec::vector::set_element(w.regs().v, 3, 0, 16, 1);
    cvm2::detail::exec::vector::set_element(w.regs().v, 3, 1, 16, 15);
    check(step_ok(w), "vwsll.vv widens e16 inputs to e32 outputs");
    check(cvm2::detail::exec::vector::element(w.regs().v, 8, 0, 32) == 0x10002,
          "vwsll shifts in 2*SEW result width");
}

CVMT_CASE(zvbb_rv32_sew64_scalar_sign_extension) {
    auto m = start<isa::rv32i, isa::v, isa::zvbb>(opv(5, 9, 6, 4, 0x01), 3, 0, 1);
    m.regs().x.st(9, 0x80000000u);
    cvm2::detail::exec::vector::set_element(m.regs().v, 6, 0, 64, ~std::uint64_t{0});
    check(step_ok(m), "RV32 Zvbb scalar form sign-extends to SEW=64");
    check(cvm2::detail::exec::vector::element(m.regs().v, 5, 0, 64) == 0x000000007FFFFFFFull,
          "vandn.vx uses the scalar sign bit without data-dependent control flow");
}

CVMT_CASE(zvbb_dispatch_preserves_rvv_integer_extension) {
    auto m = start<isa::rv64i, isa::v, isa::zvbb>(opv(8, 6, 4, 2, 0x12), 1, 0, 4);
    m.regs().v.reg[4][0] = 0x0000000000000080ull;
    check(step_ok(m), "V integer extension dispatches with Zvbb enabled");
    check(m.regs().v.reg[8][0] == 0x0000000000000080ull,
          "unary selector routes to vzext.vf2 instead of Zvbb unary handler");
}

CVMT_CASE(zvbb_widening_overlap_and_fractional_tail) {
    // Widening overlap is legal only when the narrow source occupies the
    // highest-numbered part of the wide destination group.
    auto legal = start<isa::rv64i, isa::v, isa::zvbb>(opv(8, 3, 9, 0, 0x35), 1, 0, 2);
    cvm2::detail::exec::vector::set_element(legal.regs().v, 9, 0, 16, 0x8001);
    cvm2::detail::exec::vector::set_element(legal.regs().v, 3, 0, 16, 1);
    check(step_ok(legal), "vwsll permits overlap with the high half of vd group");
    check(cvm2::detail::exec::vector::element(legal.regs().v, 8, 0, 32) == 0x10002,
          "vwsll reads overlapped source before writing destination");

    auto low_overlap = start<isa::rv64i, isa::v, isa::zvbb>(opv(8, 3, 8, 0, 0x35), 1, 0, 1);
    auto bad = low_overlap.step();
    check(bad && std::holds_alternative<cvm2::illegal_instruction>(*bad),
          "vwsll rejects overlap with the low part of vd group");

    auto partial_overlap = start<isa::rv64i, isa::v, isa::zvbb>(opv(8, 8, 4, 0, 0x35), 1, 0, 1);
    bad = partial_overlap.step();
    check(bad && std::holds_alternative<cvm2::illegal_instruction>(*bad),
          "vwsll rejects overlap between vd and shift amount source");

    auto e64 = start<isa::rv64i, isa::v, isa::zvbb>(opv(8, 3, 4, 0, 0x35), 3, 0, 1);
    bad = e64.step();
    check(bad && std::holds_alternative<cvm2::illegal_instruction>(*bad),
          "vwsll rejects SEW=64");
    auto lmul8 = start<isa::rv64i, isa::v, isa::zvbb>(opv(0, 1, 8, 0, 0x35), 2, 3, 1);
    bad = lmul8.step();
    check(bad && std::holds_alternative<cvm2::illegal_instruction>(*bad),
          "vwsll rejects a widened EMUL greater than eight");

    auto mf4 = start<isa::rv64i, isa::v, isa::zvbb>(
        opv(8, 3, 4, 3, 0x35), 0, 6, 2, 1ull << 6);
    cvm2::detail::exec::vector::set_element(mf4.regs().v, 4, 0, 8, 0x11);
    cvm2::detail::exec::vector::set_element(mf4.regs().v, 4, 1, 8, 0x22);
    cvm2::detail::exec::vector::set_element(mf4.regs().v, 8, 2, 16, 0x1234);
    cvm2::detail::exec::vector::set_element(mf4.regs().v, 8, 4, 16, 0x5678);
    check(step_ok(mf4), "vwsll executes with mf4 source EMUL");
    check(cvm2::detail::exec::vector::element(mf4.regs().v, 8, 2, 16) == 0xFFFF &&
              cvm2::detail::exec::vector::element(mf4.regs().v, 8, 4, 16) == 0x5678,
          "mf4 widening tail stops at destination VLMAX");

    auto mf8 = start<isa::rv64i, isa::v, isa::zvbb>(
        opv(8, 3, 4, 3, 0x35), 0, 5, 1, 1ull << 6);
    cvm2::detail::exec::vector::set_element(mf8.regs().v, 4, 0, 8, 0x11);
    cvm2::detail::exec::vector::set_element(mf8.regs().v, 8, 1, 16, 0x4321);
    cvm2::detail::exec::vector::set_element(mf8.regs().v, 8, 2, 16, 0x8765);
    check(step_ok(mf8), "vwsll executes with mf8 source EMUL");
    check(cvm2::detail::exec::vector::element(mf8.regs().v, 8, 1, 16) == 0xFFFF &&
              cvm2::detail::exec::vector::element(mf8.regs().v, 8, 2, 16) == 0x8765,
          "mf8 widening tail stops at destination VLMAX");
}

CVMT_CASE(zvbb_off_states_trap) {
    const auto inst = opv(2, 3, 4, 0, 0x01);
    auto v_only = start<isa::rv64i, isa::v>(inst, 0, 0, 1);
    auto t1 = v_only.step();
    check(t1 && std::holds_alternative<cvm2::illegal_instruction>(*t1),
          "V-only treats Zvbb encoding as illegal");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
