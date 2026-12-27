#pragma once

/// Zicntr 的三个底层计数：周期、时间、退休指令。cycle / instret 是只读视图，
/// mcycle / minstret 是机器级可写视图；32 位机器另有高半部 CSR。
/// 三者互不相干：周期数模拟周期（一步一格，失败时照走）、
/// 退休数只数执行完的指令、时间是平台时基的只读影子。
/// 时基默认由本组的宿主单调时钟给出，挂了 mtime 设备时改由调用方注入。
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

#include "cvm2/isa/isa.hpp"
#include "cvm2/cpu/reg/bank.hpp"
#include "cvm2/core/time.hpp"

namespace cvm2::detail::reg {

    namespace csr_addr {
        inline constexpr std::uint16_t cycle    = 0xC00;
        inline constexpr std::uint16_t time     = 0xC01;
        inline constexpr std::uint16_t instret  = 0xC02;
        inline constexpr std::uint16_t cycleh   = 0xC80;
        inline constexpr std::uint16_t timeh    = 0xC81;
        inline constexpr std::uint16_t instreth = 0xC82;
        /// 计数抑制：机器级 CSR，状态就在 counters 里
        inline constexpr std::uint16_t mcountinhibit = 0x320;
        /// Zicntr 的机器级可写视图，与 cycle / instret 共享底层计数
        inline constexpr std::uint16_t mcycle = 0xB00;
        inline constexpr std::uint16_t minstret = 0xB02;
        inline constexpr std::uint16_t mcycleh = 0xB80;
        inline constexpr std::uint16_t minstreth = 0xB82;
        /// 高性能计数器（Zihpm）：3 到 31 号，事件寄存器与计数器各一套，
        /// 32 位另有高半部视图。当前实现硬连为只读零。
        inline constexpr std::uint16_t mhpmcounter3  = 0xB03;
        inline constexpr std::uint16_t mhpmevent3    = 0x323;
    } // namespace csr_addr

    /// 计数抑制位。bit1 在规范的字段图里就是常数 0，不属于可写位
    namespace count_inhibit {
        inline constexpr std::uint32_t cy    = 1u << 0;
        inline constexpr std::uint32_t ir    = 1u << 2;
        inline constexpr std::uint32_t wmask = cy | ir;
    } // namespace count_inhibit

    /// HPM 状态的零大小标记。Zihpm 的最小合法实现将全部 counter/event
    /// 位硬连为零，因此不需要任何运行时存储；模板参数只控制 CSR 存在性。
    template <bool Enabled>
    struct hpm_state {};

    template <bool HasHpm>
    struct counters : hpm_state<HasHpm> {
        static constexpr bool has_hpm = HasHpm;

        std::uint64_t cycle   = 0;
        std::uint64_t instret = 0;
        std::uint32_t inhibit = 0; ///< 当前生效的 mcountinhibit 可写位
        std::uint32_t pending_inhibit = 0; ///< CSR 写入在当前指令退休后生效
        bool inhibit_pending = false;
        /// 复位时刻的宿主单调时间，时间计数从此刻的基值起算
        std::chrono::steady_clock::time_point epoch = std::chrono::steady_clock::now();
        /// 时间的基值，宿主可在复位后注入以对齐实时钟或固定回放
        std::uint64_t time_base   = 0;
        /// 冻结后时间恒为基值，供需要可重放的场合关掉真实时钟
        bool          time_frozen = false;

        /// 当前时间：基值加上复位以来按恒定频率走过的格数。
        /// 没有 mtime 设备时它是平台时基，也是 time CSR 的读值；
        /// 定时器中断按它判定。不受 mcountinhibit 影响
        std::uint64_t time_now() const noexcept {
            if (time_frozen)
                return time_base;
            return time_base + ::cvm2::detail::elapsed_ticks(epoch);
        }

        bool inhibited(unsigned idx) const noexcept {
            return (inhibit & (1u << idx)) != 0;
        }

        void set_inhibit(std::uint64_t v) noexcept {
            // HPM counters 硬连为零，没有可抑制的计数状态；其 inhibit 位 WARL 为零。
            inhibit = static_cast<std::uint32_t>(v) & count_inhibit::wmask;
            pending_inhibit = 0;
            inhibit_pending = false;
        }

        void defer_inhibit(std::uint64_t v) noexcept {
            pending_inhibit = static_cast<std::uint32_t>(v) & count_inhibit::wmask;
            inhibit_pending = true;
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
        counters<isa::has<isa::zihpm, Ext...>> ctr{};
    };

