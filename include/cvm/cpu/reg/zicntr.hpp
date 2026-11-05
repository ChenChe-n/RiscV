#pragma once

/// 三个 64 位只读计数器：周期、时间、退休指令；32 位机器另有高半部视图。
/// 三者互不相干：周期数模拟周期（一步一格，失败时照走）、
/// 退休数只数执行完的指令、时间按宿主单调时钟以固定频率递增。
/// 时钟源只读，纪元与基值都在机器状态里，库内没有可变的全局。
///
/// mcountinhibit 也归这一组：它抑制的是计数器本身，没有计数器的配置里
/// 连这个寄存器都不该出现。只实现 CY 与 IR 两位，高性能计数器未实现，
/// 其余位按 WARL 硬连零。bit1 必须硬连零：time CSR 只是平台 mtime 的
/// 只读影子，而 mtime 可能跨核共享，单个 hart 无权抑制它——规范原文说
/// 「Because the time counter can be shared between multiple cores, it
/// cannot be inhibited with the mcountinhibit mechanism」。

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
        /// 计数抑制：机器级 CSR，状态就在 counters 里
        inline constexpr std::uint16_t mcountinhibit = 0x320;
    } // namespace csr_addr

    /// 计数抑制位。bit1 在规范的字段图里就是常数 0，不属于可写位
    namespace count_inhibit {
        inline constexpr std::uint32_t cy    = 1u << 0;
        inline constexpr std::uint32_t ir    = 1u << 2;
        inline constexpr std::uint32_t wmask = cy | ir;
    } // namespace count_inhibit

    /// 时间的标称频率：1 MHz，64 位可以覆盖几十万年
    inline constexpr std::uint64_t time_freq_hz     = 1'000'000;
    inline constexpr std::uint64_t ns_per_time_tick = 1'000'000'000ull / time_freq_hz;
    static_assert(ns_per_time_tick * time_freq_hz == 1'000'000'000ull,
                  "TIME 频率须整除 1 GHz，才能用整数换算");

    struct counters {
        std::uint64_t cycle   = 0;
        std::uint64_t instret = 0;
        std::uint32_t inhibit = 0; ///< mcountinhibit 的可写位

        /// 复位时刻的宿主单调时间，时间计数从此刻的基值起算
        std::chrono::steady_clock::time_point epoch = std::chrono::steady_clock::now();
        /// 时间的基值，宿主可在复位后注入以对齐实时钟或固定回放
        std::uint64_t time_base   = 0;
        /// 冻结后时间恒为基值，供需要可重放的场合关掉真实时钟
        bool          time_frozen = false;

        /// 当前时间：基值加上复位以来按恒定频率走过的格数。
        /// 这是平台的 mtime，也是 time CSR 的读值；定时器中断按它判定，
        /// 两者都不受 mcountinhibit 影响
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

        bool inhibited(unsigned idx) const noexcept {
            return (inhibit & (1u << idx)) != 0;
        }

        void set_inhibit(std::uint64_t v) noexcept {
            inhibit = static_cast<std::uint32_t>(v) & count_inhibit::wmask;
        }

        /// 宿主为访存等待、陷入惩罚等注入额外周期；不影响退休计数
        void advance_cycles(std::uint64_t n) noexcept {
            if (!inhibited(0))
                cycle += n;
        }
    };

    template <class... Ext>
    struct reg_groups_of<isa::zicntr, Ext...> {
        static constexpr bool present = true;
        counters              ctr;
    };

    /// 寄存器组是否带计数器槽——控制状态指令层据此把只读地址接进 CSR 空间
    template <class Regs, class = void>
    struct has_counters : std::false_type {};
    template <class Regs>
    struct has_counters<Regs, std::void_t<decltype(std::declval<Regs&>().ctr)>> : std::true_type {};

    /// 一个模拟周期推进一次周期计数；须在取指与分派之前，失败返回时同样成立
    template <class Regs>
    constexpr void tick_cycle(Regs& r) noexcept {
        if constexpr (has_counters<Regs>::value) {
            if (!r.ctr.inhibited(0))
                ++r.ctr.cycle;
        }
    }

    /// 只有执行到底（没有返回失败）的指令才退休；失败时调用方走不到这里
    template <class Regs>
    constexpr void tick_instret(Regs& r) noexcept {
        if constexpr (has_counters<Regs>::value) {
            if (!r.ctr.inhibited(2))
                ++r.ctr.instret;
        }
    }

    /// 只读寄存器：64 位直接给全值；32 位由调用方截断低半部，高半部单独读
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

    /// mcountinhibit 归计数器组：没有计数器的配置里连这个地址都不存在
    inline bool counter_csr_read(const counters& c, std::uint16_t addr,
                                 std::uint64_t& out) noexcept {
        if (addr != csr_addr::mcountinhibit)
            return false;
        out = c.inhibit;
        return true;
    }

    inline bool counter_csr_write(counters& c, std::uint16_t addr, std::uint64_t v) noexcept {
        if (addr != csr_addr::mcountinhibit)
            return false;
        c.set_inhibit(v);
        return true;
    }

} // namespace cvm::detail::reg
