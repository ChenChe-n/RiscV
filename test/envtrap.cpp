// ECALL / EBREAK 的陷入契约：精确异常停在陷入指令，恢复点由宿主决定。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include test/envtrap.cpp

#include <cstdint>
#include <cstdio>

#include "cvm/cvm.hpp"

namespace {

    namespace isa = cvm::detail::isa;
    namespace enc = cvm::inst;

    using call = cvm::environment_call;

    int g_fails = 0;

    void check(bool ok, const char* what) {
        if (!ok) {
            ++g_fails;
            std::printf("  FAIL  %s\n", what);
        }
    }

    constexpr std::uint64_t mem_size = 1u << 16;
    constexpr std::uint64_t base     = 0x1000;

    constexpr std::uint32_t ecall  = 0x0000'0073u;
    constexpr std::uint32_t ebreak = 0x0010'0073u;
    constexpr std::uint32_t addi   = enc::I::encode(0x13, 1, 0, 0, 7); // addi x1, x0, 7
    constexpr std::uint16_t c_ebreak = 0x9002u;

    /// 抛出的异常是否满足精确陷入契约；pc 在抛前抛后都不该变
    template <class VM>
    void take_call(VM& m, call::type want, std::uint32_t inst, std::uint8_t len) {
        const std::uint64_t before = m.pc();
        try {
            m.step();
            check(false, "应抛出 environment_call");
        } catch (const call& e) {
            check(e.kind() == want, "陷入类型应为 ECALL 或 EBREAK");
            check(e.inst() == inst, "异常应带原始编码");
            check(e.length() == len, "异常应带陷入指令长度");
            check(e.pc() == before, "异常 pc 应停在陷入指令");
            check(e.resume_pc() == before + len, "恢复点应为 pc + 长度");
            check(m.pc() == before, "库不应推进 pc");
        } catch (...) {
            check(false, "异常类型应为 environment_call");
        }
    }

    void ecall_contract() {
        std::printf("-- ECALL --\n");
        cvm::vm<isa::rv32i> m{mem_size};
        m.mem().store<std::uint32_t>(base, ecall);
        m.mem().store<std::uint32_t>(base + 4, addi);
        m.regs().pc = base;

        std::uint64_t resume = 0;
        try {
            m.step();
            check(false, "ECALL 应抛异常");
        } catch (const call& e) {
            resume = e.resume_pc();
            check(e.kind() == call::type::ecall, "ECALL 的类型");
            check(e.pc() == base, "ECALL 的 pc 应停在陷入指令");
            check(e.inst() == ecall, "ECALL 应带原始编码");
            check(e.length() == 4 && resume == base + 4, "ECALL 恢复点应为 pc+4");
            check(m.pc() == base, "库不应推进 pc");

            // 宿主可按基类统一接住，也可按 kind 分派
            const cvm::trap& t = e;
            check(t.what() != nullptr, "异常应能按 cvm::trap 捕获");
        }

        // 宿主不改 pc：精确异常允许重放，不会悄悄跳过指令
        bool replayed = false;
        try {
            m.step();
        } catch (const call& e) {
            replayed = e.pc() == base && e.kind() == call::type::ecall;
        }
        check(replayed, "宿主不推进 pc 时应可重放同一条陷入");

        // 宿主自行推进后，后续指令正常提交
        m.regs().pc = static_cast<decltype(m.regs().pc)>(resume);
        m.step();
        check(m.pc() == base + 8, "宿主推进后应继续执行");
        check(m.regs().x.ld(1) == 7, "后续 addi 应生效");
    }

    void variants() {
        std::printf("-- 变体 --\n");
        {
            cvm::vm<isa::rv32i> m{mem_size};
            m.mem().store<std::uint32_t>(base, ebreak);
            m.regs().pc = base;
            take_call(m, call::type::ebreak, ebreak, 4);
        }
        {
            cvm::vm<isa::rv64i> m{mem_size};
            m.mem().store<std::uint32_t>(base, ecall);
            m.regs().pc = base;
            take_call(m, call::type::ecall, ecall, 4);
        }
        {
            cvm::vm<isa::rv32i, isa::c> m{mem_size};
            m.mem().store<std::uint16_t>(base, c_ebreak);
            m.regs().pc = base;
            take_call(m, call::type::ebreak, c_ebreak, 2);
        }
    }

    void reserved() {
        std::printf("-- 保留编码 --\n");
        // funct7=0、funct3=0 但 rs1/rd/rs2 不合规的 SYSTEM 编码仍是非法指令
        const std::uint32_t rs2_2 = enc::R::encode(0x73, 0, 0, 0, 2, 0);
        const std::uint32_t rd_1  = enc::R::encode(0x73, 1, 0, 0, 0, 0);
        const std::uint32_t rs1_1 = enc::R::encode(0x73, 0, 0, 1, 0, 0);
        constexpr std::uint32_t wfi  = 0x1050'0073u;
        constexpr std::uint32_t mret = 0x3020'0073u;

        for (const std::uint32_t inst : {rs2_2, rd_1, rs1_1, wfi, mret}) {
            cvm::vm<isa::rv32i> m{mem_size};
            m.mem().store<std::uint32_t>(base, inst);
            m.regs().pc = base;
            bool illegal = false;
            try {
                m.step();
            } catch (const cvm::illegal_instruction& e) {
                illegal = e.pc() == base && e.inst() == inst;
            } catch (...) {
            }
            check(illegal, "保留/未实现编码应是 illegal_instruction 且 pc 不动");
        }
    }

    void counters() {
        std::printf("-- 计数 --\n");
        cvm::vm<isa::rv32i, isa::zicntr> m{mem_size};
        m.mem().store<std::uint32_t>(base, ecall);
        m.mem().store<std::uint32_t>(base + 4, addi);
        m.regs().pc = base;
        try {
            m.step();
        } catch (const call& e) {
            m.regs().pc = static_cast<decltype(m.regs().pc)>(e.resume_pc());
        }
        check(m.regs().ctr.instret == 0, "陷入指令不计入已提交数");
        check(m.regs().ctr.cycle == 1, "陷入也消耗一个模拟周期，CYCLE 不停");
        check(m.regs().ctr.cycle > m.regs().ctr.instret, "CYCLE 与 INSTRET 应已解耦");
        m.step();
        check(m.regs().ctr.instret == 1, "宿主推进后正常指令才计入");
        check(m.regs().ctr.cycle == 2, "正常指令再推进一个周期");
    }

} // namespace

int main() {
    ecall_contract();
    variants();
    reserved();
    counters();
    if (g_fails == 0)
        std::printf("envtrap OK\n");
    else
        std::printf("envtrap %d failures\n", g_fails);
    return g_fails != 0;
}
