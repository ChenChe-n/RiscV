// 特权架构：模式切换、陷入交付、CSR 权限、物理内存保护、MPRV 与定时器。
//
// 每条用例都从复位状态起手，用真实指令（mret / sret / 访存 / CSR 读写）
// 驱动，只在必要时用宿主接口预置寄存器，避免测到自己写的捷径。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include test/priv.cpp

#include <cstdint>
#include <cstdio>
#include <type_traits>

#include "cvm2/cvm2.hpp"

#include "framework/framework.hpp"

namespace {

    using cvm2test::check;

    namespace isa = cvm2::isa;
    namespace enc = cvm2::detail::decode;
    namespace reg = cvm2::detail::reg;

    using cvm2::mode;
    using cvm2::mode_m;
    using cvm2::mode_s;
    using cvm2::mode_u;

    using vm_t = cvm2::test_vm<isa::rv64i, isa::m, isa::a, isa::c, isa::zicsr, isa::zicntr, isa::zifencei,
                         isa::mode_s, isa::mode_u, isa::sv39>;
    using vm32_sfence_t = cvm2::test_vm<isa::rv32i, isa::zicsr, isa::mode_s, isa::mode_u,
                                        isa::sv32>;
    using csr_vm = cvm2::vm<isa::rv64i, isa::m, isa::a, isa::c, isa::zicsr, isa::zicntr,
                            isa::zifencei, isa::mode_s, isa::mode_u, isa::sv39>;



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
    constexpr std::uint32_t csrrwi(std::uint8_t rd, std::uint16_t csr, std::uint8_t zimm) {
        return (static_cast<std::uint32_t>(csr) << 20) |
               (static_cast<std::uint32_t>(zimm & 0x1F) << 15) | (5u << 12) |
               (static_cast<std::uint32_t>(rd) << 7) | 0x73u;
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

    struct recording_sfence_mem {
        using jit_sfence_scope = cvm2::detail::memory::sfence_scope;
        unsigned calls = 0;
        jit_sfence_scope last{};
        void invalidate_translation(const jit_sfence_scope& scope) noexcept {
            ++calls;
            last = scope;
        }
    };

    // ---- 控制状态寄存器地址 ----
    constexpr std::uint16_t csr_sstatus = 0x100;
    constexpr std::uint16_t csr_stvec   = 0x105;
    constexpr std::uint16_t csr_sstateen0 = 0x10C;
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
    constexpr std::uint16_t csr_mcounteren = 0x306;
    constexpr std::uint16_t csr_scounteren = 0x106;
    constexpr std::uint16_t csr_menvcfg = 0x30A;
    constexpr std::uint16_t csr_mstateen0 = 0x30C;
    constexpr std::uint16_t csr_mcountinhibit = 0x320;
    constexpr std::uint16_t csr_mepc    = 0x341;
    constexpr std::uint16_t csr_mcause  = 0x342;
    constexpr std::uint16_t csr_mtval   = 0x343;
    constexpr std::uint16_t csr_mseccfg = 0x747;
    constexpr std::uint16_t csr_cycle   = 0xC00;
    constexpr std::uint16_t csr_time    = 0xC01;
    constexpr std::uint16_t csr_instret = 0xC02;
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
        // 有些辅助配置没有计数器组；那条分支在编译期就该消失
        if constexpr (cvm2::detail::reg::has_counters<
                          std::remove_cvref_t<decltype(m.regs())>>::value) {
            if (addr == csr_mcountinhibit) {
                m.regs().ctr.set_inhibit(v);
                return;
            }
        }
        if (m.regs().csr.write(addr, v))
            cvm2::detail::deliver::sync(m.regs(), m.mem());
    }

