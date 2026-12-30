// 编译期裁切验收：没启用的扩展不应留下任何状态、表结构或分支。
//
// 逐项断言：压缩指令决定寄存器组之外的取指流程与对齐要求；控制状态寄存器、
// 乘除、指令屏障、计数器、原子扩展在未启用时既没有状态也没有编码；
// 压缩的浮点访存只在两个扩展同时启用时进表，且 64 位上被整数压缩指令占用
// 的那几格不被抢走；启用之后各扩展的行为正确。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include test/gating.cpp

#include <array>
#include <cstdint>
#include <cstdio>
#include <type_traits>
#include <utility>

#include "cvm2/cvm2.hpp"

#include "framework/framework.hpp"

namespace {

    using cvm2test::check;

    namespace ci  = cvm2::detail::exec;
    namespace enc = cvm2::detail::decode;
    namespace isa = cvm2::isa;

    static_assert(!ci::has_duplicate(std::array{
        ci::inst_info{0x13, 0, 0, 0x7F}, ci::inst_info{0x13, 0, 1, 0x7F},
        ci::inst_info{0x13, 1, 0, 0x7F}, ci::inst_info{0x33, 0, 0, 0x7F}}),
        "dispatch key set accepts distinct instruction encodings");
    static_assert(ci::has_duplicate(std::array{
        ci::inst_info{0x13, 0, 0, 0x7F}, ci::inst_info{0x13, 0, 1, 0x7F},
        ci::inst_info{0x13, 0, 0, 0x7F}}),
        "dispatch key set detects duplicate instruction encodings");

    using rv32    = isa::rv32i;
    using rv64    = isa::rv64i;
    using cpu32    = cvm2::vcpu<rv32>;
    using cpu32c   = cvm2::vcpu<rv32, isa::c>;
    using cpu32z   = cvm2::vcpu<rv32, isa::zicsr>;
    using cpu32zv  = cvm2::vcpu<rv32, isa::zicsr, isa::v>;
    using cpu32m   = cvm2::vcpu<rv32, isa::m>;
    using cpu32zif = cvm2::vcpu<rv32, isa::zifencei>;
    using cpu32f   = cvm2::vcpu<rv32, isa::f>;
    using cpu32fd  = cvm2::vcpu<rv32, isa::f, isa::d>;
    using cpu32fc  = cvm2::vcpu<rv32, isa::f, isa::c>;
    using cpu32fdc = cvm2::vcpu<rv32, isa::f, isa::d, isa::c>;
    using cpu64fdc = cvm2::vcpu<rv64, isa::f, isa::d, isa::c>;
    using cpu32ctr = cvm2::vcpu<rv32, isa::zicsr, isa::zicntr>;
    using cpu32ctrhpm = cvm2::vcpu<rv32, isa::zicsr, isa::zicntr, isa::zihpm>;
    using cpu32a   = cvm2::vcpu<rv32, isa::a>;
    using cpu64    = cvm2::vcpu<rv64>;
    using cpu64a   = cvm2::vcpu<rv64, isa::a>;
    /// 只写机器模式标签：机器级恒在，这一档不该改变任何东西
    using cpu32mm = cvm2::vcpu<rv32, isa::mode_m>;
    // S 依赖 U（特权规范卷 II），监督级那半寄存器用 M+U+S 全集量
    using cpu32s  = cvm2::vcpu<rv32, isa::zicsr, isa::mode_s, isa::mode_u>;
    using cpu32u  = cvm2::vcpu<rv32, isa::zicsr, isa::mode_u>;
    using cpu32usupm = cvm2::vcpu<rv32, isa::zicsr, isa::mode_u, isa::supm>;
    /// 设备标签依赖 zicsr；一台设备对应一个窗口槽位
    using cpu32dev = cvm2::vcpu<rv32, isa::zicsr, isa::vio_virtio_blk>;
    using regs32    = cpu32::regs_t;
    using regs32c   = cpu32c::regs_t;
    using regs32z   = cpu32z::regs_t;
    using regs32zv  = cpu32zv::regs_t;
    using regs32m   = cpu32m::regs_t;
    using regs32zif = cpu32zif::regs_t;
    using regs32ctr = cpu32ctr::regs_t;
    using regs32a   = cpu32a::regs_t;

