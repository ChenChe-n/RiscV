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
//
// 另有一对与终端并存的文件通道，二者都可选、可只用其一：
// 设 CVM_CONSOLE_FILEOUT=<文件> 时客户机输出在走 stdout 的同时追加进
// 该文件，逐行落盘——会话日志不随进程退出丢失；多次运行累加，每次
// 开头写一行会话标记。
// 设 CVM_CONSOLE_FILEIN=<文件> 时约每 100ms 从头读一次该文件，把新增
// 字节按序送进 UART，读完立即把文件清空：外部进程随时往里追加，这里
// 追加多少消费多少。写入方一次写完整一段（命令+回车），读到与清空
// 之间的追加才不会丢。文件输入不解析 Ctrl-A，纯粹透传字节。

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX // 不许 windows.h 的 min/max 宏顶掉标准库的同名函数
#include <windows.h>
#include <conio.h>
#include <io.h>
#else
#include <poll.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#endif

#include <chrono>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/debug/debug.hpp"
#include "cvm2/machine/dtb.hpp"
#include "cvm2/host/nat.hpp"
#ifdef CVM_CONSOLE_JIT
#    include "cvm2/jit/jit_vm.hpp"
#    include <algorithm>
#    include <unordered_map>
#    if defined(__x86_64__) || defined(_M_X64)
#        include "cvm2/jit/arch/x86-64/backend.hpp"
#        define CVM_CONSOLE_JIT_BACKEND cvm2::jit::x86_64::backend
#    elif defined(__riscv) && __riscv_xlen == 64
#        include "cvm2/jit/arch/riscv/backend.hpp"
#        define CVM_CONSOLE_JIT_BACKEND cvm2::jit::riscv::backend
#    else
#        error "CVM_CONSOLE_JIT: unsupported host architecture"
#    endif
#endif

/// 宿主 socket 绑定：Linux 在 examples/linux-console/net/sock_posix.cpp，
/// Windows 在 examples/linux-console/net/sock_win.cpp，链接哪个由平台定
namespace cvm2 {
    net_host make_net_host();
}

namespace isa = cvm2::isa;

#ifdef CVM_CONSOLE_DEBUG_STATS
#    define CVM_CONSOLE_DEBUG_EXT isa::dbg_steps, isa::dbg_translate, isa::dbg_memory, isa::dbg_protection, isa::dbg_interrupt, isa::dbg_trap, isa::dbg_decode,
#else
#    define CVM_CONSOLE_DEBUG_EXT
#endif

#ifdef CVM_CONSOLE_RVA23
#    define CVM_CONSOLE_PROFILE_EXT \
        isa::v, isa::zba, isa::zbb, isa::zbs, isa::zihintpause, isa::zihintntl, \
        isa::zicond, isa::zimop, isa::zcmop, isa::zcb, isa::zfa, isa::zfhmin, \
        isa::zkt, isa::zawrs, isa::zicbom, isa::zicbop, isa::zicboz, isa::zic64b, \
        isa::za64rs, isa::ziccif, isa::ziccrse, isa::ziccamoa, isa::zicclsm, \
        isa::zvfhmin, isa::zvbb, isa::zvkt, isa::supm,
#else
#    define CVM_CONSOLE_PROFILE_EXT
#endif

/// 客户机配置的扩展清单：解释器与 JIT 目标必须完全一致，只在外面包不包
/// `jit_vm` 上分叉（JIT 目标把 step() 换成块执行，语义由 jit_vm 保持）。
#define CVM_CONSOLE_VM_EXT                                                                    \
    isa::rv64i, isa::m, isa::a, isa::c, isa::zicsr, isa::zicntr, isa::f, isa::d,             \
        isa::zihpm, isa::smstateen, isa::zifencei, CVM_CONSOLE_PROFILE_EXT isa::sv39,        \
        isa::mode_s, isa::mode_u, isa::vio_uart, isa::vio_plic, isa::vio_msip,               \
        isa::vio_mtime, isa::vio_mtimecmp, isa::vio_goldfish_rtc,                            \
        CVM_CONSOLE_DEBUG_EXT isa::vio_virtio_blk, isa::vio_virtio_rng, isa::vio_virtio_net

