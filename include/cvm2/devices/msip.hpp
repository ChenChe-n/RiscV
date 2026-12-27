#pragma once

/// 机器级软件中断 msip：CLINT 三件套里剩下的那一件。
///
/// 一个 4 字节的 MMIO 寄存器，写非零置起 MSIP、写零清掉，读回 0 或 1。
/// 它不经外部中断控制器：软件中断的来源就是软件自己，置位即挂起。
/// SBI 的核间通知与内核的重调度信号都走这里。

#include <cstdint>

#include "cvm2/core/trap.hpp"

namespace cvm2 {

    class msip {
    public:
        /// 与时基、比较值同属 CLINT 区：msip 在区首，比较值在 0x4000，
        /// 时基在 0xBFF8——单 hart 机正好把三件套摆成常见布局
        static constexpr std::uint64_t base_addr   = 0x0200'0000;
        static constexpr std::uint64_t window_size = 4;

        bool irq_line() const noexcept {
            return msip_;
        }

        /// 上电复位：软件中断不该穿越复位
        void reset() noexcept {
            msip_ = false;
        }

        // ---- 窗口访问（存储层转发；off 相对窗口基址）----

        template <class T>
        load_result<T> load(std::uint64_t off) const {
            constexpr std::uint32_t w = sizeof(T);
            if (w != 4 || off != 0)
                return {T{}, make_trap(memory_fault{off, w, memory_fault::access::load})};
            return {static_cast<T>(msip_ ? 1u : 0u), trap_ptr{}};
        }

        template <class T>
        trap_ptr store(std::uint64_t off, T v) {
            constexpr std::uint32_t w = sizeof(T);
            if (w != 4 || off != 0)
                return make_trap(memory_fault{off, w, memory_fault::access::store});
            msip_ = static_cast<unsigned long long>(v) != 0;
            return nullptr;
        }

    private:
        bool msip_ = false;
    };

} // namespace cvm2