    static_assert(!cvm2::detail::reg::has_counters<cpu32::regs_t>::value &&
                      !cvm2::detail::reg::has_counters<regs32z>::value,
                  "Zicntr disabled must omit the counter register group entirely");
    static_assert(sizeof(cvm2::detail::reg::counters<false>) ==
                      sizeof(cvm2::detail::reg::counters<true>),
                  "Zihpm's hardwired-zero implementation must not add counter state");
    static_assert(sizeof(cpu32ctr::regs_t) == sizeof(cpu32ctrhpm::regs_t),
                  "enabling Zihpm must not add runtime register storage");
    static_assert(sizeof(cpu32ctr::inst_map) == sizeof(cpu32ctrhpm::inst_map),
                  "Zihpm must not add dispatch entries or table storage");
    static_assert(!cvm2::detail::reg::has_vreg<regs32z>::value,
                  "V disabled must omit vector register and CSR state");
    static_assert(cvm2::detail::reg::has_vreg<regs32zv>::value,
                  "V enabled must contribute vector register and CSR state");
    static_assert(sizeof(cpu32zv::inst_map) > sizeof(cpu32z::inst_map),
                  "V disabled must omit vector dispatch table entries");


    /// 检测寄存器组里是否存在某成员
    template <class R, class = void>
    struct has_csr : std::false_type {};
    template <class R>
    struct has_csr<R, std::void_t<decltype(std::declval<R&>().csr)>> : std::true_type {};

    template <class R, class = void>
    struct has_freg : std::false_type {};
    template <class R>
    struct has_freg<R, std::void_t<decltype(std::declval<R&>().f)>> : std::true_type {};

    static_assert(!has_freg<regs32>::value,
                  "F disabled must omit floating-point register and CSR state");
    static_assert(has_freg<cpu32f::regs_t>::value && has_freg<cpu32fd::regs_t>::value,
                  "F and F+D configurations must both contain the shared FP state");
    static_assert(!cvm2::detail::reg::reg_groups_of<isa::d, rv32, isa::f, isa::d>::present,
                  "D must reuse F state instead of contributing another register group");

    static_assert(!cvm2::detail::reg::has_upm_state<cpu32u::regs_t>::value,
                  "Supm disabled must omit pointer-masking state");
    static_assert(cvm2::detail::reg::has_upm_state<cpu32usupm::regs_t>::value,
                  "Supm enabled must contribute pointer-masking state");

    template <class R, class = void>
    struct has_ctr : std::false_type {};
    template <class R>
    struct has_ctr<R, std::void_t<decltype(std::declval<R&>().ctr)>> : std::true_type {};

    /// 寄存器组有没有特权级可分，由控制状态寄存器组按扩展清单给出
    template <class R, class = void>
    struct has_privilege : std::false_type {};
    template <class R>
    struct has_privilege<R, std::void_t<decltype(R::has_privilege)>>
        : std::bool_constant<R::has_privilege> {};

    template <class T, class = void>
    struct has_quadrant : std::false_type {};
    template <class T>
    struct has_quadrant<T, std::void_t<decltype(std::declval<const T&>().by_quadrant)>> : std::true_type {};

    /// 窗口布局接口只在有设备的内存形态上存在
    template <class M, class = void>
    struct has_layout : std::false_type {};
    template <class M>
    struct has_layout<M, std::void_t<decltype(M::window_layout())>> : std::true_type {};

    /// 函数指针直接比 nullptr 会被 -Waddress 判为恒真（constexpr 表折叠成具体 thunk）
    template <class Tab>
    bool has_handler(const Tab& tab, std::uint32_t inst) {
        return reinterpret_cast<std::uintptr_t>(ci::lookup(tab, inst)) != 0;
    }

    constexpr std::uint32_t fence_i = 0x0000'100Fu;
    constexpr std::uint32_t fence_tso = 0x8330'000Fu;
    constexpr std::uint64_t mem_size = 1u << 16;
    constexpr std::uint64_t base     = 0x1000;

