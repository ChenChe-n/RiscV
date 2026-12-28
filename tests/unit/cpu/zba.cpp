// Zba 指令执行与扩展隔离验收。RV64 扩展指令需正确截取 32 位无符号源，
// SLLI.UW 还需保留 6 位移位量的高位。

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
        check(!trap, std::format("Zba 指令不应陷入，编码={:#010x}", inst));
        check(machine.pc() == base + 4, "Zba 指令应前进 4 字节");
        return machine.regs().x.ld(5);
    }

    constexpr std::uint32_t r(std::uint8_t op, std::uint8_t f3, std::uint8_t f7) {
        return enc::R::encode(op, 5, f3, 6, 7, f7);
    }
}

CVMT_CASE(zba_gating) {
    using rv64_plain = cvm2::vcpu<isa::rv64i>;
    using rv64_zba = cvm2::vcpu<isa::rv64i, isa::zba>;
    const auto sh1add = r(0x33, 0x2, 0x10);
    const auto add_uw = r(0x3B, 0x0, 0x04);
    const auto sh1add_uw = r(0x3B, 0x2, 0x10);
    const auto sh2add_uw = r(0x3B, 0x4, 0x10);
    const auto sh3add_uw = r(0x3B, 0x6, 0x10);
    const auto slli_uw = enc::I::encode(0x1B, 5, 0x1, 6, ((2 << 6) | 40));
    check(sizeof(typename rv64_plain::regs_t) == sizeof(typename rv64_zba::regs_t),
          "Zba 不应增加寄存器状态");
    check(sizeof(rv64_zba::inst_map) > sizeof(rv64_plain::inst_map),
          "启用 Zba 后应只增加对应的指令表项");
    check(cvm2::detail::exec::lookup(rv64_plain::inst_map, sh1add) == nullptr,
          "未启用 Zba 时 SH1ADD 不应注册");
    for (const auto inst : {add_uw, sh1add_uw, sh2add_uw, sh3add_uw, slli_uw})
        check(cvm2::detail::exec::lookup(rv64_plain::inst_map, inst) == nullptr,
              "未启用 Zba 时 RV64 专属指令不应注册");
    check(run<isa::rv64i, isa::zba>(sh1add, 9, 3) == 21,
          "SH1ADD 应计算 (rs1 << 1) + rs2");
}

CVMT_CASE(zba_rv64) {
    check(run<isa::rv64i, isa::zba>(r(0x33, 0x2, 0x10), 0xFFFF'FFFF'FFFF'FFFFull, 1) ==
              0xFFFF'FFFF'FFFF'FFFFull,
          "SH1ADD 应按 XLEN 回绕");
    check(run<isa::rv64i, isa::zba>(r(0x33, 0x4, 0x10), 3, 5) == 17,
          "SH2ADD 应计算 (rs1 << 2) + rs2");
    check(run<isa::rv64i, isa::zba>(r(0x33, 0x6, 0x10), 3, 5) == 29,
          "SH3ADD 应计算 (rs1 << 3) + rs2");

    check(run<isa::rv64i, isa::zba>(r(0x3B, 0x0, 0x04), 0xFFFF'FFFF'8000'0001ull, 9) ==
              0x8000'000Aull,
          "ADD.UW 应将 rs1 低 32 位零扩展后相加");
    check(run<isa::rv64i, isa::zba>(r(0x3B, 0x2, 0x10), 0xFFFF'FFFF'8000'0001ull, 7) ==
              0x1'0000'0009ull,
          "SH1ADD.UW 应先零扩展 rs1 低 32 位");
    check(run<isa::rv64i, isa::zba>(r(0x3B, 0x4, 0x10), 3, 5) == 17,
          "SH2ADD.UW 应正确执行");
    check(run<isa::rv64i, isa::zba>(r(0x3B, 0x6, 0x10), 3, 5) == 29,
          "SH3ADD.UW 应正确执行");

    const auto slli_uw = enc::I::encode(0x1B, 5, 0x1, 6, ((2 << 6) | 40));
    check(run<isa::rv64i, isa::zba>(slli_uw, 0xFFFF'FFFF'8000'0001ull) == 0x100'0000'0000ull,
          "SLLI.UW 应使用 6 位移位量并对 rs1 零扩展");
    const auto bad_slli_uw = enc::I::encode(0x1B, 5, 0x1, 6, ((2 << 6) | 8)) | (1u << 26);
    cvm2::test_vm<isa::rv64i, isa::zba> machine{0x4000};
    machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
    machine.mem().template store<std::uint32_t>(base, bad_slli_uw);
    const auto trap = machine.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "SLLI.UW 保留的高位编码必须非法");
}

CVMT_CASE(zba_slli_uw_max_shamt_and_reserved_precise_trap) {
    const auto max_shamt = enc::I::encode(0x1B, 5, 0x1, 6, ((2u << 6) | 63u));
    check(run<isa::rv64i, isa::zba>(max_shamt, 0xFFFF'FFFF'8000'0001ull) ==
              0x8000'0000'0000'0000ull,
          "SLLI.UW accepts shamt=63 after zero-extending the low word");

    const auto reserved = enc::I::encode(0x1B, 5, 0x1, 6, ((2u << 6) | 8u)) | (1u << 26);
    cvm2::test_vm<isa::rv64i, isa::zba> machine{0x4000};
    machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
    constexpr std::uint64_t destination_before = 0x1234'5678'9ABC'DEF0ull;
    machine.regs().x.st(5, destination_before);
    machine.regs().x.st(6, 0xFFFF'FFFF'8000'0001ull);
    machine.mem().template store<std::uint32_t>(base, reserved);
    const auto trap = machine.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "SLLI.UW rejects reserved immediate high bits");
    check(machine.regs().pc == base && machine.regs().x.ld(5) == destination_before,
          "reserved SLLI.UW preserves PC and destination register");
}

CVMT_CASE(zba_rv32_sh1_sh2_forms_and_xlen_wraparound) {
    check(run<isa::rv32i, isa::zba>(r(0x33, 0x2, 0x10), 0xC000'0001u, 0x7000'0000u) ==
              0xF000'0002u,
          "RV32 SH1ADD executes and wraps at XLEN");
    check(run<isa::rv32i, isa::zba>(r(0x33, 0x4, 0x10), 0xC000'0001u, 0x8000'0000u) ==
              0x8000'0004u,
          "RV32 SH2ADD executes and wraps at XLEN");
}
CVMT_CASE(zba_rv32_subset) {
    using rv32_zba = cvm2::vcpu<isa::rv32i, isa::zba>;
    const auto sh3add = r(0x33, 0x6, 0x10);
    const std::uint32_t rv64_only[] = {
        r(0x3B, 0x0, 0x04), r(0x3B, 0x2, 0x10), r(0x3B, 0x4, 0x10),
        r(0x3B, 0x6, 0x10), enc::I::encode(0x1B, 5, 0x1, 6, ((2 << 6) | 40)),
    };
    check(cvm2::detail::exec::lookup(rv32_zba::inst_map, sh3add) != nullptr,
          "RV32 Zba 应提供 SH3ADD");
    for (const auto inst : rv64_only)
        check(cvm2::detail::exec::lookup(rv32_zba::inst_map, inst) == nullptr,
              "RV32 不应注册任何 RV64 专属 Zba 指令");
    check(run<isa::rv32i, isa::zba>(sh3add, 0xFFFF'FFFFu, 2) == 0xFFFF'FFFAu,
          "RV32 SH3ADD 应按 32 位回绕");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
