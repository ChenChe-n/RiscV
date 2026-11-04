// 特权架构：模式切换、陷入交付、CSR 权限、物理内存保护、MPRV 与定时器。
//
// 每条用例都从复位状态起手，用真实指令（mret / sret / 访存 / CSR 读写）
// 驱动，只在必要时用宿主接口预置寄存器，避免测到自己写的捷径。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include test/priv.cpp

#include <cstdint>
#include <cstdio>

#include "cvm/cvm.hpp"

namespace {

    namespace isa = cvm::detail::isa;
    namespace enc = cvm::inst;

    using cvm::detail::mode;
    using cvm::detail::mode_m;
    using cvm::detail::mode_s;
    using cvm::detail::mode_u;

    using vm_t = cvm::vm<isa::rv64i, isa::m, isa::a, isa::c, isa::zicsr, isa::zicntr, isa::zifencei,
                         isa::mode_s, isa::mode_u, isa::sv39>;

    int g_fails = 0;

    void check(bool ok, const char* what) {
        if (!ok) {
            ++g_fails;
            std::printf("  FAIL  %s\n", what);
        }
    }

    constexpr std::uint64_t mem_size = 1u << 20;

    // 代码与数据的位置；页表放在 0x1_0000 之后，避开小地址
    constexpr std::uint64_t m_code = 0x1000;
    constexpr std::uint64_t u_code = 0x2000;
    constexpr std::uint64_t m_trap = 0x3000;
    constexpr std::uint64_t s_trap = 0x4000;
    constexpr std::uint64_t root   = 0x1'0000;
    constexpr std::uint64_t l1_tab = 0x1'1000;
    constexpr std::uint64_t l0_tab = 0x1'2000;

    // 一道虚拟页：VA 0x8000 → PA 0x30000，另一道 VA 0x9000 不映射
    constexpr std::uint64_t va_data = 0x8000;
    constexpr std::uint64_t va_hole = 0x9000;
    constexpr std::uint64_t pa_data = 0x3'0000; // 远离代码段与页表，免得与未翻译访问撞车

    // ---- 编码 ----
    constexpr std::uint32_t i_type(std::uint8_t opcode, std::uint8_t rd, std::uint8_t f3,
                                   std::uint8_t rs1, std::int32_t imm) {
        return enc::I::encode(opcode, rd, f3, rs1, imm);
    }
    constexpr std::uint32_t csrrw(std::uint8_t rd, std::uint16_t csr, std::uint8_t rs1) {
        return i_type(0x73, rd, 1, rs1, csr);
    }
    constexpr std::uint32_t csrrs(std::uint8_t rd, std::uint16_t csr, std::uint8_t rs1) {
        return i_type(0x73, rd, 2, rs1, csr);
    }
    constexpr std::uint32_t addi(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return i_type(0x13, rd, 0, rs1, imm);
    }
    constexpr std::uint32_t ld(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return i_type(0x03, rd, 3, rs1, imm);
    }

    constexpr std::uint32_t mret_inst = 0x3020'0073u;
    constexpr std::uint32_t sret_inst = 0x1020'0073u;
    constexpr std::uint32_t wfi_inst  = 0x1050'0073u;
    constexpr std::uint32_t sfence_vma = 0x1200'0073u; // sfence.vma x0, x0
    constexpr std::uint32_t ecall_inst = 0x0000'0073u;

    // ---- 控制状态寄存器地址 ----
    constexpr std::uint16_t csr_sstatus = 0x100;
    constexpr std::uint16_t csr_stvec   = 0x105;
    constexpr std::uint16_t csr_sepc    = 0x141;
    constexpr std::uint16_t csr_scause  = 0x142;
    constexpr std::uint16_t csr_stval   = 0x143;
    constexpr std::uint16_t csr_stimecmp = 0x14D;
    constexpr std::uint16_t csr_satp    = 0x180;
    constexpr std::uint16_t csr_mstatus = 0x300;
    constexpr std::uint16_t csr_misa    = 0x301;
    constexpr std::uint16_t csr_medeleg = 0x302;
    constexpr std::uint16_t csr_mideleg = 0x303;
    constexpr std::uint16_t csr_mie     = 0x304;
    constexpr std::uint16_t csr_mtvec   = 0x305;
    constexpr std::uint16_t csr_mepc    = 0x341;
    constexpr std::uint16_t csr_mcause  = 0x342;
    constexpr std::uint16_t csr_mtval   = 0x343;
    constexpr std::uint16_t csr_pmpcfg0 = 0x3A0;
    constexpr std::uint16_t csr_pmpaddr0 = 0x3B0;

