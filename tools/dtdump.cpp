// 设备树导出：用与 console 相同的机器形态生成 cvm 的 DTB，
// 落到文件供 dtc 反编译与 qemu 版本差分。不引导，生成即退出。
//
// 用法：dtdump <输出文件> [磁盘镜像]

#include <cstdio>

#include <filesystem>
#include <string>

#include "cvm2/cvm2.hpp"
#include "cvm2/machine/dtb.hpp"

namespace isa = cvm2::isa;

int main(int argc, char** argv) {
    const char* out  = argc > 1 ? argv[1] : "out/test-output/dtdump/cvm.dtb";
    const char* disk = argc > 2 ? argv[2] : ".disks/test-disk.raw";

    using vm_t = cvm2::vm<isa::rv64i, isa::m, isa::a, isa::c, isa::zicsr, isa::zicntr,
                         isa::f, isa::d, isa::zihpm, isa::smstateen, isa::zifencei,
                         isa::sv39, isa::mode_s, isa::mode_u, isa::vio_uart,
                         isa::vio_plic, isa::vio_msip, isa::vio_mtime,
                         isa::vio_mtimecmp, isa::vio_goldfish_rtc,
                         isa::vio_virtio_blk, isa::vio_virtio_rng>;
    static_assert(vm_t::windowed);

    vm_t m{0xC000'0000ull};
    auto& blk = m.io().get<isa::vio_virtio_blk>();
    if (std::filesystem::exists(disk))
        blk.attach_file(disk);

    auto blob = cvm2::dt::generate(m);
    const std::filesystem::path output_path{out};
    if (!output_path.parent_path().empty())
        std::filesystem::create_directories(output_path.parent_path());
    std::FILE* f = std::fopen(out, "wb");
    if (f == nullptr) {
        std::fprintf(stderr, "打不开输出文件：%s\n", out);
        return 1;
    }
    std::fwrite(blob.data(), 1, blob.size(), f);
    std::fclose(f);
    std::printf("设备树 %zu 字节 -> %s\n", blob.size(), out);
    return 0;
}
