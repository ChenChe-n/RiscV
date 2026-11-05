// 外部中断控制器与软件中断验收：寄存器面、优先级阈值仲裁、
// 认领与电平重挂起、监督级 context 的端到端交付、msip 的置起与清除。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include test/plic.cpp

#include <cstdint>
#include <cstdio>
#include <initializer_list>

#include "cvm/cvm.hpp"

namespace {

    namespace isa = cvm::detail::isa;
    namespace enc = cvm::inst;

    using cvm::detail::mode_m;
    using cvm::detail::mode_s;

    int g_fails = 0;
    void check(bool ok, const char* what) {
        if (!ok) {
            ++g_fails;
            std::printf("  FAIL  %s\n", what);
        }
    }

    constexpr std::uint64_t mem_size = 1ull << 20;
    constexpr std::uint64_t code     = 0x1000;
    constexpr std::uint64_t trap_vec = 0x3000;

    constexpr std::uint64_t uart_base = cvm::uart::base_addr;
    constexpr std::uint64_t plic_base = cvm::plic::base_addr;
    constexpr std::uint64_t msip_base = cvm::msip::base_addr;
    constexpr std::uint64_t p_prio1   = plic_base + 4;
    constexpr std::uint64_t p_pending = plic_base + cvm::plic::reg_pending;
    constexpr std::uint64_t p_men     = plic_base + cvm::plic::reg_enable;
    constexpr std::uint64_t p_sen     = p_men + 0x80;
    constexpr std::uint64_t p_mthr    = plic_base + cvm::plic::reg_context;
    constexpr std::uint64_t p_mclaim  = p_mthr + 4;
    constexpr std::uint64_t p_sthr    = p_mthr + 0x1000;
    constexpr std::uint64_t p_sclaim  = p_sthr + 4;

    /// 源号 1 的位图与使能位：源号 N 对应第 N 位
    constexpr std::uint32_t src1_bit = 1u << 1;

    constexpr std::uint16_t csr_sstatus  = 0x100;
    constexpr std::uint16_t csr_sie      = 0x104;
    constexpr std::uint16_t csr_stvec    = 0x105;
    constexpr std::uint16_t csr_mstatus  = 0x300;
    constexpr std::uint16_t csr_mie      = 0x304;
    constexpr std::uint16_t csr_mtvec    = 0x305;
    constexpr std::uint16_t csr_mepc     = 0x341;
    constexpr std::uint16_t csr_mcause   = 0x342;
    constexpr std::uint16_t csr_scause   = 0x142;

    constexpr std::uint64_t st_mpp_s = std::uint64_t{1} << 11;
    constexpr std::uint64_t st_mie   = std::uint64_t{1} << 3;
    constexpr std::uint64_t st_sie   = std::uint64_t{1} << 1;
    constexpr std::uint32_t mret_inst = 0x3020'0073u;

    using vm_t = cvm::vm<isa::rv64i, isa::zicsr, isa::zicntr, isa::mode_s, isa::mode_u,
                         isa::vio_uart, isa::vio_plic, isa::vio_msip>;

    static_assert(vm_t::windowed);
    static_assert(vm_t::vram_t::window_layout().size() == 3);
    static_assert(cvm::uart::irq_source == 1 && cvm::virtio_blk::irq_source == 2);
    static_assert(cvm::detail::has_plic<vm_t::vio_t> && cvm::detail::has_msip<vm_t::vio_t>);

    template <class VM>
    void put(VM& m, std::uint64_t addr, std::initializer_list<std::uint32_t> insts) {
        std::uint64_t a = addr;
        for (const std::uint32_t i : insts) {
            m.mem().write(a, &i, sizeof(i));
            a += 4;
        }
    }

    std::uint32_t addi(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return enc::I::encode(0x13, rd, 0, rs1, imm);
    }

    /// 三级特权在机，保护条目就得把设备窗口也放出来
    template <class VM>
    void allow_all(VM& m) {
        m.mem().pmp().set_addr(0, ((std::uint64_t{1} << 55) - 1) >> 2);
        m.mem().pmp().set_cfg(0, 0x1F);
    }

    template <class T, class VM>
    T mmio_read(VM& m, std::uint64_t pa) {
        cvm::load_result<T> r = m.mem().template load<T>(pa);
        check(!r.err, "MMIO 读不该失败");
        return r.value;
    }

    template <class T, class VM>
    cvm::trap_ptr mmio_store(VM& m, std::uint64_t pa, T v) {
        return m.mem().template store<T>(pa, v);
    }

    /// 让串口的接收中断线拉起来：宿主注入 + 客户机开 IER
    template <class VM>
    void raise_uart_line(VM& m) {
        m.io().template get<isa::vio_uart>().put_input('i');
        check(!mmio_store<std::uint8_t>(m, uart_base + 1, cvm::uart::ier_rx),
              "客户机应能开接收中断");
    }