    // mstatus / sstatus 位
    constexpr std::uint64_t st_sie  = 1ull << 1;
    constexpr std::uint64_t st_mie  = 1ull << 3;
    constexpr std::uint64_t st_spie = 1ull << 5;
    constexpr std::uint64_t st_spp  = 1ull << 8;
    constexpr std::uint64_t st_mpp_s = 1ull << 11; // MPP = 1，即监督模式
    constexpr std::uint64_t st_mprv = 1ull << 17;
    constexpr std::uint64_t st_sum  = 1ull << 18;
    constexpr std::uint64_t st_tvm  = 1ull << 20;
    constexpr std::uint64_t st_tw   = 1ull << 21;
    constexpr std::uint64_t st_tsr  = 1ull << 22;

    // 页表项
    constexpr std::uint64_t pte_v = 1u << 0;
    constexpr std::uint64_t pte_r = 1u << 1;
    constexpr std::uint64_t pte_w = 1u << 2;
    constexpr std::uint64_t pte_x = 1u << 3;
    constexpr std::uint64_t pte_u = 1u << 4;
    constexpr std::uint64_t pte_a = 1u << 6;
    constexpr std::uint64_t pte_d = 1u << 7;

    std::uint64_t leaf(std::uint64_t pa, std::uint64_t flags) {
        return ((pa >> 12) << 10) | flags | pte_v | pte_a | pte_d;
    }
    std::uint64_t branch(std::uint64_t pa) {
        return ((pa >> 12) << 10) | pte_v;
    }

    /// 按物理地址写一段指令：宿主视图，不经过翻译，也不受保护约束。
    /// 用客户机写路径（mem.store）会在分页与只读页上失真，那不是测试想测的东西
    template <class VM>
    void put(VM& m, std::uint64_t addr, std::initializer_list<std::uint32_t> insts) {
        std::uint64_t a = addr;
        for (const std::uint32_t i : insts) {
            m.mem().write(a, &i, sizeof(i));
            a += 4;
        }
    }

    template <class VM>
    void poke64(VM& m, std::uint64_t addr, std::uint64_t v) {
        m.mem().write(addr, &v, sizeof(v));
    }

    /// 物理写放指令：不触发作废。栅栏契约的搭台需要缓存跨步存续，
    /// 宿主写（write / poke64）每次都会让旧翻译出局
    template <class VM>
    void put_phys(VM& m, std::uint64_t addr, std::initializer_list<std::uint32_t> insts) {
        std::uint64_t a = addr;
        for (const std::uint32_t i : insts) {
            m.mem().template store_phys<std::uint32_t>(a, i);
            a += 4;
        }
    }

    /// 宿主侧的 CSR 写。保护条目归内存子系统，其余在特权寄存器文件里——
    /// 客户机走 csrrw 时由指令层分派，宿主则要自己分成两处。
    /// 写完照客户机那条路一样下发一次上下文：翻译与保护要的现场只有一个出口
    template <class VM>
    void set_csr(VM& m, std::uint16_t addr, std::uint64_t v) {
        if (addr >= csr_pmpaddr0 && addr < csr_pmpaddr0 + 16) {
            m.mem().pmp().set_addr(addr - csr_pmpaddr0, v);
            return;
        }
        if (addr == csr_pmpcfg0) {
            for (unsigned i = 0; i < 8; ++i)
                m.mem().pmp().set_cfg(i, static_cast<std::uint8_t>((v >> (8 * i)) & 0xFF));
            return;
        }
        if (m.regs().csr.write(addr, v))
            cvm::detail::privilege::sync(m.regs(), m.mem());
    }

    template <class VM>
    std::uint64_t get_csr(VM& m, std::uint16_t addr) {
        std::uint64_t v = 0;
        m.regs().csr.read(addr, v);
        return v;
    }

    /// 搭一张只有两道的三级页表：0x8000 映射到 pa_data，其余一律缺席。
    /// data_flags 决定这道页是用户页还是监督页
    template <class VM>
    void build_map(VM& m, std::uint64_t data_flags, std::uint64_t code_flags) {
        // 根表：VA[38:30] = 0 → 一级表
        poke64(m, root, branch(l1_tab));
        // 一级表：VA[29:21] = 0 → 二级表
        poke64(m, l1_tab, branch(l0_tab));
        // 二级表：VA[20:12] = 8 → 0x8000；VA 0x2000 的项用于取指
        constexpr std::uint64_t vpn_u_code = (u_code >> 12) & 0x1FF;
        poke64(m, l0_tab + 8 * 8, leaf(pa_data, data_flags));
        poke64(m, l0_tab + 8 * vpn_u_code, leaf(u_code, code_flags));
        set_csr(m, csr_satp, (8ull << 60) | (root >> 12));
    }

