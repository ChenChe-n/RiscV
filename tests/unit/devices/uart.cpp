// 串口验收：ns16550 寄存器面、输出去向、接收与溢出、中断线电平，
// 以及没有中断控制器时中断线直连机器外部中断位的旧路径。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include test/uart.cpp

#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>

#include "cvm2/cvm2.hpp"

#include "framework/framework.hpp"

namespace {

    using cvm2test::check;

    namespace isa = cvm2::isa;
    namespace enc = cvm2::detail::decode;


    constexpr std::uint64_t mem_size = 1ull << 20;
    constexpr std::uint64_t code     = 0x1000;
    constexpr std::uint64_t trap_vec = 0x3000;

    constexpr std::uint64_t uart_base = cvm2::uart::base_addr;

    constexpr std::uint16_t csr_mstatus = 0x300;
    constexpr std::uint16_t csr_mie     = 0x304;
    constexpr std::uint16_t csr_mtvec   = 0x305;
    constexpr std::uint16_t csr_mcause  = 0x342;

    using vm_t = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::zicntr, isa::vio_uart>;
    /// 中断线直连机器外部中断位的那条旧路径要有可交付的特权级
    using irq_t = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::zicntr, isa::mode_u, isa::vio_uart>;

    static_assert(vm_t::windowed);
    static_assert(vm_t::memory_t::window_layout().size() == 1);
    static_assert(vm_t::memory_t::window_layout()[0].base == cvm2::uart::base_addr);
    static_assert(cvm2::uart::irq_source == 1);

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

    template <class T, class VM>
    T mmio_read(VM& m, std::uint64_t pa) {
        cvm2::load_result<T> r = m.mem().template load<T>(pa);
        check(!r.err, "MMIO 读不该失败");
        return r.value;
    }

    template <class T, class VM>
    cvm2::trap_ptr mmio_store(VM& m, std::uint64_t pa, T v) {
        return m.mem().template store<T>(pa, v);
    }

