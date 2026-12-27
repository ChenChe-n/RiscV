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

#include "cvm2/core/port.hpp"
#include "cvm2/core/trap.hpp"

namespace cvm2 {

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

        /// 设备线电平变化才登记。电平没变时仲裁结果不可能变，
        /// 这里直接返回——退休后每步都会调用一次，省下的是 32 源 × 2 context
        /// 的整轮扫描（实测占单步开销的大头）
        CVM_FORCE_INLINE void set_line(unsigned src, bool level) noexcept {
            if (src == 0 || src >= sources)
                return;
            const std::uint32_t bit = 1u << src;
            const std::uint32_t next = level ? (lines_ | bit) : (lines_ & ~bit);
            if (next == lines_)
                return;
            lines_   = next;
            pending_ = next;
            dirty_   = true;
        }

        /// 整字更新：总线位图的位号就是源号，一次覆盖全部源。
        /// 没变化直接返回，稳态下是一次比较
        CVM_FORCE_INLINE void set_lines(std::uint32_t word) noexcept {
            if (word == lines_)
                return;
            lines_   = word;
            pending_ = word;
            dirty_   = true;
        }

        /// 两个 context 的输出打包成两位：bit0 机器级、bit1 监督级。
        /// 退休路径每步只调一次，仲裁结果的缓存也只需要查一遍脏
        CVM_FORCE_INLINE unsigned irq_mask() const noexcept {
            sync();
            return (m_irq_ ? 1u : 0u) | (s_irq_ ? 2u : 0u);
        }

        bool m_irq() const noexcept {
            return (irq_mask() & 1u) != 0;
        }
        bool s_irq() const noexcept {
            return (irq_mask() & 2u) != 0;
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
        /// 按需重算两个 context 的仲裁结果。两件事会置脏：线电平变化、
        /// 软件改使能/优先级/阈值；另外认领会清掉挂起位，而线还高着的话
        /// 下一拍必须重挂——挂起位的唯一来源是线，所以直接由 lines_ 重建。
        /// 重挂推迟到下一次查询，与「逐拍重算」的时序一致
        CVM_FORCE_INLINE void sync() const noexcept {
            // 认领清掉的挂起位在这里按线电平重建：线还高着就等于还挂起，
            // 线已落下自然不再挂——与「下一拍重算」的时序一致
            if (rehang_) {
                pending_ = lines_;
                rehang_  = false;
                dirty_   = true;
            }
            if (!dirty_)
                return;
            dirty_ = false;
            m_irq_ = best(ctx_machine) != 0;
            s_irq_ = best(ctx_supervisor) != 0;
        }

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
                // 认领：清掉挂起位交出去，线还高着的话下一次仲裁从 lines_
                // 重建——认领到重挂之间读 pending 看到的是 0，软件据此能分辨
                // 「已认领」与「还没被认领」
                const std::uint32_t id = best(ctx);
                if (id != 0) {
                    pending_ &= ~(1u << id);
                    rehang_ = true;
                    dirty_  = true;
                }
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
                if (ctx < contexts && r == 0) {
                    threshold_[ctx] = v;
                    dirty_          = true;
                }
                return; // complete 收下即可，重挂起由逐拍重算负责
            }
            if (off >= reg_enable) {
                const std::uint64_t d   = off - reg_enable;
                const unsigned      ctx = static_cast<unsigned>(d / 0x80);
                if (ctx < contexts && d % 0x80 == 0) {
                    enables_[ctx] = v;
                    dirty_        = true;
                }
                return;
            }
            if (off >= reg_pending)
                return; // 挂起位只读，线是唯一来源
            const unsigned src = off / 4;
            if (off % 4 != 0 || src == 0 || src >= sources)
                return;
            priority_[src] = v;
            dirty_         = true;
        }

        /// 各源的真实电平；挂起位由它派生，认领之后靠它重挂
        std::uint32_t          lines_   = 0;
        mutable std::uint32_t  pending_ = 0;

        /// 仲裁结果缓存；两条外部中断线每步都被读取，脏标记让重算摊到事件上
        mutable bool m_irq_  = false;
        mutable bool s_irq_  = false;
        mutable bool          dirty_  = false;
        mutable bool          rehang_ = false;

        std::uint32_t priority_[sources]   = {};
        std::uint32_t enables_[contexts]   = {};
        std::uint32_t threshold_[contexts] = {};
    };

} // namespace cvm2