    // ---------------------------------------------------------------- 结构

CVMT_CASE(struct_checks) {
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
        check(!cvm2::detail::reg::has_vreg<regs32z>::value &&
                  cvm2::detail::reg::has_vreg<regs32zv>::value,
              "关闭 V 时没有向量状态，启用后才有向量状态");
        check(sizeof(regs32zv) > sizeof(regs32z), "启用 V 后寄存器组增加向量状态");
        check(!has_handler(cpu32z::inst_map, 0x0000F157u),
              "关闭 V 时不注册 vsetvli");
        check(has_handler(cpu32zv::inst_map, 0x0000F157u),
              "启用 V 后注册 vsetvli");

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

        // 计数器：未启用零状态，启用后每台机器自带计数
        check(!has_ctr<regs32>::value, "未启用 Zicntr 时不应有计数器槽");
        check(!has_ctr<regs32z>::value, "只启用 Zicsr 不应带来计数器槽");
        check(has_ctr<regs32ctr>::value, "启用 Zicntr 后应有计数器槽");
        check(sizeof(regs32ctr) > sizeof(regs32z), "启用 Zicntr 后寄存器组应变大");

        // A：零状态扩展——保留集是内存的写监视，归 memory；编码按宽度各占一格
        check(sizeof(regs32a) == sizeof(regs32), "A 是零状态扩展，不该长寄存器组");
        // 保留集本身 16 B，但末端成员可以落进基类尾部的填充里，实际多出来的
        // 是 8 还是 16 由 ABI 决定（MSVC 复用尾部填充）。要守的性质是
        // 「A 只带来保留集、不带来别的状态」，所以取上界而不是等号
        constexpr std::size_t resv_bytes = sizeof(cvm2::detail::memory::reservation);
        check(sizeof(cpu32a::memory_t) - sizeof(cpu32::memory_t) <= resv_bytes,
              "启用 A 只给内存加保留集本身");
        check(sizeof(cpu64a::memory_t) - sizeof(cpu64::memory_t) <= resv_bytes,
              "RV64 上同样只多保留集本身");
        check(sizeof(cpu32a::inst_map) == sizeof(cpu32::inst_map),
              "A 按宽度只占一格，不该新增 funct7 子表行");
        check(sizeof(cpu64a::inst_map) == sizeof(cpu64::inst_map),
              "RV64 的 .D 也只占一格");

        check(!cpu32::compressed && cpu32c::compressed, "vcpu::compressed 应随 isa::c 变化");
        check(!decltype(cpu32::inst_map)::has_compressed, "表自身的 has_compressed 应一致");

        // 特权模式：机器级恒在，标签只是把它写进清单；后两档才带来状态
        check(sizeof(cpu32mm::regs_t) == sizeof(regs32), "isa::mode_m 不应增加寄存器组大小");
        check(sizeof(cpu32mm::memory_t) == sizeof(cpu32::memory_t), "isa::mode_m 不应改变内存子系统");
        check(sizeof(cpu32mm::inst_map) == sizeof(cpu32::inst_map), "isa::mode_m 不应改变分派表");
        check(!has_privilege<cpu32mm::regs_t>::value, "只写机器模式标签不构成可切换的特权级");

        check(has_privilege<cpu32s::regs_t>::value, "启用监督模式后应有特权级");
        check(sizeof(cpu32s::regs_t) > sizeof(regs32z), "监督模式应带出监督级那半寄存器");
        check(sizeof(cpu32s::memory_t) > sizeof(cpu32z::memory_t), "监督模式应带出物理内存保护");
        check(sizeof(cpu32s::inst_map) > sizeof(cpu32z::inst_map), "监督模式应带出特权指令");

        check(has_privilege<cpu32u::regs_t>::value, "只启用用户模式也应有特权级");
        check(sizeof(cpu32u::regs_t) < sizeof(cpu32s::regs_t), "用户模式比监督模式少半套寄存器");
        check(sizeof(cpu32u::memory_t) == sizeof(cpu32s::memory_t), "保护条目随特权级出现，与级数无关");

        // 设备窗口：一台设备一个编译期槽位，没有设备标签时整块消失
        check(std::is_same_v<cpu32z::vio_t, cvm2::vio>, "无设备时总线仍是基础形态本身");
        check(!cpu32z::vio_t::has_devices && cpu32dev::vio_t::has_devices,
              "has_devices 应随设备标签变化");
        check(sizeof(cpu32dev::memory_t) - sizeof(cpu32z::memory_t) == sizeof(void*),
              "一台设备只给内存加一个窗口槽位指针");
        check(!has_layout<cpu32z::memory_t>::value, "无设备时不应有窗口布局接口");
        check(cpu32dev::memory_t::window_layout().size() == 1, "一台设备对应一段窗口布局");
        check(cpu32dev::memory_t::window_layout()[0].base == cvm2::virtio_blk::base_addr,
              "布局里的地址应来自设备自身");

        std::printf("  vcpu<rv32i>=%zu B  vcpu<rv32i,c>=%zu B  vcpu<rv32i,zicsr>=%zu B\n",
                    sizeof(cpu32), sizeof(cpu32c), sizeof(cpu32z));
        std::printf("  vcpu<rv32i,zicsr,s,u>=%zu B  vcpu<rv32i,zicsr,u>=%zu B\n",
                    sizeof(cpu32s), sizeof(cpu32u));
        std::printf("  表 rv32i=%zu B  rv32i+c=%zu B\n", sizeof(cpu32::inst_map),
                    sizeof(cpu32c::inst_map));
    }