    template <class VM>
    std::uint64_t get_csr(VM& m, std::uint16_t addr) {
        std::uint64_t v = 0;
        if constexpr (cvm2::detail::reg::has_counters<
                          std::remove_cvref_t<decltype(m.regs())>>::value) {
            if (addr == csr_mcountinhibit)
                return m.regs().ctr.inhibit;
        }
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
    struct csr_probe_file {
        [[maybe_unused]] static constexpr bool has_s = false;
        unsigned reads = 0;
        unsigned writes = 0;
        std::uint64_t value = 0x1234'5678'9ABC'DEF0ull;

        bool accessible(std::uint16_t) const noexcept { return true; }
        bool read(std::uint16_t, std::uint64_t& out) noexcept {
            ++reads;
            out = value;
            return true;
        }
        bool write(std::uint16_t, std::uint64_t next) noexcept {
            ++writes;
            value = next;
            return true;
        }
        mode level() const noexcept { return mode_m; }
        mode data_level() const noexcept { return mode_m; }
        bool sum() const noexcept { return false; }
        bool mxr() const noexcept { return false; }
    };
    struct csr_probe_xregs {
        std::uint64_t source = 0xFEDC'BA98'7654'3210ull;
        std::uint64_t destination = 0;
        std::uint64_t ld(std::uint8_t reg) const noexcept { return reg == 2 ? source : destination; }
        void st(std::uint8_t reg, std::uint64_t value) noexcept {
            if (reg == 3) destination = value;
        }
    };
    struct csr_probe_regs {
        csr_probe_xregs x{};
        csr_probe_file csr{};
        std::uint64_t pc = 0x1000;
    };
    struct csr_probe_mem { static constexpr bool has_ctx = false; };
    struct csr_probe_io {};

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

CVMT_CASE(csrrw_x0_skips_csr_read_but_keeps_write) {
    using namespace cvm2::detail::exec::zicsr;
    using write_mode = cvm2::detail::exec::zicsr::detail::write_mode;
    constexpr std::uint16_t csr_addr = 0x340;
    constexpr auto encoded = [](unsigned rd, unsigned rs1, unsigned funct3) {
        return (static_cast<std::uint32_t>(csr_addr) << 20) | (rs1 << 15) |
               (funct3 << 12) | (rd << 7) | 0x73u;
    };
    csr_probe_regs c{};
    csr_probe_mem mem{};
    csr_probe_io io{};
    const auto initial = c.csr.value;
    const auto source = c.x.source;

    check(!csr_access<write_mode::swap, false>::exec(c, mem, io, encoded(0, 2, 1)),
          "CSRRW x0 executes successfully");
    check(c.csr.reads == 0 && c.csr.writes == 1 && c.csr.value == source && c.pc == 0x1004,
          "CSRRW x0 skips old-value read and still writes the CSR");

    c.csr.reads = 0;
    c.csr.writes = 0;
    c.csr.value = initial;
    check(!csr_access<write_mode::swap, true>::exec(c, mem, io, encoded(0, 5, 5)),
          "CSRRWI x0 executes successfully");
    check(c.csr.reads == 0 && c.csr.writes == 1 && c.csr.value == 5,
          "CSRRWI x0 skips old-value read and writes the zero-extended immediate");

    c.csr.reads = 0;
    c.csr.writes = 0;
    c.csr.value = initial;
    check(!csr_access<write_mode::set, true>::exec(c, mem, io, encoded(0, 0, 6)),
          "CSRRSI x0 with zero immediate executes successfully");
    check(c.csr.reads == 1 && c.csr.writes == 0 && c.csr.value == initial,
          "CSRRSI zero immediate reads but does not write the CSR");

    c.csr.reads = 0;
    c.csr.writes = 0;
    check(!csr_access<write_mode::clear, true>::exec(c, mem, io, encoded(0, 0, 7)),
          "CSRRCI x0 with zero immediate executes successfully");
    check(c.csr.reads == 1 && c.csr.writes == 0 && c.csr.value == initial,
          "CSRRCI zero immediate reads but does not write the CSR");

    c.csr.reads = 0;
    c.csr.writes = 0;
    c.csr.value = initial;
    check(!csr_access<write_mode::swap, false>::exec(c, mem, io, encoded(3, 2, 1)),
          "CSRRW with nonzero rd executes successfully");
    check(c.csr.reads == 1 && c.csr.writes == 1 && c.x.destination == initial,
          "CSRRW with nonzero rd reads old CSR value before writing");
}

CVMT_CASE(basics) {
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

        // MPRV 只在实现 U-mode 时可写；没有 U-mode 的配置应继续硬连零。
        cvm2::test_vm<isa::rv64i, isa::zicsr> no_u{mem_size};
        check(no_u.regs().csr.write(csr_mstatus, cvm2::detail::reg::status_bits::mprv),
              "no-U configuration accepts an mstatus write");
        check((get_csr(no_u, csr_mstatus) & cvm2::detail::reg::status_bits::mprv) == 0,
              "MPRV remains WARL zero when U-mode is not implemented");

        // 有 V 时初始 VS 报脏，SD 随之置起；sstatus 也必须暴露状态位。
        cvm2::test_vm<isa::rv64i, isa::v, isa::zicsr, isa::mode_s, isa::mode_u> mv{mem_size};
        const std::uint64_t vst = get_csr(mv, csr_mstatus);
        check(((vst >> 9) & 3) == 3, "有 V 时 mstatus.VS 初始为 Dirty");
        check((vst >> 63) != 0, "VS 脏则 mstatus.SD 应置起");
        const std::uint64_t svst = get_csr(mv, csr_sstatus);
        check(((svst >> 9) & 3) == 3, "sstatus 也要看得见 VS 脏");
        check((svst >> 63) != 0, "sstatus 的 SD 应随 VS 置起");
        check(mv.regs().csr.write(csr_mstatus, 0), "mstatus 可将 VS 写为 Off");
        const std::uint64_t vs_off = get_csr(mv, csr_mstatus);
        check(((vs_off >> 9) & 3) == 0 && (vs_off >> 63) == 0,
              "VS=Off 后 mstatus 清除 VS 与 SD");
        check(((get_csr(mv, csr_sstatus) >> 9) & 3) == 0,
              "sstatus 反映 VS=Off");

        // 无 V 的监督配置中，VS / SD 在两个 CSR 视图里都应为零。
        cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u> mnv{mem_size};
        const std::uint64_t nvst = get_csr(mnv, csr_mstatus);
        check(((nvst >> 9) & 3) == 0, "没有 V 时 mstatus.VS 应为 0");
        check((nvst >> 63) == 0, "没有 V / F 时 mstatus.SD 应为 0");
        const std::uint64_t snvst = get_csr(mnv, csr_sstatus);
        check(((snvst >> 9) & 3) == 0, "没有 V 时 sstatus.VS 应为 0");
        check((snvst >> 63) == 0, "没有 V / F 时 sstatus.SD 应为 0");

        check(m.regs().csr.level() == mode_m, "复位后应为机器模式");
        check(((status >> 11) & 3) == 0, "复位时 MPP 是最低权限级");

        // 有 F 时初始浮点状态报脏，SD 随之置起；RV32 的 SD 落在 bit 31
        cvm2::test_vm<isa::rv64i, isa::f, isa::zicsr> mf{mem_size};
        const std::uint64_t fst = get_csr(mf, csr_mstatus);
        check(((fst >> 13) & 3) == 3, "有 F 时 FS 初始为 Dirty");
        check((fst >> 63) != 0, "FS 脏则 SD 应置起");
        check(mf.regs().csr.write(csr_mstatus, 0), "mstatus 可将 FS 写为 Off");
        const std::uint64_t fs_off = get_csr(mf, csr_mstatus);
        check(((fs_off >> 13) & 3) == 0 && (fs_off >> 63) == 0,
              "FS=Off 后 mstatus 清除 FS 与 SD");

        // sstatus 是 mstatus 的切片，FS / VS 与 SD 这几个只读汇总位也要透出来。
        // 内核拿 FS 决定要不要保存与恢复浮点寄存器：漏掉它，上下文切换就会
        // 当成「浮点没在用」而跳过，换回来的任务浮点寄存器里是别人的值
        cvm2::test_vm<isa::rv64i, isa::f, isa::zicsr, isa::mode_s, isa::mode_u> msf{mem_size};
        const std::uint64_t sst = get_csr(msf, csr_sstatus);
        check(((sst >> 13) & 3) == 3, "sstatus 也要看得见 FS 脏");
        check((sst >> 63) != 0, "sstatus 的 SD 应随 FS 置起");
        check(((sst >> 32) & 3) == 2, "sstatus 的 UXL 应为 2");
        check(msf.regs().csr.write(csr_sstatus, 0), "sstatus 可将 FS 写为 Off");
        check(((get_csr(msf, csr_mstatus) >> 13) & 3) == 0,
              "sstatus 写 FS=Off 同步更新 mstatus");

        cvm2::test_vm<isa::rv32i, isa::f, isa::zicsr> m32f{mem_size};
        const std::uint64_t st32 = get_csr(m32f, csr_mstatus);
        check(((st32 >> 31) & 1) == 1, "RV32 的 SD 是 bit 31");
        check(((st32 >> 32) & 3) == 0, "RV32 不该有 UXL");

        // 32 位机器没有 UXL 字段
        cvm2::test_vm<isa::rv32i, isa::zicsr, isa::mode_s, isa::mode_u> m32{mem_size};
        check(((get_csr(m32, csr_mstatus) >> 32) & 3) == 0, "RV32 不该有 UXL");
    }

CVMT_CASE(mret_and_levels) {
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

CVMT_CASE(csr_privilege) {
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
        check(((m.regs().x.ld(6) >> 32) & 3) == 2, "监督模式读 sstatus 应合法且 UXL 应为 2");
        const cvm2::trap_ptr none = m.step();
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

CVMT_CASE(user_cycle_requires_mcounteren_and_scounteren) {
        vm_t m = machine();
        set_csr(m, csr_mtvec, m_trap);
        set_csr(m, csr_mcounteren, 1u); // CY
        put(m, u_code, {csrrs(5, csr_cycle, 0)});

        enter(m, mode_u, u_code, m_trap);
        check(m.regs().csr.level() == mode_u, "MRET 应进入用户模式");
        m.step();
        check(m.regs().csr.level() == mode_m && m.pc() == m_trap,
              "scounteren.CY=0 traps U-mode cycle read despite mcounteren.CY=1");
        check(get_csr(m, csr_mcause) == 2 && get_csr(m, csr_mepc) == u_code &&
                  get_csr(m, csr_mtval) == csrrs(5, csr_cycle, 0),
              "scounteren denial records the precise illegal instruction and retry PC");

        set_csr(m, csr_scounteren, 1u); // CY
        enter(m, mode_u, u_code, m_trap);
        check(m.regs().csr.level() == mode_u, "MRET re-enters U mode after scounteren opens");
        check(!m.step() && m.regs().csr.level() == mode_u && m.pc() == u_code + 4,
              "both counter-enable gates permit the U-mode cycle read");
}

CVMT_CASE(csr_read_only_zero_value_nonzero_rs1_traps_precisely) {
    constexpr std::uint64_t destination_before = 0xA5A5'5A5A'D3C7'19E1ull;
    for (const std::uint8_t funct3 : {std::uint8_t{2}, std::uint8_t{3}}) {
        vm_t m = machine();
        set_csr(m, csr_mtvec, m_trap);
        const auto inst = i_type(0x73, 5, funct3, 6, csr_cycle);
        m.regs().x.st(5, destination_before);
        m.regs().x.st(6, 0); // rs1 != x0, even though its value is zero.
        put(m, m_code, {inst});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        const cvm2::trap_ptr trap = m.step();
        check(!trap && m.regs().csr.level() == mode_m && m.pc() == m_trap,
              "zero-valued nonzero rs1 must trap on CSRRS/CSRRC to read-only cycle");
        check(get_csr(m, csr_mcause) == 2 && get_csr(m, csr_mepc) == m_code &&
                  get_csr(m, csr_mtval) == inst && m.regs().x.ld(5) == destination_before,
              "read-only CSR write trap preserves precise fault and destination state");
    }
}

CVMT_CASE(delegation) {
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

        const cvm2::trap_ptr none = m.step();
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

CVMT_CASE(machine_ecall_goes_to_host) {
        std::printf("-- 机器模式环境调用 --\n");
        vm_t m = machine();
        put(m, m_code, {ecall_inst});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        const cvm2::trap_ptr t = m.step();
        check(t != nullptr, "机器模式的环境调用必须交给宿主");
        if (t != nullptr && std::get_if<cvm2::environment_call>(t.get()) != nullptr)
            check(m.pc() == m_code, "交给宿主时 pc 不该前进");
        else
            check(false, "应返回 environment_call");
    }

    // ---------------------------------------------------------------- 分页

CVMT_CASE(user_page_fault) {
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
        const cvm2::trap_ptr t = m.step();
        check(!t, "已委派的缺页不该交给宿主");
        check(m.regs().csr.level() == mode_s, "缺页应进监督模式");
        check(get_csr(m, csr_scause) == 13, "读缺页的原因号应为 13");
        check(get_csr(m, csr_stval) == va_hole, "stval 应为出错的虚拟地址");
        check(get_csr(m, csr_sepc) == u_code, "sepc 应停在出错的指令上");
        check(m.pc() == s_trap, "pc 应指向 stvec");
    }

CVMT_CASE(supervisor_user_page) {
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

CVMT_CASE(pmp_basics) {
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

CVMT_CASE(mprv) {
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
CVMT_CASE(tlb_contract) {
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

    CVMT_CASE(interrupt_pending_priority_and_privilege_global_enables) {
        constexpr std::uint32_t interrupt = std::uint32_t{1} << 31;
        vm_t m = machine();
        auto& csr = m.regs().csr;
        constexpr std::uint64_t all_interrupts = reg::irq_bits::meip | reg::irq_bits::msip |
            reg::irq_bits::mtip | reg::irq_bits::seip | reg::irq_bits::ssip | reg::irq_bits::stip;
        constexpr std::uint64_t priority_bits[] = {
            reg::irq_bits::meip, reg::irq_bits::msip, reg::irq_bits::mtip,
            reg::irq_bits::seip, reg::irq_bits::ssip, reg::irq_bits::stip};
        constexpr std::uint32_t priority_causes[] = {11, 3, 7, 9, 1, 5};

        check(csr.write(csr_mie, all_interrupts), "enable every implemented interrupt source");
        check(csr.write(csr_mideleg, reg::irq_bits::s_mask), "delegate all supervisor interrupt sources");
        check(csr.write(csr_mstatus, 0), "clear global interrupt enables for priority check");
        for (const std::uint64_t bit : priority_bits)
            csr.set_pending(bit, true);
        csr.set_level(mode_u);
        for (unsigned i = 0; i < std::size(priority_bits); ++i) {
            check(csr.pending() == (interrupt | priority_causes[i]),
                  "simultaneous pending interrupts follow external/software/timer priority");
            csr.set_pending(priority_bits[i], false);
        }
        check(csr.pending() == 0, "clearing every pending source leaves no interrupt");

        csr.set_level(mode_m);
        check(csr.write(csr_mie, reg::irq_bits::ssip | reg::irq_bits::meip), "enable SSIP and MEIP");
        check(csr.write(csr_mideleg, reg::irq_bits::ssip), "delegate SSIP only");
        csr.set_pending(reg::irq_bits::ssip, true);
        check(csr.write(csr_mstatus, reg::status_bits::mie), "enable M interrupts for delegated SSIP check");
        check(csr.pending() == 0, "delegated SSIP is never delivered while executing in M mode");

        check(csr.write(csr_mstatus, 0), "disable S global interrupt enable");
        csr.set_level(mode_s);
        check(csr.pending() == 0, "delegated SSIP is masked in S mode when SIE is clear");
        csr.set_level(mode_m);
        check(csr.write(csr_mstatus, reg::status_bits::sie), "enable S global interrupt enable");
        csr.set_level(mode_s);
        check(csr.pending() == (interrupt | 1u), "delegated SSIP is delivered in S mode when SIE is set");

        csr.set_level(mode_m);
        check(csr.write(csr_mstatus, 0), "clear M and S global enables in U mode");
        csr.set_level(mode_u);
        check(csr.pending() == (interrupt | 1u), "delegated SSIP is deliverable in U mode regardless of SIE");
        csr.set_pending(reg::irq_bits::ssip, false);
        csr.set_pending(reg::irq_bits::meip, true);

        csr.set_level(mode_m);
        check(csr.pending() == 0, "MEIP is masked in M mode when MIE is clear");
        check(csr.write(csr_mstatus, reg::status_bits::mie), "enable M global interrupt enable");
        check(csr.pending() == (interrupt | 11u), "MEIP is delivered in M mode when MIE is set");

        check(csr.write(csr_mstatus, 0), "disable M global interrupt enable before lowering privilege");
        csr.set_level(mode_s);
        check(csr.pending() == (interrupt | 11u), "MEIP can preempt S mode while MIE is clear");
        csr.set_level(mode_u);
        check(csr.pending() == (interrupt | 11u), "MEIP can preempt U mode while MIE is clear");
    }

    CVMT_CASE(timer) {
        std::printf("-- 定时器 --\n");
        vm_t m = machine();
        m.regs().ctr.time_frozen = true;
        m.regs().ctr.time_base   = 1000;

        set_csr(m, csr_stvec, s_trap);
        set_csr(m, csr_mideleg, 1ull << 5);
        set_csr(m, csr_mie, 1ull << 5);
        set_csr(m, csr_menvcfg, 1ull << 63); // STCE：监督级定时器比较值可用
        set_csr(m, csr_mcounteren, 1ull << 1); // TM：低特权级可见 time 一族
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
        const cvm2::trap_ptr t = m.step();
        check(!t, "中断由机器自行交付");
        check(m.regs().csr.level() == mode_s, "中断应落在监督模式");
        check(get_csr(m, csr_scause) == (1ull << 63 | 5), "监督定时器中断的原因号应为 5");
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
        check(get_csr(n, csr_mcause) == (1ull << 63 | 7), "机器定时器中断的原因号应为 7");
    }

    // ---------------------------------------------------------------- 特权指令

CVMT_CASE(privileged_instructions) {
        std::printf("-- 特权指令 --\n");
        // MRET 只能在机器模式执行；U-mode 尝试返回必须作为非法指令精确陷入。
        {
            vm_t m = machine();
            set_csr(m, csr_mtvec, m_trap);
            set_csr(m, csr_mepc, u_code);
            set_csr(m, csr_mstatus, 0);
            put(m, m_code, {mret_inst});
            put(m, u_code, {mret_inst});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            check(m.regs().csr.level() == mode_u && m.pc() == u_code,
                  "MRET 应先将执行流交给 U-mode 测试指令");
            m.step();
            check(m.regs().csr.level() == mode_m && m.pc() == m_trap,
                  "U-mode 执行 MRET 应陷入机器模式");
            check(get_csr(m, csr_mcause) == 2 && get_csr(m, csr_mepc) == u_code &&
                      get_csr(m, csr_mtval) == mret_inst,
                  "U-mode MRET 陷入应报告非法指令并保留精确故障 PC/指令");
        }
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
        // U-only profiles do not register SFENCE.VMA and U execution traps if reached.
        {
            using u_only = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_u>;
            check(cvm2::detail::exec::lookup(vm_t::cpu_t::inst_map, sfence_vma) != nullptr,
                  "configuration with S-mode registers SFENCE.VMA");
            check(cvm2::detail::exec::lookup(u_only::cpu_t::inst_map, sfence_vma) == nullptr,
                  "U-only configuration omits SFENCE.VMA dispatch");

            vm_t u = machine();
            set_csr(u, csr_mtvec, m_trap);
            put(u, u_code, {sfence_vma});
            u.regs().pc = static_cast<decltype(u.regs().pc)>(u_code);
            u.regs().csr.set_level(mode_u);
            u.step();
            check(get_csr(u, csr_mcause) == 2,
                  "U-mode execution rejects SFENCE.VMA in an S/U configuration");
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

CVMT_CASE(sfence_scope_uses_register_indices_and_traps_are_pure) {
        recording_sfence_mem mem{};
        vm_t m = machine();
        m.regs().csr.set_level(mode_m);
        m.regs().pc = 0x1000;

        auto raw = [](std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2) {
            return sfence_vma | (static_cast<std::uint32_t>(rs2) << 20) |
                   (static_cast<std::uint32_t>(rs1) << 15) |
                   (static_cast<std::uint32_t>(rd) << 7);
        };
        check(!cvm2::detail::exec::deliver::sfence_vma_semantics(
                  m.regs(), mem, raw(0, 0, 0), 0xFFFF, 0xFFFF),
              "x0,x0 SFENCE succeeds");
        check(!mem.last.va && !mem.last.asid && mem.last.include_global,
              "x0 register indices decode to wildcard scopes");
        check(mem.calls == 1 && m.pc() == 0x1004, "legal SFENCE invalidates once and advances PC once");

        check(!cvm2::detail::exec::deliver::sfence_vma_semantics(
                  m.regs(), mem, raw(0, 1, 2), 0, 0),
              "nonzero-register zero operands succeed");
        check(mem.last.va && *mem.last.va == 0 && mem.last.asid && *mem.last.asid == 0 &&
                  !mem.last.include_global,
              "nonzero registers holding zero remain scoped VA 0 and ASID 0");
        check(mem.calls == 2 && m.pc() == 0x1008,
              "second legal SFENCE invalidates once and advances PC once");

        m.regs().pc = 0x2000;
        auto trap = cvm2::detail::exec::deliver::sfence_vma_semantics(
            m.regs(), mem, raw(1, 0, 0), 0, 0);
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              "rd!=x0 SFENCE traps as illegal");
        check(mem.calls == 2 && m.pc() == 0x2000,
              "illegal SFENCE has no invalidation or PC side effect");

        m.regs().csr.set_level(mode_u);
        trap = cvm2::detail::exec::deliver::sfence_vma_semantics(
            m.regs(), mem, raw(0, 0, 0), 0, 0);
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              "U-mode SFENCE traps as illegal");
        check(mem.calls == 2 && m.pc() == 0x2000,
              "U-mode trap has no invalidation or PC side effect");

        m.regs().csr.set_level(mode_m);
        set_csr(m, csr_mstatus, st_tvm);
        m.regs().csr.set_level(mode_s);
        trap = cvm2::detail::exec::deliver::sfence_vma_semantics(
            m.regs(), mem, raw(0, 0, 0), 0, 0);
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              "S+TVM SFENCE traps as illegal");
        check(mem.calls == 2 && m.pc() == 0x2000,
              "S+TVM trap has no invalidation or PC side effect");

        vm32_sfence_t m32{mem_size};
        m32.regs().csr.set_level(mode_m);
        m32.regs().pc = 0x1000;
        recording_sfence_mem mem32{};
        check(!cvm2::detail::exec::deliver::sfence_vma_semantics(
                  m32.regs(), mem32, raw(0, 0, 3), 0, 0x3FF),
              "RV32 ASID-scoped SFENCE succeeds");
        check(mem32.last.asid && *mem32.last.asid == 0x1FF && !mem32.last.include_global,
              "RV32 SFENCE masks ASID to nine implemented bits");

        vm_t bad_va{mem_size};
        set_csr(bad_va, csr_satp, (std::uint64_t{8} << 60) | 1);
        bad_va.regs().pc = 0x3000;
        recording_sfence_mem bad_va_mem{};
        check(!cvm2::detail::exec::deliver::sfence_vma_semantics(
                  bad_va.regs(), bad_va_mem, raw(0, 1, 0), std::uint64_t{1} << 39, 0),
              "noncanonical Sv39 VA fence retires as a no-op");
        check(bad_va_mem.calls == 0 && bad_va.pc() == 0x3004,
              "noncanonical Sv39 VA causes no invalidation but advances PC");
    }

    CVMT_CASE(satp_instruction_warl_asid_and_readback) {
        csr_vm m{mem_size};
        allow_all(m);
        constexpr std::uint64_t asid = 0xA55Au;
        constexpr std::uint64_t root_ppn = root >> 12;
        constexpr std::uint64_t sv39 = (std::uint64_t{8} << 60) | (asid << 44) | root_ppn;
        constexpr std::uint64_t bare_asid = (std::uint64_t{0x1234} << 44) | 0x23456u;
        constexpr std::uint64_t max_asid = (std::uint64_t{0xFFFF} << 44) | 0x34567u;
        constexpr std::uint8_t unsupported_modes[] = {1, 2, 3, 4, 5, 6, 7,
                                                       9, 10, 11, 12, 13, 14, 15};
        constexpr unsigned unsupported_mode_count =
            sizeof(unsupported_modes) / sizeof(unsupported_modes[0]);
        std::uint64_t pc = m_code;

        put_phys(m, pc, {csrrw(6, csr_satp, 1)});
        pc += 4;
        for (unsigned i = 0; i < unsupported_mode_count; ++i) {
            put_phys(m, pc, {csrrw(6, csr_satp, 1)});
            pc += 4;
        }
        put_phys(m, pc, {csrrs(7, csr_satp, 0)}); pc += 4;
        put_phys(m, pc, {csrrw(6, csr_satp, 2)}); pc += 4;
        put_phys(m, pc, {csrrs(7, csr_satp, 0)}); pc += 4;
        put_phys(m, pc, {csrrw(6, csr_satp, 3)}); pc += 4;
        put_phys(m, pc, {csrrs(7, csr_satp, 0)}); pc += 4;
        put_phys(m, pc, {csrrwi(6, csr_satp, 0)}); pc += 4;
        put_phys(m, pc, {csrrs(7, csr_satp, 0)});

        m.regs().x.st(1, sv39);
        m.regs().x.st(2, bare_asid);
        m.regs().x.st(3, max_asid);
        m.regs().pc = m_code;
        check(!m.step(), "CSRRW writes supported Sv39 satp without trapping");
        check(m.pc() == m_code + 4, "supported Sv39 CSRRW advances PC");
        check(get_csr(m, csr_satp) == sv39, "supported Sv39 CSRRW preserves ASID and PPN");
        check(m.mem().ctx().satp == sv39, "supported Sv39 CSRRW synchronizes memory context");

        const auto generation = m.mem().jit_version();
        for (unsigned i = 0; i < unsupported_mode_count; ++i) {
            const std::uint64_t unsupported = (std::uint64_t{unsupported_modes[i]} << 60) |
                                              (std::uint64_t{0x4321} << 44) | 0x54321u;
            m.regs().x.st(1, unsupported);
            const auto current_pc = m.pc();
            check(!m.step(), "unsupported MODE CSRRW succeeds without trapping");
            check(m.pc() == current_pc + 4, "unsupported MODE CSRRW advances PC");
            check(m.regs().x.ld(6) == sv39, "unsupported MODE CSRRW returns old satp");
            check(get_csr(m, csr_satp) == sv39, "unsupported MODE CSRRW leaves all satp fields unchanged");
            check(m.mem().ctx().satp == sv39, "unsupported MODE CSRRW leaves memory context unchanged");
            check(m.mem().jit_version() == generation,
                  "unsupported MODE CSRRW leaves translation generation unchanged");
        }

        auto current_pc = m.pc();
        check(!m.step(), "CSRRS reads back satp without trapping");
        check(m.regs().x.ld(7) == sv39, "CSRRS reads back full Sv39 satp");

        m.regs().x.st(2, bare_asid);
        current_pc = m.pc();
        check(!m.step(), "CSRRW writes Bare satp with nonzero ASID");
        check(m.pc() == current_pc + 4, "Bare CSRRW advances PC");
        check(get_csr(m, csr_satp) == bare_asid, "Bare mode retains implemented ASID and PPN");
        current_pc = m.pc();
        check(!m.step() && m.regs().x.ld(7) == bare_asid,
              "CSRRS reads back Bare satp including ASID");

        m.regs().x.st(3, max_asid);
        current_pc = m.pc();
        check(!m.step(), "CSRRW writes maximum RV64 ASID");
        check(get_csr(m, csr_satp) == max_asid, "RV64 ASIDLEN=16 retains ASID 0xFFFF");

        current_pc = m.pc();
        check(!m.step() && m.regs().x.ld(7) == max_asid,
              "CSRRS reads back maximum RV64 ASID");
        current_pc = m.pc();
        check(!m.step(), "CSRRWI writes Bare satp with zimm zero");
        check(m.pc() == current_pc + 4, "CSRRWI advances PC");
        check(m.regs().x.ld(6) == max_asid, "CSRRWI returns old satp value");
        current_pc = m.pc();
        check(!m.step() && m.regs().x.ld(7) == 0,
              "CSRRS reads back the CSRRWI Bare satp value");
    }

    CVMT_CASE(satp_instruction_privilege_traps_preserve_value) {
        // U mode cannot access satp; the CSRRWI traps and preserves the prior value.
        {
            csr_vm m{mem_size};
            allow_all(m);
            constexpr std::uint64_t original = (std::uint64_t{0x7777} << 44) | (root >> 12);
            set_csr(m, csr_satp, original);
            set_csr(m, csr_mtvec, m_trap);
            put_phys(m, u_code, {csrrwi(0, csr_satp, 0)});
            enter(m, mode_u, u_code, m_trap);
            check(!m.step(), "U-mode CSRRWI trap is delivered");
            check(get_csr(m, csr_mcause) == 2, "U-mode satp CSRRWI raises illegal instruction");
            check(m.pc() == m_trap, "U-mode satp CSRRWI redirects to mtvec");
            check(get_csr(m, csr_satp) == original, "U-mode satp trap preserves satp");
        }

        // TVM similarly blocks S-mode satp writes before the WARL MODE check.
        {
            csr_vm m{mem_size};
            allow_all(m);
            constexpr std::uint64_t original = (std::uint64_t{0x2222} << 44) | (root >> 12);
            set_csr(m, csr_satp, original);
            set_csr(m, csr_mtvec, m_trap);
            put_phys(m, m_code, {mret_inst});
            put_phys(m, u_code, {csrrw(0, csr_satp, 1)});
            set_csr(m, csr_mepc, u_code);
            set_csr(m, csr_mstatus, st_mpp_s | st_tvm);
            m.regs().pc = m_code;
            check(!m.step() && m.regs().csr.level() == mode_s,
                  "MRET enters S mode with TVM set");
            m.regs().x.st(1, std::uint64_t{0});
            check(!m.step(), "S-mode TVM satp trap is delivered");
            check(get_csr(m, csr_mcause) == 2, "S-mode TVM satp CSRRW raises illegal instruction");
            check(m.pc() == m_trap, "S-mode TVM satp CSRRW redirects to mtvec");
            check(get_csr(m, csr_satp) == original, "S-mode TVM trap preserves satp");
        }
    }

    // ------------------------------------------------- 状态使能与安全配置

CVMT_CASE(misc_csr) {
        std::printf("-- 状态使能、安全配置与计数抑制 --\n");
        // 本机没有任何可选状态，三组 WARL 寄存器读恒零、写不保留
        {
            vm_t m = machine();
            check(get_csr(m, csr_mseccfg) == 0, "mseccfg 复位为零");
            check(get_csr(m, csr_mstateen0) == 0, "mstateen0 复位为零");
            check(get_csr(m, csr_sstateen0) == 0, "sstateen0 复位为零");
            set_csr(m, csr_mseccfg, ~std::uint64_t{0});
            set_csr(m, csr_mstateen0, ~std::uint64_t{0});
            set_csr(m, csr_sstateen0, ~std::uint64_t{0});
            check(get_csr(m, csr_mseccfg) == 0 && get_csr(m, csr_mstateen0) == 0 &&
                      get_csr(m, csr_sstateen0) == 0,
                  "未实现的位不应被写入保留");

            put(m, m_code, {csrrs(5, csr_mseccfg, 0), csrrs(6, csr_mstateen0, 0),
                            csrrs(7, csr_sstateen0, 0)});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            m.step();
            m.step();
            check(m.regs().x.ld(5) == 0 && m.regs().x.ld(6) == 0 && m.regs().x.ld(7) == 0,
                  "客户机读这三个寄存器都应得到零");
            check(m.pc() == m_code + 12 && get_csr(m, csr_mcause) == 0,
                  "读恒零寄存器不该报非法指令");
        }
        // 状态使能的可见性按地址分级：机器级那半监督模式看不到
        {
            vm_t m = machine();
            enter(m, mode_s, u_code, m_trap);
            put(m, u_code, {csrrs(5, csr_sstateen0, 0), csrrs(6, csr_mstateen0, 0)});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(u_code);
            m.step();
            check(m.pc() == u_code + 4 && m.regs().x.ld(5) == 0, "监督级应能读 sstateen0");
            m.step();
            check(get_csr(m, csr_mcause) == 2, "监督级读 mstateen0 应非法");
            check(m.pc() == m_trap, "非法访问应落在机器模式向量");
        }
        // 计数抑制：只有 CY 与 IR 可写，bit1 按规范硬连零
        {
            vm_t m = machine();
            put(m, m_code, {csrrw(5, csr_mcountinhibit, 6), addi(7, 0, 1),
                            csrrs(10, csr_cycle, 0), csrrs(11, csr_instret, 0),
                            csrrw(0, csr_mcountinhibit, 0), addi(9, 0, 1)});
            m.regs().x.st(6, 0xFF);
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            check(m.regs().x.ld(5) == 0, "csrrw 应读回抑制位旧值");
            check(get_csr(m, csr_mcountinhibit) == 5, "只有 CY / IR 保留，bit1 硬连零");
            check(m.regs().ctr.cycle == 1 && m.regs().ctr.instret == 1,
                  "写 mcountinhibit 的指令仍按旧 inhibit 状态计数");
            const std::uint64_t c0 = m.regs().ctr.cycle;
            const std::uint64_t r0 = m.regs().ctr.instret;
            m.step();
            m.step();
            m.step();
            check(m.regs().ctr.cycle == c0, "CY=1 时周期计数不再推进");
            check(m.regs().ctr.instret == r0, "IR=1 时退休计数不再推进");
            check(m.regs().x.ld(7) == 1, "抑制计数不该挡住指令执行");
            check(m.regs().x.ld(10) == c0 && m.regs().x.ld(11) == r0,
                  "客户机读两个计数器也应看到冻结值");
            m.step(); // 清抑制
            check(get_csr(m, csr_mcountinhibit) == 0, "抑制位应可清除");
            check(m.regs().ctr.cycle == c0 && m.regs().ctr.instret == r0,
                  "清除 mcountinhibit 的指令仍按旧 inhibit 状态计数");
            m.step();
            check(m.regs().ctr.cycle > c0 && m.regs().ctr.instret > r0,
                  "解除后两个计数恢复推进");
        }
        // time 是共享 mtime 的影子，不可被单 hart 抑制：写全 1 也留不住 bit1，
        // 时间计数与定时器中断照常推进
        {
            vm_t m = machine();
            m.regs().ctr.time_frozen = true;
            m.regs().ctr.time_base   = 777;
            set_csr(m, csr_mcountinhibit, ~std::uint64_t{0});
            check(get_csr(m, csr_mcountinhibit) == 5, "写全 1 后 bit1 仍应读作零");
            m.regs().ctr.time_base = 999;
            put(m, m_code, {csrrs(5, csr_time, 0)});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            check(m.regs().x.ld(5) == 999, "time CSR 应随 mtime 推进，不受抑制");
            check(m.regs().ctr.time_now() == 999, "底层时间同样推进");
            set_csr(m, csr_mcountinhibit, 0);
            check(get_csr(m, csr_mcountinhibit) == 0, "抑制位应可清除");
        }
        // 计数抑制是机器级寄存器
        {
            vm_t m = machine();
            enter(m, mode_s, u_code, m_trap);
            put(m, u_code, {csrrs(5, csr_mcountinhibit, 0)});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(u_code);
            m.step();
            check(get_csr(m, csr_mcause) == 2, "监督级读 mcountinhibit 应非法");
        }
    }

    // -------------------------------------------------- Sstc 的开关与位宽
    // RV32 上 STCE 在 menvcfgh 的 bit 31、stimecmp 拆成高低两个 32 位视图

    using vm32_t = cvm2::test_vm<isa::rv32i, isa::zicsr, isa::zicntr, isa::mode_s, isa::mode_u,
                           isa::sv32>;

CVMT_CASE(stce) {
        std::printf("-- menvcfg.STCE 与监督级定时器 --\n");
        // 关闭时 stimecmp 对监督级等于不存在，也不会产生 STIP
        {
            vm_t m = machine();
            m.regs().ctr.time_frozen = true;
            m.regs().ctr.time_base   = 1000;
            set_csr(m, csr_mtvec, m_trap);
            set_csr(m, csr_mideleg, 1ull << 5);
            set_csr(m, csr_mie, 1ull << 5);
            set_csr(m, csr_stimecmp, 999); // 已经到点，但 STCE=0
            check(get_csr(m, csr_stimecmp) == 999, "机器级写 stimecmp 不受 STCE 约束");
            set_csr(m, csr_mepc, u_code);
            set_csr(m, csr_mstatus, st_mpp_s);
            put(m, m_code, {mret_inst});
            put(m, u_code, {csrrs(5, csr_stimecmp, 0)});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            check(m.regs().csr.level() == mode_s, "应进入监督模式");
            check((m.regs().csr.mip() & (1ull << 5)) == 0, "STCE=0 时到点也不该置起 STIP");
            m.step();
            check(get_csr(m, csr_mcause) == 2, "STCE=0 时监督级读 stimecmp 应非法");
            check(m.pc() == m_trap, "非法访问应落在机器模式向量");
        }
        // 打开之后 stimecmp 可见、STIP 随之置起；关掉又落下
        {
            vm_t m = machine();
            m.regs().ctr.time_frozen = true;
            m.regs().ctr.time_base   = 1000;
            set_csr(m, csr_menvcfg, 1ull << 63);
            check(get_csr(m, csr_menvcfg) == (1ull << 63), "STCE 应可写可读");
            set_csr(m, csr_stimecmp, 999);
            set_csr(m, csr_mideleg, 1ull << 5);
            set_csr(m, csr_mie, 1ull << 5);
            put(m, m_code, {addi(5, 0, 1), addi(6, 0, 1)});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            check((m.regs().csr.mip() & (1ull << 5)) != 0, "STCE=1 时到点应置起 STIP");
            set_csr(m, csr_menvcfg, 0);
            m.step();
            check((m.regs().csr.mip() & (1ull << 5)) == 0, "关掉 STCE 后 STIP 应落下");
        }
        // Sstc 的第二道门：低特权级访问 stimecmp 还要过 mcounteren.TM。
        // 它是「time 一族可见性」的复用，关掉时不该留一个能绕过它编程定时器的口子
        {
            vm_t m = machine();
            set_csr(m, csr_menvcfg, 1ull << 63);
            enter(m, mode_s, u_code, m_trap);
            put(m, u_code, {csrrs(5, csr_stimecmp, 0)});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(u_code);
            m.step();
            check(get_csr(m, csr_mcause) == 2, "mcounteren.TM=0 时监督级读 stimecmp 应非法");
            check(m.pc() == m_trap, "非法访问应落在机器模式向量");
        }
        {
            vm_t m = machine();
            set_csr(m, csr_menvcfg, 1ull << 63);
            set_csr(m, csr_mcounteren, 1ull << 1);
            enter(m, mode_s, u_code, m_trap);
            put(m, u_code, {csrrs(5, csr_stimecmp, 0)});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(u_code);
            m.step();
            check(m.pc() == u_code + 4 && get_csr(m, csr_mcause) == 0,
                  "mcounteren.TM=1 时监督级应能读 stimecmp");
        }
        // RV32 的高半部视图映射到同一个开关与同一个比较值
        {
            vm32_t k{mem_size};
            std::uint64_t v = 0;
            check(k.regs().csr.write(0x31A, 1u << 31), "RV32 应能写 menvcfgh");
            check(k.regs().csr.read(0x31A, v) && v == (1u << 31), "menvcfgh 的 bit31 应保留");
            check(k.regs().csr.stce(), "RV32 的 STCE 应接到同一个判定");
            check(k.regs().csr.write(0x14D, 0x1234), "RV32 应能写 stimecmp 低半部");
            check(k.regs().csr.write(0x15D, 0x5678), "RV32 应能写 stimecmph 高半部");
            check(k.regs().csr.stimecmp_value() == 0x5678'0000'1234ull,
                  "两个半部应拼成同一个比较值");
            check(k.regs().csr.read(0x757, v) && v == 0, "RV32 上 mseccfgh 应存在且恒零");
        }
        // RV64 上高半部地址不是寄存器，读写都要报非法指令
        {
            vm_t m = machine();
            std::uint64_t v = 0;
            check(!m.regs().csr.read(0x31A, v) && !m.regs().csr.write(0x31A, 1u << 31),
                  "RV64 不该有 menvcfgh");
            check(!m.regs().csr.read(0x15D, v) && !m.regs().csr.write(0x15D, 0),
                  "RV64 不该有 stimecmph");
            check(!m.regs().csr.stce(), "RV64 的 STCE 不该被高半部地址改动");
        }
    }

    // ------------------------------------------------------------ WFI

CVMT_CASE(wfi) {
        std::printf("-- WFI 等待中断 --\n");
        // TW 置起时低特权级仍不得执行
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
        }
        // 没有中断时停在这条指令上，两个计数都不动；宿主唤醒后继续
        {
            vm_t m = machine();
            put(m, m_code, {wfi_inst, addi(5, 0, 1)});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            check(m.waiting(), "WFI 后应处于等待状态");
            check(m.pc() == m_code, "等待时 pc 停在这条指令上");
            const std::uint64_t c0 = m.regs().ctr.cycle;
            const std::uint64_t r0 = m.regs().ctr.instret;
            m.step();
            m.step();
            check(m.pc() == m_code && m.waiting(), "空步不应改变 pc 与等待状态");
            check(m.regs().ctr.cycle == c0 && m.regs().ctr.instret == r0,
                  "等待期间周期与退休计数都不推进");
            m.wake();
            m.step();
            check(!m.waiting() && m.pc() == m_code + 4, "宿主唤醒后 WFI 应退休");
            m.step();
            check(m.regs().x.ld(5) == 1, "唤醒后应继续执行下一条指令");
        }
        // 非等待态的唤醒不该残留，否则会误唤醒后面某条 WFI
        {
            vm_t m = machine();
            m.wake();
            put(m, m_code, {wfi_inst});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            check(m.waiting(), "提前唤醒不该被缓存到下一次等待");
        }
        // 中断已经挂起时立即完成，恢复点在 WFI 之后
        {
            vm_t m = machine();
            m.regs().ctr.time_frozen = true;
            m.regs().ctr.time_base   = 10;
            set_csr(m, csr_mtvec, m_trap);
            set_csr(m, csr_mie, 1ull << 7);
            set_csr(m, csr_mstatus, st_mie);
            m.io().mtimecmp = 5;
            put(m, m_code, {wfi_inst, addi(5, 0, 1)});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
            m.step();
            check(!m.waiting(), "已有中断时 WFI 不应等待");
            check(get_csr(m, csr_mcause) == (1ull << 63 | 7),
                  "机器定时器中断原因号应为 7，中断标志在 RV64 的 63 位");
            check(m.pc() == m_trap, "中断应落在向量上");
            check(get_csr(m, csr_mepc) == m_code + 4, "中断恢复点应是 WFI 之后那条指令");
        }
    }

} // namespace

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
