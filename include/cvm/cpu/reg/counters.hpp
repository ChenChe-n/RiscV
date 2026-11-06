#pragma once

/// 三个 64 位只读计数器：周期、时间、退休指令；32 位机器另有高半部视图。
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

#include "cvm/cpu/isa.hpp"
#include "cvm/cpu/reg/bank.hpp"
#include "cvm/time.hpp"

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
        /// 高性能计数器（Zihpm）：3 到 31 号，事件寄存器与计数器各一套，
        /// 32 位另有高半部视图。存根实现：事件与计数值可写可读，
        /// 但没有自动计数——固件探测存在性够了，性能分析另说
        inline constexpr std::uint16_t mhpmcounter3  = 0xB03;
        inline constexpr std::uint16_t mhpmevent3    = 0x323;
    } // namespace csr_addr

    /// 计数抑制位。bit1 在规范的字段图里就是常数 0，不属于可写位
    namespace count_inhibit {
        inline constexpr std::uint32_t cy    = 1u << 0;
        inline constexpr std::uint32_t ir    = 1u << 2;
        inline constexpr std::uint32_t wmask = cy | ir;
    } // namespace count_inhibit

    /// Zihpm 的存根槽位数：3..31 号共 29 个
    inline constexpr unsigned hpm_slots = 29;

    struct counters {
        std::uint64_t cycle   = 0;
        std::uint64_t instret = 0;
        std::uint32_t inhibit = 0; ///< mcountinhibit 的可写位
        /// Zihpm 启用时为 29，否则 0——为 0 时 HPM 地址一律不存在
        unsigned      hpm_count = 0;
        std::uint64_t hpmcnt[hpm_slots]   = {};
        std::uint64_t hpmevent[hpm_slots] = {};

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
            return time_base + ::cvm::detail::elapsed_ticks(epoch);
        }

        bool inhibited(unsigned idx) const noexcept {
            return (inhibit & (1u << idx)) != 0;
        }

        void set_inhibit(std::uint64_t v) noexcept {
            // HPM 在场时 3 号以上的抑制位随 Zihpm 存在；bit1 恒零不变
            std::uint32_t wmask = count_inhibit::wmask;
            for (unsigned i = 0; i < hpm_count; ++i)
                wmask |= 1u << (3 + i);
            inhibit = static_cast<std::uint32_t>(v) & wmask;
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
        counters              ctr{.hpm_count = isa::has<isa::zihpm, Ext...> ? hpm_slots : 0u};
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
    inline bool counter_read(const counters& c,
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

    /// HPM 地址 → 槽位；不是 HPM 地址返回 -1。三段：事件、计数、32 位高半部
    inline int hpm_index(std::uint16_t addr) noexcept {
        if (addr >= csr_addr::mhpmcounter3 && addr < csr_addr::mhpmcounter3 + hpm_slots)
            return static_cast<int>(addr - csr_addr::mhpmcounter3);
        if (addr >= csr_addr::mhpmevent3 && addr < csr_addr::mhpmevent3 + hpm_slots)
            return static_cast<int>(addr - csr_addr::mhpmevent3);
        return -1;
    }

    /// HPM 存根读写：值可存可取，但不自动计数。hpm_count 为零时
    /// 一律不存在——「未启用即不存在」对 CSR 地址同样成立
    inline bool hpm_csr_read(const counters& c, std::uint16_t addr,
                             std::uint64_t& out, bool rv32) noexcept {
        if (c.hpm_count == 0)
            return false;
        if (int i = hpm_index(addr); i >= 0) {
            out = addr >= csr_addr::mhpmcounter3 ? c.hpmcnt[i] : c.hpmevent[i];
            return true;
        }
        if (rv32) {
            const std::uint16_t a = addr;
            if (a >= 0xC03 && a < 0xC03 + hpm_slots) {
                out = c.hpmcnt[a - 0xC03] >> 32;
                return true;
            }
            if (a >= 0x723 && a < 0x723 + hpm_slots) {
                out = c.hpmevent[a - 0x723] >> 32;
                return true;
            }
        }
        if (pmu_dbg_stub(addr)) {
            out = 0;
            return true;
        }
        return false;
    }

    inline bool hpm_csr_write(counters& c, std::uint16_t addr, std::uint64_t v) noexcept {
        if (c.hpm_count == 0)
            return false;
        if (int i = hpm_index(addr); i >= 0) {
            if (addr >= csr_addr::mhpmcounter3)
                c.hpmcnt[i] = v;
            else
                c.hpmevent[i] = v;
            return true;
        }
        if (addr >= 0xC03 && addr < 0xC03 + hpm_slots) {
            std::uint64_t cur = c.hpmcnt[addr - 0xC03];
            c.hpmcnt[addr - 0xC03] = (cur & 0xFFFFFFFFull) | (v << 32);
            return true;
        }
        if (addr >= 0x723 && addr < 0x723 + hpm_slots) {
            std::uint64_t cur = c.hpmevent[addr - 0x723];
            c.hpmevent[addr - 0x723] = (cur & 0xFFFFFFFFull) | (v << 32);
            return true;
        }
        return pmu_dbg_stub(addr); // 写忽略：存根只有「在场」没有行为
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
