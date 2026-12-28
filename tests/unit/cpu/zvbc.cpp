// Zvbc carry-less multiplication semantics and compile-time gating.
#include <cstdint>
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
    auto start(std::uint32_t inst, std::uint64_t vl, std::uint64_t vtype_extra = 0,
               unsigned lmul = 0) {
        cvm2::test_vm<Ext...> m{0x4000};
        m.regs().pc = static_cast<decltype(m.regs().pc)>(pc0);
        if constexpr (cvm2::detail::reg::has_vreg<typename cvm2::test_vm<Ext...>::regs_t>::value) {
            m.regs().v.csr.vtype = (3u << 3) | lmul | vtype_extra; // e64, LMUL=1
            m.regs().v.csr.vl = vl;
        }
        m.mem().template store<std::uint32_t>(pc0, inst);
        return m;
    }
    template <class M> bool step_ok(M& m) { return !m.step(); }
}

CVMT_CASE(zvbc_static_gating) {
    using v_only = cvm2::vcpu<isa::rv64i, isa::v>;
    using enabled = cvm2::vcpu<isa::rv64i, isa::v, isa::zvbc>;
    const auto inst = opv(2, 3, 4, 2, 0x0C);
    check(cvm2::detail::exec::lookup(v_only::inst_map, inst) == nullptr,
          "V-only does not register Zvbc");
    check(cvm2::detail::exec::lookup(enabled::inst_map, inst) != nullptr,
          "V+Zvbc registers vclmul.vv");
    check(sizeof(typename enabled::regs_t) == sizeof(typename v_only::regs_t),
          "Zvbc adds no runtime register state");
}

CVMT_CASE(zvbc_vv_low_and_high_polynomial_halves) {
    auto low = start<isa::rv64i, isa::v, isa::zvbc>(opv(4, 3, 2, 2, 0x0C), 2);
    auto& v = low.regs().v;
    cvm2::detail::exec::vector::set_element(v, 2, 0, 64, 3);
    cvm2::detail::exec::vector::set_element(v, 3, 0, 64, 5);
    cvm2::detail::exec::vector::set_element(v, 2, 1, 64, std::uint64_t{1} << 63);
    cvm2::detail::exec::vector::set_element(v, 3, 1, 64, 2);
    check(step_ok(low), "vclmul.vv executes");
    check(cvm2::detail::exec::vector::element(v, 4, 0, 64) == 0x0f,
          "vclmul returns low polynomial product");

    auto high = start<isa::rv64i, isa::v, isa::zvbc>(opv(4, 3, 2, 2, 0x0D), 2);
    auto& hv = high.regs().v;
    cvm2::detail::exec::vector::set_element(hv, 2, 0, 64, std::uint64_t{1} << 63);
    cvm2::detail::exec::vector::set_element(hv, 3, 0, 64, 2);
    cvm2::detail::exec::vector::set_element(hv, 2, 1, 64, ~std::uint64_t{0});
    cvm2::detail::exec::vector::set_element(hv, 3, 1, 64, ~std::uint64_t{0});
    check(step_ok(high), "vclmulh.vv executes");
    check(cvm2::detail::exec::vector::element(hv, 4, 0, 64) == 1,
          "vclmulh returns high polynomial product");
    check(cvm2::detail::exec::vector::element(hv, 4, 1, 64) == 0x5555555555555555ull,
          "dense carry-less product high half");
}

CVMT_CASE(zvbc_vx_zero_extends_rv32_scalar_and_honors_vector_policies) {
    auto m = start<isa::rv32i, isa::v, isa::zvbc>(opv(4, 1, 2, 6, 0x0C, false), 3,
                                                  (1u << 6) | (1u << 7));
    m.regs().v.csr.vtype |= 1u; // m2 gives four e64 lanes at VLEN=128.
    auto& v = m.regs().v;
    m.regs().x.st(1, 0xffffffffu);
    cvm2::detail::exec::vector::set_element(v, 2, 0, 64, 2);
    cvm2::detail::exec::vector::set_element(v, 2, 1, 64, 3);
    cvm2::detail::exec::vector::set_element(v, 2, 2, 64, 4);
    v.reg[0][0] = 0b011;
    m.regs().v.csr.vstart = 1;
    check(step_ok(m), "vclmul.vx executes from vstart");
    check(cvm2::detail::exec::vector::element(v, 4, 0, 64) == 0,
          "element before vstart remains undisturbed");
    check(cvm2::detail::exec::vector::element(v, 4, 1, 64) == 0x100000001ull,
          "RV32 scalar is zero-extended before carry-less multiplication");
    check(cvm2::detail::exec::vector::element(v, 4, 2, 64) == ~std::uint64_t{0},
          "masked-off element becomes agnostic when vma is set");
    check(cvm2::detail::exec::vector::element(v, 4, 3, 64) == ~std::uint64_t{0},
          "tail element becomes agnostic when vta is set");
}

