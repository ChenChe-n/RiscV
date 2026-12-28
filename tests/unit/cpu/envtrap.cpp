// ECALL / EBREAK 的陷入契约：以返回值传递，精确异常停在陷入指令。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include test/envtrap.cpp

#include <cstdint>
#include <cstdio>
#include <type_traits>

#include "cvm2/cvm2.hpp"

#include "framework/framework.hpp"

namespace {

    using cvm2test::check;

    namespace isa = cvm2::isa;
    namespace enc = cvm2::detail::decode;

    using call = cvm2::environment_call;



    constexpr std::uint64_t mem_size = 1u << 16;
    constexpr std::uint64_t base     = 0x1000;

    constexpr std::uint32_t ecall    = 0x0000'0073u;
    constexpr std::uint32_t ebreak   = 0x0010'0073u;
    constexpr std::uint32_t addi     = enc::I::encode(0x13, 1, 0, 0, 7); // addi x1, x0, 7
    constexpr std::uint16_t c_ebreak = 0x9002u;

    /// 单步返回的陷入是否满足契约；pc 在返回前后都不该变
    template <class VM>
    void take_call(VM& m, call::type want, std::uint32_t inst, std::uint8_t len) {
        const std::uint64_t before = m.pc();
        const cvm2::trap_ptr t      = m.step();
        const call*         e      = t ? std::get_if<call>(t.get()) : nullptr;
        check(e != nullptr, "应返回 environment_call");
        if (e == nullptr)
            return;
        check(e->kind == want, "陷入类型应为 ECALL 或 EBREAK");
        check(e->inst == inst, "陷入应带原始编码");
        check(e->len == len, "陷入应带指令长度");
        check(m.pc() == before, "库不应推进 pc");
    }

CVMT_CASE(ecall_contract) {
        std::printf("-- ECALL --\n");
        cvm2::test_vm<isa::rv32i> m{mem_size};
        m.mem().store<std::uint32_t>(base, ecall);
        m.mem().store<std::uint32_t>(base + 4, addi);
        m.regs().pc = base;

        const cvm2::trap_ptr t = m.step();
        const call*         e = t ? std::get_if<call>(t.get()) : nullptr;
        check(e != nullptr, "ECALL 应返回陷入");
        std::uint64_t resume = 0;
        if (e != nullptr) {
            resume = base + e->len;
            check(e->kind == call::type::ecall, "ECALL 的类型");
            check(e->inst == ecall, "ECALL 应带原始编码");
            check(e->len == 4 && resume == base + 4, "ECALL 恢复点应为 pc+4");
            check(m.pc() == base, "库不应推进 pc");
        }

        // 宿主不改 pc：精确异常允许重放，不会悄悄跳过指令
        const cvm2::trap_ptr again = m.step();
        const call*         e2    = again ? std::get_if<call>(again.get()) : nullptr;
        check(e2 != nullptr && e2->kind == call::type::ecall && m.pc() == base,
              "宿主不推进 pc 时应可重放同一条陷入");

        // 宿主自行推进后，后续指令正常提交
        m.regs().pc = static_cast<decltype(m.regs().pc)>(resume);
        m.step();
        check(m.pc() == base + 8, "宿主推进后应继续执行");
        check(m.regs().x.ld(1) == 7, "后续 addi 应生效");
    }

CVMT_CASE(variants) {
        std::printf("-- 变体 --\n");
        {
            cvm2::test_vm<isa::rv32i> m{mem_size};
            m.mem().store<std::uint32_t>(base, ebreak);
            m.regs().pc = base;
            take_call(m, call::type::ebreak, ebreak, 4);
        }
        {
            cvm2::test_vm<isa::rv64i> m{mem_size};
            m.mem().store<std::uint32_t>(base, ecall);
            m.regs().pc = base;
            take_call(m, call::type::ecall, ecall, 4);
        }
        {
            cvm2::test_vm<isa::rv32i, isa::c> m{mem_size};
            m.mem().store<std::uint16_t>(base, c_ebreak);
            m.regs().pc = base;
            take_call(m, call::type::ebreak, c_ebreak, 2);
        }
    }

CVMT_CASE(reserved) {
        std::printf("-- 保留编码 --\n");
        // 操作码与两个功能码都合法、但寄存器字段不合规的 SYSTEM 编码仍是非法指令
        const std::uint32_t rs2_2    = enc::R::encode(0x73, 0, 0, 0, 2, 0);
        const std::uint32_t rd_1     = enc::R::encode(0x73, 1, 0, 0, 0, 0);
        const std::uint32_t rs1_1    = enc::R::encode(0x73, 0, 0, 1, 0, 0);
        constexpr std::uint32_t wfi  = 0x1050'0073u;
        constexpr std::uint32_t mret = 0x3020'0073u;

        for (const std::uint32_t inst : {rs2_2, rd_1, rs1_1, wfi, mret}) {
            cvm2::test_vm<isa::rv32i> m{mem_size};
            m.mem().store<std::uint32_t>(base, inst);
            m.regs().pc = base;
            const cvm2::trap_ptr         t = m.step();
            const cvm2::illegal_instruction* e =
                t ? std::get_if<cvm2::illegal_instruction>(t.get()) : nullptr;
            check(e != nullptr && e->inst == inst && m.pc() == base,
                  "保留/未实现编码应是非法指令且 pc 不动");
        }
    }

CVMT_CASE(counters) {
        std::printf("-- 计数 --\n");
        cvm2::test_vm<isa::rv32i, isa::zicntr> m{mem_size};
        m.mem().store<std::uint32_t>(base, ecall);
        m.mem().store<std::uint32_t>(base + 4, addi);
        m.regs().pc = base;
        if (const cvm2::trap_ptr t = m.step()) {
            const call* e = std::get_if<call>(t.get());
            if (e != nullptr)
                m.regs().pc = static_cast<decltype(m.regs().pc)>(m.pc() + e->len);
        }
        check(m.regs().ctr.instret == 0, "陷入指令不计入已提交数");
        check(m.regs().ctr.cycle == 1, "陷入也消耗一个模拟周期，周期计数不停");
        check(m.regs().ctr.cycle > m.regs().ctr.instret, "周期与退休计数应已解耦");
        m.step();
        check(m.regs().ctr.instret == 1, "宿主推进后正常指令才计入");
        check(m.regs().ctr.cycle == 2, "正常指令再推进一个周期");

        using ctr_off = cvm2::detail::reg::counters<false>;
        using ctr_on = cvm2::detail::reg::counters<true>;
        static_assert(sizeof(ctr_off) == sizeof(ctr_on),
                      "只读零 HPM 实现不应增加 counters 实例空间");

        constexpr auto csr_inst = [](std::uint8_t f3, std::uint8_t rd, std::uint8_t rs1,
                                     std::uint16_t csr) {
            return enc::I::encode(0x73, rd, f3, rs1, csr);
        };
        constexpr std::uint16_t mhpmcounter3 = 0xB03;
        constexpr std::uint16_t mhpmevent3 = 0x323;

        // Zihpm 关闭时地址不存在，读写均触发非法指令。
        cvm2::test_vm<isa::rv64i, isa::zicsr, isa::zicntr> closed{mem_size};
        closed.regs().x.st(1, 0x55);
        closed.mem().store<std::uint32_t>(base, csr_inst(2, 2, 0, mhpmcounter3));
        closed.regs().pc = base;
        check(static_cast<bool>(closed.step()), "Zihpm 关闭时 HPM counter CSR 应不存在");
        closed.mem().store<std::uint32_t>(base + 4, csr_inst(1, 0, 1, mhpmcounter3));
        closed.mem().store<std::uint32_t>(base + 8, csr_inst(2, 2, 0, mhpmevent3));
        closed.mem().store<std::uint32_t>(base + 12, csr_inst(1, 0, 1, mhpmevent3));
        constexpr std::uint16_t pmu_hole = 0x321;
        closed.mem().store<std::uint32_t>(base + 16, csr_inst(2, 4, 0, pmu_hole));
        closed.mem().store<std::uint32_t>(base + 20, csr_inst(1, 0, 1, pmu_hole));
        closed.mem().store<std::uint32_t>(base + 24, csr_inst(2, 5, 0, pmu_hole));
        closed.regs().pc = base + 4;
        check(static_cast<bool>(closed.step()), "Zihpm 关闭时 HPM counter 写应非法");
        closed.regs().pc = base + 8;
        check(static_cast<bool>(closed.step()), "Zihpm 关闭时 event selector CSR 应不存在");
        closed.regs().pc = base + 12;
        check(static_cast<bool>(closed.step()), "Zihpm 关闭时 event selector 写应非法");
        closed.regs().pc = base + 16;
        check(!closed.step(), "独立 PMU 兼容存根读应保持合法");
        closed.regs().pc = base + 20;
        check(!closed.step(), "独立 PMU 兼容存根写应保持合法");
        closed.regs().pc = base + 24;
        check(!closed.step() && closed.regs().x.ld(4) == 0 && closed.regs().x.ld(5) == 0,
              "独立 PMU 兼容存根应读零且忽略写入");

        // Zihpm 开启时计数器与 event selector 都是硬连零；M 写入成功但无效果。
        cvm2::test_vm<isa::rv64i, isa::zicsr, isa::zicntr, isa::zihpm> open{mem_size};
        open.regs().x.st(1, 0x55);
        open.mem().store<std::uint32_t>(base, csr_inst(1, 0, 1, mhpmcounter3));
        open.mem().store<std::uint32_t>(base + 4, csr_inst(2, 2, 0, mhpmcounter3));
        open.mem().store<std::uint32_t>(base + 8, csr_inst(1, 0, 1, mhpmevent3));
        open.mem().store<std::uint32_t>(base + 12, csr_inst(2, 3, 0, mhpmevent3));
        open.regs().pc = base;
        for (unsigned i = 0; i < 4; ++i)
            check(!open.step(), "Zihpm CSR 读写应合法");
        check(open.regs().x.ld(2) == 0 && open.regs().x.ld(3) == 0,
              "HPM counter 与 event selector 写入后仍应读零");
        open.mem().store<std::uint32_t>(base + 16, csr_inst(1, 0, 1, 0xB83));
        open.regs().pc = base + 16;
        check(static_cast<bool>(open.step()), "RV64 不应实现 RV32 HPM 高半部 CSR");

        // RV32 的机器 counter/event 高半部也必须存在为零，写入被忽略。
        cvm2::test_vm<isa::rv32i, isa::zicsr, isa::zicntr, isa::zihpm> rv32{mem_size};
        constexpr std::uint16_t mhpmcounter3h = 0xB83;
        constexpr std::uint16_t mhpmevent3h = 0x723;
        rv32.regs().x.st(1, 0x1234);
        rv32.mem().store<std::uint32_t>(base, csr_inst(1, 0, 1, mhpmcounter3h));
        rv32.mem().store<std::uint32_t>(base + 4, csr_inst(2, 2, 0, mhpmcounter3h));
        rv32.mem().store<std::uint32_t>(base + 8, csr_inst(1, 0, 1, mhpmevent3h));
        rv32.mem().store<std::uint32_t>(base + 12, csr_inst(2, 3, 0, mhpmevent3h));
        rv32.regs().pc = base;
        for (unsigned i = 0; i < 4; ++i)
            check(!rv32.step(), "RV32 HPM 高半部 CSR 读写应合法");
        check(rv32.regs().x.ld(2) == 0 && rv32.regs().x.ld(3) == 0,
              "RV32 HPM 高半部写入后仍应读零");

        constexpr std::uint64_t hpm3_enable = std::uint64_t{1} << 3;
        constexpr std::uint16_t u_hpmcounter3 = 0xC03;
        cvm2::test_vm<isa::rv64i, isa::zicsr, isa::zicntr, isa::zihpm, isa::mode_s, isa::mode_u>
            priv64{mem_size};
        priv64.mem().pmp().set_addr(0, 0x4000 >> 2);
        priv64.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                        cvm2::detail::memory::pmp_file::w |
                                        cvm2::detail::memory::pmp_file::x |
                                        cvm2::detail::memory::pmp_file::a_tor);
        static_assert(cvm2::detail::reg::has_hpm_counters<
                          std::remove_reference_t<decltype(priv64.regs())>>::value,
                      "test VM should compile in HPM counter classification");
        static_assert(cvm2::detail::exec::zicsr::detail::counter_index<true>(u_hpmcounter3) == 3,
                      "U HPM CSR should classify as counter 3");
        check(priv64.regs().csr.write(0x306, 0), "设置测试初始 mcounteren");
        priv64.mem().store<std::uint32_t>(base, csr_inst(2, 6, 0, u_hpmcounter3));
        priv64.regs().pc = base;
        check(!priv64.step() && priv64.regs().x.ld(6) == 0,
              "M-mode 读取 HPM U 视图不受 counteren 限制");
        priv64.regs().csr.set_level(cvm2::mode_s);
        check(priv64.regs().csr.write(0x106, hpm3_enable), "设置测试初始 scounteren");
        priv64.regs().csr.set_level(cvm2::mode_u);
        check(!priv64.regs().csr.counter_ok(3), "测试状态应关闭 U-mode HPM counteren");
        priv64.regs().pc = base;
        priv64.step();
        std::uint64_t cause = 0;
        std::uint64_t epc = 0;
        check(priv64.regs().csr.read(0x342, cause) && cause == 2 &&
                  priv64.regs().csr.read(0x341, epc) && epc == base,
              "U-mode HPM 读在 mcounteren 关闭时应因非法 CSR 陷入");
        priv64.regs().csr.set_level(cvm2::mode_m);
        check(priv64.regs().csr.write(0x306, hpm3_enable), "开启 HPM counteren bit 3");
        priv64.regs().csr.set_level(cvm2::mode_s);
        check(priv64.regs().csr.write(0x106, 0), "关闭 scounteren bit 3");
        priv64.regs().csr.set_level(cvm2::mode_u);
        priv64.regs().pc = base;
        priv64.step();
        epc = 0;
        check(priv64.regs().csr.read(0x342, cause) && cause == 2 &&
                  priv64.regs().csr.read(0x341, epc) && epc == base,
              "U-mode HPM 读在 scounteren 关闭时应因非法 CSR 陷入");
        priv64.regs().csr.set_level(cvm2::mode_s);
        check(priv64.regs().csr.write(0x106, hpm3_enable), "开启 scounteren bit 3");
        priv64.regs().csr.set_level(cvm2::mode_u);
        priv64.regs().pc = base;
        check(!priv64.step() && priv64.regs().x.ld(6) == 0,
              "U-mode HPM 读在两级 counteren 开启后应返回零");

