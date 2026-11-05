// 组合覆盖：单特性各有自己的组，这里只钉「特性交叉」的路径——
// 分页翻译之后的地址命中设备窗口、三道闸门（保护→窗口→内存）的次序、
// 浮点访存在 MPRV + 分页下的降权判定。这些交叉在单特性组与官方差分里
// 都轮不到：设备组不开分页，特权组不挂设备，浮点组不降权。

#include <cstdio>

#include "cvm/cvm.hpp"

#include "../framework/framework.hpp"

namespace {

    namespace isa = cvm::isa;
    namespace enc = cvm::detail::decode;

    using cvmtest::check;
    using cvm::mode;
    using cvm::mode_m;
    using cvm::mode_s;
    using cvm::mode_u;

    constexpr std::uint64_t mem_size = 1u << 20;

    // 代码与页表的位置；与 priv 组同一套布局习惯
    constexpr std::uint64_t m_code  = 0x1000;
    constexpr std::uint64_t s_code  = 0x2000;
    constexpr std::uint64_t m_trap  = 0x3000;
    constexpr std::uint64_t s_trap  = 0x4000;
    constexpr std::uint64_t root    = 0x1'0000;
    constexpr std::uint64_t l1_tab  = 0x1'1000;
    constexpr std::uint64_t l0_tab  = 0x1'2000;

    constexpr std::uint64_t va_data = 0x8000;
    constexpr std::uint64_t pa_data = 0x3'0000;
    constexpr std::uint64_t va_sup  = 0x9000;
    constexpr std::uint64_t pa_sup  = 0x3'1000;

    constexpr std::uint16_t csr_sstatus = 0x100;
    constexpr std::uint16_t csr_stvec   = 0x105;
    constexpr std::uint16_t csr_scause  = 0x142;
    constexpr std::uint16_t csr_stval   = 0x143;
    constexpr std::uint16_t csr_satp    = 0x180;
    constexpr std::uint16_t csr_mstatus = 0x300;
    constexpr std::uint16_t csr_medeleg = 0x302;
    constexpr std::uint16_t csr_mtvec   = 0x305;
    constexpr std::uint16_t csr_mepc    = 0x341;
    constexpr std::uint16_t csr_mcause  = 0x342;
    constexpr std::uint16_t csr_mtval   = 0x343;
    constexpr std::uint16_t csr_pmpcfg0  = 0x3A0;
    constexpr std::uint16_t csr_pmpaddr0 = 0x3B0;

    constexpr std::uint64_t st_mie  = 1ull << 3;
    constexpr std::uint64_t st_mpp_s = 1ull << 11;
    constexpr std::uint64_t st_mprv = 1ull << 17;
    constexpr std::uint64_t fs_dirty = 3ull << 13;

    constexpr std::uint64_t pte_v = 1u << 0;
    constexpr std::uint64_t pte_r = 1u << 1;
    constexpr std::uint64_t pte_w = 1u << 2;
    constexpr std::uint64_t pte_x = 1u << 3;
    constexpr std::uint64_t pte_u = 1u << 4;
    constexpr std::uint64_t pte_a = 1u << 6;
    constexpr std::uint64_t pte_d = 1u << 7;

    constexpr std::uint32_t mret_inst = 0x3020'0073u;

    constexpr std::uint32_t i_type(std::uint8_t opcode, std::uint8_t rd, std::uint8_t f3,
                                   std::uint8_t rs1, std::int32_t imm) {
        return enc::I::encode(opcode, rd, f3, rs1, imm);
    }
    constexpr std::uint32_t s_type(std::uint8_t opcode, std::uint8_t f3,
                                   std::uint8_t rs1, std::uint8_t rs2, std::int32_t imm) {
        return enc::S::encode(opcode, f3, rs1, rs2, imm);
    }
    constexpr std::uint32_t ld(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return i_type(0x03, rd, 3, rs1, imm);
    }
    constexpr std::uint32_t lbu(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return i_type(0x03, rd, 4, rs1, imm);
    }
    constexpr std::uint32_t lwu(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return i_type(0x03, rd, 6, rs1, imm);
    }
    constexpr std::uint32_t sb(std::uint8_t rs1, std::uint8_t rs2, std::int32_t imm) {
        return s_type(0x23, 0, rs1, rs2, imm);
    }
    constexpr std::uint32_t sw(std::uint8_t rs1, std::uint8_t rs2, std::int32_t imm) {
        return s_type(0x23, 2, rs1, rs2, imm);
    }
    constexpr std::uint32_t fsw(std::uint8_t rs1, std::uint8_t rs2, std::int32_t imm) {
        return s_type(0x27, 2, rs1, rs2, imm);
    }
    constexpr std::uint32_t flw(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return i_type(0x07, rd, 2, rs1, imm);
    }

