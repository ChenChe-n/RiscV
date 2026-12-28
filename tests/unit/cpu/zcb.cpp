// Zcb: 指令语义、逐条子扩展依赖、RV32/RV64 以及零额外表空间。

#include <cstdint>
#include <cstdio>
#include <format>

#include "framework/framework.hpp"
#include "cvm2/cvm2.hpp"

namespace {
    namespace isa = cvm2::isa;
    using cvm2test::check;
    constexpr std::uint64_t base = 0x1000;

    template <class... Ext>
    auto make_machine(std::uint16_t inst, std::uint64_t a = 0, std::uint64_t b = 0) {
        cvm2::test_vm<Ext...> m{0x5000};
        m.regs().pc = static_cast<decltype(m.regs().pc)>(base);
        m.regs().x.st(10, a);
        m.regs().x.st(11, b);
        m.mem().template store<std::uint16_t>(base, inst);
        return m;
    }

    template <class... Ext>
    auto run(std::uint16_t inst, std::uint64_t a = 0, std::uint64_t b = 0) {
        auto       m    = make_machine<Ext...>(inst, a, b);
        const auto trap = m.step();
        check(!trap, std::format("Zcb 指令应成功，编码={:#06x}", inst));
        check(m.pc() == base + 2, "Zcb 指令应前进 2 字节");
        return m;
    }

    constexpr std::uint16_t reg_field = static_cast<std::uint16_t>(2u << 7); // x10
    constexpr std::uint16_t dst_field = static_cast<std::uint16_t>(3u << 2); // x11
    constexpr std::uint16_t byte_imm(std::uint16_t imm) {
        return static_cast<std::uint16_t>(((imm & 2u) << 4) | ((imm & 1u) << 6));
    }
    constexpr std::uint16_t half_imm(std::uint16_t imm) {
        return static_cast<std::uint16_t>((imm & 2u) << 4);
    }

    template <class... Ext>
    bool illegal(std::uint16_t inst) {
        cvm2::test_vm<Ext...> m{0x5000};
        m.regs().pc = static_cast<decltype(m.regs().pc)>(base);
        m.mem().template store<std::uint16_t>(base, inst);
        const auto trap = m.step();
        return trap && std::holds_alternative<cvm2::illegal_instruction>(*trap);
    }
} // namespace

CVMT_CASE(zcb_gate_and_no_table_growth) {
    using c_only = cvm2::vcpu<isa::rv64i, isa::c>;
    using c_zcb  = cvm2::vcpu<isa::rv64i, isa::c, isa::zcb>;
    static_assert(!decltype(c_only::inst_map)::has_zcb);
    static_assert(decltype(c_zcb::inst_map)::has_zcb);
    check(sizeof(typename c_only::regs_t) == sizeof(typename c_zcb::regs_t),
          "Zcb 不应增加寄存器状态");
    check(sizeof(c_only::inst_map) == sizeof(c_zcb::inst_map),
          "Zcb 专用分派不应增加表空间");
    constexpr std::uint16_t lbu = 0x8000 | reg_field | dst_field;
    constexpr std::uint16_t zextb = 0x9C61 | reg_field;
    constexpr std::uint16_t notv = 0x9C75 | reg_field;
    check(cvm2::detail::exec::lookup(c_only::inst_map, lbu) == nullptr,
          "未启用 Zcb 时 C.LBU 不应注册");
    check(illegal<isa::rv64i, isa::c>(zextb),
          "未启用 Zcb 时 C.ZEXT.B 编码应非法");
    check(illegal<isa::rv64i, isa::c>(notv),
          "未启用 Zcb 时 C.NOT 编码应非法");
    check(cvm2::detail::exec::lookup(c_zcb::inst_map, lbu) != nullptr,
          "启用 Zcb 后 C.LBU 应可分派");
    check(!illegal<isa::rv64i, isa::c, isa::zcb>(zextb),
          "启用 Zcb 后不依赖 Zbb 的 C.ZEXT.B 应执行");
    check(!illegal<isa::rv64i, isa::c, isa::zcb>(notv),
          "启用 Zcb 后不依赖 Zbb 的 C.NOT 应执行");
}

CVMT_CASE(zcb_reserved_alu_encoding_traps_without_retirement) {
    constexpr std::uint16_t reserved = 0x9C79 | reg_field;
    auto m = make_machine<isa::rv64i, isa::c, isa::zcb, isa::zbb, isa::zba, isa::m>(
        reserved, 0x1234'5678'9ABC'DEF0ull);
    const auto trap = m.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "Zcb 依赖全部开启时保留 C.ALU 编码仍应非法");
    check(m.pc() == base, "保留 C.ALU 编码陷阱时 PC 不应退休前进");
    check(m.regs().x.ld(10) == 0x1234'5678'9ABC'DEF0ull,
          "保留 C.ALU 编码陷阱时目的寄存器不应写回");
}

