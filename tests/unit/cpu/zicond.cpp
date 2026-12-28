// Zicond：覆盖条件为零/非零时的选择语义和扩展隔离。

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
    std::uint64_t run(std::uint32_t inst, std::uint64_t value, std::uint64_t condition) {
        cvm2::test_vm<Ext...> machine{0x4000};
        machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
        machine.regs().x.st(6, value);
        machine.regs().x.st(7, condition);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(!trap, std::format("Zicond 指令不应陷入，编码={:#010x}", inst));
        check(machine.pc() == base + 4, "Zicond 指令应前进 4 字节");
        return machine.regs().x.ld(5);
    }

    constexpr std::uint32_t r(std::uint8_t funct3) {
        return enc::R::encode(0x33, 5, funct3, 6, 7, 0x07);
    }
}

CVMT_CASE(zicond_gating) {
    using plain = cvm2::vcpu<isa::rv64i>;
    using with_ext = cvm2::vcpu<isa::rv64i, isa::zicond>;
    check(sizeof(typename plain::regs_t) == sizeof(typename with_ext::regs_t),
          "Zicond 不应增加寄存器状态");
    check(sizeof(with_ext::inst_map) > sizeof(plain::inst_map),
          "启用 Zicond 后应增加指令表项");
    check(cvm2::detail::exec::lookup(plain::inst_map, r(5)) == nullptr,
          "未启用 Zicond 时 CZERO.EQZ 不应注册");
    check(cvm2::detail::exec::lookup(plain::inst_map, r(7)) == nullptr,
          "未启用 Zicond 时 CZERO.NEZ 不应注册");
}

CVMT_CASE(zicond_rv64) {
    check(run<isa::rv64i, isa::zicond>(r(5), 0x1234'5678'9ABC'DEF0ull, 0) == 0,
          "CZERO.EQZ 在 rs2=0 时清零");
    check(run<isa::rv64i, isa::zicond>(r(5), 0x1234'5678'9ABC'DEF0ull, 1) ==
              0x1234'5678'9ABC'DEF0ull,
          "CZERO.EQZ 在 rs2 非零时复制 rs1");
    check(run<isa::rv64i, isa::zicond>(r(7), 0x1234'5678'9ABC'DEF0ull, 0) ==
              0x1234'5678'9ABC'DEF0ull,
          "CZERO.NEZ 在 rs2=0 时复制 rs1");
    check(run<isa::rv64i, isa::zicond>(r(7), 0x1234'5678'9ABC'DEF0ull, 1) == 0,
          "CZERO.NEZ 在 rs2 非零时清零");
    check(run<isa::rv64i, isa::zicond>(r(5), 0x1234'5678'9ABC'DEF0ull,
                                      0x8000'0000'0000'0000ull) ==
              0x1234'5678'9ABC'DEF0ull,
          "CZERO.EQZ 应将仅最高位为 1 的 rs2 判为非零");
    check(run<isa::rv64i, isa::zicond>(r(7), 0x1234'5678'9ABC'DEF0ull,
                                      0x8000'0000'0000'0000ull) == 0,
          "CZERO.NEZ 应将仅最高位为 1 的 rs2 判为非零");
}

CVMT_CASE(zicond_rv32) {
    check(run<isa::rv32i, isa::zicond>(r(5), 0xFFFF'FFFFu, 0) == 0,
          "RV32 CZERO.EQZ");
    check(run<isa::rv32i, isa::zicond>(r(7), 0xFFFF'FFFFu, 0) == 0xFFFF'FFFFu,
          "RV32 CZERO.NEZ");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
