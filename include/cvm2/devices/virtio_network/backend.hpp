#pragma once

/// 虚拟网卡与宿主网络之间的对接面。
///
/// 这里只定义「设备要求宿主提供什么」，不定义怎么实现。实现放在宿主侧
/// （用户态 NAT、TAP、帧管道），设备与实现之间不共享其它类型，也不引入
/// 任何系统头——库内零操作系统是硬约束，验收方式是一行：
/// `grep -rn "sys/socket\|winsock2\|windows.h" include/` 必须为空。
///
/// 两个方向的形状不一样，接口照实给：
///
///   发送由客户机敲门铃触发，设备当场把帧交出去，成败当场知道；
///   接收由宿主决定何时有帧，设备只能周期性来拉。
///
/// 所以接收是「拉」不是回调：设备不必把自己的指针交给后端，后端的
/// 生命周期与调用时机完全留在宿主手里。这也是真实网卡在宿主侧的形态——
/// 网卡不会「被通知」有包，它自己轮询描述符。

#include <cstdint>

namespace cvm2 {

    /// 以太网帧长上限，不含前导码与 FCS，含 14 字节帧头。
    /// 1500 是标准 MTU 的载荷上限；带 VLAN 标签的帧是 1518，本设备不开
    /// VLAN 卸载，超长帧由后端整帧丢弃，不截断
    inline constexpr std::uint32_t net_frame_max = 1514;

    /// 宿主网络后端。用函数指针而不是虚函数：客户机每收发一帧都要走
    /// 这里一次，热路径上不要间接调用表
    struct net_backend {
        void* self = nullptr;

        /// 交一帧给宿主网络。true 表示后端收下了（可能进了后端队列）；
        /// false 表示此刻收不下（后端队列满、socket 发送缓冲满），设备把帧
        /// 留在自己的发送暂存里下一轮重试——这不是发送失败，不要当成丢包。
        /// 实现必须在返回前把 data 拷走：设备下一轮就会复用这块缓冲
        bool (*transmit)(void* self, const std::uint8_t* data, std::uint32_t len) = nullptr;

        /// 取一帧进 buf，返回帧长；0 表示当前没有帧。
        /// cap 是设备给的缓冲上限：帧比它长时实现必须整帧丢弃并自己记数，
        /// 不能截断——截断的帧在客户机里会表现成校验和错误或莫名其妙的
        /// 连接复位，比丢包难查得多
        std::uint32_t (*receive)(void* self, std::uint8_t* buf, std::uint32_t cap) = nullptr;

        /// 两个入口齐全才算挂上；挂上即链路 up，配置区的 status 位随之置起
        bool attached() const noexcept {
            return transmit != nullptr && receive != nullptr;
        }
    };

} // namespace cvm2
