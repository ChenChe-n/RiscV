// Zimop: all MOP.R.N / MOP.RR.N selectors and extension gating.

#include <cstdint>
#include <cstdio>

#include "framework/framework.hpp"
#include "cvm2/cvm2.hpp"

namespace {
    namespace enc = cvm2::detail::exec::zimop;
    namespace isa = cvm2::isa;
    using cvm2test::check;
    constexpr std::uint64_t base = 0x1000;

    template <class... Ext>
    void run(std::uint32_t inst, std::uint8_t rd) {
        cvm2::test_vm<Ext...> m{0x4000};
        m.regs().pc = static_cast<decltype(m.regs().pc)>(base);
        m.regs().x.st(rd, 0xDEAD'BEEF);
        m.regs().x.st(6, 0x1234);
        m.regs().x.st(7, 0x5678);
        m.mem().template store<std::uint32_t>(base, inst);
        const auto trap = m.step();
        check(!trap, "MOP 指令不应陷入");
        check(m.pc() == base + 4, "MOP 指令应前进 4 字节");
        check(m.regs().x.ld(rd) == 0, "MOP 指令应将 rd 写零");
        check(m.regs().x.ld(6) == 0x1234 && m.regs().x.ld(7) == 0x5678,
              "MOP 指令不应修改源寄存器");
    }

    constexpr std::uint32_t r_code(std::uint32_t n, std::uint8_t rd = 5, std::uint8_t rs1 = 6) {
        return enc::mop_r_match(n) | (static_cast<std::uint32_t>(rs1) << 15) |
               (static_cast<std::uint32_t>(rd) << 7);
    }

    constexpr std::uint32_t rr_code(std::uint32_t n, std::uint8_t rd = 5, std::uint8_t rs1 = 6, std::uint8_t rs2 = 7) {
        return enc::mop_rr_match(n) | (static_cast<std::uint32_t>(rs2) << 20) |
               (static_cast<std::uint32_t>(rs1) << 15) |
               (static_cast<std::uint32_t>(rd) << 7);
    }

    template <class... Ext>
    bool illegal(std::uint32_t inst) {
        cvm2::test_vm<Ext...> m{0x4000};
        m.regs().pc = static_cast<decltype(m.regs().pc)>(base);
        m.mem().template store<std::uint32_t>(base, inst);
        const auto trap = m.step();
        return trap && std::holds_alternative<cvm2::illegal_instruction>(*trap);
    }
} // namespace

CVMT_CASE(zimop_gate_and_no_table_growth) {
    using plain   = cvm2::vcpu<isa::rv64i>;
    using enabled = cvm2::vcpu<isa::rv64i, isa::zimop>;
    static_assert(!decltype(plain::inst_map)::has_zimop);
    static_assert(decltype(enabled::inst_map)::has_zimop);
    check(sizeof(typename plain::regs_t) == sizeof(typename enabled::regs_t),
          "Zimop 不应增加寄存器状态");
    check(sizeof(plain::inst_map) == sizeof(enabled::inst_map),
          "Zimop 专用识别不应增加分派表空间");
    check(cvm2::detail::exec::lookup(plain::inst_map, r_code(0)) == nullptr,
          "未启用 Zimop 时 MOP.R 编码不应注册");
    check(cvm2::detail::exec::lookup(plain::inst_map, rr_code(0)) == nullptr,
          "未启用 Zimop 时 MOP.RR 编码不应注册");
    check(illegal<isa::rv64i>(r_code(0)),
          "未启用 Zimop 时执行 MOP.R 应报非法指令");
    check(illegal<isa::rv64i>(rr_code(0)),
          "未启用 Zimop 时执行 MOP.RR 应报非法指令");
}

CVMT_CASE(zimop_all_selector_values) {
    check(enc::mop_r_match(0) == 0x81C04073u && enc::mop_r_match(1) == 0x81D04073u &&
              enc::mop_r_match(4) == 0x85C04073u && enc::mop_r_match(16) == 0xC1C04073u,
          "MOP.R selector 位位置应与规范编码一致");
    check(enc::mop_rr_match(0) == 0x82004073u && enc::mop_rr_match(1) == 0x86004073u &&
              enc::mop_rr_match(4) == 0xC2004073u,
          "MOP.RR selector 位位置应与规范编码一致");
    check(!enc::is_encoding(0x00004073u), "普通 SYSTEM funct3=4 编码不应误识别为 MOP");
    for (std::uint32_t n = 0; n < 32; ++n) {
        const std::uint32_t inst = r_code(n);
        check(enc::is_encoding(inst), "MOP.R selector 应匹配");
        run<isa::rv64i, isa::zimop>(inst, 5);
    }
    for (std::uint32_t n = 0; n < 8; ++n) {
        const std::uint32_t inst = rr_code(n);
        check(enc::is_encoding(inst), "MOP.RR selector 应匹配");
        run<isa::rv64i, isa::zimop>(inst, 5);
    }
    run<isa::rv32i, isa::zimop>(r_code(31), 5);
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