    // ---- 机器形态 ----------------------------------------------------------

    /// 分页 + 串口 + 块设备：MMIO 访问要先过页表再命中窗口
    using paged_dev_t = cvm::vm<isa::rv64i, isa::zicsr, isa::sv39, isa::mode_s, isa::mode_u,
                                isa::vio_uart, isa::vio_virtio_blk>;

    /// 分页 + 浮点：浮点访存要在 MPRV 降权之下过权限判定
    using paged_fp_t = cvm::vm<isa::rv64i, isa::f, isa::zicsr, isa::sv39, isa::mode_s,
                               isa::mode_u, isa::zifencei>;

    static_assert(paged_dev_t::windowed);
    static_assert(paged_dev_t::vram_t::window_layout().size() == 2);

    // ---- 搭台 --------------------------------------------------------------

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

    template <class VM>
    void set_csr(VM& m, std::uint16_t addr, std::uint64_t v) {
        if (addr == csr_pmpaddr0) {
            m.mem().pmp().set_addr(0, v);
            return;
        }
        if (addr == csr_pmpcfg0) {
            m.mem().pmp().set_cfg(0, static_cast<std::uint8_t>(v & 0xFF));
            return;
        }
        if (m.regs().csr.write(addr, v))
            cvm::detail::deliver::sync(m.regs(), m.mem());
    }

    template <class VM>
    std::uint64_t get_csr(VM& m, std::uint16_t addr) {
        std::uint64_t v = 0;
        m.regs().csr.read(addr, v);
        return v;
    }

