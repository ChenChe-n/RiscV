#pragma once

/// Zicntr：cycle / time / instret 三个只读计数器，RV32 另有 *h 高半部分。
/// 没有 mtime 设备，time 按 cycle 八分频得到虚拟时间，保证结果可重放；
/// 单发射顺序执行下 instret 与 cycle 同速，两者分开存便于以后接入中断。
/// 计数器由 vm::step 推进：异常穿透的指令不计入已提交数。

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

    struct counters {
        std::uint64_t cycle   = 0;
        std::uint64_t instret = 0;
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

    /// 每条已提交指令推进一次；未启用 Zicntr 时整个函数被 constexpr 消掉
    template <class Regs>
    constexpr void tick_counters(Regs& r) noexcept {
        if constexpr (has_counters<Regs>::value) {
            ++r.ctr.cycle;
            ++r.ctr.instret;
        }
    }

    inline constexpr std::uint64_t time_div = 8;

    /// 只读 CSR；rv32=false 时不认 *h（RV64 上这些地址保留）
    constexpr bool counter_read(const counters& c,
                                std::uint16_t   addr,
                                std::uint64_t&  out,
                                bool            rv32) noexcept {
        switch (addr) {
        case csr_addr::cycle: out = c.cycle; return true;
        case csr_addr::time: out = c.cycle / time_div; return true;
        case csr_addr::instret: out = c.instret; return true;
        case csr_addr::cycleh:
            if (!rv32) return false;
            out = c.cycle >> 32;
            return true;
        case csr_addr::timeh:
            if (!rv32) return false;
            out = (c.cycle / time_div) >> 32;
            return true;
        case csr_addr::instreth:
            if (!rv32) return false;
            out = c.instret >> 32;
            return true;
        default: return false;
        }
    }

} // namespace cvm::detail::reg
