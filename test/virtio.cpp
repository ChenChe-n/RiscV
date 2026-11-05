// virtio-blk 设备验收：裸机驱动（gcc -O2）在真实指令里走完协议全程。
//
// 配置是三级特权全开（设备中断要经特权交付落进 M 向量），驱动本身跑在机器模式。
// 宿主在背板预置数据、校验写回，客户机经设备窗口做控制面，数据面全走 DMA。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include test/virtio.cpp -o test/.build/virtio

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "../tools/elfload.hpp"
#include "../tools/guest.hpp"
#include "cvm/cvm.hpp"

namespace {

    namespace isa = cvm::detail::isa;

    constexpr std::uint64_t kBase     = 0x8000'0000;
    constexpr std::uint64_t kMemSize  = 1ull << 26;   // 64 MiB：结果字在 0x8200'0000，上界必须盖过它
    constexpr std::uint64_t kMemLimit = kBase + kMemSize;
    constexpr std::uint64_t kResult   = 0x8200'0000;
    constexpr std::uint32_t kOk       = 0xC0DE'600D;
    constexpr std::uint64_t kSectors  = 16;
    constexpr std::uint64_t kMaxSteps = 200'000'000;

} // namespace

int main() {
    const std::string out = "test/.build/virtio";

    const tools::target t{"rv64imac_zicsr", "lp64", "test/virtio/blk.c",
                          "test/primebench/prime.ld", "blk.elf"};
    tools::build(t, out);

    using vm_t = cvm::vm<isa::rv64i, isa::m, isa::a, isa::c, isa::zicsr, isa::zicntr,
                         isa::mode_s, isa::mode_u, isa::mode_m, isa::vio_virtio_blk>;
    vm_t m{kMemLimit};

    // 装载与背板预置：扇区 5 的读参考、扇区 7 留给客户机写
    const tools::image img = tools::load_elf(out + "/blk.elf");
    tools::load_segments(m.mem(), img);
    m.io().blk.set_sectors(kSectors);
    auto& disk = m.io().blk.disk();
    for (std::size_t i = 0; i < 512; ++i)
        disk[5 * 512 + i] = static_cast<std::byte>((i * 7u + 5u) & 0xFFu);

    m.regs().pc = static_cast<decltype(m.regs().pc)>(img.entry);
    const tools::run_result r = tools::run_until_stop(m, img.stop, 0, kMaxSteps);
    if (!r.err.empty()) {
        std::printf("virtio  失败：%s（步数 %llu）\n", r.err.c_str(),
                    static_cast<unsigned long long>(r.steps));
        return 1;
    }

    // 结果字：客户机的错误码或全过标记
    std::uint32_t verdict = 0;
    if (auto e = m.mem().read(kResult, &verdict, sizeof(verdict)))
        throw std::runtime_error("读结果字失败");
    if (verdict != kOk) {
        std::uint8_t d[8] = {};
        m.mem().read(0x8100'4000, d, 8);
        std::printf("virtio  失败：客户机错误码 %#x；DATA 前 8 字节 ", verdict);
        for (int i = 0; i < 8; ++i) std::printf("%02x ", d[i]);
        std::printf("（期望 05 0c 13 1a 21 28 2f 36）\n");
        return 1;
    }

    // 背板校验：扇区 5 应原样保留，扇区 7 应是客户机写进来的 pattern
    for (std::size_t i = 0; i < 512; ++i) {
        if (std::to_integer<unsigned>(disk[5 * 512 + i]) != ((i * 7u + 5u) & 0xFFu)) {
            std::printf("virtio  失败：扇区 5 被改写（第 %zu 字节）\n", i);
            return 1;
        }
        if (std::to_integer<unsigned>(disk[7 * 512 + i]) != ((i * 11u + 7u) & 0xFFu)) {
            std::printf("virtio  失败：扇区 7 写入不一致（第 %zu 字节）\n", i);
            return 1;
        }
    }

    std::printf("virtio  OK（握手 / 建环 / 读 / 写 / flush / 中断交付，%llu 步 %.2f 秒）\n",
                static_cast<unsigned long long>(r.steps), r.sec);
    return 0;
}
