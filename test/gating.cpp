// 编译期功能裁切验收：没启用的扩展不应留下任何结构与流程。
//
// 三件事必须同时成立：
//   1. 未启用 C：寄存器组不长、表里没有 by_quadrant、取指一次整字读、16 位编码非法、
//      pc 须 4 字节对齐；
//   2. 未启用 Zicsr：没有 CSR 成员、csrr* 不在表里、执行即非法指令；
//   3. 未启用 M：乘除编码不在表里、执行即非法指令，且启用后也不增加寄存器状态；
//   4. 启用后行为正确（C 走 16 位、zicsr 能读能写、M 能算乘积）。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include test/gating.cpp

#include <cstdint>
#include <cstdio>
#include <type_traits>
#include <utility>

#include "cvm/cvm.hpp"

namespace {

    namespace ci  = cvm::cpu::inst;
    namespace enc = cvm::inst;
    namespace isa = cvm::detail::isa;

    using rv32    = isa::rv32i;
    using rv64    = isa::rv64i;
    using cpu32   = cvm::vcpu<rv32>;
    using cpu32c  = cvm::vcpu<rv32, isa::c>;
    using cpu32z  = cvm::vcpu<rv32, isa::zicsr>;
    using cpu32m  = cvm::vcpu<rv32, isa::m>;
    using regs32  = cpu32::regs_t;
    using regs32c = cpu32c::regs_t;
    using regs32z = cpu32z::regs_t;
    using regs32m = cpu32m::regs_t;

    int g_fails = 0;

    void check(bool ok, const char* what) {
        if (!ok) {
            ++g_fails;
            std::printf("  FAIL  %s\n", what);
        }
    }

    /// 检测寄存器组里是否存在某成员
    template <class R, class = void>
    struct has_csr : std::false_type {};
    template <class R>
    struct has_csr<R, std::void_t<decltype(std::declval<R&>().csr)>> : std::true_type {};

    template <class R, class = void>
    struct has_freg : std::false_type {};
    template <class R>
    struct has_freg<R, std::void_t<decltype(std::declval<R&>().f)>> : std::true_type {};

    template <class T, class = void>
    struct has_quadrant : std::false_type {};
    template <class T>
    struct has_quadrant<T, std::void_t<decltype(std::declval<const T&>().by_quadrant)>> : std::true_type {};

    constexpr std::uint64_t mem_size = 1u << 16;
    constexpr std::uint64_t base     = 0x1000;

    // ---------------------------------------------------------------- 结构

    void struct_checks() {
        std::printf("-- 结构 --\n");

        // C 不引入寄存器状态：两个配置的寄存器组一样大
        check(sizeof(regs32c) == sizeof(regs32), "isa::c 不应增加寄存器组大小");
        // 未启用 C 的表里根本没有 by_quadrant
        check(!has_quadrant<decltype(cpu32::inst_map)>::value, "未启用 C 时不应存在 by_quadrant");
        check(has_quadrant<decltype(cpu32c::inst_map)>::value, "启用 C 后应有 by_quadrant");
        check(sizeof(cpu32c::inst_map) > sizeof(cpu32::inst_map), "启用 C 后分派表应变大");

        // Zicsr 的 9 个 CSR 字段约 72 B；未启用时一个字节都不占
        check(!has_csr<regs32>::value, "未启用 Zicsr 时不应有 csr 成员");
        check(has_csr<regs32z>::value, "启用 Zicsr 后应有 csr 成员");
        check(sizeof(regs32z) > sizeof(regs32), "启用 Zicsr 后寄存器组应变大");

        // M 与 C 一样不带架构状态，寄存器组一个字节都不该长
        check(sizeof(regs32m) == sizeof(regs32), "isa::m 不应增加寄存器组大小");

        // 未启用任何扩展时也不该带浮点状态
        check(!has_freg<regs32>::value, "未启用 F 时不应有浮点寄存器组");

        check(!cpu32::compressed && cpu32c::compressed, "vcpu::compressed 应随 isa::c 变化");
        check(!decltype(cpu32::inst_map)::has_compressed, "表自身的 has_compressed 应一致");
        std::printf("  vcpu<rv32i>=%zu B  vcpu<rv32i,c>=%zu B  vcpu<rv32i,zicsr>=%zu B\n",
                    sizeof(cpu32), sizeof(cpu32c), sizeof(cpu32z));
        std::printf("  表 rv32i=%zu B  rv32i+c=%zu B\n", sizeof(cpu32::inst_map),
                    sizeof(cpu32c::inst_map));
    }

    // ---------------------------------------------------------------- 行为

