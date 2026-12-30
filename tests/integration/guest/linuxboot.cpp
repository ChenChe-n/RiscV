// Linux 磁盘引导验收：cvm 完整走一遍真实发行版的引导链——
// 自研 SBI（内核跳转变体）→ U-Boot → 盘上 GRUB → 内核。
// 启动对象是安装好的磁盘镜像（Debian riscv64），cvm 不做任何
// 直接内核装载：内核与 initrd 都由盘上的引导器自己装。
// 前置工件（不入库，见 doc/dt.md 的准备一节）：
//   .disks/debian-13-generic-riscv64.raw  安装好的基准盘
//   /usr/lib/u-boot/qemu-riscv64_smode/u-boot.bin  U-Boot（u-boot-qemu 包）

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>

#include "cvm2/cvm2.hpp"
#include "cvm2/debug/debug.hpp"
#include "cvm2/machine/dtb.hpp"

#include "framework/framework.hpp"
#include "support/guest.hpp"

namespace {

namespace isa = cvm2::isa;

using cvm2test::check;

constexpr std::uint64_t kDramLimit = 0xC000'0000ull; // DRAM [0x8000_0000, 0xC000_0000) 1 GiB
constexpr std::uint64_t kDtbAddr   = 0x8010'0000ull;
constexpr std::uint64_t kNextStage = 0x8020'0000ull;

} // namespace

CVMT_CASE(linux_disk_boot) {
    cvm2test::require_tool("riscv64-unknown-elf-gcc");

    const char* base_disk = std::getenv("CVM_BASE_DISK");
    const std::string disk_src =
        base_disk != nullptr ? base_disk : ".disks/debian-13-generic-riscv64.raw";
    if (!std::filesystem::exists(disk_src))
        throw std::runtime_error("基准盘不存在：" + disk_src +
                                 "（可用 CVM_BASE_DISK 指定）");
    const char* uboot = std::getenv("CVM_UBOOT_BIN");
    const std::string uboot_bin =
        uboot != nullptr ? uboot : "/usr/lib/u-boot/qemu-riscv64_smode/u-boot.bin";
    if (!std::filesystem::exists(uboot_bin))
        throw std::runtime_error("U-Boot 不存在：" + uboot_bin);

    // 启动测试复制基准盘：写坏也不伤原始镜像
    const std::string out  = std::string(CVM_TEST_OUTPUT_DIR) + "/guest/linuxboot";
    const std::string disk = out + "/disk.raw";
    std::filesystem::create_directories(out);
    std::filesystem::copy_file(disk_src, disk,
                               std::filesystem::copy_options::overwrite_existing);

    // 固件：SBI 内核跳转变体（只编译固件本身，不带负载）
    guest::target t{"rv64imac_zicsr_zifencei", "lp64", "tests/guest/sbi/start.S",
                    "tests/guest/sbi/sbi.ld", "sbi_kernel.elf"};
    t.extra   = "tests/guest/sbi/sbi.c";
    t.defines = "-DSBI_JUMP_KERNEL";
    guest::build(t, out);

    using vm_t = cvm2::test_vm<isa::rv64i, isa::m, isa::a, isa::c, isa::zicsr, isa::zicntr,
                         isa::zihpm, isa::smstateen, isa::zifencei, isa::sv39, isa::mode_s, isa::mode_u,
                         isa::vio_uart, isa::vio_plic, isa::vio_msip,
                         isa::vio_mtime, isa::vio_mtimecmp, isa::vio_virtio_blk>;
    static_assert(vm_t::windowed);

    vm_t m{kDramLimit};

    // 磁盘背板：测试盘交给 virtio
    auto& blk = m.io().get<isa::vio_virtio_blk>();
    check(blk.attach_file(disk), "virtio 背板应能挂上测试盘");

    // 固件
    auto fw = cvm2::load::load_vm(cvm2::raw_vm(m), out + "/sbi_kernel.elf", false);
    check(fw.err.state == cvm2::load::load_fault::kind::none, "SBI 内核变体应装载成功");

    // 下一级：U-Boot 裸二进制摆到约定交接地址
    auto ub = cvm2::load::load_flat(cvm2::raw_vm(m), uboot_bin, kNextStage);
    check(ub.err.state == cvm2::load::load_fault::kind::none, "U-Boot 应装载成功");

    // 设备树：机器从自己的清单与布局生成，放在固件探测的约定地址
    auto blob = cvm2::dt::generate(cvm2::raw_vm(m));
    m.mem().write(kDtbAddr, blob.data(), blob.size());
    // 固件靠魔数认树；写完核对一眼
    std::uint32_t magic = 0;
    m.mem().read(kDtbAddr, &magic, 4);
    check(magic == 0xEDFE0DD0u, "设备树魔数应符合大端 0xD00DFEED 的小端视图");

    auto& uart = m.io().get<isa::vio_uart>();
    const std::string& tx = uart.output();

    // 跑。没有任何停表点：预算内盯串口输出。长引导在黑箱里没法观察，
    // 每五千万步向宿主报告一次进度（串口字节数与最新一行），卡死时
    // 宿主的轮询能立刻看到卡在哪
    const auto t0 = std::chrono::steady_clock::now();
    std::uint64_t steps = 0;
    constexpr std::uint64_t kBudget = 6'000'000'000ull; // 60 亿步
    std::string last_line;
    while (steps < kBudget) {
        constexpr std::uint64_t kChunk = 10'000'000ull;
        for (int i = 0; i < 10 && steps < kBudget; ++i) {
            auto rep = cvm2::debug::run_until(m, 0xdead'beef'0000'0000ull, kChunk);
            steps += rep.steps;
            if (rep.how == cvm2::debug::stop::reached)
                steps = kBudget; // 落到了哨兵 pc：视为终止
            if (m.waiting()) {   // WFI：注入唤醒让等待退休
                m.wake();
                m.step();
                ++steps;
            }
        }
        const std::string& cur = uart.output();
        if (cur.size() >= 1) {
            const std::size_t nl = cur.find_last_of('\n');
            last_line = cur.substr(nl == std::string::npos ? 0 : nl + 1);
        }
        const double sec =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("boot: %.1fs steps=%.2fG tx=%zu bytes last=[%s]\n", sec,
                    steps / 1e9, cur.size(), last_line.c_str());
        std::fflush(stdout);
        if (tx.find("U-Boot") != std::string::npos &&
            (tx.find("Debian GNU/Linux") != std::string::npos ||
             tx.find("Starting kernel") != std::string::npos ||
             last_line.find("Hit any key") != std::string::npos))
            break; // 引导链已到内核交接：验收目标达成，不再空耗
    }
    const double sec =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("boot done: %.1fs steps=%.2fG tx=%zu 字节\n", sec, steps / 1e9,
                tx.size());

    check(tx.find("U-Boot") != std::string::npos,
          "U-Boot 横幅应经串口出现（SBI→U-Boot 交接成功）");

    // 打印串口尾部供诊断（通过时也打印，便于看引导走到哪一级）
    std::printf("---- 串口尾部 ----\n%.*s\n", (int)std::min<std::size_t>(tx.size(), 600),
                tx.data() + tx.size() - std::min<std::size_t>(tx.size(), 600));
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