        // RV32 的高半部用户视图也按计数器编号 3 检查 mcounteren/scounteren。
        constexpr std::uint16_t u_hpmcounter3h = 0xC83;
        cvm2::test_vm<isa::rv32i, isa::zicsr, isa::zicntr, isa::zihpm, isa::mode_s, isa::mode_u>
            priv32{mem_size};
        priv32.mem().pmp().set_addr(0, 0x4000 >> 2);
        priv32.mem().pmp().set_cfg(0, cvm2::detail::memory::pmp_file::r |
                                        cvm2::detail::memory::pmp_file::w |
                                        cvm2::detail::memory::pmp_file::x |
                                        cvm2::detail::memory::pmp_file::a_tor);
        check(priv32.regs().csr.write(0x306, hpm3_enable), "RV32 开启 mcounteren bit 3");
        priv32.regs().csr.set_level(cvm2::mode_s);
        check(priv32.regs().csr.write(0x106, hpm3_enable), "RV32 开启 scounteren bit 3");
        priv32.mem().store<std::uint32_t>(base, csr_inst(2, 6, 0, u_hpmcounter3h));
        priv32.regs().csr.set_level(cvm2::mode_u);
        priv32.regs().pc = base;
        check(!priv32.step() && priv32.regs().x.ld(6) == 0,
              "RV32 U-mode 高半部 HPM CSR 在 counteren 开启后应返回零");
        priv32.regs().csr.set_level(cvm2::mode_m);
        check(priv32.regs().csr.write(0x306, 0), "RV32 关闭 mcounteren bit 3");
        priv32.regs().csr.set_level(cvm2::mode_u);
        priv32.regs().pc = base;
        priv32.step();
        cause = 0;
        epc = 0;
        check(priv32.regs().csr.read(0x342, cause) && cause == 2 &&
                  priv32.regs().csr.read(0x341, epc) && epc == base,
              "RV32 U-mode 高半部 HPM CSR 应因 counteren 关闭而非法陷入");
    }

} // namespace

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
