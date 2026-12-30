// Zbb：覆盖全部基本位操作、RV64 字操作、按 XLEN 变化的编码与非法保留编码。

#include <cstdint>
#include <cstdio>
#include <format>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {
    namespace enc = cvm2::detail::decode;
    namespace isa = cvm2::isa;
    using cvm2test::check;

    constexpr std::uint64_t base = 0x1000;

    template <class... Ext>
    std::uint64_t run(std::uint32_t inst, std::uint64_t a, std::uint64_t b = 0) {
        cvm2::test_vm<Ext...> machine{0x4000};
        machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
        machine.regs().x.st(6, a);
        machine.regs().x.st(7, b);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(!trap, std::format("Zbb 指令不应陷入，编码={:#010x}", inst));
        check(machine.pc() == base + 4, "Zbb 指令应前进 4 字节");
        return machine.regs().x.ld(5);
    }

    constexpr std::uint32_t r(std::uint8_t op, std::uint8_t f3, std::uint8_t f7,
                              std::uint8_t rs2 = 7) {
        return enc::R::encode(op, 5, f3, 6, rs2, f7);
    }

    constexpr std::uint32_t i(std::uint8_t op, std::uint8_t f3, std::int32_t imm) {
        return enc::I::encode(op, 5, f3, 6, imm);
    }

    template <class... Ext>
    bool illegal(std::uint32_t inst) {
        cvm2::test_vm<Ext...> machine{0x4000};
        machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
        constexpr std::uint64_t destination_before = 0xA5A5'5A5A'D3C7'19E1ull;
        machine.regs().x.st(5, destination_before);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        return trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
               machine.regs().pc == base && machine.regs().x.ld(5) == destination_before;
    }
}

CVMT_CASE(zbb_gating) {
    using rv64_plain = cvm2::vcpu<isa::rv64i>;
    using rv64_zbb = cvm2::vcpu<isa::rv64i, isa::zbb>;
    check(sizeof(typename rv64_plain::regs_t) == sizeof(typename rv64_zbb::regs_t),
          "Zbb 不应增加寄存器状态");
    check(sizeof(rv64_zbb::inst_map) > sizeof(rv64_plain::inst_map),
          "启用 Zbb 后应增加指令表项");
    check(cvm2::detail::exec::lookup(rv64_plain::inst_map, r(0x33, 0x7, 0x20)) == nullptr,
          "未启用 Zbb 时 ANDN 不应注册");
    check(cvm2::detail::exec::lookup(rv64_plain::inst_map, i(0x13, 0x1, 0x600)) == nullptr,
          "未启用 Zbb 时 CLZ 不应注册");
}