    // ---------------------------------------------------------------- 行为

    /// 在给定 pc 上放一条指令并单步；返回是否得到指定类型的陷入
    template <class Ex, class... Ext>
    bool steps_to_trap(std::uint64_t pc, std::uint32_t inst, std::uint16_t width) {
        cvm2::test_vm<Ext...> machine{mem_size};
        machine.regs().pc = static_cast<decltype(machine.regs().pc)>(pc);
        if (width == 2)
            machine.mem().template store<std::uint16_t>(base, static_cast<std::uint16_t>(inst));
        else
            machine.mem().template store<std::uint32_t>(base, inst);
        const cvm2::trap_ptr t = machine.step();
        return t && std::holds_alternative<Ex>(*t);
    }

    /// 放一条指令单步后取 pc；抛异常返回 0
    template <class... Ext>
    std::uint64_t step_pc(std::uint32_t inst, std::uint16_t width) {
        cvm2::test_vm<Ext...> machine{mem_size};
        machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
        if (width == 2)
            machine.mem().template store<std::uint16_t>(base, static_cast<std::uint16_t>(inst));
        else
            machine.mem().template store<std::uint32_t>(base, inst);
        machine.step();
        return machine.pc();
    }

CVMT_CASE(behavior_checks) {
        std::printf("-- 行为 --\n");

        const std::uint32_t addi = enc::I::encode(0x13, 1, 0, 0, 1); // addi x1, x0, 1
        const std::uint32_t cnop = 0x0001u;                          // c.nop
        const std::uint32_t csrrw = enc::I::encode(0x73, 1, 1, 0, 0x340); // csrrw x1, mscratch, x0

        // 未启用 C：32 位指令照常，16 位编码非法
        check(step_pc<rv32>(addi, 4) == base + 4, "未启用 C：addi 应前进 4");
        check(steps_to_trap<cvm2::illegal_instruction, rv32>(base, cnop, 2),
              "未启用 C：16 位编码应报非法指令");

        // 未启用 C：pc 必须 4 字节对齐
        check(steps_to_trap<cvm2::misaligned_fetch, rv32>(base + 2, addi, 4),
              "未启用 C：pc 非 4 对齐应报 misaligned_fetch");

        // 启用 C：16 位指令可执行，pc 前进 2；奇数 pc 仍非法
        check(step_pc<rv32, isa::c>(cnop, 2) == base + 2, "启用 C：c.nop 应前进 2");
        check(steps_to_trap<cvm2::misaligned_fetch, rv32, isa::c>(base + 1, addi, 4),
              "启用 C：pc 奇数应报 misaligned_fetch");
        {
            cvm2::test_vm<rv32, isa::c> machine{mem_size};
            machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base + 2);
            machine.mem().template store<std::uint32_t>(base + 2, addi);
            machine.step();
            check(machine.regs().x.ld(1) == 1 && machine.pc() == base + 6,
                  "启用 C：4n+2 处的 32 位指令应正确取指并前进 4");
        }

