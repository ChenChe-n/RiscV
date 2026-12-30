// Zcmop：八个保留编码启用后作为提示执行，关闭时仍然非法。

#include <cstdint>
#include <cstdio>

#include "framework/framework.hpp"
#include "cvm2/cvm2.hpp"

namespace {
    namespace isa = cvm2::isa;
    using cvm2test::check;
    constexpr std::uint64_t base = 0x1000;

    template <class... Ext>
    bool illegal(std::uint16_t inst) {
        cvm2::test_vm<Ext...> m{0x4000};
        m.regs().pc = static_cast<decltype(m.regs().pc)>(base);
        m.mem().template store<std::uint16_t>(base, inst);
        const auto trap = m.step();
        return trap && std::holds_alternative<cvm2::illegal_instruction>(*trap);
    }
} // namespace

CVMT_CASE(zcmop_gate_and_no_table_growth) {
    using plain   = cvm2::vcpu<isa::rv64i, isa::c>;
    using enabled = cvm2::vcpu<isa::rv64i, isa::c, isa::zcmop>;
    static_assert(!decltype(plain::inst_map)::has_zcmop);
    static_assert(decltype(enabled::inst_map)::has_zcmop);
    check(sizeof(typename plain::regs_t) == sizeof(typename enabled::regs_t),
          "Zcmop 不应增加寄存器状态");
    check(sizeof(plain::inst_map) == sizeof(enabled::inst_map),
          "Zcmop 的专用分派不应增加表空间");
}

CVMT_CASE(zcmop_all_hints_are_noops) {
    for (std::uint32_t n = 1; n <= 15; n += 2) {
        const auto inst = static_cast<std::uint16_t>(0x6081u + (((n - 1) / 2) << 8));
        check(illegal<isa::rv64i, isa::c>(inst), "未启用 Zcmop 时 C.MOP.N 编码应保留/非法");

        cvm2::test_vm<isa::rv64i, isa::c, isa::zcmop> m{0x4000};
        m.regs().pc                = static_cast<decltype(m.regs().pc)>(base);
        const std::uint64_t before = 0x1234'5678'9ABC'0000ull | n;
        m.regs().x.st(static_cast<std::uint8_t>(n), before);
        m.mem().template store<std::uint16_t>(base, inst);
        const auto trap = m.step();
        check(!trap, "启用 Zcmop 后 C.MOP.N 不应陷入");
        check(m.pc() == base + 2, "C.MOP.N 应前进 2 字节");
        check(m.regs().x.ld(static_cast<std::uint8_t>(n)) == before,
              "C.MOP.N 不应改变整数寄存器");
    }
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
