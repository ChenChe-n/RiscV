#pragma once

/// 地址翻译的运行期上下文。分页的有无是编译期的事，这里只回答
/// 「现在要不要翻译、按哪个特权级、看哪个根页表」。
/// 由控制状态寄存器的写入路径与特权级切换同步进来，内存子系统因此
/// 不需要认识那些寄存器。

#include <cstdint>

namespace cvm::detail::vram {

    /// 特权级编码与 mstatus.MPP 一致
    enum class priv : std::uint8_t {
        user       = 0,
        supervisor = 1,
        machine    = 3,
    };

    struct mmu_ctx {
        std::uint64_t satp  = 0;      ///< 根页表基址与模式
        std::uint8_t  level = 3;      ///< 当前特权级
        bool          sum   = false;  ///< 监督模式允许读写用户页
        bool          mxr   = false;  ///< 可执行页也算可读

        priv current() const noexcept {
            return static_cast<priv>(level);
        }
    };

    /// 一次访存是否跨页。跨页时两页的映射与权限可能不同，必须分别翻译
    constexpr bool page_cross(std::uint64_t va, std::uint64_t len) noexcept {
        return (va & 0xFFF) + len > 0x1000;
    }

} // namespace cvm::detail::vram
