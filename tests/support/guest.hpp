#pragma once

/// 客户机测试骨架（库之外）：编译裸机程序、单步到停表点。
/// 装载不在这里——那是库侧的自动化接口 cvm2::tools::load_vm。
/// target 决定编译目标，run_until_stop 决定运行实现。

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>

namespace guest {

    /// 客户机目标：一份编译命令的全部参数
    struct target {
        std::string march;     ///< 架构串，如 rv64imac_zicsr
        std::string abi;       ///< ABI，如 lp64
        std::string source;    ///< 客户机源文件
        std::string ldscript;  ///< 链接脚本
        std::string name;      ///< 产物名，落在输出目录里
        std::string extra = {};///< 其余源文件（空格分隔），加在 source 之后，可空
        std::string defines = {}; ///< 额外 -D 宏定义（空格分隔），可空
    };

    /// 编译裸机程序。关闭小数据段：freestanding 下没人初始化 gp
    inline void build(const target& t, const std::string& out_dir) {
        std::filesystem::create_directories(out_dir);
        const std::string cmd = std::string("riscv64-unknown-elf-gcc -O2 ") + t.defines + " -march=" + t.march +
                                " -mabi=" + t.abi +
                                " -mcmodel=medany -msmall-data-limit=0 -ffreestanding -nostdlib "
                                "-nostartfiles -static -Wl,-T," +
                                t.ldscript + " " + t.source +
                                (t.extra.empty() ? "" : " " + t.extra) +
                                " -o " + out_dir + "/" + t.name;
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
            // 停在 WFI 上时让出 CPU：时间计数走真实时钟，睡过去定时器照样到点。
            // 等待策略属于宿主，这里只是一份够用的默认值
            if constexpr (requires { m.waiting(); }) {
                if (m.waiting())
                    std::this_thread::sleep_for(std::chrono::microseconds(100));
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

} // namespace guest
