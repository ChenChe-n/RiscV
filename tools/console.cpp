// 异步串口 TTY 适配器：把 cvm 的 ns16550 直连到本终端。
//
// 一头是客户机的 UART（宿主注入接收字节、实时收走发送字节），
// 一头是本进程的 stdin/stdout。终端切原始模式：按键即刻进客户机，
// 客户机输出即刻上屏，两边都不经行缓冲——这就是一台挂在串口上的
// 裸机终端。Ctrl-A X 退出（与 qemu -nographic 同款约定）。
//
// 运行是异步的：模拟在前台一路单步，宿主侧用 poll 非阻塞地喂输入、
// 抽输出；两方向的字节都不过夜。
//
// 用法：console <u-boot.bin> [dtb]，缺省用 .disks 下引导 Debian 盘的
// 全套工件（OpenSBI + U-Boot + cvm 设备树）。

#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <filesystem>

#include "cvm/cvm.hpp"
#include "cvm/debug/debug.hpp"
#include "cvm/dt/dtb.hpp"

namespace isa = cvm::isa;

namespace {

constexpr std::uint64_t kDtbAddr   = 0x8010'0000ull;
constexpr std::uint64_t kNextStage = 0x8020'0000ull;
constexpr std::uint64_t kDynInfo   = 0x8006'0000ull;

void put64(void* p, std::uint64_t v) { std::memcpy(p, &v, 8); }

/// 终端原始模式守护：构造时进入，析构时恢复
struct raw_terminal {
    explicit raw_terminal(bool on) : on_(on) {
        if (!on_ || tcgetattr(0, &saved_) != 0) {
            on_ = false;
            return;
        }
        termios raw = saved_;
        raw.c_lflag &= ~(ICANON | ECHO | ISIG); // 关行缓冲、回显与信号
        raw.c_iflag &= ~(IXON | ICRNL);         // 关流控与回车转换
        raw.c_oflag &= ~(ONLCR);                // 客户机的 \n\r 自己管
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        tcsetattr(0, TCSANOW, &raw);
    }
    ~raw_terminal() {
        if (on_)
            tcsetattr(0, TCSANOW, &saved_);
    }
    bool          on_;
    struct termios saved_ = {};
};

/// 发送回调：客户机每写一个字节就落一个到 stdout
void uart_to_stdout(void*, char c) {
    std::fputc(c, stdout);
    if (c == '\n')
        std::fflush(stdout);
}

} // namespace

int main(int argc, char** argv) {
    const char* uboot = argc > 1 ? argv[1] : "/usr/lib/u-boot/qemu-riscv64_smode/u-boot.bin";
    const char* disk  = argc > 2 ? argv[2] : ".disks/test-disk.raw";

    using vm_t = cvm::vm<isa::rv64i, isa::m, isa::a, isa::c, isa::zicsr, isa::zicntr,
                         isa::f, isa::d, isa::zihpm, isa::smstateen, isa::zifencei,
                         isa::sv39, isa::mode_s, isa::mode_u, isa::vio_uart,
                         isa::vio_plic, isa::vio_msip, isa::vio_mtime,
                         isa::vio_mtimecmp, isa::vio_virtio_blk, isa::vio_virtio_rng>;
    static_assert(vm_t::windowed);

    if (!std::filesystem::exists(uboot)) {
        std::fprintf(stderr, "U-Boot 不存在：%s\n", uboot);
        return 1;
    }

    vm_t m{0xC000'0000ull};
    auto& blk = m.io().get<isa::vio_virtio_blk>();
    if (std::filesystem::exists(disk))
        blk.attach_file(disk);
    else
        std::fprintf(stderr, "警告：磁盘 %s 不存在，无盘引导\n", disk);

    // 固件链：OpenSBI → U-Boot → 盘上引导器
    if (cvm::load::load_flat(m, "/usr/lib/riscv64-linux-gnu/opensbi/generic/fw_dynamic.bin",
                             0x8000'0000ull)
            .err.state != cvm::load::load_fault::kind::none) {
        std::fprintf(stderr, "OpenSBI 装载失败\n");
        return 1;
    }
    if (cvm::load::load_flat(m, uboot, kNextStage).err.state !=
        cvm::load::load_fault::kind::none) {
        std::fprintf(stderr, "U-Boot 装载失败\n");
        return 1;
    }
    auto blob  = cvm::dt::generate(m);
    m.mem().write(kDtbAddr, blob.data(), blob.size());
    std::uint64_t dyn[10] = {};
    put64(&dyn[0], 0x4942'534Full); // fw_dynamic magic
    put64(&dyn[1], 2);              // version
    put64(&dyn[2], kNextStage);     // next_addr
    put64(&dyn[3], 1);              // next_mode = S
    put64(&dyn[4], kDtbAddr);       // next_arg1
    m.mem().write(kDynInfo, dyn, sizeof dyn);
    m.regs().pc = 0x8000'0000ull;
    m.regs().x.st(10, 0); // hartid
    m.regs().x.st(11, kDtbAddr);
    m.regs().x.st(12, kDynInfo);

    auto& uart = m.io().get<isa::vio_uart>();
    uart.attach_sink(nullptr, uart_to_stdout);

    raw_terminal raw{isatty(0) != 0};
    if (raw.on_)
        std::printf("== cvm 串口控制台（Ctrl-A X 退出）==\r\n");
    std::fflush(stdout);

    // 主循环：跑一段 → 抽输入 → 看退出键。poll 的零超时让宿主
    // 不忙等；模拟本身在单线程里交替推进
    bool     quit  = false;
    bool     ctrl_a = false;
    long long total = 0;
    while (!quit) {
        // 跑 100 万步（约几十毫秒），期间输出经回调直上屏幕
        auto rep = cvm::debug::run_until(m, 0xdead'beef'0000'0000ull, 1'000'000ull);
        total += rep.steps;
        if (m.waiting()) { // WFI：客户机在等中断，注入一个时钟续命
            m.wake();
            m.step();
            ++total;
        }

        // 非阻塞收键：有就全部喂给 UART，Ctrl-A X 退出
        pollfd p{0, POLLIN, 0};
        while (poll(&p, 1, 0) > 0) {
            char buf[64];
            ssize_t n = ::read(0, buf, sizeof buf);
            if (n <= 0)
                break;
            for (ssize_t k = 0; k < n; ++k) {
                if (ctrl_a) {
                    ctrl_a = false;
                    if (buf[k] == 'x' || buf[k] == 'X') {
                        quit = true;
                        break;
                    }
                    uart.put_input(static_cast<std::uint8_t>(0x01)); // 透传 Ctrl-A
                }
                if (buf[k] == 0x01) { // Ctrl-A：进入转义
                    ctrl_a = true;
                    continue;
                }
                uart.put_input(static_cast<std::uint8_t>(buf[k]));
            }
            if (quit)
                break;
            p = {0, POLLIN, 0};
        }
        if (raw.on_)
            std::fflush(stdout);
    }
    if (raw.on_)
        std::printf("\r\n== 会话结束（%lld 步）==\r\n", total);
    return 0;
}