    template <class VM>
    std::uint64_t mcause_of(VM& m) {
        std::uint64_t v = 0;
        m.regs().csr.read(csr_mcause, v);
        return v;
    }

    template <class VM>
    std::uint64_t scause_of(VM& m) {
        std::uint64_t v = 0;
        m.regs().csr.read(csr_scause, v);
        return v;
    }

    void registers() {
        std::printf("-- 寄存器面 --\n");
        vm_t m{mem_size};
        allow_all(m);

        check(mmio_read<std::uint32_t>(m, p_mclaim) == 0, "无挂起时认领应得零");
        check(mmio_read<std::uint32_t>(m, p_pending) == 0, "复位后不应有挂起");
        check(mmio_read<std::uint32_t>(m, p_pending + 4) == 0,
              "源号之外的挂起字应读零");
        check(mmio_read<std::uint32_t>(m, p_men) == 0, "复位后使能应全关");

        // 线登记：串口线拉高之后挂起位才出现
        raise_uart_line(m);
        put(m, code, {addi(5, 0, 1)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        check(!m.step() && m.pc() == code + 4, "登记不该影响指令执行");
        check(mmio_read<std::uint32_t>(m, p_pending) == src1_bit,
              "源号 1 的挂起位应由中断线驱动");

        // 挂起位只读：写了不改，仍由线决定
        check(!mmio_store<std::uint32_t>(m, p_pending, 0xFFFF'FFFFu),
              "写挂起位不该报错");
        check(mmio_read<std::uint32_t>(m, p_pending) == src1_bit, "挂起位不该被写改");

        // 优先级与阈值可写可读
        check(!mmio_store<std::uint32_t>(m, p_prio1, 3), "应能写优先级");
        check(mmio_read<std::uint32_t>(m, p_prio1) == 3, "优先级应能读回");
        check(!mmio_store<std::uint32_t>(m, p_mthr, 2), "应能写阈值");
        check(mmio_read<std::uint32_t>(m, p_mthr) == 2, "阈值应能读回");

        // 宽度不对的访问一律失败
        check(!!mmio_store<std::uint8_t>(m, p_prio1, 1u), "控制器只收 32 位写");
        check(!!mmio_store<std::uint32_t>(m, p_prio1 + 2, 1u), "未对齐写应失败");
        check(!!(m.mem().template load<std::uint64_t>(p_pending).err),
              "控制器只收 32 位读");
    }

    void machine_delivery() {
        std::printf("-- 机器级仲裁与认领 --\n");
        vm_t m{mem_size};
        allow_all(m);
        m.regs().csr.write(csr_mtvec, trap_vec);
        m.regs().csr.write(csr_mie, std::uint64_t{1} << 11);
        m.regs().csr.write(csr_mstatus, st_mie);
        cvm::detail::privilege::sync(m.regs(), m.mem());

        check(!mmio_store<std::uint32_t>(m, p_prio1, 1), "应能写优先级");
        check(!mmio_store<std::uint32_t>(m, p_men, src1_bit), "应能开机器级使能");
        raise_uart_line(m);

        // 优先级没高过阈值就不交付
        check(!mmio_store<std::uint32_t>(m, p_mthr, 1), "应能写阈值");
        put(m, code, {addi(5, 0, 1)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        check(!m.step() && m.pc() == code + 4, "优先级不高于阈值不该中断");

        // 阈值放行：退休之后才判定，中断落在指令边界上
        check(!mmio_store<std::uint32_t>(m, p_mthr, 0), "应能改阈值");
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        check(!m.step(), "外部中断应由机器自行交付");
        check(mcause_of(m) == 0x8000'000Bull, "机器外部中断的原因号应为 11");
        check(m.pc() == trap_vec, "pc 应落在 mtvec");
        check(mmio_read<std::uint32_t>(m, p_pending) == src1_bit,
              "未认领之前挂起位应保持");

        // 认领：拿到源号、挂起位清掉
        check(mmio_read<std::uint32_t>(m, p_mclaim) == 1, "认领应得源号 1");
        check(mmio_read<std::uint32_t>(m, p_pending) == 0, "认领后挂起位应清掉");

        // 线还高着：下一拍重新挂起、重新交付——软件必须处理事件源
        check(!mmio_store<std::uint32_t>(m, p_men, 1), "使能应保持");
        m.regs().csr.write(csr_mstatus, st_mie);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        check(!m.step(), "线未清时应在处理完事件后再次交付");
        check(mcause_of(m) == 0x8000'000Bull, "重新交付的原因号应为 11");

        // 处理完事件源：读走字节、线落下，世界安静
        check(mmio_read<std::uint8_t>(m, uart_base) == 'i', "处理程序应能取走字节");
        check(mmio_read<std::uint32_t>(m, p_mclaim) == 0, "线落下后认领应得零");
        m.regs().csr.write(csr_mstatus, st_mie);
        put(m, code, {addi(5, 0, 1)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        check(!m.step() && m.pc() == code + 4, "事件源消失后不该再中断");

        // 没进使能的源号永远不会吵
        check(!mmio_store<std::uint32_t>(m, p_men, 0), "应能关机器级使能");
        m.io().get<isa::vio_uart>().put_input('j');
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        check(!m.step() && m.pc() == code + 4, "未使能的源号不该中断");
    }

    void supervisor_delivery() {
        std::printf("-- 监督级端到端 --\n");
        vm_t m{mem_size};
        allow_all(m);
        // 控制器只对监督级 context 放行；S 级外部中断按规范永远委派
        check(!mmio_store<std::uint32_t>(m, p_prio1, 1), "应能写优先级");
        check(!mmio_store<std::uint32_t>(m, p_sen, src1_bit), "应能开监督级使能");
        raise_uart_line(m);

        // 监督级的中断在机器模式不交付
        m.regs().csr.write(csr_mie, std::uint64_t{1} << 11);
        m.regs().csr.write(csr_mstatus, st_mie);
        put(m, code, {addi(5, 0, 1)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        check(!m.step() && m.pc() == code + 4, "监督级的外部中断不该落在机器模式");

        // MRET 进监督级，监督级使能打开之后才轮到它
        m.regs().csr.write(csr_stvec, trap_vec);
        m.regs().csr.write(csr_mepc, code);
        m.regs().csr.write(csr_mstatus, st_mpp_s);
        put(m, code, {mret_inst});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        check(!m.step() && m.regs().csr.level() == mode_s, "应进入监督模式");

        m.regs().csr.write(csr_sstatus, st_sie);
        m.regs().csr.write(csr_sie, std::uint64_t{1} << 9);
        put(m, code, {addi(5, 0, 1)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        check(!m.step(), "外部中断应交付进监督模式");
        check(scause_of(m) == 0x8000'0009ull, "监督外部中断的原因号应为 9");
        check(m.pc() == trap_vec, "pc 应落在 stvec");

        // 监督级自己认领
        check(mmio_read<std::uint32_t>(m, p_sclaim) == 1, "监督级认领应得源号 1");
        check(mmio_read<std::uint32_t>(m, p_sen) == src1_bit, "监督级使能应独立于机器级");
        check(mmio_read<std::uint32_t>(m, p_men) == 0, "机器级使能应保持关闭");
    }

    void software_irq() {
        std::printf("-- 软件中断 --\n");
        vm_t m{mem_size};
        allow_all(m);
        m.regs().csr.write(csr_mtvec, trap_vec);
        m.regs().csr.write(csr_mie, std::uint64_t{1} << 3);
        m.regs().csr.write(csr_mstatus, st_mie);
        cvm::detail::privilege::sync(m.regs(), m.mem());

        put(m, code, {addi(5, 0, 1)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        check(!m.step() && m.pc() == code + 4, "没写 msip 不该中断");

        // 写非零置起，写零清掉；读回所见即所写
        check(!mmio_store<std::uint32_t>(m, msip_base, 1u), "应能写 msip");
        check(mmio_read<std::uint32_t>(m, msip_base) == 1, "msip 应读回一");
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        check(!m.step(), "软件中断应由机器自行交付");
        check(mcause_of(m) == 0x8000'0003ull, "机器软件中断的原因号应为 3");
        check(m.pc() == trap_vec, "pc 应落在 mtvec");

        // 软件中断是电平：清零即安静
        check(!mmio_store<std::uint32_t>(m, msip_base, 0u), "应能清 msip");
        check(mmio_read<std::uint32_t>(m, msip_base) == 0, "msip 应读回零");
        m.regs().csr.write(csr_mstatus, st_mie);
        put(m, code, {addi(5, 0, 1)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        check(!m.step() && m.pc() == code + 4, "清掉之后不该再中断");

        // 寄存器就是 4 字节一个字：别的宽度不收
        check(!!mmio_store<std::uint8_t>(m, msip_base, 1u), "msip 只收 32 位写");
        check(!!mmio_store<std::uint32_t>(m, msip_base + 4, 1u), "越过窗口应失败");
    }

} // namespace

int main() {
    std::printf("=== 外部中断控制器与软件中断 ===\n");
    registers();
    machine_delivery();
    supervisor_delivery();
    software_irq();
    std::printf("\n%s（%d 项失败）\n", g_fails == 0 ? "全部通过" : "存在失败", g_fails);
    return g_fails == 0 ? 0 : 1;
}