CVMT_CASE(zvkt_zvbc_vclmul_preserves_masked_and_tail_lanes) {
    auto m = start<isa::rv64i, isa::v, isa::zvbc, isa::zvkt>(
        opv(8, 4, 2, 2, 0x0C, false), 3, 0, 1);
    auto& v = m.regs().v;
    v.csr.vtype &= ~((1u << 6) | (1u << 7)); // vma=0, vta=0
    v.reg[0][0] = 0b0101; // lanes 0 and 2 active
    for (unsigned lane = 0; lane < 4; ++lane) {
        cvm2::detail::exec::vector::set_element(v, 8, lane, 64, 0xD00D'BEEF'1234'5678ull);
        cvm2::detail::exec::vector::set_element(v, 2, lane, 64, lane == 0 ? 3 : 6);
        cvm2::detail::exec::vector::set_element(v, 4, lane, 64, lane == 0 ? 5 : 7);
    }
    check(step_ok(m), "Zvkt vclmul executes with undisturbed mask and tail policies");
    check(cvm2::detail::exec::vector::element(v, 8, 0, 64) == 0x0F,
          "active vclmul lane writes the carry-less product");
    check(cvm2::detail::exec::vector::element(v, 8, 1, 64) == 0xD00D'BEEF'1234'5678ull,
          "vma=0 preserves the masked destination lane");
    check(cvm2::detail::exec::vector::element(v, 8, 2, 64) == 0x12,
          "second active vclmul lane writes its carry-less product");
    check(cvm2::detail::exec::vector::element(v, 8, 3, 64) == 0xD00D'BEEF'1234'5678ull,
          "vta=0 preserves the tail destination lane");
}

CVMT_CASE(zvbc_allows_v0_as_masked_source) {
    auto m = start<isa::rv64i, isa::v, isa::zvbc>(opv(4, 3, 0, 2, 0x0C, false), 2);
    auto& v = m.regs().v;
    v.reg[0][0] = 0b11; // Active lanes 0 and 1; also source element 0 is 3.
    cvm2::detail::exec::vector::set_element(v, 3, 0, 64, 5);
    cvm2::detail::exec::vector::set_element(v, 3, 1, 64, 7);

    check(step_ok(m), "masked vclmul.vv permits v0 as a source operand");
    check(cvm2::detail::exec::vector::element(v, 4, 0, 64) == 0x0F,
          "v0 source data participates in the active lane carry-less product");
    check(cvm2::detail::exec::vector::element(v, 4, 1, 64) == 0,
          "v0 source data is read for the second active lane");
}

CVMT_CASE(zvbc_rejects_non_e64_and_preserves_overlapping_sources) {
    auto invalid = start<isa::rv64i, isa::v, isa::zvbc>(opv(4, 3, 2, 2, 0x0C), 1);
    invalid.regs().v.csr.vtype = 0;
    auto trap = invalid.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "Zvbc traps when SEW is not 64");

    auto overlap = start<isa::rv64i, isa::v, isa::zvbc>(opv(2, 3, 2, 2, 0x0C), 1);
    cvm2::detail::exec::vector::set_element(overlap.regs().v, 2, 0, 64, 3);
    cvm2::detail::exec::vector::set_element(overlap.regs().v, 3, 0, 64, 5);
    check(step_ok(overlap), "vclmul permits destination/source overlap");
    check(cvm2::detail::exec::vector::element(overlap.regs().v, 2, 0, 64) == 0x0f,
          "overlapping source is read before destination write");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }

