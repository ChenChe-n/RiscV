#pragma once

/// 地址翻译的运行期上下文。分页的有无是编译期的事，这里只回答
/// 「现在要不要翻译、按哪个特权级、看哪个根页表」。
/// 由控制状态寄存器的写入路径与特权级切换同步进来，内存子系统因此
/// 不需要认识那些寄存器。

#include <cstdint>
#include <optional>

#include "cvm/mode.hpp"

namespace cvm::detail::vram {

    struct mmu_ctx {
        std::uint64_t     satp  = 0;      ///< 根页表基址与模式
        mode              level = mode_m; ///< 当前特权级：取指、控制状态寄存器权限、陷入判定
        /// 数据访存的分叉：只有机器模式置起降权位时才有值，常态与当前级同源，
        /// 因此这里不存第二份副本，空就表示「跟随当前级」
        std::optional<mode> data{};
        bool sum = false; ///< 监督模式允许读写用户页
        bool mxr = false; ///< 可执行页也算可读

        /// 取指与数据共用同一个当前级，只有降权时才分叉。两者都只由这一个入口同步
        void set_level(mode current, mode accessor) noexcept {
            level = current;
            data  = accessor == current ? std::nullopt : std::optional<mode>{accessor};
        }

        mode current() const noexcept {
            return level;
        }

        /// 数据访存按这一级查权限，与 current() 的区别只在降权
        mode accessor() const noexcept {
            return data.value_or(level);
        }
    };

    /// 一次访存是否跨页。跨页时两页的映射与权限可能不同，必须分别翻译
    constexpr bool page_cross(std::uint64_t va, std::uint64_t len) noexcept {
        return (va & 0xFFF) + len > 0x1000;
    }

} // namespace cvm::detail::vram