    /// RAM 段的 NAPOT 条目：设备窗口的 PA 在它之外，正好用来搭否定路径
    constexpr std::uint64_t napot_ram = ((mem_size / 2) - 1) >> 2;
    /// 盖住 RAM 与设备窗口（0x1000'0000 一带）的半 GiB 条目
    constexpr std::uint64_t napot_all = (0x2000'0000ull / 2 - 1) >> 2;

    template <class VM>
    void set_pmp0(VM& m, std::uint64_t addr) {
        set_csr(m, csr_pmpaddr0, addr);
        set_csr(m, csr_pmpcfg0, 0x1F); // R|W|X|NAPOT
    }

    /// 一道 1 GiB 恒等映射大页盖住整个低地址段：RAM、代码、设备窗口
    /// 全在 VA == PA 的位置上。取指与数据都经这道翻译走
    template <class VM>
    void map_identity_gigapage(VM& m) {
        poke64(m, root, ((0ull >> 12) << 10) | pte_r | pte_w | pte_x | pte_v | pte_a | pte_d);
        set_csr(m, csr_satp, (8ull << 60) | (root >> 12));
    }

    /// 从机器模式 MRET 进监督模式，落点 s_code
    template <class VM>
    void enter_s(VM& m) {
        set_pmp0(m, napot_all);
        map_identity_gigapage(m);
        set_csr(m, csr_mtvec, m_trap);
        set_csr(m, csr_stvec, s_trap);
        set_csr(m, csr_mepc, s_code);
        set_csr(m, csr_mstatus, st_mpp_s);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        put(m, m_code, {mret_inst});
        m.step();
        check(m.regs().csr.level() == mode_s, "应进入监督模式");
    }

    template <class VM>
    std::uint64_t mcause_of(VM& m) {
        return get_csr(m, m.regs().csr.level() == mode_s ? csr_scause : csr_mcause);
    }

    template <class VM>
    std::uint64_t mtval_of(VM& m) {
        return get_csr(m, m.regs().csr.level() == mode_s ? csr_stval : csr_mtval);
    }

    // ---------------------------------------------------------------- 组合一

    CVMT_CASE(paging_mmio) {
        std::printf("-- 分页翻译命中设备窗口 --\n");
        paged_dev_t m{mem_size};
        enter_s(m);

        // 串口 LSR 经翻译读：VA == PA 的恒等大页把地址送进窗口，
        // 窗口命中即转发给设备。发送恒空 + 发送完成 = 0x60
        put(m, s_code, {lbu(9, 7, 0)});
        m.regs().x.st(7, cvm::uart::base_addr + 5);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(s_code);
        check(!m.step(), "翻译后的 MMIO 读不该交给宿主");
        check(m.regs().x.ld(9) == 0x60, "经页表翻译的 LSR 读应命中窗口");

        // 经翻译写字节到 THR：宿主侧的输出缓冲应收到
        put(m, s_code, {sb(7, 8, 0)});
        m.regs().x.st(7, cvm::uart::base_addr);
        m.regs().x.st(8, 'x');
        m.regs().pc = static_cast<decltype(m.regs().pc)>(s_code);
        check(!m.step(), "翻译后的 MMIO 写不该交给宿主");
        check(m.io().get<isa::vio_uart>().output() == "x", "经翻译的发送应到达宿主");

        // 第二个窗口：virtio 魔数经翻译读，证明多窗口在翻译路径下仍各归各
        put(m, s_code, {lwu(9, 7, 0)});
        m.regs().x.st(7, cvm::virtio_blk::base_addr);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(s_code);
        check(!m.step(), "翻译后的 virtio 读不该交给宿主");
        check(m.regs().x.ld(9) == 0x7472'6976, "经翻译的魔数读应命中块设备窗口");

        // 经翻译写设备状态寄存器，宿主从物理地址直读应看到同一个量
        put(m, s_code, {sw(7, 8, 0x70)});
        m.regs().x.st(7, cvm::virtio_blk::base_addr);
        m.regs().x.st(8, 1);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(s_code);
        check(!m.step(), "翻译后的状态寄存器写不该交给宿主");
        const cvm::load_result<std::uint32_t> st =
            m.mem().load<std::uint32_t>(cvm::virtio_blk::base_addr + 0x70);
        check(!st.err && st.value == 1, "设备状态应经翻译写进来");
    }

    // ---------------------------------------------------------------- 组合二

    CVMT_CASE(triple_gate) {
        std::printf("-- 保护先行，窗口其次 --\n");
        paged_dev_t m{mem_size};
        set_pmp0(m, napot_ram); // 只放行 RAM 段；设备窗口的 PA 不在任何条目里
        map_identity_gigapage(m);
        set_csr(m, csr_mtvec, m_trap);
        set_csr(m, csr_stvec, s_trap);
        set_csr(m, csr_medeleg, 0xFFFF);
        set_csr(m, csr_mepc, s_code);
        set_csr(m, csr_mstatus, st_mpp_s);
        put(m, m_code, {mret_inst});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        m.step();
        check(m.regs().csr.level() == mode_s, "应进入监督模式");

        // 页表放行（恒等大页 V|R|W|X），设备也会收——但保护条目没盖住
        // 设备的物理地址，这道闸门先行，访问必须失败。写访问的原因号
        // 是 store access fault（7），mtval 是出错的物理地址
        put(m, s_code, {sb(7, 8, 0)});
        m.regs().x.st(7, cvm::uart::base_addr);
        m.regs().x.st(8, 'x');
        m.regs().pc = static_cast<decltype(m.regs().pc)>(s_code);
        check(!m.step(), "保护拦截不该交给宿主");
        check(mcause_of(m) == 7, "保护拦截的写应是 store access fault");
        check(mtval_of(m) == cvm::uart::base_addr, "mtval 应为被拦的物理地址");

        // 保护放开之后，同一条指令经同样的页表命中窗口
        set_pmp0(m, napot_all);
        // 重新落回 s_code：陷入把 pc 带去了 s_trap
        put(m, s_code, {sb(7, 8, 0)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(s_code);
        check(!m.step(), "保护放行后不该再陷入");
        check(m.io().get<isa::vio_uart>().output() == "x", "放行后发送应到达宿主");

        // 反向验证窗口自己也在闸门序列里：RAM 之内的地址同一套页表直接落内存
        put(m, s_code, {sw(7, 8, 0)});
        m.regs().x.st(7, pa_data);
        m.regs().x.st(8, 0x55);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(s_code);
        check(!m.step(), "RAM 写不该陷入");
        const cvm::load_result<std::uint32_t> v =
            m.mem().load<std::uint32_t>(pa_data);
        check(!v.err && v.value == 0x55, "RAM 写应落到内存");
    }

    // ---------------------------------------------------------------- 组合三

    CVMT_CASE(fp_mprv_sv39) {
        std::printf("-- 浮点访存 × MPRV × 分页 --\n");
        paged_fp_t m{mem_size};
        set_pmp0(m, napot_all);
        // 两道数据页：一道用户页、一道监督页；机器模式取指不翻译，代码不需要映射。
        // Sv39 是三级：根表 → 一级表 → 二级表，少一层中间表整条路都走不通
        poke64(m, l0_tab + 8 * ((va_data >> 12) & 0x1FF),
               ((pa_data >> 12) << 10) | pte_r | pte_w | pte_u | pte_v | pte_a | pte_d);
        poke64(m, l0_tab + 8 * ((va_sup >> 12) & 0x1FF),
               ((pa_sup >> 12) << 10) | pte_r | pte_w | pte_v | pte_a | pte_d);
        poke64(m, l1_tab, ((l0_tab >> 12) << 10) | pte_v);
        poke64(m, root, ((l1_tab >> 12) << 10) | pte_v);
        set_csr(m, csr_satp, (8ull << 60) | (root >> 12));
        set_csr(m, csr_mtvec, m_trap);
        // FS 必须离开 Off 态，浮点访存才合法；MPP=U + MPRV 是降权组合
        set_csr(m, csr_mstatus, st_mprv | fs_dirty);
        check(m.regs().csr.data_level() == mode_u, "MPRV 之下的有效级应是 U");

        constexpr std::uint64_t bits = 0x4049'0FDBull; // 3.14159f
        m.regs().f.st(5, bits);
        m.regs().x.st(7, va_data);

        // MPRV 降权下浮点存：用户页放行，落到物理页
        put(m, m_code, {fsw(7, 5, 0)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        check(!m.step(), "用户页上的浮点存不该陷入");
        // 宿主校验走物理路径：MPRV 仍开着，普通 load 会把 PA 当 VA 翻译
        const cvm::load_result<std::uint32_t> stored =
            m.mem().load_phys<std::uint32_t>(pa_data);
        check(!stored.err && stored.value == 0x4049'0FDBull, "浮点存应按翻译落到物理页");

        // 浮点取回：翻译 + 位段原样
        put(m, m_code, {flw(6, 7, 0)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        check(!m.step(), "用户页上的浮点取不该陷入");
        check((m.regs().f.ld(6) & 0xFFFF'FFFFull) == 0x4049'0FDBull,
              "浮点取回的位段应原样");

        // 降权撞上监督页：UM=0 的页在 U 级不可写，浮点存应缺页
        put(m, m_code, {fsw(7, 5, 0)});
        m.regs().x.st(7, va_sup);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        check(!m.step(), "缺页不该交给宿主");
        check(mcause_of(m) == 15, "降权浮点存撞监督页应是 store page fault");
        check(mtval_of(m) == va_sup, "mtval 应为出错的虚拟地址");
        check(m.regs().csr.level() == mode_m, "未委派的缺页应落在机器模式");

        // 对照：MPRV 关掉，同一地址按机器模式裸物理访问，畅通
        set_csr(m, csr_mstatus, fs_dirty);
        put(m, m_code, {fsw(7, 5, 0)});
        m.regs().x.st(7, pa_sup);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(m_code);
        check(!m.step(), "MPRV=0 时机器模式浮点存不该陷入");
        const cvm::load_result<std::uint32_t> direct =
            m.mem().load_phys<std::uint32_t>(pa_sup);
        check(!direct.err && direct.value == 0x4049'0FDBull, "裸物理路径的浮点存应直落");
    }

} // namespace

int main(int argc, char** argv) {
    return cvmtest::main_all(argc, argv);
}