CVMT_CASE(zcb_rv64_byte_half_load_store) {
    {
        auto m = make_machine<isa::rv64i, isa::c, isa::zcb>(
            static_cast<std::uint16_t>(0x8000 | reg_field | dst_field | byte_imm(3)),
            0x2000);
        m.mem().template store<std::uint8_t>(0x2003, 0xA5);
        check(!m.step() && m.regs().x.ld(11) == 0xA5, "C.LBU 零扩展与立即数");
    }
    {
        auto m = make_machine<isa::rv64i, isa::c, isa::zcb>(
            static_cast<std::uint16_t>(0x8400 | reg_field | dst_field | half_imm(2)),
            0x2000);
        m.mem().template store<std::uint16_t>(0x2002, 0x8001);
        check(!m.step() && m.regs().x.ld(11) == 0x8001, "C.LHU 零扩展");
    }
    {
        auto m = make_machine<isa::rv64i, isa::c, isa::zcb>(
            static_cast<std::uint16_t>(0x8440 | reg_field | dst_field | half_imm(2)),
            0x2000);
        m.mem().template store<std::uint16_t>(0x2002, 0x8001);
        check(!m.step() && m.regs().x.ld(11) == 0xFFFF'FFFF'FFFF'8001ull, "C.LH 符号扩展");
    }
    {
        auto m = make_machine<isa::rv64i, isa::c, isa::zcb>(
            0x8800 | reg_field | dst_field | byte_imm(1),
            0x2000,
            0xAB);
        check(!m.step(), "C.SB 应成功");
        check(m.mem().template load<std::uint8_t>(0x2001).value == 0xAB, "C.SB 写入低 8 位");
    }
    {
        auto m = make_machine<isa::rv64i, isa::c, isa::zcb>(
            0x8C00 | reg_field | dst_field | half_imm(2),
            0x2000,
            0xCAFE);
        check(!m.step(), "C.SH 应成功");
        check(m.mem().template load<std::uint16_t>(0x2002).value == 0xCAFE, "C.SH 写入低 16 位");
    }
}

CVMT_CASE(zcb_bit_ops_and_dependencies) {
    auto zextb = run<isa::rv64i, isa::c, isa::zcb>(0x9C61 | reg_field, 0x1234'5678'9ABC'DEFFull);
    check(zextb.regs().x.ld(10) == 0xFF, "C.ZEXT.B");
    auto notv = run<isa::rv64i, isa::c, isa::zcb>(0x9C75 | reg_field, 0x1234);
    check(notv.regs().x.ld(10) == ~std::uint64_t{0x1234}, "C.NOT");
    auto sextb = run<isa::rv64i, isa::c, isa::zcb, isa::zbb>(0x9C65 | reg_field, 0x80);
    check(sextb.regs().x.ld(10) == 0xFFFF'FFFF'FFFF'FF80ull, "C.SEXT.B 依赖 Zbb");
    auto zexth = run<isa::rv64i, isa::c, isa::zcb, isa::zbb>(0x9C69 | reg_field, 0x1234'5678);
    check(zexth.regs().x.ld(10) == 0x5678, "C.ZEXT.H 依赖 Zbb");
    auto sexth = run<isa::rv64i, isa::c, isa::zcb, isa::zbb>(0x9C6D | reg_field, 0x8001);
    check(sexth.regs().x.ld(10) == 0xFFFF'FFFF'FFFF'8001ull, "C.SEXT.H 依赖 Zbb");
    auto zextw = run<isa::rv64i, isa::c, isa::zcb, isa::zba>(0x9C71 | reg_field, 0xFFFF'FFFF'1234'5678ull);
    check(zextw.regs().x.ld(10) == 0x1234'5678, "C.ZEXT.W 依赖 RV64 Zba");
    auto mul = run<isa::rv64i, isa::c, isa::zcb, isa::m>(0x9C41 | reg_field | dst_field, 7, 9);
    check(mul.regs().x.ld(10) == 63 && mul.regs().x.ld(11) == 9, "C.MUL 结果写回 rd'");

    check(illegal<isa::rv64i, isa::c, isa::zcb>(0x9C65 | reg_field),
          "无 Zbb 时 C.SEXT.B 编码应非法");
    check(illegal<isa::rv64i, isa::c, isa::zcb>(0x9C71 | reg_field),
          "无 Zba 时 C.ZEXT.W 编码应非法");
    check(illegal<isa::rv64i, isa::c, isa::zcb>(0x9C41 | reg_field | dst_field),
          "无 M 时 C.MUL 编码应非法");
    check(illegal<isa::rv32i, isa::c, isa::zcb, isa::zba>(0x9C71 | reg_field),
          "RV32 不提供 C.ZEXT.W");
    for (std::uint16_t op = 4; op < 8; ++op) {
        const auto reserved = static_cast<std::uint16_t>((0x8000 | reg_field | dst_field) |
                                                         (op << 10));
        check(illegal<isa::rv64i, isa::c, isa::zcb>(reserved),
              "Zcb Q0 保留操作码不得分派或写寄存器");
    }
    auto rv32 = run<isa::rv32i, isa::c, isa::zcb>(0x9C61 | reg_field, 0x1234'56FFu);
    check(rv32.regs().x.ld(10) == 0xFF, "RV32 C.ZEXT.B");
    auto rv32_not = run<isa::rv32i, isa::c, isa::zcb>(0x9C75 | reg_field, 0);
    check(rv32_not.regs().x.ld(10) == 0xFFFF'FFFFu, "RV32 C.NOT 按 XLEN 取反");
    auto rv32_mul = run<isa::rv32i, isa::c, isa::zcb, isa::m>(
        0x9C41 | reg_field | dst_field, 0xFFFF'FFFFu, 2);
    check(rv32_mul.regs().x.ld(10) == 0xFFFF'FFFEu && rv32_mul.regs().x.ld(11) == 2,
          "RV32 C.MUL 结果按 XLEN 截断并写回 rd'");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
