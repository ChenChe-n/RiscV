#pragma once

/// 宿主侧的运行与观测工具：单步循环、停点、内存比对。
///
/// 库本身只给单步；这一层把「跑到哪停、怎么算跑飞、怎么比对结果」这些
/// 每个宿主都要重写的样板收拢成一份。等待策略仍归宿主：机器停在 WFI 上
/// 时工具直接返回，睡多久、要不要让出 CPU 由调用方决定。
/// 所有函数都不过翻译不过保护地看物理内存——与差分比对的对象一致。

#include <cstdint>
#include <utility>

#include "cvm2/machine/machine.hpp"

namespace cvm2::debug {

    /// 一次受控运行怎么停的
    enum class stop {
        reached,  ///< 到达停点
        budget,   ///< 超出步数上限
        trap,     ///< 指令失败，陷入交还宿主
        wait,     ///< 停在 WFI 上等中断
        visitor,  ///< 访问者主动叫停
    };

    struct report {
        std::uint64_t steps = 0;
        stop          how   = stop::budget;
        trap_ptr      err;  ///< how == trap 时有效，寄存器组停在出错指令上
    };

    /// 逐条单步。visit 在每条指令执行前收到当前 pc，返回 false 即停。
    /// WFI 等待态不计步也不取指，见到即返回 wait。
    template <class VM, class Visit>
    report for_each_step(VM& m, Visit&& visit, std::uint64_t max_steps) {
        report r;
        while (r.steps < max_steps) {
            if constexpr (requires { m.waiting(); }) {
                if (m.waiting()) {
                    r.how = stop::wait;
                    return r;
                }
            }
            if (!visit(m.pc())) {
                r.how = stop::visitor;
                return r;
            }
            if (auto t = m.step()) {
                r.how = stop::trap;
                r.err = std::move(t);
                return r;
            }
            // JIT machines may retire several instructions in one block entry.
            // Charge the budget for all of them; plain interpreters report no
            // total and are charged exactly one step here like before.
            if constexpr (requires { m.last_total_steps(); }) {
                const auto n = m.last_total_steps();
                r.steps += n != 0 ? n : 1;
            } else {
                ++r.steps;
            }
        }
        return r;
    }

    /// 单步跑到 pc 停点。停点是「下一条就退休的指令」——比如裸机测试末尾
    /// 的死循环标签，pc 落上去即视为跑完，那条自跳不执行。
    template <class VM>
    report run_until(VM& m, std::uint64_t stop_pc, std::uint64_t max_steps) {
        if constexpr (requires { m.set_jit_stop_pc(stop_pc); })
            m.set_jit_stop_pc(stop_pc);
        auto r = for_each_step(m, [&](std::uint64_t pc) { return pc != stop_pc; }, max_steps);
        if constexpr (requires { m.set_jit_stop_pc(std::uint64_t{0}); })
            m.set_jit_stop_pc(~std::uint64_t{0});
        if (r.how == stop::visitor)
            r.how = stop::reached;
        return r;
    }

    /// 物理内存与期望字节逐段比对，返回首个差异的偏移；全部一致返回 len。
    /// 宿主读失败视作该处不一致——读不到的地址本来就不该出现在期望里
    template <class VM>
    std::uint64_t first_mismatch(const VM& m, std::uint64_t addr, const void* expect,
                                 std::uint64_t len) {
        constexpr std::uint64_t kChunk = 256;
        const auto*             want   = static_cast<const std::byte*>(expect);
        for (std::uint64_t i = 0; i < len; i += kChunk) {
            const std::uint64_t n = len - i < kChunk ? len - i : kChunk;
            std::byte           buf[kChunk];
            if (m.mem().read(addr + i, buf, n))
                return i;
            for (std::uint64_t k = 0; k < n; ++k)
                if (buf[k] != want[i + k])
                    return i + k;
        }
        return len;
    }

} // namespace cvm2::debug