    template <class VM>
    std::uint64_t mcause_of(VM& m) {
        std::uint64_t v = 0;
        m.regs().csr.read(csr_mcause, v);
        return v;
    }

CVMT_CASE(registers) {
        std::printf("-- 寄存器面 --\n");
        vm_t m{mem_size};
        auto& uart = m.io().get<isa::vio_uart>();

        check(mmio_read<std::uint8_t>(m, uart_base + 5) == 0x60,
              "复位后 LSR 应为发送全空");
        check(!uart.input_pending() && !uart.irq_line(), "复位后不该有接收与中断");

        // 发送：写 THR 立即完成，字节进宿主缓冲
        check(!mmio_store<std::uint8_t>(m, uart_base, 'A'), "写 THR 不该失败");
        check(!mmio_store<std::uint8_t>(m, uart_base, 'B'), "写 THR 不该失败");
        check(uart.output() == "AB", "发送应逐字节进宿主缓冲");
        check(mmio_read<std::uint8_t>(m, uart_base + 5) == 0x60,
              "发送立即完成后 LSR 应仍是发送全空");

        // DLAB：除数与数据 / 中断使能共用偏移，由 LCR 最高位切换
        check(!mmio_store<std::uint8_t>(m, uart_base + 3, 0x80), "应能写 LCR");
        check(!mmio_store<std::uint8_t>(m, uart_base, 0x11), "应能写 DLL");
        check(!mmio_store<std::uint8_t>(m, uart_base + 1, 0x22), "应能写 DLM");
        check(mmio_read<std::uint8_t>(m, uart_base) == 0x11 &&
                  mmio_read<std::uint8_t>(m, uart_base + 1) == 0x22,
              "DLAB 打开时偏移 0/1 应是除数低高字节");
        check(!mmio_store<std::uint8_t>(m, uart_base + 3, 0x03), "应能关 DLAB");
        check(mmio_read<std::uint8_t>(m, uart_base + 1) == 0, "DLAB 关闭后偏移 1 应是 IER");

        // FCR 的高位应反映在 IIR 的 FIFO 位上；无中断时位 0 置起
        check(!mmio_store<std::uint8_t>(m, uart_base + 2, 0xC7), "应能写 FCR");
        check(mmio_read<std::uint8_t>(m, uart_base + 2) == 0xC1,
              "无中断时 IIR 应只置无挂起位并带上 FIFO 位");

        // 只读寄存器写了不报错；SCR 可读写；MSR 报恒就绪
        check(!mmio_store<std::uint8_t>(m, uart_base + 5, 0xFF), "写只读 LSR 不该报错");
        check(mmio_read<std::uint8_t>(m, uart_base + 5) == 0x60, "LSR 不该被写改");
        check(!mmio_store<std::uint8_t>(m, uart_base + 7, 0x5A), "应能写 SCR");
        check(mmio_read<std::uint8_t>(m, uart_base + 7) == 0x5A, "SCR 应能读回");
        check(mmio_read<std::uint8_t>(m, uart_base + 6) == 0xB0, "MSR 应报恒就绪");

        // 串口是一字节宽的设备：更宽的访问不该拆进 RAM
        check(!!mmio_store<std::uint32_t>(m, uart_base, 0u),
              "串口窗口的宽访问应报失败");
        check(!!mmio_store<std::uint8_t>(m, uart_base + 8, 0u),
              "越过窗口的访问应报失败");
    }

CVMT_CASE(receive_and_irq) {
        std::printf("-- 接收与中断线 --\n");
        vm_t m{mem_size};
        auto& uart = m.io().get<isa::vio_uart>();

        // 未使能：有接收也没有中断
        uart.put_input('x');
        check(uart.input_pending(), "宿主注入后接收应就绪");
        check(mmio_read<std::uint8_t>(m, uart_base + 5) == 0x61,
              "接收就绪应置起 LSR 的 DR 位");
        check(!uart.irq_line(), "没开 IER 不该有中断线");

        // 打开接收中断：线拉高，识别码是接收
        check(!mmio_store<std::uint8_t>(m, uart_base + 1, cvm2::uart::ier_rx),
              "应能写 IER");
        check(uart.irq_line(), "接收就绪加使能应拉高中断线");
        check(mmio_read<std::uint8_t>(m, uart_base + 2) == cvm2::uart::iir_rx,
              "挂起的应是接收中断");

        // 读走数据：就绪位落下，线跟着落下
        check(mmio_read<std::uint8_t>(m, uart_base) == 'x', "RBR 应读到注入的字节");
        check(!uart.input_pending() && !uart.irq_line(),
              "读走之后接收与中断都该落下");
        check(mmio_read<std::uint8_t>(m, uart_base + 2) == 0x01,
              "事件处理完后 IIR 应回到无挂起");

        // 环形缓冲：按序读回；写满后再来按溢出丢新、记溢出位
        uart.put_input('y');
        uart.put_input('z');
        check(mmio_read<std::uint8_t>(m, uart_base) == 'y', "缓冲应按序吐出字节");
        check(mmio_read<std::uint8_t>(m, uart_base) == 'z', "缓冲应按序吐出字节");
        check(mmio_read<std::uint8_t>(m, uart_base) == 0, "读空之后应读到零");

        // 溢出：写满整个环形缓冲再来一个字节，丢新的、记溢出位。
        // 深度是实现取舍（文件头注释），规范值 16 对解释器必然丢键
        for (unsigned i = 0; i < cvm2::uart::rx_depth; ++i)
            uart.put_input(static_cast<std::uint8_t>(i & 0xFF));
        uart.put_input(0xFF);
        check((mmio_read<std::uint8_t>(m, uart_base + 5) & cvm2::uart::lsr_oe) != 0,
              "溢出应置起 LSR 的 OE 位");
        check(mmio_read<std::uint8_t>(m, uart_base) == 0,
              "缓冲首字节应是注入序列的第一个");
        for (unsigned i = 1; i < cvm2::uart::rx_depth; ++i)
            check(mmio_read<std::uint8_t>(m, uart_base) ==
                      static_cast<std::uint8_t>(i & 0xFF),
                  "环形缓冲应保持字节序");
        check(mmio_read<std::uint8_t>(m, uart_base) == 0, "读空之后应读到零");

        // 发送保持空那一路：使能即拉高，关闭即落下
        check(!mmio_store<std::uint8_t>(m, uart_base + 1, cvm2::uart::ier_thre),
              "应能改 IER");
        check(uart.irq_line(), "使能发送中断后线应拉高");
        check(mmio_read<std::uint8_t>(m, uart_base + 2) == cvm2::uart::iir_thre,
              "挂起的应是发送中断");
        check(!mmio_store<std::uint8_t>(m, uart_base + 1, 0), "应能关 IER");
        check(!uart.irq_line(), "关掉 IER 线应落下");
    }

CVMT_CASE(sink) {
        std::printf("-- 输出下沉 --\n");
        vm_t m{mem_size};
        auto& uart = m.io().get<isa::vio_uart>();

        static std::string got;
        got.clear();
        uart.attach_sink(&got, [](void* self, char c) {
            static_cast<std::string*>(self)->push_back(c);
        });
        check(!mmio_store<std::uint8_t>(m, uart_base, 'O'), "写 THR 不该失败");
        check(!mmio_store<std::uint8_t>(m, uart_base, 'K'), "写 THR 不该失败");
        check(got == "OK", "挂了回调输出应实时转交");
        check(uart.output().empty(), "挂了回调就不该再攒缓冲");
    }

    /// 没有中断控制器：串口中断线直连机器外部中断位，交付照旧
CVMT_CASE(direct_delivery) {
        std::printf("-- 无控制器直连 --\n");
        irq_t m{mem_size};
        m.mem().pmp().set_addr(0, ((mem_size / 2) - 1) >> 2);
        m.mem().pmp().set_cfg(0, 0x1F);
        m.regs().csr.write(csr_mtvec, trap_vec);
        m.regs().csr.write(csr_mie, std::uint64_t{1} << 11);
        m.regs().csr.write(csr_mstatus, std::uint64_t{1} << 3);
        cvm2::detail::deliver::sync(m.regs(), m.mem());

        m.io().get<isa::vio_uart>().put_input('i');
        check(!mmio_store<std::uint8_t>(m, uart_base + 1, cvm2::uart::ier_rx),
              "客户机应能开接收中断");

        put(m, code, {addi(5, 0, 1)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        check(!m.step(), "串口中断应由机器自行交付");
        check(mcause_of(m) == (1ull << 63 | 11), "机器外部中断的原因号应为 11");
        check(m.pc() == trap_vec, "pc 应落在 mtvec");

        // 读走数据、线落下之后不再交付
        check(mmio_read<std::uint8_t>(m, uart_base) == 'i', "处理程序应能取走字节");
        put(m, code, {addi(5, 0, 1)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        check(!m.step() && m.pc() == code + 4, "事件源消失后不该再中断");
    }

} // namespace

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