namespace {

constexpr std::uint64_t kDtbAddr   = 0x8010'0000ull;
constexpr std::uint64_t kNextStage = 0x8020'0000ull;
constexpr std::uint64_t kDynInfo   = 0x8006'0000ull;

void put64(void* p, std::uint64_t v) { std::memcpy(p, &v, 8); }

/// 终端原始模式守护：构造时进入，析构时恢复。Windows 用控制台模式位，
/// POSIX 用 termios，两边都只做「按键即刻进客户机」这一件事
struct raw_terminal {
    explicit raw_terminal(bool on) : on_(on) {
        if (!on_) {
            return;
        }
#ifdef _WIN32
        h_ = ::GetStdHandle(STD_INPUT_HANDLE);
        if (h_ == INVALID_HANDLE_VALUE || !::GetConsoleMode(h_, &saved_)) {
            on_ = false;
            return;
        }
        DWORD raw = saved_;
        raw &= ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT);
        ::SetConsoleMode(h_, raw);
#else
        if (tcgetattr(0, &saved_) != 0) {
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
#endif
    }
    ~raw_terminal() {
        if (!on_)
            return;
#ifdef _WIN32
        ::SetConsoleMode(h_, saved_);
#else
        tcsetattr(0, TCSANOW, &saved_);
#endif
    }
    bool on_;
#ifdef _WIN32
    HANDLE h_     = nullptr;
    DWORD  saved_ = 0;
#else
    struct termios saved_ = {};
#endif
};

/// 串口输出滚动窗口。喂入剧本靠它判断「要等的东西到了没有」——
/// 必须看客户机真实发出来的字节，而不是宿主墙钟：解释执行的进度
/// 随负载漂移，按秒数猜提示符迟早错位。未启用剧本时它只占一块
/// 固定内存，不参与任何判断。
std::string tx_window;
constexpr std::size_t tx_window_keep = 8192;

/// 文件输出通道：CVM_CONSOLE_FILEOUT 指定的日志文件，nullptr 即未启用
std::FILE* file_out = nullptr;

/// 发送回调：客户机每写一个字节就落一个到 stdout；启用文件输出时
/// 同步追加进日志，逐行冲刷。不带换行的提示符不会触发逐行冲刷，
/// 主循环每轮结束还会再落一次盘，外部异步写入方才能看到它。
void uart_to_stdout(void*, char c) {
    std::fputc(c, stdout);
    if (c == '\n')
        std::fflush(stdout);
    if (file_out != nullptr) {
        std::fputc(c, file_out);
        if (c == '\n')
            std::fflush(file_out);
    }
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

/// 文件输入通道的一次扫掠：从头读入输入文件的全部新增字节按序送进
/// UART，随后把文件清空——外部进程追加多少，这里就消费多少。文件
/// 不存在当作这一轮为空（外部还没建它），不报错。读取与清空之间的
/// 追加会丢失，约定写入方一次写完整一段。
void drain_file_input(const char* path, cvm2::uart& uart) {
    std::FILE* f = std::fopen(path, "rb");
    if (f == nullptr)
        return;
    char buf[4096];
    const std::size_t n = std::fread(buf, 1, sizeof buf, f);
    std::fclose(f);
    if (n == 0)
        return;
    for (std::size_t i = 0; i < n; ++i)
        uart.put_input(static_cast<std::uint8_t>(buf[i]));
    // 消费完毕：以写模式重开即截断，Windows 与 POSIX 都成立
    if (std::FILE* t = std::fopen(path, "wb"); t != nullptr)
        std::fclose(t);
}

/// WFI 等待时宿主该睡多久：睡到下一个时间比较值到点那一刻为止。
///
/// 时基 1MHz，一格就是 1µs，所以「还差几格」直接换成宿主纳秒睡过去，
/// 醒来正好该发定时器中断——亚毫秒级的定时器也是准的，不会因为宿主
/// 睡过头而迟到。比较值已经过期就睡很短一段，让紧接着的那次重采样
/// 把它交付掉；没挂定时器的机器退化成 1ms 一轮。
///
/// 只认 mtimecmp：isa 里没有 sstc，监督级定时器一律经 SBI 落到 mtimecmp，
/// 因此不存在「stimecmp 更早到点却睡过头」的情况。
///
/// 上限 5ms 管的是设备事件（串口收字节）的最坏发现延迟；键盘输入走的是
/// ppoll 的同一个等待，有键立刻醒，不受这个上限影响。
template <class VM>
std::uint64_t idle_slice(VM& m) {
    constexpr long long k_fallback_ns = 1'000'000; // 1ms
    constexpr long long k_cap_ns      = 5'000'000; // 5ms
    long long           ns            = k_fallback_ns;
    if constexpr (requires { m.io().mtime(); m.io().mtimecmp; }) {
        const std::uint64_t now = m.io().mtime();
        const std::uint64_t cmp = m.io().mtimecmp;
        if (cmp > now) {
            const std::uint64_t ticks = cmp - now;
            const auto          room  = static_cast<std::uint64_t>(k_cap_ns / 1000);
            ns = static_cast<long long>(ticks < room ? ticks : room) * 1000;
        } else {
            // 比较值已过期：紧接的一次重采样就会把它交付掉，睡一小会儿即可。
            // 不取 1µs 是为了兜住「过期但中断被屏蔽」的情形——那时客户机只能
            // 等设备事件，1µs 轮询会把宿主空转成百万次每秒
            ns = 50'000;
        }
    }
    if (ns < 1000)
        ns = 1000;
    return static_cast<std::uint64_t>(ns); ///< 纳秒；各平台自己换算成等待原语
}

#ifdef CVM_CONSOLE_DEBUG_STATS
void print_decode_histogram(const cvm2::detail::debug::decode_stats& stats) {
    struct item {
        std::uint64_t count = 0;
        unsigned key = 0;
    };
    std::array<item, 16> top{};
    for (unsigned key = 0; key < stats.standard.size(); ++key) {
        const std::uint64_t count = stats.standard[key];
        if (count <= top.back().count)
            continue;
        std::size_t at = top.size() - 1;
        while (at > 0 && count > top[at - 1].count) {
            top[at] = top[at - 1];
            --at;
        }
        top[at] = {count, key};
    }

    std::fprintf(stderr, "[dbg_decode] standard=%llu compressed=%llu top:",
                 static_cast<unsigned long long>(stats.standard_total),
                 static_cast<unsigned long long>(stats.compressed_total));
    for (const item& e : top) {
        if (e.count == 0)
            break;
        const unsigned opcode = e.key >> 10;
        const unsigned funct3 = (e.key >> 7) & 7u;
        const unsigned funct7 = e.key & 127u;
        std::fprintf(stderr, " %02x/%u/%02x=%llu", opcode, funct3, funct7,
                     static_cast<unsigned long long>(e.count));
    }
    std::fprintf(stderr, " compressed-keys:");
    for (unsigned key = 0; key < stats.compressed.size(); ++key)
        if (stats.compressed[key] != 0)
            std::fprintf(stderr, " %u/%u=%llu", key >> 3, key & 7u,
                         static_cast<unsigned long long>(stats.compressed[key]));
    std::fprintf(stderr, "\n");
}
#endif

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    // 发布包把固件与根盘放在 exe 同目录，start.bat 先切到该目录
    const char* default_uboot = "u-boot.bin";
    const char* default_disk  = "test-disk.raw";
    const char* default_sbi   = "fw_dynamic.bin";
#else
    const char* default_uboot = "/usr/lib/u-boot/qemu-riscv64_smode/u-boot.bin";
    const char* default_disk  = ".disks/test-disk.raw";
    const char* default_sbi   = "/usr/lib/riscv64-linux-gnu/opensbi/generic/fw_dynamic.bin";
#endif
    const char* uboot = argc > 1 ? argv[1] : default_uboot;
    const char* disk  = argc > 2 ? argv[2] : default_disk;
    const char* opensbi = std::getenv("CVM_OPENSBI");
    if (opensbi == nullptr || *opensbi == '\0')
        opensbi = default_sbi;

#ifdef CVM_CONSOLE_JIT
    /// JIT 目标：执行走 jit_vm（按宿主选后端），设备/内存/调试访问器与解释器一致
    using vm_t = cvm2::jit::jit_vm<CVM_CONSOLE_JIT_BACKEND, CVM_CONSOLE_VM_EXT>;
#else
    using vm_t = cvm2::vm<CVM_CONSOLE_VM_EXT>;
#endif
    static_assert(vm_t::windowed);

    if (!std::filesystem::exists(uboot)) {
        std::fprintf(stderr, "U-Boot 不存在：%s\n", uboot);
        return 1;
    }

    // VM 内含设备帧队列与翻译缓存，必须是堆对象：放栈上会顶穿默认栈，
    // 队列深度以后也只会往上调。栈上只留引用，下面全部用法不变
    auto  m_owner = std::make_unique<vm_t>(0xC000'0000ull);
    auto& m       = *m_owner;
    // 装载与设备树生成只接受 cvm2::vm<...>&：JIT 目标用 jit_vm 包装的那个
    // 解释器 VM（此刻还没有任何 JIT 块），其余地方一律经 m 的转发访问器。
#ifdef CVM_CONSOLE_JIT
    auto& raw_vm = m.inner();
#else
    auto& raw_vm = m;
#endif
    auto& blk = m.io().get<isa::vio_virtio_blk>();
    if (std::filesystem::exists(disk))
        blk.attach_file(disk);
    else
        std::fprintf(stderr, "警告：磁盘 %s 不存在，无盘引导\n", disk);

    // 固件链：OpenSBI → U-Boot → 盘上引导器
    if (cvm2::load::load_flat(raw_vm, opensbi, 0x8000'0000ull).err.state !=
        cvm2::load::load_fault::kind::none) {
        std::fprintf(stderr, "OpenSBI 装载失败\n");
        return 1;
    }
    if (cvm2::load::load_flat(raw_vm, uboot, kNextStage).err.state !=
        cvm2::load::load_fault::kind::none) {
        std::fprintf(stderr, "U-Boot 装载失败\n");
        return 1;
    }
    auto blob  = cvm2::dt::generate(raw_vm);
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

    // 网络：设 CVM_NET=1 时挂用户态 NAT（10.0.2.0/24，guest 由 DHCP 拿
    // 10.0.2.15）。不设则设备在链路 down 的状态下存在，客户机看不见网络
    const bool net_on = [] {
        const char* v = std::getenv("CVM_NET");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    // NAT 的出口帧队列是定长数组，同样只能在堆上承载
    auto           nat_owner = std::make_unique<cvm2::ip_nat>();
    auto&          nat       = *nat_owner;
    cvm2::net_host  net_host{};
    auto&          netdev = m.io().get<isa::vio_virtio_net>();
    const auto     net_t0 = std::chrono::steady_clock::now();
    if (net_on) {
        net_host = cvm2::make_net_host();
        nat.attach(nat.device_view(), net_host);
        netdev.attach_backend(nat.device_view());
        std::fprintf(stderr, "[net] 用户态 NAT 已挂：guest 10.0.2.15，网关 10.0.2.2\n");
    }

    // 文件输出：追加模式打开，写一行会话标记分隔各次运行
    if (const char* fo = std::getenv("CVM_CONSOLE_FILEOUT");
        fo != nullptr && *fo != '\0') {
        file_out = std::fopen(fo, "ab");
        if (file_out != nullptr) {
            const std::time_t t0 = std::time(nullptr);
            char stamp[32] = {};
            std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S",
                          std::localtime(&t0));
            std::fprintf(file_out, "\n== cvm 会话开始 %s ==\n", stamp);
            std::fflush(file_out);
        } else {
            std::fprintf(stderr, "日志文件打不开：%s\n", fo);
        }
    }
    // 文件输入：外部追加命令的通道，主循环里定期扫掠
    const char* file_in = std::getenv("CVM_CONSOLE_FILEIN");
    if (file_in != nullptr && *file_in == '\0')
        file_in = nullptr;

#ifdef _WIN32
    raw_terminal raw{::_isatty(::_fileno(stdin)) != 0};
#else
    raw_terminal raw{isatty(0) != 0};
#endif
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

#ifdef CVM_CONSOLE_JIT
    // JIT 观测（CVM_JIT_DIAG=1）：每五秒往 stderr 报一次块/翻译/入口/回退计数与
    // 客户机当前 PC。宿主超时强杀进程时这是最后的定位依据；不影响执行路径。
    const bool jit_diag = [] {
        const char* v = std::getenv("CVM_JIT_DIAG");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    const auto jit_t0 = std::chrono::steady_clock::now();
    auto       jit_tp = jit_t0;
    std::uint64_t jit_prev_blocks = 0, jit_prev_translated = 0;
    std::uint64_t jit_prev_entries = 0, jit_prev_fallbacks = 0;
    long long     jit_prev_total = 0;
    std::uint64_t jit_samples    = 0;
    std::unordered_map<std::uint64_t, std::uint64_t> jit_pc_hist;
    // 观测模式下缩小每轮步数预算，让诊断节拍与 PC 采样更密；语义不变（只
    // 影响宿主何时回来查一次串口/喂一次输入）。
    const std::uint64_t run_chunk = jit_diag ? 50'000ull : 1'000'000ull;
#else
    constexpr std::uint64_t run_chunk = 1'000'000ull;
#endif

    // 喂入剧本：设 CVM_CONSOLE_FEED 时按串口输出推进。脚本化的取证
    // 只该等事件、不该等时间——引导每一步花多少墙钟取决于宿主此刻
    // 在跑什么，按秒数对齐必然错位
    const std::vector<feed_step> feed = load_feed(std::getenv("CVM_CONSOLE_FEED"));
    std::size_t                  feed_at = 0;

    // 文件输入的扫掠节流：约 100ms 一轮。主循环在 WFI 时每步一转，
    // 不节流会变成每步一次打开文件
    auto drain_tp = std::chrono::steady_clock::now();

    // stdin 读到 EOF（重定向 /dev/null 之类）后不再轮询，否则每次主
    // 循环都在对永远就绪的描述符空转
    bool stdin_eof = false;

    // 主循环：跑一段 → 抽输入 → 看退出键。poll 的零超时让宿主
    // 不忙等；模拟本身在单线程里交替推进
    bool     quit  = false;
    bool     ctrl_a = false;
    long long total = 0;

    while (!quit) {
        // 跑 100 万步（约几十毫秒），期间输出经回调直上屏幕
        auto rep = cvm2::debug::run_until(m, 0xdead'beef'0000'0000ull, run_chunk);
        total += rep.steps;
#ifdef CVM_CONSOLE_JIT
        if (jit_diag) {
            ++jit_samples;
            ++jit_pc_hist[m.pc()];
            if (rep.how == cvm2::debug::stop::trap) {
                std::fprintf(stderr, "[jit-trap] pc=0x%llx after_steps=%llu\n",
                             static_cast<unsigned long long>(m.pc()),
                             static_cast<unsigned long long>(rep.steps));
                std::fflush(stderr);
            }
        }
#endif
        // 网络推进：TCP 流维护与帧交换。WFI 等待分支里也要来一轮，
        // 否则客户机睡觉期间到的包要等它醒来才被看见
        if (net_on) {
            nat.tick(std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - net_t0).count());
            nat.pump();
            netdev.pump();
        }
        // WFI：客户机停在这条指令上等中断。这里不能无条件 wake() 硬叫醒它。
        // 规范允许 WFI 因任何原因结束，但宿主每轮都叫醒一次，等于让客户机的
        // 空闲循环以模拟器全速空转：宿主一个核被烧满，退休步数被空转灌水，
        // 报出来的步率也就不再是「真干活」的速率。
        // 该做的是把这一段宿主时间真正让出去，醒来只重采样一次中断源，
        // 由定时器与设备自己决定 WFI 何时结束——客户机看到的 time 走宿主
        // 时钟，睡过去不会让它落后，超时的时长一点没变，变的只是「到点被
        // 发现」晚了不超过一个睡眠片
        if (m.waiting()) {
            ++idle_total;
            const std::uint64_t slice_ns = idle_slice(m);
#ifdef _WIN32
            // 键盘由主循环末尾的非阻塞扫掠收走；这里只按定时器片睡，
            // 延迟至多一个片（≤5ms），不必把控制台句柄接进等待原语
            const std::uint64_t slice_ms = (slice_ns + 999'999ull) / 1'000'000ull;
            ::Sleep(static_cast<DWORD>(slice_ms > 0 ? slice_ms : 1));
#else
            const timespec slice{static_cast<time_t>(slice_ns / 1'000'000'000ull),
                                 static_cast<long>(slice_ns % 1'000'000'000ull)};
            pollfd in{0, POLLIN, 0};
            if (stdin_eof) {
                // 读端已 EOF：再 poll 它会永远就绪，只能按时间睡
                nanosleep(&slice, nullptr);
            } else {
                // 定时器到点或键盘有键，先到先醒——键盘延迟不受这段睡眠影响
                ppoll(&in, 1, &slice, nullptr);
            }
#endif
            if (net_on) {
                nat.tick(std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - net_t0).count());
                nat.pump();
                netdev.pump();
            }
            m.step(); // 等待态：只重采样中断源，有中断才让 WFI 退休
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
#ifdef CVM_CONSOLE_DEBUG_STATS
                {
                    const auto& s = m.debug().steps.value;
                    std::fprintf(stderr, "[dbg_steps] attempted=%llu retired=%llu traps=%llu waits=%llu\n",
                                 static_cast<unsigned long long>(s.attempted),
                                 static_cast<unsigned long long>(s.retired),
                                 static_cast<unsigned long long>(s.traps),
                                 static_cast<unsigned long long>(s.waits));
                }
                {
                    const auto& s = m.debug().translate.value;
                    std::fprintf(stderr, "[dbg_translate] tlb_hit=%llu tlb_miss=%llu fast=%llu walks=%llu pte=%llu\n",
                                 static_cast<unsigned long long>(s.tlb_hits),
                                 static_cast<unsigned long long>(s.tlb_misses),
                                 static_cast<unsigned long long>(s.fast_hits),
                                 static_cast<unsigned long long>(s.page_walks),
                                 static_cast<unsigned long long>(s.pte_reads));
                }
                {
                    const auto& s = m.debug().memory.value;
                    std::fprintf(stderr, "[dbg_memory] fetch=%llu/%llu load=%llu/%llu store=%llu/%llu bytes\n",
                                 static_cast<unsigned long long>(s.fetches),
                                 static_cast<unsigned long long>(s.fetch_bytes),
                                 static_cast<unsigned long long>(s.loads),
                                 static_cast<unsigned long long>(s.load_bytes),
                                 static_cast<unsigned long long>(s.stores),
                                 static_cast<unsigned long long>(s.store_bytes));
                }
                {
                    const auto& s = m.debug().protection.value;
                    std::fprintf(stderr, "[dbg_protection] checks=%llu code=%llu data=%llu failures=%llu\n",
                                 static_cast<unsigned long long>(s.checks),
                                 static_cast<unsigned long long>(s.code_checks),
                                 static_cast<unsigned long long>(s.data_checks),
                                 static_cast<unsigned long long>(s.failures));
                }
                {
                    const auto& s = m.debug().interrupt.value;
                    std::fprintf(stderr, "[dbg_interrupt] samples=%llu line_changes=%llu pending=%llu delivered=%llu\n",
                                 static_cast<unsigned long long>(s.samples),
                                 static_cast<unsigned long long>(s.line_changes),
                                 static_cast<unsigned long long>(s.pending),
                                 static_cast<unsigned long long>(s.delivered));
                }
                {
                    const auto& s = m.debug().trap.value;
                    std::fprintf(stderr, "[dbg_trap] fetch=%llu execute=%llu delivered=%llu\n",
                                 static_cast<unsigned long long>(s.fetch_faults),
                                 static_cast<unsigned long long>(s.execute_faults),
                                 static_cast<unsigned long long>(s.delivered));
                }
                print_decode_histogram(m.debug().decode.value);
#endif
                if (net_on) {
                    std::fprintf(stderr,
                                 "[net] dev: guest发=%llu 丢=%llu 客户机收=%llu 丢=%llu "
                                 "短缓冲=%llu | nat: 入=%llu(arp=%llu ip=%llu 其他=%llu) "
                                 "出=%llu 丢=%llu 流=%u\n",
                                 static_cast<unsigned long long>(netdev.tx_frames()),
                                 static_cast<unsigned long long>(netdev.tx_dropped()),
                                 static_cast<unsigned long long>(netdev.rx_frames()),
                                 static_cast<unsigned long long>(netdev.rx_dropped()),
                                 static_cast<unsigned long long>(netdev.rx_short()),
                                 static_cast<unsigned long long>(nat.frames_in()),
                                 static_cast<unsigned long long>(nat.frames_in_arp()),
                                 static_cast<unsigned long long>(nat.frames_in_ip()),
                                 static_cast<unsigned long long>(nat.frames_in_other()),
                                 static_cast<unsigned long long>(nat.frames_out()),
                                 static_cast<unsigned long long>(nat.frames_dropped()),
                                 nat.flows_live());
                    if (nat.frames_in() != 0) {
                        std::fprintf(stderr, "[net] 末帧(%u):", nat.last_in_len());
                        for (std::uint32_t i = 0; i < nat.last_in_len(); ++i)
                            std::fprintf(stderr, " %02x", nat.last_in()[i]);
                        std::fprintf(stderr, "\n");
                    }
                }
                stats_tp   = now;
                stats_mark = total;
            }
        }

#ifdef CVM_CONSOLE_JIT
        if (jit_diag) {
            const auto   now = std::chrono::steady_clock::now();
            const double dt  = std::chrono::duration<double>(now - jit_tp).count();
            if (dt >= 5.0) {
                jit_tp = now;
                const double all = std::chrono::duration<double>(now - jit_t0).count();
                const auto   blocks = m.blocks_created();
                const auto   translated = m.instructions_translated();
                const auto   entries = m.jit_entries();
                const auto   fallbacks = m.jit_fallbacks();
                std::fprintf(stderr,
                             "[jit] %.1fs pc=0x%llx steps=%.2fM dblocks=%llu "
                             "dtranslated=%llu dentries=%llu dfallbacks=%llu "
                             "| total blocks=%llu translated=%llu entries=%llu fallbacks=%llu\n",
                             all, static_cast<unsigned long long>(m.pc()),
                             static_cast<double>(total - jit_prev_total) / 1.0e6,
                             static_cast<unsigned long long>(blocks - jit_prev_blocks),
                             static_cast<unsigned long long>(translated - jit_prev_translated),
                             static_cast<unsigned long long>(entries - jit_prev_entries),
                             static_cast<unsigned long long>(fallbacks - jit_prev_fallbacks),
                             static_cast<unsigned long long>(blocks),
                             static_cast<unsigned long long>(translated),
                             static_cast<unsigned long long>(entries),
                             static_cast<unsigned long long>(fallbacks));
                if (!jit_pc_hist.empty()) {
                    std::vector<std::pair<std::uint64_t, std::uint64_t>> top(
                        jit_pc_hist.begin(), jit_pc_hist.end());
                    std::sort(top.begin(), top.end(),
                              [](const auto& a, const auto& b) { return a.second > b.second; });
                    std::fprintf(stderr, "[jit-pc] samples=%llu top:",
                                 static_cast<unsigned long long>(jit_samples));
                    for (std::size_t k = 0; k < top.size() && k < 8; ++k)
                        std::fprintf(stderr, " 0x%llx:%llu",
                                     static_cast<unsigned long long>(top[k].first),
                                     static_cast<unsigned long long>(top[k].second));
                    std::fprintf(stderr, "\n");
                    jit_pc_hist.clear();
                }
                jit_prev_blocks     = blocks;
                jit_prev_translated = translated;
                jit_prev_entries    = entries;
                jit_prev_fallbacks  = fallbacks;
                jit_prev_total      = total;
                std::fflush(stderr);
            }
        }
#endif

        // 剧本推进：该等的串真出现在串口输出里，才发下一段。
        // 发完就清窗口，免得后一段被前一段的旧输出误命中
        if (feed_at < feed.size() &&
            tx_window.find(feed[feed_at].wait) != std::string::npos) {
            for (char ch : feed[feed_at].send)
                uart.put_input(static_cast<std::uint8_t>(ch));
            tx_window.clear();
            ++feed_at;
        }

        // 文件输入扫掠：节流到约 100ms 一轮
        const auto now_in = std::chrono::steady_clock::now();
        if (file_in != nullptr &&
            std::chrono::duration<double>(now_in - drain_tp).count() >= 0.1) {
            drain_tp = now_in;
            drain_file_input(file_in, uart);
        }

        // 非阻塞收键：有就全部喂给 UART，Ctrl-A X 退出
        if (!stdin_eof) {
            auto feed_key = [&](char ch) {
                if (ctrl_a) {
                    ctrl_a = false;
                    if (ch == 'x' || ch == 'X') {
                        quit = true;
                        return;
                    }
                    uart.put_input(static_cast<std::uint8_t>(0x01)); // 透传 Ctrl-A
                }
                if (ch == 0x01) { // Ctrl-A：进入转义
                    ctrl_a = true;
                    return;
                }
                uart.put_input(static_cast<std::uint8_t>(ch));
            };
#ifdef _WIN32
            while (!quit && ::_kbhit() != 0)
                feed_key(static_cast<char>(::_getch()));
#else
            pollfd p{0, POLLIN, 0};
            while (poll(&p, 1, 0) > 0) {
                char buf[64];
                ssize_t n = ::read(0, buf, sizeof buf);
                if (n < 0)
                    break;
                if (n == 0) { // 输入端已关闭：此后不再看 stdin
                    stdin_eof = true;
                    break;
                }
                for (ssize_t k = 0; k < n; ++k) {
                    feed_key(buf[k]);
                    if (quit)
                        break;
                }
                if (quit)
                    break;
                p = {0, POLLIN, 0};
            }
#endif
        }
        if (raw.on_)
            std::fflush(stdout);
        // 提示符等无换行片段只在回调里写进 stdio 缓冲；每轮落盘，
        // 让经 FILEIN/FILEOUT 协作的外部进程能及时看见并回应
        if (file_out != nullptr)
            std::fflush(file_out);
    }
    if (raw.on_)
        std::printf("\r\n== 会话结束（%lld 步）==\r\n", total);
    if (file_out != nullptr) {
        const std::time_t t1 = std::time(nullptr);
        char stamp[32] = {};
        std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", std::localtime(&t1));
        std::fprintf(file_out, "\n== 会话结束 %s（%lld 步）==\n", stamp, total);
        std::fclose(file_out);
    }
#ifdef CVM_CONSOLE_JIT
    if (jit_diag) {
        std::fprintf(stderr,
                     "[jit-exit] pc=0x%llx blocks=%llu translated=%llu entries=%llu "
                     "fallbacks=%llu\n",
                     static_cast<unsigned long long>(m.pc()),
                     static_cast<unsigned long long>(m.blocks_created()),
                     static_cast<unsigned long long>(m.instructions_translated()),
                     static_cast<unsigned long long>(m.jit_entries()),
                     static_cast<unsigned long long>(m.jit_fallbacks()));
        std::fflush(stderr);
    }
#endif
    return 0;
}
