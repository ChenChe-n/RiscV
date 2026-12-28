// Zbs：覆盖寄存器/立即数形式、XLEN 相关位号范围、保留编码及扩展隔离。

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
    std::uint64_t run(std::uint32_t inst, std::uint64_t a, std::uint64_t index = 0) {
        cvm2::test_vm<Ext...> machine{0x4000};
        machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
        machine.regs().x.st(6, a);
        machine.regs().x.st(7, index);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(!trap, std::format("Zbs 指令不应陷入，编码={:#010x}", inst));
        check(machine.pc() == base + 4, "Zbs 指令应前进 4 字节");
        return machine.regs().x.ld(5);
    }

    constexpr std::uint32_t r(std::uint8_t f3, std::uint8_t f7) {
        return enc::R::encode(0x33, 5, f3, 6, 7, f7);
    }

    constexpr std::uint32_t i(std::uint8_t f3, std::uint8_t funct6, std::uint8_t shamt) {
        return enc::I::encode(0x13, 5, f3, 6, (static_cast<std::int32_t>(funct6) << 6) | shamt);
    }

    template <class... Ext>
    bool illegal(std::uint32_t inst) {
        cvm2::test_vm<Ext...> machine{0x4000};
        machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        return trap && std::holds_alternative<cvm2::illegal_instruction>(*trap);
    }

    template <class... Ext>
    void illegal_preserves_state(std::uint32_t inst) {
        cvm2::test_vm<Ext...> machine{0x4000};
        machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
        machine.regs().x.st(5, 0x1234);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              "保留的 Zbs 编码必须陷入非法指令");
        check(machine.pc() == base, "非法 Zbs 指令不得推进 PC");
        check(machine.regs().x.ld(5) == 0x1234, "非法 Zbs 指令不得写回 rd");
    }
}

CVMT_CASE(zbs_gating) {
    using rv64_plain = cvm2::vcpu<isa::rv64i>;
    using rv64_zbs = cvm2::vcpu<isa::rv64i, isa::zbs>;
    check(sizeof(typename rv64_plain::regs_t) == sizeof(typename rv64_zbs::regs_t),
          "Zbs 不应增加寄存器状态");
    check(sizeof(rv64_zbs::inst_map) > sizeof(rv64_plain::inst_map),
          "启用 Zbs 后应增加指令表项");
    check(cvm2::detail::exec::lookup(rv64_plain::inst_map, r(1, 0x14)) == nullptr,
          "未启用 Zbs 时 BSET 不应注册");
    check(cvm2::detail::exec::lookup(rv64_plain::inst_map, i(1, 0x0A, 63)) == nullptr,
          "未启用 Zbs 时 BSETI 不应注册");
}

CVMT_CASE(zbs_rv64_register) {
    check(run<isa::rv64i, isa::zbs>(r(1, 0x14), 0x100, 4) == 0x110,
          "BSET");
    check(run<isa::rv64i, isa::zbs>(r(1, 0x24), 0x11F, 4) == 0x10F,
          "BCLR");
    check(run<isa::rv64i, isa::zbs>(r(1, 0x34), 0x110, 4) == 0x100,
          "BINV");
    check(run<isa::rv64i, isa::zbs>(r(5, 0x24), 0x110, 4) == 1,
          "BEXT set bit");
    check(run<isa::rv64i, isa::zbs>(r(5, 0x24), 0x110, 5) == 0,
          "BEXT clear bit");
    check(run<isa::rv64i, isa::zbs>(r(1, 0x14), 0, 64) == 1,
          "BSET register index uses XLEN low bits");
}

CVMT_CASE(zbs_rv64_immediate) {
    check(run<isa::rv64i, isa::zbs>(i(1, 0x0A, 63), 0) == 0x8000'0000'0000'0000ull,
          "BSETI shamt[5]");
    check(run<isa::rv64i, isa::zbs>(i(1, 0x12, 63), UINT64_MAX) == 0x7FFF'FFFF'FFFF'FFFFull,
          "BCLRI shamt[5]");
    check(run<isa::rv64i, isa::zbs>(i(1, 0x1A, 63), 0x7FFF'FFFF'FFFF'FFFFull) == UINT64_MAX,
          "BINVI shamt[5]");
    check(run<isa::rv64i, isa::zbs>(i(5, 0x12, 63), UINT64_MAX) == 1,
          "BEXTI shamt[5]");
    check(run<isa::rv64i, isa::zbs>(i(5, 0x12, 63), 0x7FFF'FFFF'FFFF'FFFFull) == 0,
          "BEXTI clear high bit");
}

CVMT_CASE(zbs_rv32) {
    check(run<isa::rv32i, isa::zbs>(i(1, 0x0A, 31), 0) == 0x8000'0000u,
          "RV32 BSETI shamt[4]");
    check(run<isa::rv32i, isa::zbs>(i(1, 0x12, 31), 0xFFFF'FFFFu) == 0x7FFF'FFFFu,
          "RV32 BCLRI");
    check(run<isa::rv32i, isa::zbs>(i(1, 0x1A, 31), 0x7FFF'FFFFu) == 0xFFFF'FFFFu,
          "RV32 BINVI");
    check(run<isa::rv32i, isa::zbs>(i(5, 0x12, 31), 0x8000'0000u) == 1,
          "RV32 BEXTI");
    check(run<isa::rv32i, isa::zbs>(r(1, 0x14), 0, 32) == 1,
          "RV32 register index uses only the low five bits");
}

CVMT_CASE(zbs_reserved_encodings) {
    check(illegal<isa::rv32i, isa::zbs>(i(1, 0x0A, 0x20)),
          "RV32 BSETI shamt[5] 超出 XLEN 必须非法");
    check(illegal<isa::rv64i>(i(1, 0x0A, 63)),
          "未启用 Zbs 时 BSETI 必须非法");
    illegal_preserves_state<isa::rv32i, isa::zbs>(i(1, 0x0A, 0x20));
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