    /// 寄存器组是否带计数器槽——控制状态指令层据此把只读地址接进 CSR 空间
    template <class Regs, class = void>
    struct has_counters : std::false_type {};
    template <class Regs>
    struct has_counters<Regs, std::void_t<decltype(std::declval<Regs&>().ctr)>> : std::true_type {};

    /// Zihpm is compiled into the counter-group type so CSR dispatch can omit its helper
    /// entirely when the extension is disabled.
    template <class Regs, class = void>
    struct has_hpm_counters : std::false_type {};
    template <class Regs>
    struct has_hpm_counters<Regs, std::void_t<decltype(std::declval<Regs&>().ctr)>>
        : std::bool_constant<std::remove_cv_t<std::remove_reference_t<
              decltype(std::declval<Regs&>().ctr)>>::has_hpm> {};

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
            // The current instruction uses the inhibit state that was active
            // before it began. A write to mcountinhibit becomes visible only
            // after this retirement event has been accounted for.
            if (!r.ctr.inhibited(2))
                ++r.ctr.instret;
            if (r.ctr.inhibit_pending) {
                r.ctr.inhibit = r.ctr.pending_inhibit;
                r.ctr.inhibit_pending = false;
            }
        }
    }

    /// time / timeh 是平台时基的只读影子。时基由调用方给出：挂了 mtime 设备
    /// 就传设备读值，否则传计数器组那份，两个视图的格式在这里只有一套算法
    inline bool time_read(std::uint16_t addr, std::uint64_t now, bool rv32,
                          std::uint64_t& out) noexcept {
        switch (addr) {
        case csr_addr::time:
            out = now;
            return true;
        case csr_addr::timeh:
            if (!rv32) return false;
            out = now >> 32;
            return true;
        default: return false;
        }
    }

    /// 只读寄存器：64 位直接给全值；32 位由调用方截断低半部，高半部单独读
    template <bool HasHpm>
    inline bool counter_read(const counters<HasHpm>& c,
                             std::uint16_t   addr,
                             std::uint64_t&  out,
                             bool            rv32) noexcept {
        switch (addr) {
        case csr_addr::cycle: out = c.cycle; return true;
        case csr_addr::instret: out = c.instret; return true;
        case csr_addr::cycleh:
            if (!rv32) return false;
            out = c.cycle >> 32;
            return true;
        case csr_addr::instreth:
            if (!rv32) return false;
            out = c.instret >> 32;
            return true;
        case csr_addr::time:
        case csr_addr::timeh:
            return time_read(addr, c.time_now(), rv32, out);
        default: return false;
        }
    }

    /// PMU 溢出与调试触发器的兼容存根（Sscofpmf / Sdtrig 的 CSR 面只有
    /// 「存在」没有行为）：OpenSBI 冷启动会探测这些地址，qemu 对它们全是
    /// WARL 读零写忽略。真触发器在路线图上，存根只是引导兼容，不进 isa 串
    inline bool pmu_dbg_stub(std::uint16_t addr) noexcept {
        switch (addr) {
        case 0x321:            // PMU 事件块空洞（mhpmevent2 不在 Zihpm 编号内，
        case 0x322:            // 但内核经 SBI PMU 会按索引摸到这里）
        case 0x721:            // 上述两处的 RV32 高半部
        case 0x722:
        case 0xB01:            // 计数块空洞（mhpmcounter2 同上）
        case 0xB02:
        case 0x7A0:            // tselect
        case 0x7A1:            // tdata1
        case 0x7A2:            // tdata2
        case 0x7A3:            // tdata3
        case 0x7A8:            // mcontext
        case 0x7A9:            // scontext
        case 0xDA0:            // scountovf
        case 0xFB0:            // OpenSBI 探测的调试面地址
            return true;
        default:
            return false;
        }
    }

    /// Compatibility-only PMU/debug probe addresses are independent of Zihpm.
    inline bool pmu_dbg_csr_read(std::uint16_t addr, std::uint64_t& out) noexcept {
        if (!pmu_dbg_stub(addr))
            return false;
        out = 0;
        return true;
    }

    inline bool pmu_dbg_csr_write(std::uint16_t addr) noexcept {
        return pmu_dbg_stub(addr);
    }

    /// HPM CSR 地址在 Zihpm 关闭时不存在；开启时全部实现为只读零。
    /// RV32 的机器级高半部、用户级只读视图和事件选择器高半部同样硬连零。
    template <bool HasHpm>
    inline bool hpm_csr_read(const counters<HasHpm>&, std::uint16_t addr,
                             std::uint64_t& out, bool rv32) noexcept {
        if constexpr (HasHpm) {
            const bool machine_counter = addr >= 0xB03 && addr <= 0xB1F;
            const bool event_selector = addr >= 0x323 && addr <= 0x33F;
            const bool user_counter = addr >= 0xC03 && addr <= 0xC1F;
            const bool machine_counter_high = rv32 && addr >= 0xB83 && addr <= 0xB9F;
            const bool user_counter_high = rv32 && addr >= 0xC83 && addr <= 0xC9F;
            const bool event_selector_high = rv32 && addr >= 0x723 && addr <= 0x73F;
            if (machine_counter || event_selector || user_counter || machine_counter_high ||
                user_counter_high || event_selector_high) {
                out = 0;
                return true;
            }
        }
        return false;
    }

    template <bool HasHpm>
    inline bool hpm_csr_write(counters<HasHpm>&, std::uint16_t addr, std::uint64_t,
                              bool rv32) noexcept {
        if constexpr (HasHpm) {
            // M-mode event selectors and counters (including RV32 high halves) are
            // implemented as writable CSRs whose implemented bits are all read-only zero.
            if ((addr >= 0xB03 && addr <= 0xB1F) ||
                (addr >= 0x323 && addr <= 0x33F) ||
                (rv32 && addr >= 0xB83 && addr <= 0xB9F) ||
                (rv32 && addr >= 0x723 && addr <= 0x73F))
                return true;
        }
        return false;
    }

    /// Zicntr 机器级 CSR 直接读写底层 64 位计数。RV32 的高半部只在 RV32 存在。
    template <bool HasHpm>
    inline bool machine_counter_csr_read(const counters<HasHpm>& c, std::uint16_t addr,
                                         std::uint64_t& out, bool rv32) noexcept {
        switch (addr) {
        case csr_addr::mcycle: out = c.cycle; return true;
        case csr_addr::minstret: out = c.instret; return true;
        case csr_addr::mcycleh:
            if (!rv32) return false;
            out = c.cycle >> 32;
            return true;
        case csr_addr::minstreth:
            if (!rv32) return false;
            out = c.instret >> 32;
            return true;
        default: return false;
        }
    }

    template <bool HasHpm>
    inline bool machine_counter_csr_write(counters<HasHpm>& c, std::uint16_t addr,
                                          std::uint64_t value, bool rv32) noexcept {
        std::uint64_t* target = nullptr;
        bool high_half = false;
        switch (addr) {
        case csr_addr::mcycle: target = &c.cycle; break;
        case csr_addr::minstret: target = &c.instret; break;
        case csr_addr::mcycleh:
            if (!rv32) return false;
            target = &c.cycle; high_half = true; break;
        case csr_addr::minstreth:
            if (!rv32) return false;
            target = &c.instret; high_half = true; break;
        default: return false;
        }
        if (high_half)
            *target = (*target & 0xFFFF'FFFFull) | ((value & 0xFFFF'FFFFull) << 32);
        else if (rv32)
            *target = (*target & 0xFFFF'FFFF'0000'0000ull) | (value & 0xFFFF'FFFFull);
        else
            *target = value;

        // tick_instret runs after the CSR handler. Make this write's visible value
        // the post-retirement count, including the IR-inhibited case.
        if (addr == csr_addr::minstret || addr == csr_addr::minstreth) {
            if (!c.inhibited(2))
                --*target;
        }
        return true;
    }

    /// mcountinhibit 归计数器组：没有计数器的配置里连这个地址都不存在
    template <bool HasHpm>
    inline bool counter_csr_read(const counters<HasHpm>& c, std::uint16_t addr,
                                 std::uint64_t& out) noexcept {
        if (addr != csr_addr::mcountinhibit)
            return false;
        out = c.inhibit;
        return true;
    }

    template <bool HasHpm>
    inline bool counter_csr_write(counters<HasHpm>& c, std::uint16_t addr, std::uint64_t v) noexcept {
        if (addr != csr_addr::mcountinhibit)
            return false;
        c.defer_inhibit(v);
        return true;
    }

} // namespace cvm2::detail::reg
