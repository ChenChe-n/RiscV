#pragma once

/// 外部中断控制器 PLIC（RISC-V PLIC 规范的设备形态）。
///
/// 设备中断线不再直连机器外部中断位：每次退休由机器把各设备的线按源号
/// 登记进来，控制器在两个 context——0 号机器级、1 号监督级——里各自
/// 用使能、优先级与阈值仲裁，谁有资格谁拉起对应级的外部中断位。
/// 认领语义照规范：claim 清掉源号的挂起位，线还高着的话下一拍重新置起，
/// 软件必须处理完事件源或屏蔽源号才能安静下来；complete 收下即可，
/// 电平模型里重挂起本来就是逐拍重算的。
///
/// 源号 0 保留，优先级 0 表示永不中断。寄存器只收 32 位访问，
/// 其余宽度一律报访存失败。

#include <cstdint>

#include "cvm/trap.hpp"

namespace cvm {

    class plic {
    public:
        // ---- 平台参数：窗口位置与宽度（照规范的完整映射留足）----
        static constexpr std::uint64_t base_addr   = 0x0C00'0000;
        static constexpr std::uint64_t window_size = 0x40'0000;

        /// 源号数；位图正好一个 32 位字。设备各自声明自己的源号
        static constexpr unsigned sources  = 32;
        /// context 数：单 hart 的机器级与监督级各一个
        static constexpr unsigned contexts = 2;

        // ---- 寄存器区基址（相对窗口）----
        static constexpr std::uint32_t reg_priority = 0x0000'0000; ///< 每源 4 字节
        static constexpr std::uint32_t reg_pending  = 0x0000'1000; ///< 只读
        static constexpr std::uint32_t reg_enable   = 0x0000'2000; ///< 每 context 0x80
        static constexpr std::uint32_t reg_context  = 0x0020'0000; ///< 每 context 0x1000

        /// context 的两个视图：机器级在前，监督级在后
        static constexpr unsigned ctx_machine    = 0;
        static constexpr unsigned ctx_supervisor = 1;

        void set_line(unsigned src, bool level) noexcept {
            if (src == 0 || src >= sources)
                return;
            const std::uint32_t bit = 1u << src;
            if (level)
                pending_ |= bit;
            else
                pending_ &= ~bit;
        }

        /// 两个 context 的输出：有资格的中断就拉起对应级的外部中断位
        bool m_irq() const noexcept {
            return best(ctx_machine) != 0;
        }
        bool s_irq() const noexcept {
            return best(ctx_supervisor) != 0;
        }

        // ---- 窗口访问（存储层转发；off 相对窗口基址）----
        // claim 是读动作：读它就有副作用，因此 load 不带 const

        template <class T>
        load_result<T> load(std::uint64_t off) {
            constexpr std::uint32_t w = sizeof(T);
            if (w != 4 || (off & 3) != 0 || off >= window_size)
                return {T{}, make_trap(memory_fault{off, w, memory_fault::access::load})};
            return {static_cast<T>(read32(static_cast<std::uint32_t>(off))), trap_ptr{}};
        }

        template <class T>
        trap_ptr store(std::uint64_t off, T v) {
            constexpr std::uint32_t w = sizeof(T);
            if (w != 4 || (off & 3) != 0 || off >= window_size)
                return make_trap(memory_fault{off, w, memory_fault::access::store});
            write32(static_cast<std::uint32_t>(off), static_cast<std::uint32_t>(v));
            return nullptr;
        }

    private:
        /// 当前该交付的源号：挂起、使能、优先级高于阈值三者齐备，
        /// 优先级相同取小号。返回 0 表示没有
        std::uint32_t best(unsigned ctx) const noexcept {
            std::uint32_t chosen    = 0;
            std::uint32_t best_prio = threshold_[ctx];
            for (unsigned s = 1; s < sources; ++s) {
                const std::uint32_t bit = 1u << s;
                if ((pending_ & bit) == 0 || (enables_[ctx] & bit) == 0)
                    continue;
                if (priority_[s] > best_prio) {
                    chosen    = static_cast<std::uint32_t>(s);
                    best_prio = priority_[s];
                }
            }
            return chosen;
        }

        std::uint32_t read32(std::uint32_t off) {
            if (off >= reg_context) {
                const std::uint64_t d   = off - reg_context;
                const unsigned      ctx = static_cast<unsigned>(d / 0x1000);
                const std::uint32_t r   = d % 0x1000;
                if (ctx >= contexts || r > 4)
                    return 0;
                if (r == 0)
                    return threshold_[ctx];
                // 认领：把选中源号的挂起位清掉，线还高着下一拍会重新置起
                const std::uint32_t id = best(ctx);
                if (id != 0)
                    pending_ &= ~(1u << id);
                return id;
            }
            if (off >= reg_enable) {
                const std::uint64_t d   = off - reg_enable;
                const unsigned      ctx = static_cast<unsigned>(d / 0x80);
                if (ctx >= contexts || d % 0x80 != 0)
                    return 0;
                return enables_[ctx];
            }
            if (off >= reg_pending) {
                if (off - reg_pending != 0)
                    return 0;
                return pending_;
            }
            const unsigned src = off / 4;
            if (off % 4 != 0 || src == 0 || src >= sources)
                return 0;
            return priority_[src];
        }

        void write32(std::uint32_t off, std::uint32_t v) {
            if (off >= reg_context) {
                const std::uint64_t d   = off - reg_context;
                const unsigned      ctx = static_cast<unsigned>(d / 0x1000);
                const std::uint32_t r   = d % 0x1000;
                if (ctx < contexts && r == 0)
                    threshold_[ctx] = v;
                return; // complete 收下即可，重挂起由逐拍重算负责
            }
            if (off >= reg_enable) {
                const std::uint64_t d   = off - reg_enable;
                const unsigned      ctx = static_cast<unsigned>(d / 0x80);
                if (ctx < contexts && d % 0x80 == 0)
                    enables_[ctx] = v;
                return;
            }
            if (off >= reg_pending)
                return; // 挂起位只读，线是唯一来源
            const unsigned src = off / 4;
            if (off % 4 != 0 || src == 0 || src >= sources)
                return;
            priority_[src] = v;
        }

        std::uint32_t pending_    = 0;
        std::uint32_t priority_[sources]     = {};
        std::uint32_t enables_[contexts]     = {};
        std::uint32_t threshold_[contexts]   = {};
    };

} // namespace cvm
