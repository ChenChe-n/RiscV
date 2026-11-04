#pragma once

/// 设备总线：留给块设备、网络、自定义协议的落点。
/// 现在只有一个定时器比较值——平台把它放在内存映射的设备里，本库没有设备窗口，
/// 于是由宿主写这个字段扮演固件，与「宿主就是机器模式」这条分工一致。
///
/// 将来设备可以映射成内存窗口，也可以走自定义指令；两者都从这里分发，
/// 不进 vram——vram 只管 RAM，A 的保留集与 PMP 也在那里，与设备无关。

#include <cstdint>

namespace cvm {

    class vio {
    public:
        /// 机器级定时器比较值：当前时间到达它就置起 MTIP。
        /// 初值为最大值，等于「永不触发」
        std::uint64_t mtimecmp = ~std::uint64_t{0};
    };

} // namespace cvm
