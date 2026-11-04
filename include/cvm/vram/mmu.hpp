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
        /// 数据一侧「与当前级相同」的标记：常态下不另存第二份真值
        static constexpr std::uint8_t follow = 0xFF;

        std::uint64_t satp  = 0;     ///< 根页表基址与模式
        std::uint8_t  level = 3;     ///< 当前特权级：取指、控制状态寄存器权限、陷入判定
        std::uint8_t  data  = follow; ///< 数据访存的有效特权级；MPRV 生效时是 mstatus.MPP
        bool          sum   = false; ///< 监督模式允许读写用户页
        bool          mxr   = false; ///< 可执行页也算可读

        /// 取指与数据共用同一个「当前级」，只有在机器模式置起 MPRV 时才分叉：
        /// 数据一侧降到 MPP，取指仍按当前级。两者都只由这一个入口同步
        void set_level(priv current, priv accessor) noexcept {
            level = static_cast<std::uint8_t>(current);
            data  = accessor == current ? follow : static_cast<std::uint8_t>(accessor);
        }

        priv current() const noexcept {
            return static_cast<priv>(level);
        }

        /// 数据访存按这一级查权限，与 current() 的区别只在 MPRV
        priv accessor() const noexcept {
            return data == follow ? current() : static_cast<priv>(data);
        }
    };

    /// 一次访存是否跨页。跨页时两页的映射与权限可能不同，必须分别翻译
    constexpr bool page_cross(std::uint64_t va, std::uint64_t len) noexcept {
        return (va & 0xFFF) + len > 0x1000;
    }

} // namespace cvm::detail::vram
