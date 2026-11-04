// 编译期功能裁切验收：没启用的扩展不应留下任何结构与流程。
//
//   1. 未启用 C：寄存器组不长、表里没有 by_quadrant、取指一次整字读、16 位编码非法、
//      pc 须 4 字节对齐；
//   2. 未启用 Zicsr：没有 CSR 成员、csrr* 不在表里、执行即非法指令；
//   3. 未启用 M：乘除编码不在表里、执行即非法指令，且启用后也不增加寄存器状态；
//   4. 未启用 Zifencei：fence.i 不在表里；FENCE 仍属于 I；
//   5. C 的浮点压缩访存只在 C 与 F/D 同时启用时注册，RV64 的 Q0/3 仍是 C.LD；
//   6. 未启用 Zicntr：没有计数器槽、cycle 地址非法；启用后 CYCLE 数模拟周期、
//      INSTRET 数退休指令，陷入时前者继续走、后者不动；
//   7. 未启用 A：没有保留槽、opcode 0x2F 非法；启用后按宽度只占一格，
//      不进 funct7 子表（表大小不变），.D 只在 RV64 注册；
//   8. 启用后行为正确（C 走 16 位、zicsr 能读能写、M 能算乘积、AMO 能读改写）。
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
    using cpu32    = cvm::vcpu<rv32>;
    using cpu32c   = cvm::vcpu<rv32, isa::c>;
    using cpu32z   = cvm::vcpu<rv32, isa::zicsr>;
    using cpu32m   = cvm::vcpu<rv32, isa::m>;
    using cpu32zif = cvm::vcpu<rv32, isa::zifencei>;
    using cpu32f   = cvm::vcpu<rv32, isa::f>;
    using cpu32fc  = cvm::vcpu<rv32, isa::f, isa::c>;
    using cpu32fdc = cvm::vcpu<rv32, isa::f, isa::d, isa::c>;
    using cpu64fdc = cvm::vcpu<rv64, isa::f, isa::d, isa::c>;
    using cpu32ctr = cvm::vcpu<rv32, isa::zicsr, isa::zicntr>;
    using cpu32a   = cvm::vcpu<rv32, isa::a>;
    using cpu64    = cvm::vcpu<rv64>;
    using cpu64a   = cvm::vcpu<rv64, isa::a>;
    using regs32    = cpu32::regs_t;
    using regs32c   = cpu32c::regs_t;
    using regs32z   = cpu32z::regs_t;
    using regs32m   = cpu32m::regs_t;
    using regs32zif = cpu32zif::regs_t;
    using regs32ctr = cpu32ctr::regs_t;
    using regs32a   = cpu32a::regs_t;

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

    template <class R, class = void>
    struct has_resv : std::false_type {};
    template <class R>
    struct has_resv<R, std::void_t<decltype(std::declval<R&>().resv)>> : std::true_type {};

    template <class R, class = void>
    struct has_ctr : std::false_type {};
    template <class R>
    struct has_ctr<R, std::void_t<decltype(std::declval<R&>().ctr)>> : std::true_type {};

    template <class T, class = void>
    struct has_quadrant : std::false_type {};
    template <class T>
    struct has_quadrant<T, std::void_t<decltype(std::declval<const T&>().by_quadrant)>> : std::true_type {};

    /// 函数指针直接比 nullptr 会被 -Waddress 判为恒真（constexpr 表折叠成具体 thunk）
    template <class Tab>
    bool has_handler(const Tab& tab, std::uint32_t inst) {
        return reinterpret_cast<std::uintptr_t>(ci::lookup(tab, inst)) != 0;
    }

    constexpr std::uint32_t fence_i = 0x0000'100Fu;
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

        // Zifencei：一条指令、零状态；FENCE 仍留在 I 里
        check(sizeof(regs32zif) == sizeof(regs32), "isa::zifencei 不应增加寄存器组大小");
        check(!has_handler(cpu32::inst_map, fence_i), "未启用 Zifencei 时 fence.i 应未注册");
        check(has_handler(cpu32zif::inst_map, fence_i), "启用 Zifencei 后 fence.i 应注册");
        check(has_handler(cpu32::inst_map, 0x0000'000Fu), "FENCE 属于 I，不该被拆走");

        // C 的浮点压缩访存：只在 C 与 F/D 同时启用时进表
        check(!decltype(cpu32f::inst_map)::has_compressed, "只启用 F 不应带压缩维度");
        check(!has_handler(cpu32c::inst_map, 0x6000u), "只启用 C 不应注册 C.FLW");
        check(has_handler(cpu32fc::inst_map, 0x6000u), "C+F 应注册 C.FLW");
        check(has_handler(cpu32fc::inst_map, 0xE022u), "C+F 应注册 C.FSWSP");
        check(!has_handler(cpu32fc::inst_map, 0x2000u), "没启用 D 不应注册 C.FLD");
        check(has_handler(cpu32fdc::inst_map, 0x2402u), "C+F+D 应注册 C.FLDSP");
        check(has_handler(cpu64fdc::inst_map, 0x2402u), "RV64 的 C+F+D 应注册 C.FLDSP");
        check(has_handler(cpu64fdc::inst_map, 0x6000u), "RV64 的 Q0/3 仍是 C.LD");

        // Zicntr：未启用零状态，启用后每组 hart 自带计数
        check(!has_ctr<regs32>::value, "未启用 Zicntr 时不应有计数器槽");
        check(!has_ctr<regs32z>::value, "只启用 Zicsr 不应带来计数器槽");
        check(has_ctr<regs32ctr>::value, "启用 Zicntr 后应有计数器槽");
        check(sizeof(regs32ctr) > sizeof(regs32z), "启用 Zicntr 后寄存器组应变大");

        // A：只在启用后才有保留槽；编码按宽度各占一格，不引入 funct7 子表行
        check(!has_resv<regs32>::value, "未启用 A 时不应有保留槽");
        check(has_resv<regs32a>::value, "启用 A 后应有保留槽");
        check(sizeof(regs32a) > sizeof(regs32), "启用 A 后寄存器组应变大");
        check(sizeof(cpu32a::inst_map) == sizeof(cpu32::inst_map),
              "A 按宽度只占一格，不该新增 funct7 子表行");
        check(sizeof(cpu64a::inst_map) == sizeof(cpu64::inst_map),
              "RV64 的 .D 也只占一格");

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

        // ------------------------------------------------ Zifencei
        check(steps_to_trap<cvm::illegal_instruction, rv32>(base, fence_i, 4),
              "未启用 Zifencei：fence.i 应报非法指令");
        check(step_pc<rv32, isa::zifencei>(fence_i, 4) == base + 4,
              "启用 Zifencei：fence.i 应前进 4");

        // RV64 的 Q0/3 是 C.LD，不能被 C.FLW 顶掉
        {
            cvm::vm<rv64, isa::f, isa::d, isa::c> machine{mem_size};
            machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
            machine.regs().x.st(8, base + 16);
            machine.mem().template store<std::uint16_t>(base, 0x6000u); // c.ld x8, 0(x8)
            machine.mem().template store<std::uint64_t>(base + 16, 0x1122'3344'5566'7788ull);
            machine.step();
            check(machine.regs().x.ld(8) == 0x1122'3344'5566'7788ull,
                  "RV64 的 Q0/3 应执行 C.LD 而不是 C.FLW");
        }

        // ------------------------------------------------ A
        const std::uint32_t amoadd_w = enc::R::encode(0x2F, 7, 2, 5, 6, 0x00);
        const std::uint32_t amoadd_d = enc::R::encode(0x2F, 7, 3, 5, 6, 0x00);
        check(steps_to_trap<cvm::illegal_instruction, rv32>(base, amoadd_w, 4),
              "未启用 A：amoadd.w 应报非法指令");
        check(steps_to_trap<cvm::illegal_instruction, rv32, isa::a>(base, amoadd_d, 4),
              "RV32 启用 A：amoadd.d 仍应非法（只有 RV64 注册）");

        {
            cvm::vm<rv32, isa::a> machine{mem_size};
            machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
            machine.regs().x.st(5, 0x100);
            machine.regs().x.st(6, 5);
            machine.mem().template store<std::uint32_t>(base, amoadd_w);
            machine.mem().template store<std::uint32_t>(0x100, 0x37);
            machine.step();
            check(machine.regs().x.ld(7) == 0x37 && machine.mem().template load<std::uint32_t>(0x100) == 0x3C,
                  "启用 A：amoadd.w 应返回旧值并写回新值");

            // 原子指令要求自然对齐
            machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
            machine.regs().x.st(5, 0x102);
            machine.mem().template store<std::uint32_t>(base, amoadd_w);
            bool trapped = false;
            try {
                machine.step();
            } catch (const cvm::misaligned_access&) {
                trapped = true;
            }
            check(trapped, "启用 A：未对齐的 amoadd.w 应报 misaligned_access");
        }

        // ------------------------------------------------ Zicntr
        constexpr std::uint32_t csrr_cycle  = enc::I::encode(0x73, 6, 2, 0, 0xC00);
        constexpr std::uint32_t csrr_time   = enc::I::encode(0x73, 7, 2, 0, 0xC01);
        constexpr std::uint32_t csrr_high   = enc::I::encode(0x73, 8, 2, 0, 0xC80);
        constexpr std::uint32_t csrr_timeh  = enc::I::encode(0x73, 9, 2, 0, 0xC81);
        constexpr std::uint32_t csrr_insth  = enc::I::encode(0x73, 10, 2, 0, 0xC82);
        constexpr std::uint32_t csrrw_cycle = enc::I::encode(0x73, 0, 1, 0, 0xC00);
        check(steps_to_trap<cvm::illegal_instruction, rv32, isa::zicsr>(base, csrr_cycle, 4),
              "未启用 Zicntr：读 cycle 应报非法指令");
        check(steps_to_trap<cvm::illegal_instruction, rv64, isa::zicsr, isa::zicntr>(
                  base, csrr_high, 4),
              "RV64 上 cycleh 是保留地址，应报非法指令");
        check(steps_to_trap<cvm::illegal_instruction, rv64, isa::zicsr, isa::zicntr>(
                  base, csrr_timeh, 4),
              "RV64 上 timeh 是保留地址，应报非法指令");
        {
            cvm::vm<rv32, isa::zicsr, isa::zicntr> machine{mem_size};
            const std::uint32_t addi0 = enc::I::encode(0x13, 0, 0, 0, 0);
            for (int i = 0; i < 10; ++i) {
                machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
                machine.mem().template store<std::uint32_t>(base, addi0);
                machine.step();
            }
            check(machine.regs().ctr.cycle == 10 && machine.regs().ctr.instret == 10,
                  "10 个模拟周期 + 10 条成功退休（理想 CPI=1 时两者相等）");

            const auto read_csr = [&](std::uint32_t inst, std::uint8_t id) {
                machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
                machine.mem().template store<std::uint32_t>(base, inst);
                machine.step();
                return static_cast<std::uint64_t>(machine.regs().x.ld(id));
            };
            // CYCLE 在周期开始推进，rdcycle 读到的是含当前周期的计数
            check(read_csr(csrr_cycle, 6) == 11, "csrrs 应读到含当前周期的 cycle");
            // TIME 是独立的真实时钟：注入基值并冻结后应读到确定的 64 位值
            machine.regs().ctr.time_frozen = true;
            machine.regs().ctr.time_base   = 0x1'0000'0042ull;
            check(read_csr(csrr_time, 7) == 0x42u, "RV32 的 time 应读到低 32 位");
            check(read_csr(csrr_timeh, 9) == 1u, "RV32 的 timeh 应读到高 32 位");
            machine.regs().ctr.time_frozen = false;
            const auto t0 = machine.regs().ctr.time_now();
            const auto t1 = machine.regs().ctr.time_now();
            check(t1 >= t0, "未冻结时 TIME 应按固定频率单调不减");
            machine.regs().ctr.cycle = 0x1'0000'0042ull;
            check(read_csr(csrr_high, 8) == 1, "RV32 cycleh 应读到高 32 位");
            machine.regs().ctr.instret = 0x1'0000'0042ull;
            check(read_csr(csrr_insth, 10) == 1u, "RV32 instreth 应读到高 32 位");

            // 异常穿透：时钟照走，但没有指令退休，两个计数器从此不再相等
            const auto cycle_before   = machine.regs().ctr.cycle;
            const auto instret_before = machine.regs().ctr.instret;
            const auto gap_before     = cycle_before - instret_before;
            machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
            machine.mem().template store<std::uint32_t>(base, csrrw_cycle);
            bool trapped = false;
            try {
                machine.step();
            } catch (const cvm::illegal_instruction&) {
                trapped = true;
            }
            check(trapped, "写只读计数器应报非法指令");
            check(machine.regs().ctr.cycle == cycle_before + 1,
                  "异常周期仍应推进 CYCLE（时钟不停）");
            check(machine.regs().ctr.instret == instret_before, "异常指令不算退休");
            check(machine.regs().ctr.cycle - machine.regs().ctr.instret == gap_before + 1,
                  "每次陷入都应拉开 CYCLE 与 INSTRET 的差");

            // 连续陷入、取指不对齐、访存越界三类异常同样只推进 CYCLE
            const auto gap = machine.regs().ctr.cycle - machine.regs().ctr.instret;
            for (int i = 0; i < 3; ++i) {
                try {
                    machine.step();
                } catch (const cvm::illegal_instruction&) {
                }
            }
            machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base + 2);
            try {
                machine.step();
            } catch (const cvm::misaligned_fetch&) {
            }
            machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
            machine.mem().template store<std::uint32_t>(base, enc::I::encode(0x03, 5, 2, 1, 0));
            machine.regs().x.st(1, 0xFFFF'FFF0u);
            try {
                machine.step();
            } catch (const cvm::memory_fault&) {
            }
            check(machine.regs().ctr.cycle - machine.regs().ctr.instret == gap + 5,
                  "3 次非法 + 1 次不对齐 + 1 次访存越界应共 5 个无退休周期");

            // 宿主可为访存等待、陷入惩罚额外注入周期，不影响 INSTRET
            const auto c = machine.regs().ctr.cycle;
            const auto i = machine.regs().ctr.instret;
            machine.regs().ctr.advance_cycles(7);
            check(machine.regs().ctr.cycle == c + 7 && machine.regs().ctr.instret == i,
                  "advance_cycles 只推进 CYCLE");

            machine.reset();
            check(machine.regs().ctr.cycle == 0 && machine.regs().ctr.instret == 0,
                  "reset 应清零计数器");
            check(machine.regs().ctr.time_base == 0 && !machine.regs().ctr.time_frozen,
                  "reset 应重建 TIME 的纪元与基值");
        }
        // 计数器是 per-hart 状态，两台机器互不干扰
        {
            cvm::vm<rv32, isa::zicsr, isa::zicntr> a{mem_size}, b{mem_size};
            const std::uint32_t addi0 = enc::I::encode(0x13, 0, 0, 0, 0);
            for (auto* m : {&a, &a, &a, &b}) {
                m->regs().pc = static_cast<decltype(m->regs().pc)>(base);
                m->mem().template store<std::uint32_t>(base, addi0);
                m->step();
            }
            check(a.regs().ctr.cycle == 3 && b.regs().ctr.cycle == 1,
                  "计数器应按 hart 隔离");
        }
        // RV64 的 rdtime 直接给出完整 64 位，不需要 *h
        {
            cvm::vm<rv64, isa::zicsr, isa::zicntr> machine{mem_size};
            machine.regs().ctr.time_frozen = true;
            machine.regs().ctr.time_base   = 0x1'0000'0042ull;
            machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
            machine.mem().template store<std::uint32_t>(base, csrr_time);
            machine.step();
            check(machine.regs().x.ld(7) == 0x1'0000'0042ull,
                  "RV64 的 time 应读到完整 64 位");
        }
    }

} // namespace

int main() {
    std::printf("=== 编译期功能裁切 ===\n");
    struct_checks();
    behavior_checks();
    std::printf("\n%s（%d 项失败）\n", g_fails == 0 ? "全部通过" : "存在失败", g_fails);
    return g_fails == 0 ? 0 : 1;
}
