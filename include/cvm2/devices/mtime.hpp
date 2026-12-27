#pragma once

/// 平台定时器的两个内存映射寄存器，地址取常见 CLINT / ACLINT 布局：
/// 比较值在窗口起点，时基在其后 0xBFF8。两台设备各自独立启停，
/// 未启用就没有窗口、没有状态，也不需要中断线。
///
/// 时基按 ACLINT MTIMER 规范可写（SiFive CLINT 的旧约定是只读，ACLINT
/// 把它改成了 RW，OpenSBI 暖启动同步时基就依赖这一点）。写入即校准：
/// 把当前时刻对到写入值，此后仍按宿主真实速率前进。取值来自宿主单调
/// 时钟按固定频率折算——不是指令计数，也不随单步推进。比较值可写，
/// 它是总线里那个字段的窗口视图：客户机写寄存器与宿主直接写字段落到
/// 同一个量，定时器判定也只读这一处。

#include <chrono>
#include <cstdint>

#include "cvm2/core/time.hpp"
#include "cvm2/core/trap.hpp"

namespace cvm2 {

    /// 平台时基：8 字节寄存器，单 hart 机只有这一个时基
    class mtime {
    public:
        static constexpr std::uint64_t base_addr   = 0x0200'BFF8;
        static constexpr std::uint64_t window_size = 8;
        /// 设备树里要写的 timebase-frequency，换算用的也是这一个常数
        static constexpr std::uint64_t freq_hz = ::cvm2::timebase_freq_hz;

        /// 当前时基：纪元之后的真实时间加基值。基值只作整体平移，
        /// 供宿主对齐实时钟；读值走的仍是真实速率。
        /// 客户机显式读时基给真值：jent 这类靠测执行抖动收熵的代码，
        /// 时基冻结会毁掉它的测量
        std::uint64_t read() const noexcept {
            return base_ + ::cvm2::detail::elapsed_ticks(epoch_);
        }

        /// 摊薄采样：每步一次的定时器中断判定也问时基，把 vDSO 调用摊到
        /// 每 refresh_every 次一次，两次刷新之间时基冻结。冻结窗口换算成
        /// 时基格是误差上限——解释器 8M 步/s 下约 8µs ≈ 8 格，对毫秒级的
        /// 软件定时器不可见。与 read 的分工：判定要的是「到点没有」，
        /// 不在乎几微秒的迟到；读值要的是真值
        static constexpr unsigned refresh_every = 64;

        std::uint64_t sample() const noexcept {
            if ((++sample_reads_ & (refresh_every - 1u)) == 0u) [[unlikely]]
                sample_cache_ = ::cvm2::detail::elapsed_ticks(epoch_);
            return base_ + sample_cache_;
        }

        void set_base(std::uint64_t v) noexcept {
            base_ = v;
        }
        std::uint64_t base() const noexcept {
            return base_;
        }

        template <class T>
        load_result<T> load(std::uint64_t off) const {
            constexpr std::uint32_t w = sizeof(T);
            if ((off & (w - 1)) != 0 || off > window_size - w)
                return {T{}, make_trap(memory_fault{off, w, memory_fault::access::load})};
            return {static_cast<T>(read() >> (off * 8)), trap_ptr{}};
        }

        /// ACLINT MTIMER 的 MTIME 可写：写入即把当前时刻校准到写入值，
        /// 校准后时基仍按真实速率前进（base 平移，纪元不动）。
        /// 32 位软件分两次写高低半部：只改自己那半，别把另一半清掉
        template <class T>
        trap_ptr store(std::uint64_t off, T v) {
            constexpr std::uint32_t w = sizeof(T);
            if ((off & (w - 1)) != 0 || off > window_size - w)
                return make_trap(memory_fault{off, w, memory_fault::access::store});
            // 八字节时全宽掩码不能由移位拼出（1 << 64 无定义），
            // 求值分支要按宽度在编译期分开，不能靠运行期的三目
            std::uint64_t mask = ~std::uint64_t{0};
            if constexpr (w != 8)
                mask = (std::uint64_t{1} << (w * 8)) - 1;
            std::uint64_t next = (read() & ~(mask << (off * 8))) |
                                 ((static_cast<std::uint64_t>(v) & mask) << (off * 8));
            base_ = next - ::cvm2::detail::elapsed_ticks(epoch_);
            return nullptr;
        }

    private:
        /// 时基是平台设备，不随处理器复位重取纪元：它与 hart 不绑定
        std::chrono::steady_clock::time_point epoch_ = std::chrono::steady_clock::now();
        std::uint64_t                        base_  = 0;
        /// 摊薄采样的缓存；read 不经过它
        mutable std::uint64_t                sample_cache_ = 0;
        mutable std::uint32_t                sample_reads_ = 0;
    };

    /// 机器级定时器比较值：8 字节可写寄存器。单 hart 机只有一条
    class mtimecmp {
    public:
        /// CLINT 区里 msip 之后的那个位置，与时基一起留出标准布局
        static constexpr std::uint64_t base_addr   = 0x0200'4000;
        static constexpr std::uint64_t window_size = 8;

        /// 绑定到总线里的比较值：客户机与宿主读写的是同一个量。
        /// 总线装配时调用，未绑定的设备一律报告访存失败
        void attach_compare(std::uint64_t* p) noexcept {
            compare_ = p;
        }

        std::uint64_t read() const noexcept {
            return compare_ != nullptr ? *compare_ : ~std::uint64_t{0};
        }

        template <class T>
        load_result<T> load(std::uint64_t off) const {
            constexpr std::uint32_t w = sizeof(T);
            if (compare_ == nullptr || (off & (w - 1)) != 0 || off > window_size - w)
                return {T{}, make_trap(memory_fault{off, w, memory_fault::access::load})};
            return {static_cast<T>(*compare_ >> (off * 8)), trap_ptr{}};
        }

        template <class T>
        trap_ptr store(std::uint64_t off, T v) {
            constexpr std::uint32_t w = sizeof(T);
            if (compare_ == nullptr || (off & (w - 1)) != 0 || off > window_size - w)
                return make_trap(memory_fault{off, w, memory_fault::access::store});
            // 32 位软件分两次写高低半部：只改自己那半，别把另一半清掉
            std::uint64_t mask = 0;
            if constexpr (w == 8)
                mask = ~std::uint64_t{0};
            else
                mask = (std::uint64_t{1} << (w * 8)) - 1;
            *compare_ = (*compare_ & ~(mask << (off * 8))) |
                        ((static_cast<std::uint64_t>(v) & mask) << (off * 8));
            return nullptr;
        }

    private:
        std::uint64_t* compare_ = nullptr;
    };

} // namespace cvm2
