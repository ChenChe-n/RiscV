#pragma once

/// 中断线位图：把「哪台设备的线是高的」压成几个机器字。
///
/// 位数由设备清单在编译期算出（取最大源号 + 1），64 条线一个字。设备状态
/// 变化时只改自己那一位，机器每步只把整张位图与上一次的快照比一次——判定
/// 成本与设备数量无关，一到两个字就是全部开销。
///
/// 这条路径上不能逐台问：退休之后每步都要回答「有没有中断」，而设备线是
/// 电平信号，一秒也许只翻转几次。逐台调用等于把电平信号当软件轮询来模拟。
///
/// 位号就是中断源号，因此 PLIC 的挂起位图可以直接吃这张表，不必再翻译一次。

#include <array>
#include <cstdint>
#include <type_traits>

#include "cvm2/core/port.hpp"

namespace cvm2::detail {

    /// 设备是否声明了中断源号。没声明的（时基、比较值、控制器自身）
    /// 不占位图里的位
    template <class D, class = void>
    struct irq_source_of {
        static constexpr bool     present = false;
        static constexpr unsigned value   = 0;
    };

    template <class D>
    struct irq_source_of<D, std::void_t<decltype(D::irq_source)>> {
        static constexpr bool     present = true;
        static constexpr unsigned value   = D::irq_source;
    };

    /// 位图宽度：最大源号 + 1。设备清单是编译期定长的，这里也是常量
    template <class... D>
    constexpr unsigned irq_width() noexcept {
        unsigned w = 0;
        ((w = (irq_source_of<D>::present && irq_source_of<D>::value + 1u > w
                   ? irq_source_of<D>::value + 1u
                   : w)),
         ...);
        return w;
    }

    /// 编译期定宽位图。宽度为 0 时留一个字，免得零长数组，也让比较有对象可比
    template <unsigned Bits>
    class irq_lines {
    public:
        static constexpr unsigned width = Bits == 0 ? 1 : Bits;
        static constexpr unsigned words = (width + 63) / 64;

        void set(unsigned bit, bool on) noexcept {
            if (bit >= width)
                return;
            const std::uint64_t mask = std::uint64_t{1} << (bit % 64);
            if (on)
                v_[bit / 64] |= mask;
            else
                v_[bit / 64] &= ~mask;
        }

        bool any() const noexcept {
            for (const std::uint64_t w : v_)
                if (w != 0)
                    return true;
            return false;
        }

        /// PLIC 的源号是 32 位位图，低字正好对齐
        std::uint32_t low32() const noexcept {
            return static_cast<std::uint32_t>(v_[0]);
        }

        /// 设备拿这一位的地址自己置位；装配时按源号分一次，之后每步都不必再问
        std::uint64_t* word_ptr(unsigned bit) noexcept {
            return &v_[bit / 64];
        }

        /// 每步比较用：整张表相等即「自上次快照以来没有任何线翻转」。
        /// 不能交给标准库：数组的相等比较会被降级成通用 memcmp，每步一次
        /// 跨编译单元的函数调用，实测吃掉近两成吞吐。字数是编译期常量，
        /// 手写循环展开后就是一到两条比较加一个分支
        friend CVM_FORCE_INLINE bool operator==(const irq_lines& a,
                                                const irq_lines& b) noexcept {
            for (unsigned i = 0; i < words; ++i)
                if (a.v_[i] != b.v_[i])
                    return false;
            return true;
        }

    private:
        std::array<std::uint64_t, words> v_{};
    };

} // namespace cvm2::detail
