// virtio-blk 设备验收：裸机驱动（gcc -O2）在真实指令里走完协议全程。
//
// 配置是三级特权全开（设备中断要经特权交付落进 M 向量），驱动本身跑在机器模式。
// 宿主在背板预置数据、校验写回，客户机经设备窗口做控制面，数据面全走 DMA。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include -I tests tests/integration/guest/virtio.cpp

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>

#include "cvm2/cvm2.hpp"
#include "support/guest.hpp"

#include "framework/framework.hpp"

namespace {

    using cvm2test::check;

    namespace isa = cvm2::isa;

    constexpr std::uint64_t kBase     = 0x8000'0000;
    constexpr std::uint64_t kMemSize  = 1ull << 26;   // 64 MiB：结果字在 0x8200'0000，上界必须盖过它
    constexpr std::uint64_t kMemLimit = kBase + kMemSize;
    constexpr std::uint64_t kResult   = 0x8200'0000;
    constexpr std::uint32_t kOk       = 0xC0DE'600D;
    constexpr std::uint64_t kSectors  = 16;
    constexpr std::uint64_t kMaxSteps = 200'000'000;

} // namespace

CVMT_CASE(virtio_flow) {
    cvm2test::require_tool("riscv64-unknown-elf-gcc");
    const std::string out = std::string(CVM_TEST_OUTPUT_DIR) + "/guest/virtio";

    const guest::target t{"rv64imac_zicsr", "lp64", "tests/guest/virtio/blk.c",
                          "tests/guest/primebench/prime.ld", "blk.elf"};
    guest::build(t, out);

    using vm_t = cvm2::test_vm<isa::rv64i, isa::m, isa::a, isa::c, isa::zicsr, isa::zicntr,
                         isa::mode_s, isa::mode_u, isa::mode_m, isa::vio_virtio_blk>;
    vm_t m{kMemLimit};

    // 装载与背板：关联宿主文件（每次跑清空重来），扇区 5 的读参考预进背板，
    // 扇区 7 留给客户机写。文件背板下宿主直接改背板不同步文件，
    // 所以扇区 5 只用于客户机读，持久化校验只看客户机写出的扇区 7
    // 装载：库侧接口一次完成拷段与指入口；返回镜像只为拿停表点
    cvm2::load::loaded res = cvm2::load::load_vm(cvm2::raw_vm(m), out + "/blk.elf");
    if (res.err.state != cvm2::load::load_fault::kind::none)
        throw std::runtime_error("装载失败：blk.elf");
    const cvm2::load::image& img = res.img;
    const std::string img_path = out + "/disk.img";
    std::remove(img_path.c_str());
    auto& blk = m.io().get<isa::vio_virtio_blk>();
    if (!blk.attach_file(img_path))
        throw std::runtime_error("打不开盘文件 " + img_path);
    blk.set_sectors(kSectors);
    auto& disk = blk.disk();
    for (std::size_t i = 0; i < 512; ++i)
        disk[5 * 512 + i] = static_cast<std::byte>((i * 7u + 5u) & 0xFFu);

    const guest::run_result r = guest::run_until_stop(m, img.stop, 0, kMaxSteps);
    if (!r.err.empty()) {
        std::printf("virtio  失败：%s（步数 %llu）\n", r.err.c_str(),
                    static_cast<unsigned long long>(r.steps));
        throw cvm2test::check_failed{"见上一行输出"};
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
        throw cvm2test::check_failed{"见上一行输出"};
    }

    // 背板校验：扇区 5 应原样保留，扇区 7 应是客户机写进来的 pattern
    for (std::size_t i = 0; i < 512; ++i) {
        if (std::to_integer<unsigned>(disk[5 * 512 + i]) != ((i * 7u + 5u) & 0xFFu)) {
            std::printf("virtio  失败：扇区 5 被改写（第 %zu 字节）\n", i);
            throw cvm2test::check_failed{"见上一行输出"};
        }
        if (std::to_integer<unsigned>(disk[7 * 512 + i]) != ((i * 11u + 7u) & 0xFFu)) {
            std::printf("virtio  失败：扇区 7 写入不一致（第 %zu 字节）\n", i);
            throw cvm2test::check_failed{"见上一行输出"};
        }
    }

    // 持久化校验：绕开背板，直接从宿主文件读客户机写出的扇区。
    // 穿写只覆盖扇区 7 那一段，文件前段按稀疏零读回
    std::ifstream persisted(img_path, std::ios::binary);
    if (!persisted)
        throw std::runtime_error("盘文件不见了 " + img_path);
    persisted.seekg(static_cast<std::streamoff>(7 * 512));
    std::array<std::byte, 512> from_file{};
    persisted.read(reinterpret_cast<char*>(from_file.data()), 512);
    if (persisted.gcount() != 512)
        throw std::runtime_error("盘文件长度不足，穿写没有落盘");
    for (std::size_t i = 0; i < 512; ++i)
        if (std::to_integer<unsigned>(from_file[i]) != ((i * 11u + 7u) & 0xFFu)) {
            std::printf("virtio  失败：宿主文件里的扇区 7 不一致（第 %zu 字节）\n", i);
            throw cvm2test::check_failed{"见上一行输出"};
        }

    // 纯内存背板也必须支持客户机写入；它没有关联文件可穿写。
    vm_t memory_vm{kMemLimit};
    const auto memory_img = cvm2::load::load_vm(cvm2::raw_vm(memory_vm), out + "/blk.elf");
    check(memory_img.err.state == cvm2::load::load_fault::kind::none,
          "纯内存背板 guest 应装载成功");
    auto& memory_blk = memory_vm.io().get<isa::vio_virtio_blk>();
    memory_blk.set_sectors(kSectors);
    auto& memory_disk = memory_blk.disk();
    for (std::size_t i = 0; i < 512; ++i)
        memory_disk[5 * 512 + i] = static_cast<std::byte>((i * 7u + 5u) & 0xFFu);
    const guest::run_result memory_run =
        guest::run_until_stop(memory_vm, memory_img.img.stop, 0, kMaxSteps);
    check(memory_run.err.empty(), "纯内存背板 virtio guest 应成功完成");
    for (std::size_t i = 0; i < 512; ++i)
        if (std::to_integer<unsigned>(memory_disk[7 * 512 + i]) != ((i * 11u + 7u) & 0xFFu)) {
            std::printf("virtio 失败：纯内存背板扇区 7 写入不一致（第 %zu 字节）\n", i);
            throw cvm2test::check_failed{"见上一行输出"};
        }

    std::printf("virtio  OK（握手 / 建环 / 读 / 写 / flush 落盘 / 中断交付，文件背板已校验，%llu 步 %.2f 秒）\n",
                static_cast<unsigned long long>(r.steps), r.sec);
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