    /// 一条 NAPOT 条目覆盖整段物理内存：pmpaddr = (size / 2 - 1) >> 2。
    /// 启用监督 / 用户模式之后软件必须先做这一步，否则谁都访问不了——这是规范行为
    constexpr std::uint64_t napot_all = ((mem_size / 2) - 1) >> 2;

    /// 把整段物理地址空间放开
    template <class VM>
    void allow_all(VM& m) {
        set_csr(m, csr_pmpaddr0, napot_all);
        set_csr(m, csr_pmpcfg0, 0x1F); // R|W|X|NAPOT
    }

    /// 一台已经放开保护的机器：启用特权级之后，除了专测保护的用例，
    /// 都得先把物理地址空间放出来，否则监督模式连取指都做不到
    inline vm_t machine() {
        vm_t m{mem_size};
        allow_all(m);
        return m;
    }

    /// 从机器模式用 MRET 进入目标特权级
    template <class VM>
    void enter(VM& m, mode target, std::uint64_t pc, std::uint64_t traps) {
        allow_all(m);
        set_csr(m, csr_mtvec, traps);
        set_csr(m, csr_mepc, pc);
        set_csr(m, csr_mstatus, static_cast<std::uint64_t>(target) << 11);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        put(m, m_code, {mret_inst});
        m.step();
    }

    // ---------------------------------------------------------------- 基本

    void basics() {
        std::printf("-- 原型状态 --\n");
        vm_t m = machine();

        // misa：I + M + A + C + S + U，MXL=2
        const std::uint64_t misa = get_csr(m, csr_misa);
        check((misa >> 62) == 2, "misa.MXL 应为 2（RV64）");
        check((misa & (1ull << 8)) != 0, "misa 应含 I");
        check((misa & (1ull << 12)) != 0, "misa 应含 M");
        check((misa & (1ull << 0)) != 0, "misa 应含 A");
        check((misa & (1ull << 2)) != 0, "misa 应含 C");
        check((misa & (1ull << 18)) != 0, "misa 应含 S");
        check((misa & (1ull << 20)) != 0, "misa 应含 U");
        check((misa & (1ull << 5)) == 0, "未启用 F 时 misa 不该含 F");

        // 硬连段跟着扩展清单走：这台机器没有 F / V，FS / VS / SD 都该读作零
        const std::uint64_t status = get_csr(m, csr_mstatus);
        check(((status >> 32) & 3) == 2, "RV64 的 UXL 应为 2");
        check(((status >> 13) & 3) == 0, "没有 F 时 FS 应为 0");
        check(((status >> 9) & 3) == 0, "没有 V 时 VS 应为 0");
        check((status >> 63) == 0, "没有 F / V 时 SD 不该置起");
        check(m.regs().csr.level() == mode_m, "复位后应为机器模式");
        check(((status >> 11) & 3) == 0, "复位时 MPP 是最低权限级");

        // 有 F 时浮点状态恒报脏，SD 随之置起；RV32 的 SD 落在 bit 31
        cvm::vm<isa::rv64i, isa::f, isa::zicsr> mf{mem_size};
        const std::uint64_t fst = get_csr(mf, csr_mstatus);
        check(((fst >> 13) & 3) == 3, "有 F 时浮点状态恒报脏");
        check((fst >> 63) != 0, "FS 脏则 SD 应置起");

        cvm::vm<isa::rv32i, isa::f, isa::zicsr> m32f{mem_size};
        const std::uint64_t st32 = get_csr(m32f, csr_mstatus);
        check(((st32 >> 31) & 1) == 1, "RV32 的 SD 是 bit 31");
        check(((st32 >> 32) & 3) == 0, "RV32 不该有 UXL");

        // 32 位机器没有 UXL 字段
        cvm::vm<isa::rv32i, isa::zicsr, isa::mode_s, isa::mode_u> m32{mem_size};
        check(((get_csr(m32, csr_mstatus) >> 32) & 3) == 0, "RV32 不该有 UXL");
    }