        // 未启用 Zicsr：csrr* 不在表里
        check(steps_to_trap<cvm2::illegal_instruction, rv32>(base, csrrw, 4),
              "未启用 Zicsr：csrrw 应报非法指令");
        // 启用 Zicsr：能执行并读到 mscratch
        {
            cvm2::test_vm<rv32, isa::zicsr> machine{mem_size};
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
        check(steps_to_trap<cvm2::illegal_instruction, rv32>(base, mul, 4),
              "未启用 M：mul 应报非法指令");
        {
            cvm2::test_vm<rv32, isa::m> machine{mem_size};
            machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
            machine.regs().x.st(6, 0xFFFF'FFFFu);
            machine.regs().x.st(7, 2u);
            machine.mem().template store<std::uint32_t>(base, mul);
            machine.step();
            check(machine.regs().x.ld(5) == 0xFFFF'FFFEu, "启用 M：mul 应取低 32 位乘积");
        }

        // 浮点的 fcsr 属于 F，与 Zicsr 无关：启用 F 就该有
        check(!has_freg<regs32z>::value, "只启用 Zicsr 不应带来浮点寄存器");
        check(has_freg<cvm2::vcpu<rv32, isa::f>::regs_t>::value, "启用 F 应带浮点寄存器组");

        // FENCE.TSO is a mandatory FENCE encoding and uses the same, stronger host fence.
        check(has_handler(cpu32::inst_map, fence_tso), "base I implementation registers FENCE.TSO");
        check(step_pc<rv32>(fence_tso, 4) == base + 4, "FENCE.TSO completes and advances pc");

        // ------------------------------------------------ Zifencei
        check(steps_to_trap<cvm2::illegal_instruction, rv32>(base, fence_i, 4),
              "未启用 Zifencei：fence.i 应报非法指令");
        check(step_pc<rv32, isa::zifencei>(fence_i, 4) == base + 4,
              "启用 Zifencei：fence.i 应前进 4");

        // RV64 的 Q0/3 是 C.LD，不能被 C.FLW 顶掉
        {
            cvm2::test_vm<rv64, isa::f, isa::d, isa::c> machine{mem_size};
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
        check(steps_to_trap<cvm2::illegal_instruction, rv32>(base, amoadd_w, 4),
              "未启用 A：amoadd.w 应报非法指令");
        check(steps_to_trap<cvm2::illegal_instruction, rv32, isa::a>(base, amoadd_d, 4),
              "RV32 启用 A：amoadd.d 仍应非法（只有 RV64 注册）");

        {
            cvm2::test_vm<rv32, isa::a> machine{mem_size};
            machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
            machine.regs().x.st(5, 0x100);
            machine.regs().x.st(6, 5);
            machine.mem().template store<std::uint32_t>(base, amoadd_w);
            machine.mem().template store<std::uint32_t>(0x100, 0x37);
            machine.step();
            check(machine.regs().x.ld(7) == 0x37 && machine.mem().template load<std::uint32_t>(0x100).value == 0x3C,
                  "启用 A：amoadd.w 应返回旧值并写回新值");

            // 原子指令要求自然对齐
            machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
            machine.regs().x.st(5, 0x102);
            machine.mem().template store<std::uint32_t>(base, amoadd_w);
            const cvm2::trap_ptr t = machine.step();
            check(t && std::holds_alternative<cvm2::misaligned_access>(*t),
                  "启用 A：未对齐的 amoadd.w 应报 misaligned_access");
        }

        // ------------------------------------------------ Zicntr
        constexpr std::uint32_t csrr_cycle  = enc::I::encode(0x73, 6, 2, 0, 0xC00);
        constexpr std::uint32_t csrr_time   = enc::I::encode(0x73, 7, 2, 0, 0xC01);
        constexpr std::uint32_t csrr_high   = enc::I::encode(0x73, 8, 2, 0, 0xC80);
        constexpr std::uint32_t csrr_timeh  = enc::I::encode(0x73, 9, 2, 0, 0xC81);
        constexpr std::uint32_t csrr_insth  = enc::I::encode(0x73, 10, 2, 0, 0xC82);
        constexpr std::uint32_t csrrw_cycle = enc::I::encode(0x73, 0, 1, 0, 0xC00);
        constexpr std::uint32_t csrr_mcycle = enc::I::encode(0x73, 6, 2, 0, 0xB00);
        constexpr std::uint32_t csrr_minstret = enc::I::encode(0x73, 7, 2, 0, 0xB02);
        constexpr std::uint32_t csrrw_mcycle = enc::I::encode(0x73, 0, 1, 0, 0xB00);
        constexpr std::uint32_t csrrw_minstret = enc::I::encode(0x73, 0, 1, 0, 0xB02);
        check(steps_to_trap<cvm2::illegal_instruction, rv32, isa::zicsr>(base, csrr_cycle, 4),
              "未启用 Zicntr：读 cycle 应报非法指令");
        check(steps_to_trap<cvm2::illegal_instruction, rv32, isa::zicsr>(base, csrr_mcycle, 4),
              "未启用 Zicntr：读 mcycle 应报非法指令");
        check(steps_to_trap<cvm2::illegal_instruction, rv32, isa::zicsr>(base, csrr_minstret, 4),
              "未启用 Zicntr：读 minstret 应报非法指令");
        check(steps_to_trap<cvm2::illegal_instruction, rv32, isa::zicsr>(base, csrrw_mcycle, 4),
              "未启用 Zicntr：写 mcycle 应报非法指令");
        check(steps_to_trap<cvm2::illegal_instruction, rv32, isa::zicsr>(base, csrrw_minstret, 4),
              "未启用 Zicntr：写 minstret 应报非法指令");
        check(steps_to_trap<cvm2::illegal_instruction, rv64, isa::zicsr, isa::zicntr>(
                  base, csrr_high, 4),
              "RV64 上 cycleh 是保留地址，应报非法指令");
        check(steps_to_trap<cvm2::illegal_instruction, rv64, isa::zicsr, isa::zicntr>(
                  base, csrr_timeh, 4),
              "RV64 上 timeh 是保留地址，应报非法指令");
        {
            cvm2::test_vm<rv32, isa::zicsr, isa::zicntr> machine{mem_size};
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
            check(t1 >= t0, "未冻结时时间应按固定频率单调不减");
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
            const cvm2::trap_ptr ro = machine.step();
            check(ro && std::holds_alternative<cvm2::illegal_instruction>(*ro),
                  "写只读计数器应报非法指令");
            check(machine.regs().ctr.cycle == cycle_before + 1,
                  "异常周期仍应推进周期计数");
            check(machine.regs().ctr.instret == instret_before, "异常指令不算退休");
            check(machine.regs().ctr.cycle - machine.regs().ctr.instret == gap_before + 1,
                  "每次陷入都应拉开周期与退休计数的差");

            // 连续陷入、取指不对齐、访存越界三类异常同样只推进 CYCLE
            const auto gap = machine.regs().ctr.cycle - machine.regs().ctr.instret;
            for (int i = 0; i < 3; ++i)
                (void)machine.step();
            machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base + 2);
            (void)machine.step();
            machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
            machine.mem().template store<std::uint32_t>(base, enc::I::encode(0x03, 5, 2, 1, 0));
            machine.regs().x.st(1, 0xFFFF'FFF0u);
            (void)machine.step();
            check(machine.regs().ctr.cycle - machine.regs().ctr.instret == gap + 5,
                  "3 次非法 + 1 次不对齐 + 1 次访存越界应共 5 个无退休周期");

            // 宿主可为访存等待、陷入惩罚额外注入周期，不影响 INSTRET
            const auto c = machine.regs().ctr.cycle;
            const auto i = machine.regs().ctr.instret;
            machine.regs().ctr.advance_cycles(7);
            check(machine.regs().ctr.cycle == c + 7 && machine.regs().ctr.instret == i,
                  "advance_cycles 只推进周期计数");

            machine.reset();
            check(machine.regs().ctr.cycle == 0 && machine.regs().ctr.instret == 0,
                  "reset 应清零计数器");
            check(machine.regs().ctr.time_base == 0 && !machine.regs().ctr.time_frozen,
                  "reset 应重建时间的纪元与基值");
        }
        // 计数器是每台机器自己的状态，两台机器互不干扰
        {
            cvm2::test_vm<rv32, isa::zicsr, isa::zicntr> a{mem_size}, b{mem_size};
            const std::uint32_t addi0 = enc::I::encode(0x13, 0, 0, 0, 0);
            for (auto* m : {&a, &a, &a, &b}) {
                m->regs().pc = static_cast<decltype(m->regs().pc)>(base);
                m->mem().template store<std::uint32_t>(base, addi0);
                m->step();
            }
            check(a.regs().ctr.cycle == 3 && b.regs().ctr.cycle == 1,
                  "两台机器的计数互不干扰");
        }
        // RV64 的 rdtime 直接给出完整 64 位，不需要 *h
        {
            cvm2::test_vm<rv64, isa::zicsr, isa::zicntr> machine{mem_size};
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

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
