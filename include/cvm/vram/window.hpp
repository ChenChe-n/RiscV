#pragma once

/// 设备窗口：物理地址空间里划给设备的一段。
/// 访存命中窗口就转发给设备，不命中照走 RAM。窗口是存储层的编译期策略：
/// 没有设备的配置用空类型，判定与转发一起消失，访存路径回到纯搬运。
///
/// 三道闸门的次序固定：保护先行（PMP 管全部物理内存，含 I/O），
/// 窗口其次，地址空间判定最后。取指不分发——设备窗口里没有代码。

#include <cstdint>

#include "cvm/trap.hpp"

namespace cvm::detail::vram {

    /// 没有设备的配置：零状态占位。device_type 仅为让受约束的声明可解析
    struct no_window {
        static constexpr bool present = false;
        using device_type = void;
    };

    /// Dev 提供 base_addr / window_size 与模板 load<T> / store<T>，
    /// 访存以「窗口内偏移」交给设备，设备的陷入值因此也是偏移——
    /// 设备访问出错时软件看到的是寄存器偏移，不是物理地址，这反而更好定位
    template <class Dev>
    struct window {
        static constexpr bool          present = true;
        static constexpr std::uint64_t base    = Dev::base_addr;
        static constexpr std::uint64_t size    = Dev::window_size;
        using device_type = Dev;

        Dev* dev = nullptr;

        /// 是否命中；设备未装配时一律不命中——窗口在，设备可以不在
        bool in_range(std::uint64_t pa) const noexcept {
            return dev != nullptr && pa >= base && pa - base < size;
        }

        template <class T>
        load_result<T> load(std::uint64_t pa) const {
            return dev->template load<T>(pa - base);
        }

        template <class T>
        trap_ptr store(std::uint64_t pa, T v) {
            return dev->template store<T>(pa - base, v);
        }
    };

} // namespace cvm::detail::vram
