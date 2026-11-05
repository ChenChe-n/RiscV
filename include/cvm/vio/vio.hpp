#pragma once

/// 设备总线：形态由扩展清单唯一确定。
///
/// 基础形态只有定时器比较值——平台把它放在内存映射的设备里，没有设备窗口时
/// 由宿主写这个字段扮演固件，与「宿主就是机器模式」这条分工一致。
/// 清单里出现设备标签（如 vio_virtio_blk）时，选中的形态多挂对应设备：
/// 设备逻辑都在本目录各设备自己的文件里，内存子系统只负责把落在窗口里的
/// 访存转发过来——保护先行，窗口其次，RAM 最后。

#include <cstdint>
#include <type_traits>

#include "cvm/cpu/isa.hpp"
#include "cvm/vio/virtio_blk.hpp"

namespace cvm {

    class vio {
    public:
        /// 机器级定时器比较值：当前时间到达它就置起 MTIP。
        /// 初值为最大值，等于「永不触发」
        std::uint64_t mtimecmp = ~std::uint64_t{0};
    };

    /// 带块设备的形态：定时器照旧，多一台 virtio-blk
    class virtio_machine : public vio {
    public:
        virtio_blk blk;
    };

    /// 形态选择是内部机制：宿主按扩展清单写 vm<...>，
    /// 配置设备时用 io() 视图，不需要点名这个别名
    namespace detail {
        template <class... Ext>
        using vio_of = std::conditional_t<isa::has<isa::vio_virtio_blk, Ext...>,
                                          ::cvm::virtio_machine, ::cvm::vio>;
    } // namespace detail

} // namespace cvm