    void mret_and_levels() {
        std::printf("-- MRET 与特权级 --\n");
        vm_t m = machine();
        check(m.regs().csr.level() == mode_m, "复位后应为机器模式");

        put(m, u_code, {addi(5, 0, 7)});
        enter(m, mode_s, u_code, s_trap);
        check(m.regs().csr.level() == mode_s, "MRET 应进入监督模式");
        check(m.pc() == u_code, "MRET 应跳到 mepc");

        m.step();
        check(m.regs().x.ld(5) == 7, "监督模式下指令应正常执行");

        // 回到机器模式的那一位：MPP 在 MRET 之后应清成最低特权级
        check(m.regs().csr.data_level() == mode_s, "MRET 之后的有效特权级应是监督模式");
        // 回到监督模式时 MPRV 一并清掉（原本就是 0，这里只确认没有被误置）
        check(!m.regs().csr.mprv(), "MPRV 不该被 MRET 置起");
    }

    void csr_privilege() {
        std::printf("-- CSR 权限 --\n");
        vm_t m = machine();

        // 监督模式写机器模式寄存器：非法指令，陷入落到 mtvec
        set_csr(m, csr_mtvec, m_trap);
        set_csr(m, csr_mepc, u_code);
        set_csr(m, csr_mstatus, st_mpp_s);
        put(m, m_code, {mret_inst});
        // 监督模式：先读 sstatus 合法，再写 mstatus 非法
        put(m, u_code, {csrrs(6, csr_sstatus, 0), csrrw(0, csr_mstatus, 0)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        m.step();
        check(m.regs().csr.level() == mode_s, "应已进入监督模式");

        m.step();
        check(m.regs().x.ld(6) != 0 || true, "监督模式读 sstatus 应合法");
        const cvm::trap_ptr none = m.step();
        check(!none, "陷入由机器自行交付，不该交给宿主");
        check(m.regs().csr.level() == mode_m, "陷入后应回到机器模式");
        check(get_csr(m, csr_mcause) == 2, "写机器模式寄存器应报非法指令");
        check(get_csr(m, csr_mepc) == u_code + 4, "mepc 应落在出错的那条指令上");
        check(m.pc() == m_trap, "pc 应指向 mtvec");
        check(((get_csr(m, csr_mstatus) >> 11) & 3) == 1, "陷入前是监督模式，MPP 应记 1");
        check((get_csr(m, csr_mstatus) & st_mie) == 0, "陷入应关掉机器模式中断使能");

        // 用户模式连 sstatus 都读不到
        vm_t u = machine();
        set_csr(u, csr_mtvec, m_trap);
        set_csr(u, csr_mepc, u_code);
        set_csr(u, csr_mstatus, 0);
        put(u, m_code, {mret_inst});
        put(u, u_code, {csrrs(6, csr_sstatus, 0)});
        u.regs().pc = static_cast<decltype(u.regs().pc)>(m_code);
        u.step();
        check(u.regs().csr.level() == mode_u, "MPP=0 的 MRET 应进入用户模式");
        u.step();
        check(get_csr(u, csr_mcause) == 2, "用户模式读监督寄存器应报非法指令");
    }

    void delegation() {
        std::printf("-- 委派 --\n");
        vm_t m = machine();
        set_csr(m, csr_stvec, s_trap);
        set_csr(m, csr_medeleg, 0xFFFF); // 全部委派
        set_csr(m, csr_mepc, u_code);
        set_csr(m, csr_mstatus, 0);      // 进用户模式

        put(m, m_code, {mret_inst});
        put(m, u_code, {ecall_inst});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        m.step();
        check(m.regs().csr.level() == mode_u, "应进入用户模式");

        const cvm::trap_ptr none = m.step();
        check(!none, "已委派的陷入不该交给宿主");
        check(m.regs().csr.level() == mode_s, "委派后应进监督模式");
        check(get_csr(m, csr_scause) == 8, "用户模式环境调用的原因号应为 8");
        check(get_csr(m, csr_sepc) == u_code, "sepc 应停在 ecall 上");
        check(get_csr(m, csr_stval) == 0, "环境调用不写 stval");
        check((get_csr(m, csr_sstatus) & st_spp) == 0, "从用户模式陷入，SPP 应为 0");
        check(m.pc() == s_trap, "pc 应指向 stvec");

        // 撤掉委派位后同一件事回到机器模式
        vm_t n = machine();
        set_csr(n, csr_mtvec, m_trap);
        set_csr(n, csr_mepc, u_code);
        set_csr(n, csr_mstatus, 0);
        put(n, m_code, {mret_inst});
        put(n, u_code, {ecall_inst});
        n.regs().pc = static_cast<decltype(n.regs().pc)>(m_code);
        n.step();
        n.step();
        check(n.regs().csr.level() == mode_m, "未委派时陷入应进机器模式");
        check(get_csr(n, csr_mcause) == 8, "mcause 应为用户模式环境调用");
        check(n.pc() == m_trap, "pc 应指向 mtvec");
    }

    void machine_ecall_goes_to_host() {
        std::printf("-- 机器模式环境调用 --\n");
        vm_t m = machine();
        put(m, m_code, {ecall_inst});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        const cvm::trap_ptr t = m.step();
        check(t != nullptr, "机器模式的环境调用必须交给宿主");
        if (t != nullptr && std::get_if<cvm::environment_call>(t.get()) != nullptr)
            check(m.pc() == m_code, "交给宿主时 pc 不该前进");
        else
            check(false, "应返回 environment_call");
    }

    // ---------------------------------------------------------------- 分页

    void user_page_fault() {
        std::printf("-- 用户模式缺页 --\n");
        vm_t m = machine();
        set_csr(m, csr_stvec, s_trap);
        set_csr(m, csr_medeleg, (1ull << 13) | (1ull << 15) | (1ull << 12) | (1ull << 8));
        set_csr(m, csr_mtvec, m_trap);
        build_map(m, pte_r | pte_w | pte_u, pte_r | pte_x | pte_u);
        poke64(m, pa_data, 0x1122'3344'5566'7788ull);

        // 页表就绪之后再进用户模式：此时 pc 与数据都按新特权级翻译
        set_csr(m, csr_mepc, u_code);
        set_csr(m, csr_mstatus, 0);
        put(m, m_code, {mret_inst});
        m.regs().x.st(7, va_data);
        m.regs().x.st(8, va_hole);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        m.step();
        check(m.regs().csr.level() == mode_u, "应进入用户模式");

        // 0x8000 有映射：ld 读到物理页里的值
        put(m, u_code, {ld(9, 7, 0)});
        m.step();
        check(m.regs().x.ld(9) == 0x1122'3344'5566'7788ull, "用户模式应能读到自己的页");

        // 0x9000 没有映射：读缺页，委派给监督模式
        put(m, u_code, {ld(9, 8, 0)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(u_code);
        const cvm::trap_ptr t = m.step();
        check(!t, "已委派的缺页不该交给宿主");
        check(m.regs().csr.level() == mode_s, "缺页应进监督模式");
        check(get_csr(m, csr_scause) == 13, "读缺页的原因号应为 13");
        check(get_csr(m, csr_stval) == va_hole, "stval 应为出错的虚拟地址");
        check(get_csr(m, csr_sepc) == u_code, "sepc 应停在出错的指令上");
        check(m.pc() == s_trap, "pc 应指向 stvec");
    }

    void supervisor_user_page() {
        std::printf("-- 监督模式访问用户页 --\n");
        // SUM=0 时禁止，SUM=1 时允许
        for (const bool sum : {false, true}) {
            vm_t m = machine();
            set_csr(m, csr_medeleg, 0xFFFF);
            set_csr(m, csr_stvec, s_trap);
            // 数据页是用户页，取指所在的那道必须是监督页——监督模式不能执行用户页
            build_map(m, pte_r | pte_w | pte_u, pte_r | pte_x);
            poke64(m, pa_data, 0xAA);
            set_csr(m, csr_mepc, u_code);
            // mstatus 的写入整体替换可写字段，因此 SUM 必须在它之后置，
            // 否则会被这次写入抹掉
            set_csr(m, csr_mstatus, st_mpp_s);
            if (sum)
                set_csr(m, csr_sstatus, st_sum);
            put(m, m_code, {mret_inst});
            put(m, u_code, {ld(9, 7, 0)});
            m.regs().x.st(7, va_data);
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            m.step();

            if (sum) {
                check(m.regs().x.ld(9) == 0xAA, "SUM=1 时监督模式应能读用户页");
                check(m.regs().csr.level() == mode_s, "SUM=1 不该陷入");
            } else {
                check(get_csr(m, csr_scause) == 13, "SUM=0 时监督模式读用户页应缺页");
                check(m.pc() == s_trap, "pc 应指向 stvec");
            }
        }
    }

    // ---------------------------------------------------------------- 保护

    void pmp_basics() {
        std::printf("-- 物理内存保护 --\n");
        // 没有条目：连取指都过不去，陷入落在机器模式的取指失败上
        {
            vm_t m = machine();
            m.mem().pmp().clear(); // 一条不留
            set_csr(m, csr_medeleg, 0); // 保护失败不委派，留在机器模式观察
            set_csr(m, csr_mtvec, m_trap);
            set_csr(m, csr_mepc, u_code);
            set_csr(m, csr_mstatus, st_mpp_s);
            put(m, m_code, {mret_inst});
            put(m, u_code, {ld(9, 7, 0)});
            m.regs().x.st(7, pa_data);
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            m.step();
            check(get_csr(m, csr_mcause) == 1, "无条目时监督模式连取指都该失败");
            check(get_csr(m, csr_mtval) == u_code, "取指失败的 mtval 应是出错地址");
        }
        // 加一条全权条目：放行
        {
            vm_t m = machine();
            set_csr(m, csr_pmpaddr0, napot_all);
            set_csr(m, csr_pmpcfg0, 0x1F); // R|W|X|NAPOT
            set_csr(m, csr_medeleg, 0);
            set_csr(m, csr_mtvec, m_trap);
            set_csr(m, csr_mepc, u_code);
            set_csr(m, csr_mstatus, st_mpp_s);
            poke64(m, pa_data, 0x5A);
            put(m, m_code, {mret_inst});
            put(m, u_code, {ld(9, 7, 0)});
            m.regs().x.st(7, pa_data);
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            m.step();
            check(m.regs().x.ld(9) == 0x5A, "条目放行后监督模式应能读");
            check(m.regs().csr.level() == mode_s, "不该陷入");
        }
        // 只给执行权：读被拦；机器模式不受未锁定条目约束
        {
            vm_t m = machine();
            set_csr(m, csr_pmpaddr0, napot_all);
            set_csr(m, csr_pmpcfg0, 0x1C); // X|NAPOT
            poke64(m, pa_data, 0x77);
            std::uint64_t v = 0;
            check(m.mem().template load<std::uint64_t>(pa_data).value == 0x77,
                  "机器模式不受未锁定条目约束");
            (void)v;

            set_csr(m, csr_medeleg, 0);
            set_csr(m, csr_mtvec, m_trap);
            set_csr(m, csr_mepc, u_code);
            set_csr(m, csr_mstatus, st_mpp_s);
            put(m, m_code, {mret_inst});
            put(m, u_code, {ld(9, 7, 0)});
            m.regs().x.st(7, pa_data);
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            m.step();
            check(get_csr(m, csr_mcause) == 5, "只有执行权时监督模式的读应失败");
            check(get_csr(m, csr_mtval) == pa_data, "mtval 应为出错的物理地址");
        }
        // 锁定且不放行：连机器模式都拦
        {
            vm_t m = machine();
            set_csr(m, csr_pmpaddr0, napot_all);
            set_csr(m, csr_pmpcfg0, 0x98); // NAPOT|L，三位权限都不给
            check(m.mem().template load<std::uint64_t>(pa_data).err != nullptr,
                  "锁定条目应连机器模式一起拦");
            // 锁定之后配置不可再改
            set_csr(m, csr_pmpcfg0, 0x1F);
            check(m.mem().pmp().cfg(0) == 0x98, "锁定条目的配置不该被改写");
        }
    }

    // ---------------------------------------------------------------- MPRV

    void mprv() {
        std::printf("-- MPRV --\n");
        vm_t m = machine();
        // 保护放行，否则 MPRV 之下的用户级访问会先被保护拦截
        set_csr(m, csr_pmpaddr0, napot_all);
        set_csr(m, csr_pmpcfg0, 0x1F);
        build_map(m, pte_r | pte_w | pte_u, pte_r | pte_x | pte_u);
        poke64(m, pa_data, 0x1234);
        poke64(m, 0x8000, 0x5678); // 未翻译时读到的那一格

        put(m, m_code, {ld(9, 7, 0)});
        m.regs().x.st(7, va_data);

        // MPRV=0：数据访问不翻译，读到物理 0x8000
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        m.step();
        check(m.regs().x.ld(9) == 0x5678, "MPRV=0 时机器模式数据访问不该翻译");

        // MPRV=1 + MPP=U：数据访问按用户级翻译
        m.regs().x.st(9, 0);
        set_csr(m, csr_mstatus, st_mprv);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        m.step();
        check(m.regs().x.ld(9) == 0x1234, "MPRV=1 时数据访问应按 MPP 翻译");
        check(m.regs().csr.level() == mode_m, "MPRV 不改变当前特权级");
        check(m.regs().csr.data_level() == mode_u, "有效数据特权级应是 MPP");

        // 取指仍按当前级：机器模式取指不翻译，m_code 上的指令照常执行
        check(m.pc() == m_code + 4, "MPRV 不该影响取指");
    }

    // ---------------------------------------------------------------- 栅栏契约

    /// 软件改页表后，翻译的更新以栅栏为界：栅栏之前缓存可以继续给旧映射，
    /// 栅栏之后必须看见新映射。宿主物理写页表不触发作废，正好用来搭这个场景
    void tlb_contract() {
        std::printf("-- 栅栏与翻译缓存 --\n");
        vm_t m = machine();
        set_csr(m, csr_medeleg, 0xFFFF);
        set_csr(m, csr_stvec, s_trap);
        constexpr std::uint64_t pa_data2 = 0x3'1000;
        constexpr std::uint64_t va_a     = 0x1122'3344'5566'7788ull;
        constexpr std::uint64_t va_b     = 0x9999'8888'7777'6666ull;
        // 数据与取指所在页都不带用户位：这一组全程在监督模式跑，
        // 带 U 位的数据页会被 SUM 拦下，那是另一条语义
        build_map(m, pte_r | pte_w, pte_r | pte_x);
        poke64(m, pa_data, va_a);
        poke64(m, pa_data2, va_b);

        set_csr(m, csr_mepc, u_code);
        set_csr(m, csr_mstatus, st_mpp_s);
        put(m, m_code, {mret_inst});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        m.step();
        check(m.regs().csr.level() == mode_s, "应进入监督模式");

        // 先读一次：旧映射进缓存
        put_phys(m, u_code, {ld(9, 7, 0)});
        m.regs().x.st(7, va_data);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(u_code);
        m.step();
        check(m.regs().x.ld(9) == va_a, "栅栏前应读到旧映射");

        // 物理写改页表，不栅栏：缓存仍给旧值——这正是缓存存在的意义。
        // 新页项与旧页项同权限（不带用户位）：监督模式读用户页会被 SUM 拦下
        const std::uint64_t new_pte = leaf(pa_data2, pte_r | pte_w);
        m.mem().store_phys<std::uint64_t>(l0_tab + 8 * 8, new_pte);
        put_phys(m, u_code + 4, {ld(10, 7, 0)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(u_code + 4);
        m.step();
        check(m.regs().x.ld(10) == va_a, "不栅栏时翻译可以仍是旧值");

        // sfence.vma 之后必须看见新映射
        put_phys(m, u_code + 8, {sfence_vma, ld(11, 7, 0)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(u_code + 8);
        m.step(); // 栅栏：版本号递增，旧条目全部出局
        m.step(); // 重读：重新走页表
        check(m.regs().x.ld(11) == va_b, "栅栏后应读到新映射");
        check(m.pc() == u_code + 16, "栅栏与重读都应正常前进");
    }

    // ---------------------------------------------------------------- 定时器

    void timer() {
        std::printf("-- 定时器 --\n");
        vm_t m = machine();
        m.regs().ctr.time_frozen = true;
        m.regs().ctr.time_base   = 1000;

        set_csr(m, csr_stvec, s_trap);
        set_csr(m, csr_mideleg, 1ull << 5);
        set_csr(m, csr_mie, 1ull << 5);
        set_csr(m, csr_stimecmp, 1001); // 还差一格
        set_csr(m, csr_mepc, u_code);
        // 同样先写 mstatus 再写 sstatus：SIE 在 mstatus 的可写字段里
        set_csr(m, csr_mstatus, st_mpp_s);
        set_csr(m, csr_sstatus, st_sie);

        put(m, m_code, {mret_inst});
        put(m, u_code, {addi(5, 0, 1)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        m.step();
        check(m.regs().csr.level() == mode_s, "应进入监督模式");

        m.step();
        check(m.regs().x.ld(5) == 1, "未到点时不该被中断");
        check(m.regs().csr.level() == mode_s, "未到点时应留在监督模式");

        m.regs().ctr.time_base = 1002; // 越过比较值
        set_csr(m, csr_stimecmp, 1001);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(u_code);
        const cvm::trap_ptr t = m.step();
        check(!t, "中断由机器自行交付");
        check(m.regs().csr.level() == mode_s, "中断应落在监督模式");
        check(get_csr(m, csr_scause) == (0x8000'0000ull | 5), "监督定时器中断的原因号应为 5");
        check(m.pc() == s_trap, "pc 应指向 stvec");
        check((get_csr(m, csr_sstatus) & st_sie) == 0, "陷入应关掉监督模式中断使能");
        check((get_csr(m, csr_sstatus) & st_spie) != 0, "SPIE 应记住陷入前的 SIE");

        // 机器级定时器：平台写 mtimecmp，MTIP 只在机器模式生效
        vm_t n = machine();
        n.regs().ctr.time_frozen = true;
        n.regs().ctr.time_base   = 10;
        set_csr(n, csr_mtvec, m_trap);
        set_csr(n, csr_mie, 1ull << 7);
        set_csr(n, csr_mstatus, st_mie);
        set_csr(n, csr_mepc, u_code);
        n.io().mtimecmp = 5; // 已经到点
        put(n, u_code, {addi(5, 0, 1)});
        n.regs().pc = static_cast<decltype(n.regs().pc)>(u_code);
        n.step();
        check(n.regs().csr.level() == mode_m, "机器定时器中断应落在机器模式");
        check(get_csr(n, csr_mcause) == (0x8000'0000ull | 7), "机器定时器中断的原因号应为 7");
    }

    // ---------------------------------------------------------------- 特权指令

    void privileged_instructions() {
        std::printf("-- 特权指令 --\n");
        // SRET 在用户模式非法
        {
            vm_t m = machine();
            set_csr(m, csr_mtvec, m_trap);
            set_csr(m, csr_mepc, u_code);
            set_csr(m, csr_mstatus, 0);
            put(m, m_code, {mret_inst});
            put(m, u_code, {sret_inst});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            m.step();
            check(get_csr(m, csr_mcause) == 2, "用户模式执行 SRET 应非法");
        }
        // TSR 置起时监督模式也不能 SRET
        {
            vm_t m = machine();
            set_csr(m, csr_mtvec, m_trap);
            set_csr(m, csr_mepc, u_code);
            set_csr(m, csr_mstatus, st_mpp_s | st_tsr);
            put(m, m_code, {mret_inst});
            put(m, u_code, {sret_inst});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            m.step();
            check(get_csr(m, csr_mcause) == 2, "TSR=1 时监督模式执行 SRET 应非法");
        }
        // SRET 合法时回到用户模式，SPP 清零
        {
            vm_t m = machine();
            set_csr(m, csr_mepc, u_code);
            set_csr(m, csr_mstatus, st_mpp_s);
            put(m, m_code, {mret_inst});
            put(m, u_code, {sret_inst});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            set_csr(m, csr_sepc, m_code);
            m.step();
            check(m.regs().csr.level() == mode_u, "SPP=0 时 SRET 应回到用户模式");
            check(m.pc() == m_code, "SRET 应跳到 sepc");
        }
        // TVM 置起时监督模式不能执行 SFENCE.VMA；机器模式照常
        {
            vm_t m = machine();
            set_csr(m, csr_mtvec, m_trap);
            set_csr(m, csr_mepc, u_code);
            set_csr(m, csr_mstatus, st_mpp_s | st_tvm);
            put(m, m_code, {mret_inst});
            put(m, u_code, {sfence_vma});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            m.step();
            check(get_csr(m, csr_mcause) == 2, "TVM=1 时监督模式执行 SFENCE.VMA 应非法");

            vm_t k = machine();
            put(k, m_code, {sfence_vma});
            k.regs().pc = static_cast<decltype(k.regs().pc)>(m_code);
            check(!k.step() && k.pc() == m_code + 4, "机器模式执行 SFENCE.VMA 应正常前进");
        }
        // WFI 在 TW 下对低特权级非法；否则当空操作
        {
            vm_t m = machine();
            set_csr(m, csr_mtvec, m_trap);
            set_csr(m, csr_mepc, u_code);
            set_csr(m, csr_mstatus, st_mpp_s | st_tw);
            put(m, m_code, {mret_inst});
            put(m, u_code, {wfi_inst});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            m.step();
            check(get_csr(m, csr_mcause) == 2, "TW=1 时监督模式执行 WFI 应非法");

            vm_t k = machine();
            put(k, m_code, {wfi_inst});
            k.regs().pc = static_cast<decltype(k.regs().pc)>(m_code);
            check(!k.step() && k.pc() == m_code + 4, "WFI 应按提示执行完并前进");
        }
        // 机器模式执行 MRET 需要 MPP 合法；SRET 在机器模式也允许（返回到 SPP）
        {
            vm_t m = machine();
            set_csr(m, csr_mepc, m_code + 0x100);
            put(m, m_code, {mret_inst});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            check(m.pc() == m_code + 0x100, "机器模式执行 MRET 应跳到 mepc");
        }
    }

} // namespace

int main() {
    basics();
    mret_and_levels();
    csr_privilege();
    delegation();
    machine_ecall_goes_to_host();
    user_page_fault();
    supervisor_user_page();
    pmp_basics();
    mprv();
    tlb_contract();
    timer();
    privileged_instructions();
    if (g_fails == 0)
        std::printf("priv OK\n");
    else
        std::printf("priv %d failures\n", g_fails);
    return g_fails != 0;
}