    /// 在给定 pc 上放一条指令并单步；返回是否抛出 Ex
    template <class Ex, class... Ext>
    bool steps_to_trap(std::uint64_t pc, std::uint32_t inst, std::uint16_t width) {
        cvm::vm<Ext...> machine{mem_size};
        machine.regs().pc = static_cast<decltype(machine.regs().pc)>(pc);
        if (width == 2)
            machine.mem().template store<std::uint16_t>(base, static_cast<std::uint16_t>(inst));
        else
            machine.mem().template store<std::uint32_t>(base, inst);
        try {
            machine.step();
        } catch (const Ex&) {
            return true;
        } catch (...) {
            return false;
        }
        return false;
    }

    /// 放一条指令单步后取 pc；抛异常返回 0
    template <class... Ext>
    std::uint64_t step_pc(std::uint32_t inst, std::uint16_t width) {
        cvm::vm<Ext...> machine{mem_size};
        machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
        if (width == 2)
            machine.mem().template store<std::uint16_t>(base, static_cast<std::uint16_t>(inst));
        else
            machine.mem().template store<std::uint32_t>(base, inst);
        machine.step();
        return machine.pc();
    }

    void behavior_checks() {
        std::printf("-- 行为 --\n");

        const std::uint32_t addi = enc::I::encode(0x13, 1, 0, 0, 1); // addi x1, x0, 1
        const std::uint32_t cnop = 0x0001u;                          // c.nop
        const std::uint32_t csrrw = enc::I::encode(0x73, 1, 1, 0, 0x340); // csrrw x1, mscratch, x0

        // 未启用 C：32 位指令照常，16 位编码非法
        check(step_pc<rv32>(addi, 4) == base + 4, "未启用 C：addi 应前进 4");
        check(steps_to_trap<cvm::illegal_instruction, rv32>(base, cnop, 2),
              "未启用 C：16 位编码应报非法指令");

        // 未启用 C：pc 必须 4 字节对齐
        check(steps_to_trap<cvm::misaligned_fetch, rv32>(base + 2, addi, 4),
              "未启用 C：pc 非 4 对齐应报 misaligned_fetch");

        // 启用 C：16 位指令可执行，pc 前进 2；奇数 pc 仍非法
        check(step_pc<rv32, isa::c>(cnop, 2) == base + 2, "启用 C：c.nop 应前进 2");
        check(steps_to_trap<cvm::misaligned_fetch, rv32, isa::c>(base + 1, addi, 4),
              "启用 C：pc 奇数应报 misaligned_fetch");

        // 未启用 Zicsr：csrr* 不在表里
        check(steps_to_trap<cvm::illegal_instruction, rv32>(base, csrrw, 4),
              "未启用 Zicsr：csrrw 应报非法指令");
        // 启用 Zicsr：能执行并读到 mscratch
        {
            cvm::vm<rv32, isa::zicsr> machine{mem_size};
            machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
            machine.regs().csr.write(0x340, 0x1234'5678u);
            machine.mem().template store<std::uint32_t>(base, csrrw);
            machine.step();
            check(machine.regs().x.ld(1) == 0x1234'5678u, "启用 Zicsr：csrrw 应读到旧的 mscratch");

            std::uint64_t now = 0;
            check(machine.regs().csr.read(0x340, now) && now == 0,
                  "启用 Zicsr：csrrw 的 rs1=x0 应把 mscratch 清零");
        }

        // 未启用 M：乘除编码不在表里；启用后能算出低 32 位乘积
        const std::uint32_t mul = enc::R::encode(0x33, 5, 0, 6, 7, 0x01);
        check(steps_to_trap<cvm::illegal_instruction, rv32>(base, mul, 4),
              "未启用 M：mul 应报非法指令");
        {
            cvm::vm<rv32, isa::m> machine{mem_size};
            machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
            machine.regs().x.st(6, 0xFFFF'FFFFu);
            machine.regs().x.st(7, 2u);
            machine.mem().template store<std::uint32_t>(base, mul);
            machine.step();
            check(machine.regs().x.ld(5) == 0xFFFF'FFFEu, "启用 M：mul 应取低 32 位乘积");
        }

        // 浮点的 fcsr 属于 F，与 Zicsr 无关：启用 F 就该有
        check(!has_freg<regs32z>::value, "只启用 Zicsr 不应带来浮点寄存器");
        check(has_freg<cvm::vcpu<rv32, isa::f>::regs_t>::value, "启用 F 应带浮点寄存器组");
    }

} // namespace

int main() {
    std::printf("=== 编译期功能裁切 ===\n");
    struct_checks();
    behavior_checks();
    std::printf("\n%s（%d 项失败）\n", g_fails == 0 ? "全部通过" : "存在失败", g_fails);
    return g_fails == 0 ? 0 : 1;
}