CVMT_CASE(zbb_rv64_integer) {
    check(run<isa::rv64i, isa::zbb>(r(0x33, 0x7, 0x20), 0xFF00, 0x0F0F) == 0xF000,
          "ANDN");
    check(run<isa::rv64i, isa::zbb>(r(0x33, 0x6, 0x20), 0xF000, 0x0F0F) == 0xFFFF'FFFF'FFFF'F0F0,
          "ORN");
    check(run<isa::rv64i, isa::zbb>(r(0x33, 0x4, 0x20), 0xAAAA, 0x0F0F) == ~(0xAAAAull ^ 0x0F0Full),
          "XNOR");

    check(run<isa::rv64i, isa::zbb>(r(0x33, 0x4, 0x05), UINT64_MAX, 1) == UINT64_MAX,
          "MIN signed");
    check(run<isa::rv64i, isa::zbb>(r(0x33, 0x5, 0x05), UINT64_MAX, 1) == 1,
          "MINU");
    check(run<isa::rv64i, isa::zbb>(r(0x33, 0x6, 0x05), UINT64_MAX, 1) == 1,
          "MAX signed");
    check(run<isa::rv64i, isa::zbb>(r(0x33, 0x7, 0x05), UINT64_MAX, 1) == UINT64_MAX,
          "MAXU");

    check(run<isa::rv64i>(i(0x13, 0x5, 63), 0x8000'0000'0000'0000ull) == 1,
          "RV64I SRLI 保留 shamt[5]");
    check(run<isa::rv64i, isa::zbb>(i(0x13, 0x1, 63), 1) == 0x8000'0000'0000'0000ull,
          "RV64 SLLI 保留 shamt[5]");
    check(run<isa::rv64i, isa::zbb>(r(0x33, 0x1, 0x30), 0x1234, 8) == 0x123400,
          "ROL");
    check(run<isa::rv64i, isa::zbb>(r(0x33, 0x5, 0x30), 0x1234, 8) == 0x3400'0000'0000'0012ull,
          "ROR");
    check(run<isa::rv64i, isa::zbb>(i(0x13, 0x5, (0x18 << 6) | 8), 0x1234) ==
              0x3400'0000'0000'0012ull,
          "RORI");

    check(run<isa::rv64i, isa::zbb>(i(0x13, 0x1, 0x600), 0x8000'0000'0000'0000ull) == 0,
          "CLZ");
    check(run<isa::rv64i, isa::zbb>(i(0x13, 0x1, 0x600), 0) == 64,
          "CLZ(0)");
    check(run<isa::rv64i, isa::zbb>(i(0x13, 0x1, 0x601), 0x1000) == 12,
          "CTZ");
    check(run<isa::rv64i, isa::zbb>(i(0x13, 0x1, 0x601), 0) == 64,
          "CTZ(0)");
    check(run<isa::rv64i, isa::zbb>(i(0x13, 0x1, 0x602), 0xF0F) == 8,
          "CPOP");
    check(run<isa::rv64i, isa::zbb>(i(0x13, 0x1, 0x604), 0x80) == 0xFFFF'FFFF'FFFF'FF80ull,
          "SEXT.B");
    check(run<isa::rv64i, isa::zbb>(i(0x13, 0x1, 0x605), 0x8001) == 0xFFFF'FFFF'FFFF'8001ull,
          "SEXT.H");
    check(run<isa::rv64i, isa::zbb>(i(0x13, 0x5, 0x287), 0x0001'0000'0000'AB00ull) ==
              0x00FF'0000'0000'FF00ull,
          "ORC.B");
    check(run<isa::rv64i, isa::zbb>(i(0x13, 0x5, 0x6B8), 0x1122'3344'5566'7788ull) ==
              0x8877'6655'4433'2211ull,
          "REV8 RV64 编码");
    check(run<isa::rv64i, isa::zbb>(r(0x3B, 0x4, 0x04, 0), 0x1234'5678) == 0x5678,
          "ZEXT.H RV64");
}

CVMT_CASE(zbb_rv64_word) {
    check(run<isa::rv64i, isa::zbb>(r(0x3B, 0x1, 0x30), 0x4000'0000, 1) ==
              0xFFFF'FFFF'8000'0000ull,
          "ROLW 符号扩展负的 word 结果");
    check(run<isa::rv64i, isa::zbb>(r(0x3B, 0x5, 0x30), 1, 1) ==
              0xFFFF'FFFF'8000'0000ull,
          "RORW 符号扩展负的 word 结果");
    check(run<isa::rv64i, isa::zbb>(i(0x1B, 0x5, (0x18 << 6) | 1), 1) ==
              0xFFFF'FFFF'8000'0000ull,
          "RORIW 符号扩展负的 word 结果");
    check(run<isa::rv64i, isa::zbb>(i(0x1B, 0x1, 0x600), 0x8000'0000) == 0,
          "CLZW");
    check(run<isa::rv64i, isa::zbb>(i(0x1B, 0x1, 0x601), 0) == 32,
          "CTZW(0)");
    check(run<isa::rv64i, isa::zbb>(i(0x1B, 0x1, 0x602), 0xF0F0) == 8,
          "CPOPW");
    check(run<isa::rv64i, isa::zbb>(i(0x1B, 0x1, 0x600), 0xFFFF'FFFF'0000'0001ull) == 31,
          "CLZW 只统计低 32 位");
    check(run<isa::rv64i, isa::zbb>(i(0x1B, 0x1, 0x601), 0xFFFF'FFFF'0000'0001ull) == 0,
          "CTZW 只统计低 32 位");
    check(run<isa::rv64i, isa::zbb>(i(0x1B, 0x1, 0x602), 0xFFFF'FFFF'0000'0001ull) == 1,
          "CPOPW 只统计低 32 位");
    check(run<isa::rv64i, isa::zbb>(i(0x13, 0x5, 0x6B8), 0x1122'3344'5566'7788ull) ==
              0x8877'6655'4433'2211ull,
          "REV8 RV64");
}

CVMT_CASE(zbb_rv64_word_rotates_isolate_low_32_bits) {
    constexpr std::uint64_t high_bits_set = 0xDEAD'BEEF'8000'0000ull;
    constexpr std::uint64_t shift_one_with_high_bits = 0xFFFF'FFFF'0000'0001ull;

    check(run<isa::rv64i, isa::zbb>(r(0x3B, 0x1, 0x30), high_bits_set | 1u,
                                     shift_one_with_high_bits) == 3,
          "ROLW ignores upper rs1/rs2 bits and sign-extends its 32-bit result");
    check(run<isa::rv64i, isa::zbb>(r(0x3B, 0x5, 0x30), high_bits_set | 3u,
                                     shift_one_with_high_bits) == 0xFFFF'FFFF'C000'0001ull,
          "RORW ignores upper rs1/rs2 bits and sign-extends its 32-bit result");
    check(run<isa::rv64i, isa::zbb>(i(0x1B, 0x5, (0x18 << 6) | 1),
                                     high_bits_set | 3u) == 0xFFFF'FFFF'C000'0001ull,
          "RORIW ignores upper rs1 bits and sign-extends its 32-bit result");
}

CVMT_CASE(zbb_rv32) {
    check(run<isa::rv32i, isa::zbb>(r(0x33, 0x4, 0x05), 0xFFFF'FFFFu, 1) == 0xFFFF'FFFFu,
          "RV32 MIN signed");
    check(run<isa::rv32i, isa::zbb>(i(0x13, 0x1, 0x600), 0x8000'0000u) == 0,
          "RV32 CLZ");
    check(run<isa::rv32i, isa::zbb>(i(0x13, 0x5, 0x698), 0x1122'3344u) == 0x4433'2211u,
          "REV8 RV32 encoding");
    check(run<isa::rv32i, isa::zbb>(r(0x33, 0x4, 0x04, 0), 0x1234'5678u) == 0x5678,
          "ZEXT.H RV32");
}

CVMT_CASE(zbb_reserved_encodings) {
    check(illegal<isa::rv64i, isa::zbb>(i(0x13, 0x1, 0x603)), "CLZ/CTZ/CPOP 组内保留编码必须非法");
    check(illegal<isa::rv64i, isa::zbb>(i(0x13, 0x5, 0x288)), "ORC.B 非规范 rs2 编码必须非法");
    check(illegal<isa::rv64i, isa::zbb>(r(0x3B, 0x4, 0x04, 1)), "ZEXT.H 的 rs2 必须为零");
    check(illegal<isa::rv64i>(i(0x13, 0x1, (1 << 6))), "RV64I SLLI 的 funct6 保留位必须非法");
    check(illegal<isa::rv64i>(i(0x13, 0x5, (0x18 << 6) | 8)), "未启用 Zbb 时 RORI 必须非法");
    const auto roriw_reserved = i(0x1B, 0x5, (0x18 << 6) | 0x20);
    check(illegal<isa::rv64i, isa::zbb>(roriw_reserved), "RORIW 的 shamt[5] 保留位必须非法");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
