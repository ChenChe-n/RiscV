#pragma once

/// 裸机客户机（gcc -O2，freestanding）的编译与运行骨架。
/// 模板配置决定目标与实现：target 是编译目标（架构、ABI、源与脚本），
/// run_until_stop 是运行实现（单步到 _stop，跑飞有双重保护）。
/// 宿主测试各自给出机器配置与预置，装载与循环不再各写一遍。

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace tools {

    /// 客户机目标：一份编译命令的全部参数
    struct target {
        std::string march;     ///< 架构串，如 rv64imac_zicsr
        std::string abi;       ///< ABI，如 lp64
        std::string source;    ///< 客户机源文件
        std::string ldscript;  ///< 链接脚本
        std::string name;      ///< 产物名，落在输出目录里
    };

    /// 编译裸机程序。关闭小数据段：freestanding 下没人初始化 gp，
    /// 关掉它编译器就不会生成 gp 相对寻址
    inline void build(const target& t, const std::string& out_dir) {
        std::filesystem::create_directories(out_dir);
        const std::string cmd = std::string("riscv64-unknown-elf-gcc -O2 -march=") + t.march +
                                " -mabi=" + t.abi +
                                " -mcmodel=medany -msmall-data-limit=0 -ffreestanding -nostdlib "
                                "-nostartfiles -static -Wl,-T," +
                                t.ldscript + " " + t.source + " -o " + out_dir + "/" + t.name;
        if (std::system(cmd.c_str()) != 0)
            throw std::runtime_error("编译失败：" + cmd);
    }

    struct run_result {
        std::uint64_t steps = 0;
        double        sec   = 0;
        std::string   err;
    };

    /// 单步循环到 _stop 停表。死循环落点与步数上限是跑飞的两重保护；
    /// step() 返回非空表示陷入交还宿主——对无特权交付的配置这意味着跑飞
    template <class VM>
    run_result run_until_stop(VM& m, std::uint64_t stop, std::uint64_t trap_loop,
                              std::uint64_t max_steps) {
        run_result o{};
        const auto t0 = std::chrono::steady_clock::now();
        while (m.pc() != stop) {
            if (trap_loop != 0 && m.pc() == trap_loop) {
                o.err = "落进陷阱死循环";
                break;
            }
            if (m.step()) {
                o.err = "指令失败，陷入交还宿主";
                break;
            }
            if (++o.steps > max_steps) {
                o.err = "超出步数上限";
                break;
            }
        }
        const auto t1 = std::chrono::steady_clock::now();
        o.sec = std::chrono::duration<double>(t1 - t0).count();
        return o;
    }

} // namespace tools
