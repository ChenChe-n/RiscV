#pragma once

/// 用户态 NAT 的宿主 socket 绑定面。
///
/// NAT 的全部网络行为都经这一张函数表出去：UDP 套接字、非阻塞 TCP 连接、
/// 域名解析。两平台的差异（winsock 与 POSIX 的句柄、初始化、错误码、
/// 非阻塞开关）收在 tools/net/ 的两个实现里，这一层与 NAT 本体都看不到。
///
/// 地址一律用宿主序的 32 位整数（a.b.c.d = a<<24|b<<16|c<<8|d），
/// 不用 in_addr / sockaddr：那两样会把系统头拽进库里。
///
/// 所有入口都可能阻塞的只有 resolve（域名解析）；其余全部非阻塞，
/// 「现在没有」返回负值或零，不等待。console 是单线程同步循环，
/// resolve 阻塞期间客户机停着，无碍。

#include <cstdint>

namespace cvm {

    using net_handle = std::uintptr_t;
    inline constexpr net_handle net_handle_none = 0;

    /// 宿主序 IPv4：0x0A00'0202 = 10.0.2.2
    using ip4 = std::uint32_t;

    struct net_host {
        void* self = nullptr;

        /// 开一个绑定随机端口的 UDP 套接字
        net_handle (*udp_open)(void* self) = nullptr;

        /// 发一份数据报。返回已发长度，负值表示失败（套接字坏了）
        int (*udp_sendto)(void* self, net_handle h, const std::uint8_t* data,
                          std::uint32_t len, ip4 dst, std::uint16_t dport) = nullptr;

        /// 收一份数据报：>0 长度，0 没有包，负值失败。
        /// 源地址写回 src/sport，供应答定址
        int (*udp_recvfrom)(void* self, net_handle h, std::uint8_t* buf,
                            std::uint32_t cap, ip4* src, std::uint16_t* sport) = nullptr;

        void (*udp_close)(void* self, net_handle h) = nullptr;

        /// 非阻塞发起 TCP 连接，返回句柄；0 表示开不出来
        net_handle (*tcp_connect)(void* self, ip4 dst, std::uint16_t dport) = nullptr;

        /// 连接进度：1 已建立，0 仍在进行，负值失败
        int (*tcp_status)(void* self, net_handle h) = nullptr;

        /// 发数据：>=0 已收下的字节数（可能小于 len），负值连接已断
        int (*tcp_send)(void* self, net_handle h, const std::uint8_t* data,
                        std::uint32_t len) = nullptr;

        /// 收数据：>0 长度，0 对端关闭，负值暂时没有
        int (*tcp_recv)(void* self, net_handle h, std::uint8_t* buf, std::uint32_t cap) = nullptr;

        void (*tcp_close)(void* self, net_handle h) = nullptr;

        /// 域名解析，只取 A 记录（IPv4）。失败返回 false——DNS 应答
        /// 会回 NXDOMAIN，让客户机的解析器自己走下一台
        bool (*resolve)(void* self, const char* name, ip4* out) = nullptr;

        bool attached() const noexcept {
            return udp_open != nullptr;
        }
    };

} // namespace cvm
