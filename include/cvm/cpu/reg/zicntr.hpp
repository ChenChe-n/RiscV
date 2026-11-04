#pragma once

/// Zicntr：CYCLE / TIME / INSTRET 三个 64 位只读计数器，RV32 另有 *h 读高半部。
/// 三者互不相干：CYCLE 数模拟周期（一次 step 一个，陷入与故障时钟也不停）、
/// INSTRET 只数成功退休的指令、TIME 按宿主单调时间以固定频率递增。
/// 时钟源是宿主只读的 steady_clock，纪元与基值仍是 per-hart 状态，无可变全局。

#include <chrono>
#include <cstdint>
#include <type_traits>
#include <utility>

#include "cvm/cpu/isa.hpp"
#include "cvm/cpu/reg/core.hpp"

namespace cvm::detail::reg {

    namespace csr_addr {
        inline constexpr std::uint16_t cycle    = 0xC00;
        inline constexpr std::uint16_t time     = 0xC01;
        inline constexpr std::uint16_t instret  = 0xC02;
        inline constexpr std::uint16_t cycleh   = 0xC80;
        inline constexpr std::uint16_t timeh    = 0xC81;
        inline constexpr std::uint16_t instreth = 0xC82;
    } // namespace csr_addr

    /// TIME 的标称频率：1 MHz（1 us 一个 tick），64 位可覆盖约 58 万年
    inline constexpr std::uint64_t time_freq_hz     = 1'000'000;
    inline constexpr std::uint64_t ns_per_time_tick = 1'000'000'000ull / time_freq_hz;
    static_assert(ns_per_time_tick * time_freq_hz == 1'000'000'000ull,
                  "TIME 频率须整除 1 GHz，才能用整数换算");

    struct counters {
        std::uint64_t cycle   = 0;
        std::uint64_t instret = 0;

        /// 复位时刻的宿主单调时间；TIME 从此刻的 time_base 起算
        std::chrono::steady_clock::time_point epoch = std::chrono::steady_clock::now();
        /// TIME 的 64 位基值，宿主可在复位后注入以对齐 RTC 或固定回放
        std::uint64_t time_base   = 0;
        /// 冻结后 TIME 恒为 time_base，供差分测试关掉真实时钟
        bool          time_frozen = false;

        /// 当前 TIME：基值 + 复位以来按恒定频率走过的 tick 数
        std::uint64_t time_now() const noexcept {
            if (time_frozen)
                return time_base;
            const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now() - epoch)
                                .count();
            if (ns <= 0)
                return time_base;
            return time_base + static_cast<std::uint64_t>(ns) / ns_per_time_tick;
        }

        /// 宿主为访存等待、陷入惩罚等额外注入周期；不影响 INSTRET
        void advance_cycles(std::uint64_t n) noexcept {
            cycle += n;
        }
    };

    template <>
    struct reg_groups_of<isa::zicntr> {
        static constexpr bool present = true;
        counters              ctr;
    };

    /// 寄存器组是否带计数器槽——CSR 指令层用它把只读地址接进 CSR 空间
    template <class Regs, class = void>
    struct has_counters : std::false_type {};
    template <class Regs>
    struct has_counters<Regs, std::void_t<decltype(std::declval<Regs&>().ctr)>> : std::true_type {};

    /// 一个模拟周期推进一次 CYCLE；须在取指与分派之前，故障/陷入穿透时同样成立
    template <class Regs>
    constexpr void tick_cycle(Regs& r) noexcept {
        if constexpr (has_counters<Regs>::value)
            ++r.ctr.cycle;
    }

    /// 只有执行到底（未抛异常）的指令才退休；异常穿透时调用方走不到这里
    template <class Regs>
    constexpr void tick_instret(Regs& r) noexcept {
        if constexpr (has_counters<Regs>::value)
            ++r.ctr.instret;
    }

    /// 只读 CSR：RV64 直接给 64 位；RV32 低半部由调用方按 XLEN 截断，*h 给高 32 位
    inline bool counter_read(const counters& c,
                             std::uint16_t   addr,
                             std::uint64_t&  out,
                             bool            rv32) noexcept {
        switch (addr) {
        case csr_addr::cycle: out = c.cycle; return true;
        case csr_addr::time: out = c.time_now(); return true;
        case csr_addr::instret: out = c.instret; return true;
        case csr_addr::cycleh:
            if (!rv32) return false;
            out = c.cycle >> 32;
            return true;
        case csr_addr::timeh:
            if (!rv32) return false;
            out = c.time_now() >> 32;
            return true;
        case csr_addr::instreth:
            if (!rv32) return false;
            out = c.instret >> 32;
            return true;
        default: return false;
        }
    }

} // namespace cvm::detail::reg
