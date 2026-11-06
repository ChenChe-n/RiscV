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
// 全套工件（OpenSBI + U-Boot + cvm 设备树）。设 CVM_CONSOLE_STATS=1
// 时每五秒往 stderr 报一次步率与等待次数，用来分辨「跑得慢」与
// 「在等中断」——引导的时间花在实时时钟与访存上，不花在算术上。
// 设 CVM_CONSOLE_FEED=<文件> 时按剧本自动喂输入：每行「等串<TAB>送串」，
// 串口输出里出现等串才送下一段，全程不看墙钟。

#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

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

/// 串口输出滚动窗口。喂入剧本靠它判断「要等的东西到了没有」——
/// 必须看客户机真实发出来的字节，而不是宿主墙钟：解释执行的进度
/// 随负载漂移，按秒数猜提示符迟早错位。未启用剧本时它只占一块
/// 固定内存，不参与任何判断。
std::string tx_window;
constexpr std::size_t tx_window_keep = 8192;

/// 发送回调：客户机每写一个字节就落一个到 stdout
void uart_to_stdout(void*, char c) {
    std::fputc(c, stdout);
    if (c == '\n')
        std::fflush(stdout);
    tx_window.push_back(c);
    if (tx_window.size() > tx_window_keep)
        tx_window.erase(0, tx_window.size() - tx_window_keep);
}

/// 剧本里的一段：等 wait 出现在串口输出里，再把 send 送进客户机。
/// send 支持 \r \n \t \\ 转义，其余字节原样。
struct feed_step {
    std::string wait;
    std::string send;
};

/// 展开剧本里的转义。写 \r 是因为 U-Boot 与 shell 都以回车收行，
/// 只发 \n 在原始模式下不进命令行。
std::string unescape(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] != '\\' || i + 1 == raw.size()) {
            out.push_back(raw[i]);
            continue;
        }
        switch (raw[++i]) {
        case 'r': out.push_back('\r'); break;
        case 'n': out.push_back('\n'); break;
        case 't': out.push_back('\t'); break;
        case '\\': out.push_back('\\'); break;
        default: out.push_back('\\'); out.push_back(raw[i]); break;
        }
    }
    return out;
}

/// 读剧本：一行一段，等串与送串以制表符分隔，空行与 # 开头的行跳过。
/// 文件打不开就当没有剧本——工具照常当纯终端用。
std::vector<feed_step> load_feed(const char* path) {
    std::vector<feed_step> steps;
    if (path == nullptr)
        return steps;
    std::FILE* f = std::fopen(path, "rb");
    if (f == nullptr) {
        std::fprintf(stderr, "剧本打不开：%s\n", path);
        return steps;
    }
    char line[4096];
    while (std::fgets(line, sizeof line, f) != nullptr) {
        std::string s{line};
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r'))
            s.pop_back();
        if (s.empty() || s[0] == '#')
            continue;
        const auto tab = s.find('\t');
        if (tab == std::string::npos)
            continue; ///< 没有等待条件就不发：宁可不动，也不瞎猜时机
        steps.push_back({s.substr(0, tab), unescape(s.substr(tab + 1))});
    }
    std::fclose(f);
    return steps;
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

    // 吞吐观测：设 CVM_CONSOLE_STATS 时每五秒往 stderr 报一段速率。
    // 引导是被访存、陷入与外设拖住的负载，步率天然远低于同期基准里的
    // 算术循环；等待占比单独报出来，免得把「在等中断」读成「跑得慢」。
    const bool stats     = std::getenv("CVM_CONSOLE_STATS") != nullptr;
    const auto stats_t0  = std::chrono::steady_clock::now();
    auto       stats_tp  = stats_t0;
    long long  stats_mark = 0;   // 上一段结束时的步数
    long long  idle_total = 0;   // 主循环里撞上 WFI 的次数

    // 喂入剧本：设 CVM_CONSOLE_FEED 时按串口输出推进。脚本化的取证
    // 只该等事件、不该等时间——引导每一步花多少墙钟取决于宿主此刻
    // 在跑什么，按秒数对齐必然错位
    const std::vector<feed_step> feed = load_feed(std::getenv("CVM_CONSOLE_FEED"));
    std::size_t                  feed_at = 0;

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
            ++idle_total;
        }

        if (stats) {
            const auto   now = std::chrono::steady_clock::now();
            const double dt  = std::chrono::duration<double>(now - stats_tp).count();
            if (dt >= 5.0) {
                const double all = std::chrono::duration<double>(now - stats_t0).count();
                std::fprintf(stderr,
                             "[host] %.1fs 步数=%.2fG 本轮=%.1f Mops 平均=%.1f Mops "
                             "等待=%lld 次\n",
                             all, static_cast<double>(total) / 1e9,
                             static_cast<double>(total - stats_mark) / dt / 1e6,
                             static_cast<double>(total) / all / 1e6, idle_total);
                stats_tp   = now;
                stats_mark = total;
            }
        }

        // 剧本推进：该等的串真出现在串口输出里，才发下一段。
        // 发完就清窗口，免得后一段被前一段的旧输出误命中
        if (feed_at < feed.size() &&
            tx_window.find(feed[feed_at].wait) != std::string::npos) {
            for (char ch : feed[feed_at].send)
                uart.put_input(static_cast<std::uint8_t>(ch));
            tx_window.clear();
            ++feed_at;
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
