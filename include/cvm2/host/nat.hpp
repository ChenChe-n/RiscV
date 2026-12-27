#pragma once

/// 用户态 NAT：虚拟网卡背后的那台「路由器」。
///
/// 普通用户权限拿不到原始套接字，所以这里不做桥接——guest 的 IP 流量
/// 全部由本机终结再以宿主身份重新发起，与 qemu 的 slirp 同一思路：
///
///   地址计划 10.0.2.0/24：guest 10.0.2.15（DHCP 分配），网关与 DNS
///   各占 10.0.2.2 / 10.0.2.3，都是虚拟的。
///   ARP 全部代答成网关 MAC——guest 要去哪都先送到这里。
///   DHCP 四步完整支持；DNS 在 10.0.2.3 本地终结，转发给宿主解析器
///   （A 记录，AAAA 回空答案让客户机立刻回落，不能不理——等超时要
///   五秒）；其余 UDP 按四元组建流转发给宿主套接字。
///   ICMP：网关自己的 echo 原样照回；去外网的 echo 经 net_host 的
///   可选 ICMP 通道代发（Linux ping socket / Windows IcmpSendEcho2），
///   通道不可用时回 destination-unreachable，诚实报不可达。
///   TCP 转发所有出站连接：非阻塞 connect + 字节流重编号 + 发送队列
///   重传，与真实对端之间丢包由宿主内核兜，本机与 guest 之间的丢包
///   （出口队列满）由重传兜。
///
/// 序列号翻译的形状：宿主内核的 ISN 从外面看不见，所以 guest 看到的
/// 发送序号是本机自己编的（每流一个计数器，SYN 占 1、FIN 占 1、数据
/// 按字节推进）。guest → 宿主方向没有重排缓冲：只接受 guest_nxt 起的
/// 连续段，且只 ACK 宿主套接字真正收下的字节——发不进去的部分不确认，
/// guest 自己会重传。宿主 → guest 方向有完整的发送队列与重传（重复
/// ACK 三次或 RTO 超时重发），并遵守 guest 通告的接收窗口。
///
/// 纯逻辑零系统头：宿主 socket 全部经 net_host 函数表，与 virtio-net
/// 的 net_backend 一样是函数指针，测试用内存里的假宿主就能驱动全程。
/// 时间由 tick() 注入毫秒，超时行为在测试里可控。

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "cvm2/host/network.hpp"
#include "cvm2/devices/virtio_network/backend.hpp"

namespace cvm2 {

    class ip_nat {
    public:
        // ---- 地址计划 ----
        static constexpr ip4 guest_ip = 0x0A00'0200 + 15; ///< 10.0.2.15
        static constexpr ip4 gw_ip    = 0x0A00'0200 + 2;  ///< 10.0.2.2
        static constexpr ip4 dns_ip   = 0x0A00'0200 + 3;  ///< 10.0.2.3
        static constexpr ip4 netmask  = 0xFFFF'FF00;

        /// 表与队列一律按「突发不丢」给足，宿主内存不是约束。对象由宿主
        /// 堆分配，放大这些常量不会挤占栈；真正受限的只有 MTU 那几项
        static constexpr unsigned flow_max   = 1024;  ///< 并发 TCP 流
        static constexpr unsigned uflow_max  = 1024;  ///< 并发 UDP 流
        static constexpr unsigned ping_max   = 1024;  ///< 在途 echo 请求
        static constexpr unsigned outq_max   = 4096;  ///< 待投递给设备的帧
        static constexpr unsigned eth_h      = 14;
        static constexpr unsigned frame_cap  = 1514;  ///< 以太 MTU，协议上限
        /// 1500 - 20(IP) - 20(TCP)，与 SYN 里通告的 MSS 一致
        static constexpr unsigned mss        = 1460;
        /// 单流发送队列上限：满了就不再从宿主套接字读，让内核替我们背
        static constexpr std::uint32_t txq_cap = 8 * 1024 * 1024;
        /// 外网 echo 载荷上限：受 frame_cap 约束，不是可调深度
        static constexpr unsigned ping_pay_max = 1400;

        // ---- 超时（毫秒，tick 注入的时基）----
        static constexpr std::uint64_t connect_to  = 10'000;
        static constexpr std::uint64_t rto         = 300;
        static constexpr unsigned      retx_max    = 20;
        static constexpr std::uint64_t tcp_idle_to = 600'000;
        static constexpr std::uint64_t udp_idle_to = 60'000;
        static constexpr std::uint64_t ping_to     = 3'000;

        ip_nat() = default;
        ip_nat(const ip_nat&)            = delete;
        ip_nat& operator=(const ip_nat&) = delete;

        /// 挂设备后端与宿主 socket 表。backend 的 transmit/receive 都
        /// 指回本对象：设备发来的帧从 transmit 进，发往设备的帧在
        /// receive 里出
        void attach(const net_backend& dev, const net_host& host) noexcept {
            backend_ = dev;
            host_    = host;
        }

        bool attached() const noexcept {
            return backend_.attached() && host_.attached();
        }

        /// 注入宿主毫秒时基。console 每轮主循环喂一次；不喂时所有超时
        /// 都不触发（now 恒 0），测试里手动推进
        void tick(std::uint64_t ms) noexcept { now_ms_ = ms; }

        /// 宿主主循环驱动：TCP 流维护、UDP 回程、ICMP 回程
        void pump() {
            if (!attached())
                return;
            pump_tcp();
            pump_udp();
            pump_icmp();
        }

        // ---- 设备方向 ----

        /// net_backend::transmit 落点：设备交来一帧
        static bool on_transmit(void* self, const std::uint8_t* data, std::uint32_t len) {
            static_cast<ip_nat*>(self)->from_guest(data, len);
            return true;
        }

        /// net_backend::receive 落点：弹一帧给设备
        static std::uint32_t on_receive(void* self, std::uint8_t* buf, std::uint32_t cap) {
            ip_nat& n = *static_cast<ip_nat*>(self);
            if (n.out_count_ == 0)
                return 0;
            const frame_buf& f = n.outq_[n.out_head_];
            const std::uint32_t len =
                f.len <= cap ? f.len : 0; // 超长只能整帧丢，不能截断
            if (len != 0)
                std::memcpy(buf, f.data, len);
            n.out_head_ = (n.out_head_ + 1) % outq_max;
            --n.out_count_;
            return len;
        }

        /// 出口队列有没有帧。诊断与测试探测用，不消费
        bool has_output() const noexcept {
            return out_count_ != 0;
        }

        net_backend device_view() noexcept {
            return net_backend{this, &on_transmit, &on_receive};
        }

        // ---- 诊断计数 ----
        std::uint64_t frames_out() const noexcept { return frames_out_; }
        std::uint64_t frames_dropped() const noexcept { return frames_dropped_; }
        /// 设备交来的帧总数（含被丢弃的）
        std::uint64_t frames_in() const noexcept { return in_frames_; }
        /// 入帧分类：ARP / IPv4 / 其它（IPv6 等，本机不接）
        std::uint64_t frames_in_arp() const noexcept { return in_arp_; }
        std::uint64_t frames_in_ip() const noexcept { return in_ip_; }
        std::uint64_t frames_in_other() const noexcept { return in_other_; }
        /// 最近一帧的前 14 字节采样（以太头），诊断用
        const std::uint8_t* last_in() const noexcept { return last_in_; }
        std::uint32_t last_in_len() const noexcept { return last_in_len_; }
        unsigned      flows_live() const noexcept {
            unsigned n = 0;
            for (const auto& f : flows_)
                n += f.used ? 1u : 0u;
            return n;
        }

    private:
        // ---- 字节序与校验和 ----
        static void put16(std::uint8_t* p, std::uint16_t v) noexcept {
            p[0] = static_cast<std::uint8_t>(v >> 8);
            p[1] = static_cast<std::uint8_t>(v);
        }
        static void put32(std::uint8_t* p, std::uint32_t v) noexcept {
            for (int i = 0; i < 4; ++i)
                p[i] = static_cast<std::uint8_t>(v >> (24 - 8 * i));
        }
        static std::uint16_t get16(const std::uint8_t* p) noexcept {
            return static_cast<std::uint16_t>(p[0] << 8 | p[1]);
        }
        static std::uint32_t get32(const std::uint8_t* p) noexcept {
            return static_cast<std::uint32_t>(p[0]) << 24 | static_cast<std::uint32_t>(p[1]) << 16 |
                   static_cast<std::uint32_t>(p[2]) << 8 | p[3];
        }

        /// 反码和校验和（IP 头直接用）
        static std::uint16_t cksum(const std::uint8_t* p, unsigned n) noexcept {
            std::uint32_t s = 0;
            while (n > 1) {
                s += get16(p);
                p += 2;
                n -= 2;
            }
            if (n != 0)
                s += static_cast<std::uint16_t>(p[0] << 8);
            while (s >> 16)
                s = (s & 0xFFFF) + (s >> 16);
            return static_cast<std::uint16_t>(~s);
        }

        /// TCP/UDP 校验和：先铺伪头再算。ICMPv4 绝不能走这里——它不带
        /// 伪首部，只对自己那一段报文求反码和；用带伪头的和会让客户机
        /// 内核把每个 echo reply 当坏包静默丢掉，表现是 ARP 通、ping 全丢
        static std::uint16_t l4_cksum(ip4 src, ip4 dst, std::uint8_t proto,
                                      const std::uint8_t* p, unsigned n) noexcept {
            std::uint8_t hdr[12];
            put32(hdr, src);
            put32(hdr + 4, dst);
            hdr[8] = 0;
            hdr[9] = proto;
            put16(hdr + 10, static_cast<std::uint16_t>(n));
            std::uint32_t s = 0;
            for (unsigned i = 0; i < 12; i += 2)
                s += get16(hdr + i);
            for (unsigned i = 0; i + 1 < n; i += 2)
                s += get16(p + i);
            if (n & 1)
                s += static_cast<std::uint16_t>(p[n - 1] << 8);
            while (s >> 16)
                s = (s & 0xFFFF) + (s >> 16);
            return static_cast<std::uint16_t>(~s);
        }

        /// TCP 序号比较：a 在 b 之前（含相等为假）。uint32 回绕安全
        static bool seq_before(std::uint32_t a, std::uint32_t b) noexcept {
            return static_cast<std::int32_t>(a - b) < 0;
        }

        // ---- 帧出口 ----
        struct frame_buf {
            std::uint32_t len = 0;
            std::uint8_t  data[frame_cap] = {};
        };

        bool emit(const std::uint8_t* frame, std::uint32_t len) {
            if (out_count_ == outq_max || len > frame_cap) {
                ++frames_dropped_;
                return false;
            }
            frame_buf& f = outq_[out_tail_];
            std::memcpy(f.data, frame, len);
            f.len = len;
            out_tail_ = (out_tail_ + 1) % outq_max;
            ++out_count_;
            ++frames_out_;
            return true;
        }

        /// 铺以太网 + IPv4 头，返回载荷起点。off 后由调用方填 proto 前
        /// 的定长字段
        std::uint8_t* ip_frame(std::uint8_t* out, const std::uint8_t* dst_mac, ip4 src,
                               ip4 dst, std::uint8_t proto, std::uint16_t payload) {
            static const std::uint8_t my_mac[6] = {0x52, 0x54, 0x00, 0x55, 0x44, 0x33};
            std::memcpy(out, dst_mac, 6);
            std::memcpy(out + 6, my_mac, 6);
            put16(out + 12, 0x0800);
            std::uint8_t* h = out + eth_h;
            h[0] = 0x45; // v4, ihl 5
            h[1] = 0;
            put16(h + 2, static_cast<std::uint16_t>(20 + payload));
            put16(h + 4, ++ip_id_);
            put16(h + 6, 0x4000); // 不分片
            h[8] = 64;
            h[9] = proto;
            put16(h + 10, 0);
            put32(h + 12, src);
            put32(h + 16, dst);
            put16(h + 10, cksum(h, 20));
            return h + 20;
        }

        void udp_out(const std::uint8_t* dst_mac, ip4 src, ip4 dst, std::uint16_t sport,
                     std::uint16_t dport, const std::uint8_t* payload, unsigned len) {
            if (8 + len > frame_cap - eth_h - 20)
                return;
            std::uint8_t out[frame_cap];
            std::uint8_t* u = ip_frame(out, dst_mac, src, dst, 17,
                                       static_cast<std::uint16_t>(8 + len));
            put16(u, sport);
            put16(u + 2, dport);
            put16(u + 4, static_cast<std::uint16_t>(8 + len));
            put16(u + 6, 0);
            std::memcpy(u + 8, payload, len);
            put16(u + 6, l4_cksum(src, dst, 17, u, 8 + len));
            emit(out, static_cast<std::uint32_t>(eth_h + 20 + 8 + len));
        }

        // ---- guest 来的帧 ----
        void from_guest(const std::uint8_t* f, std::uint32_t len) {
            ++in_frames_;
            last_in_len_ = len < 14 ? len : 14;
            std::memcpy(last_in_, f, last_in_len_);
            if (len < eth_h + 2)
                return;
            const std::uint16_t et = get16(f + 12);
            if (et == 0x0806) {
                ++in_arp_;
                arp_in(f, len);
            } else if (et == 0x0800 && len >= eth_h + 20) {
                ++in_ip_;
                ip_in(f + eth_h, static_cast<unsigned>(len - eth_h), f + 6);
            } else {
                ++in_other_;
            }
        }

        void arp_in(const std::uint8_t* f, std::uint32_t len) {
            const std::uint8_t* a = f + eth_h;
            if (len < eth_h + 28 || get16(a + 6) != 1) // 只答 request
                return;
            const std::uint8_t* sha = a + 8;
            const std::uint32_t spa = get32(a + 14);
            const std::uint32_t tpa = get32(a + 24);
            std::uint8_t out[eth_h + 28];
            std::memcpy(out, sha, 6);
            static const std::uint8_t my_mac[6] = {0x52, 0x54, 0x00, 0x55, 0x44, 0x33};
            std::memcpy(out + 6, my_mac, 6);
            put16(out + 12, 0x0806);
            std::uint8_t* r = out + eth_h;
            put16(r, 1);                       // 硬件以太
            put16(r + 2, 0x0800);              // 协议 IPv4
            r[4] = 6;
            r[5] = 4;
            put16(r + 6, 2);                   // reply
            std::memcpy(r + 8, my_mac, 6);     // sender = 网关
            put32(r + 14, tpa);                // 代答：请求什么 IP 都算网关名下
            std::memcpy(r + 18, sha, 6);
            put32(r + 24, spa);
            emit(out, eth_h + 28);
        }

        void ip_in(const std::uint8_t* h, unsigned len, const std::uint8_t* guest_mac) {
            if ((h[0] >> 4) != 4 || (h[0] & 0xF) != 5 || len < 20)
                return;
            if ((get16(h + 6) & 0x3FFF) != 0)
                return; // 分片（MF 或偏移非零）不接，本机没有重组缓冲
            const unsigned      total = get16(h + 2);
            const std::uint8_t  proto = h[9];
            const ip4           src   = get32(h + 12);
            const ip4           dst   = get32(h + 16);
            const unsigned      plen  = total < len ? total - 20 : len - 20;
            const std::uint8_t* p     = h + 20;

            if (proto == 1 && plen >= 8) {
                icmp_in(src, dst, p, plen, guest_mac);
                return;
            }
            if (proto == 17 && plen >= 8) {
                const std::uint16_t sport = get16(p);
                const std::uint16_t dport = get16(p + 2);
                udp_in(src, dst, sport, dport, p + 8, plen - 8, guest_mac);
                return;
            }
            if (proto == 6 && plen >= 20)
                tcp_in(src, dst, p, plen, guest_mac);
        }

        void icmp_in(ip4 src, ip4 dst, const std::uint8_t* p, unsigned len,
                     const std::uint8_t* guest_mac) {
            if (p[0] != 8) // 只处理 echo request
                return;
            if (dst == gw_ip) {
                // 网关自己的 echo：原样照回，type 0，重算校验和
                std::uint8_t out[frame_cap];
                std::memcpy(out + eth_h + 20, p, len);
                out[eth_h + 20] = 0;
                put16(out + eth_h + 22, 0);
                put16(out + eth_h + 22, cksum(out + eth_h + 20, len));
                ip_frame(out, guest_mac, gw_ip, src, 1, static_cast<std::uint16_t>(len));
                emit(out, static_cast<std::uint32_t>(eth_h + 20 + len));
                return;
            }
            // 去外网的 echo：经平台 ICMP 通道代发；通道没有或载荷太大
            // 时回 destination-unreachable，诚实报不可达
            const unsigned dlen = len - 8;
            if (host_.icmp_ping == nullptr || dlen > ping_pay_max) {
                icmp_unreachable(src, dst, p, len, guest_mac);
                return;
            }
            ping* q = alloc_ping();
            if (q == nullptr)
                return; // 在途太多：静默，guest 自己超时重试
            q->dst  = dst;
            q->id   = get16(p + 4);     // guest 的 identifier，回包要原样
            q->gseq = get16(p + 6);     // guest 的序号
            q->seq  = next_seq_++;      // 本机代发的序号，回包匹配键
            std::memcpy(q->mac, guest_mac, 6);
            q->deadline = now_ms_ + ping_to;
            q->h = host_.icmp_ping(host_.self, dst, q->seq, p + 8, dlen);
            if (q->h == net_handle_none)
                *q = ping{}; // 通道拒绝：guest 侧超时，不假装成功
        }

        void icmp_unreachable(ip4 src, ip4 /*dst*/, const std::uint8_t* p, unsigned len,
                              const std::uint8_t* guest_mac) {
            (void)len;
            std::uint8_t out[frame_cap];
            std::uint8_t* l4 = ip_frame(out, guest_mac, gw_ip, src, 1, 36);
            l4[0] = 3; // destination unreachable
            l4[1] = 1; // host unreachable
            put16(l4 + 2, 0);
            put16(l4 + 4, 0);
            std::memcpy(l4 + 8, p - 20, 20 + 8); // 原始 IP 头 + 其载荷前 8 字节
            put16(l4 + 2, cksum(l4, 36));
            emit(out, static_cast<std::uint32_t>(eth_h + 20 + 36));
        }

        // ---- UDP：DHCP、DNS 本地终结，其余按流转发 ----
        void udp_in(ip4 src, ip4 dst, std::uint16_t sport, std::uint16_t dport,
                    const std::uint8_t* p, unsigned len, const std::uint8_t* guest_mac) {
            if (dport == 67 && sport == 68) {
                dhcp_in(p, len, guest_mac);
                return;
            }
            if (dport == 53 && dst == dns_ip) {
                dns_in(src, sport, p, len, guest_mac);
                return;
            }
            // 通用转发：给这条流找一个宿主套接字。广播不给转——DHCP
            // 已在上面截住，剩下的广播出去也是扰民
            if (dst == 0xFFFF'FFFF || dst == (guest_ip | ~netmask) || dst == gw_ip)
                return;
            uflow* u = find_uflow(dst, dport, sport);
            if (u == nullptr) {
                if (host_.udp_open == nullptr)
                    return;
                u = alloc_uflow(dst, dport, sport, guest_mac);
                if (u == nullptr)
                    return;
                u->h = host_.udp_open(host_.self);
                if (u->h == net_handle_none) {
                    *u = uflow{};
                    return;
                }
            }
            if (len != 0)
                host_.udp_sendto(host_.self, u->h, p, len, dst, dport);
            u->last_ms = now_ms_;
        }

        struct uflow {
            bool          used = false;
            ip4           dst  = 0;
            std::uint16_t dport = 0;
            std::uint16_t sport = 0;
            std::uint8_t  mac[6] = {};
            net_handle    h    = net_handle_none;
            std::uint64_t last_ms = 0;
        };

        uflow* find_uflow(ip4 dst, std::uint16_t dport, std::uint16_t sport) {
            for (auto& u : uflows_)
                if (u.used && u.dst == dst && u.dport == dport && u.sport == sport)
                    return &u;
            return nullptr;
        }

        uflow* alloc_uflow(ip4 dst, std::uint16_t dport, std::uint16_t sport,
                           const std::uint8_t* guest_mac) {
            for (auto& u : uflows_) {
                if (u.used)
                    continue;
                u = uflow{};
                u.used = true;
                u.dst = dst;
                u.dport = dport;
                u.sport = sport;
                std::memcpy(u.mac, guest_mac, 6);
                return &u;
            }
            return nullptr;
        }

        /// UDP 回程：宿主套接字上到的报文按流反查封帧发回 guest
        void pump_udp() {
            for (auto& u : uflows_) {
                if (!u.used)
                    continue;
                std::uint8_t buf[frame_cap - eth_h - 20 - 8];
                for (int i = 0; i < 8; ++i) {
                    ip4           src   = 0;
                    std::uint16_t sport = 0;
                    const int     n     = host_.udp_recvfrom(host_.self, u.h, buf, sizeof buf,
                                                             &src, &sport);
                    if (n <= 0)
                        break;
                    udp_out(u.mac, u.dst, guest_ip, u.dport, u.sport, buf,
                            static_cast<unsigned>(n));
                    u.last_ms = now_ms_;
                }
                if (now_ms_ - u.last_ms > udp_idle_to) {
                    if (host_.udp_close != nullptr)
                        host_.udp_close(host_.self, u.h);
                    u = uflow{};
                }
            }
        }

        // ---- ICMP 在途表 ----
        struct ping {
            bool          used = false;
            ip4           dst  = 0;
            std::uint16_t id   = 0;    ///< guest 的 identifier
            std::uint16_t gseq = 0;    ///< guest 的序号
            std::uint16_t seq  = 0;    ///< 本机代发的序号（匹配键）
            net_handle    h    = net_handle_none;
            std::uint64_t deadline = 0;
            std::uint8_t  mac[6] = {};
        };

        ping* alloc_ping() {
            for (auto& p : pings_) {
                if (!p.used) {
                    p = ping{};
                    p.used = true;
                    return &p;
                }
            }
            return nullptr;
        }

        /// ICMP 回程：代发的 echo 回来了就还原成 guest 的 id/seq 照回
        void pump_icmp() {
            for (auto& p : pings_) {
                if (!p.used)
                    continue;
                std::uint8_t buf[ping_pay_max];
                const int n = host_.icmp_result != nullptr
                                  ? host_.icmp_result(host_.self, p.h, p.seq, buf, sizeof buf)
                                  : -1;
                if (n > 0) {
                    std::uint8_t out[frame_cap];
                    std::uint8_t* l4 = out + eth_h + 20;
                    l4[0] = 0; // echo reply
                    l4[1] = 0;
                    put16(l4 + 2, 0);
                    put16(l4 + 4, p.id);
                    put16(l4 + 6, p.gseq);
                    std::memcpy(l4 + 8, buf, static_cast<unsigned>(n));
                    // 源地址用被 ping 的那个，不是网关——guest 的 ping
                    // 套接字按五元组匹配回应
                    put16(l4 + 2, cksum(l4, 8u + static_cast<unsigned>(n)));
                    ip_frame(out, p.mac, p.dst, guest_ip, 1,
                             static_cast<std::uint16_t>(8 + n));
                    emit(out, static_cast<std::uint32_t>(eth_h + 20 + 8 + n));
                    drop_ping(p);
                } else if (n < 0 || now_ms_ > p.deadline) {
                    drop_ping(p);
                }
            }
        }

        void drop_ping(ping& p) {
            if (host_.icmp_cancel != nullptr)
                host_.icmp_cancel(host_.self, p.h);
            p = ping{};
        }

        // ---- UDP：DHCP 与 DNS（本地终结的两样）----
        void dhcp_in(const std::uint8_t* p, unsigned len, const std::uint8_t* guest_mac) {
            if (len < 240 || get32(p + 236) != 0x6382'5363)
                return;
            const std::uint32_t xid = get32(p + 4);
            unsigned msg = 0;
            for (unsigned i = 240; i + 2 <= len;) {
                const std::uint8_t o = p[i];
                if (o == 255)
                    break;
                if (o == 0) {
                    ++i;
                    continue;
                }
                if (o == 53 && p[i + 1] >= 1)
                    msg = p[i + 2];
                i += 2u + p[i + 1];
            }
            if (msg != 1 && msg != 3)
                return;
            // 简化：DISCOVER 与 REQUEST 都直接给同一份租约。客户机对
            // REQUEST 里点名的服务器不一致时重试 Discover，行为仍正确
            std::uint8_t out[frame_cap];
            std::uint8_t* d = out + eth_h + 20 + 8;
            std::memset(d, 0, 240);
            d[0] = 2; // bootreply
            d[1] = 1; // ethernet
            d[2] = 6;
            put32(d + 4, xid);
            put16(d + 8, 0); // secs
            put16(d + 10, 0x8000); // broadcast flag：应答走广播
            std::memcpy(d + 28, guest_mac, 6);
            put32(d + 16, guest_ip);      // yiaddr
            put32(d + 20, gw_ip);         // siaddr
            put32(d + 236, 0x6382'5363);
            std::uint8_t* o = d + 240;
            *o++ = 53; *o++ = 1; *o++ = static_cast<std::uint8_t>(msg == 1 ? 2 : 5);
            *o++ = 54; *o++ = 4; put32(o, gw_ip); o += 4;
            *o++ = 51; *o++ = 4; put32(o, 3600); o += 4;
            *o++ = 1;  *o++ = 4; put32(o, netmask); o += 4;
            *o++ = 3;  *o++ = 4; put32(o, gw_ip); o += 4;
            *o++ = 6;  *o++ = 4; put32(o, dns_ip); o += 4;
            *o++ = 28; *o++ = 4; put32(o, 0x0A00'02FF); o += 4;
            *o++ = 255;
            const unsigned opt = static_cast<unsigned>(o - (d + 240));
            udp_out(guest_mac, gw_ip, 0xFFFF'FFFF, 67, 68, d,
                    240 + opt);
        }

        void dns_in(ip4 src, std::uint16_t sport, const std::uint8_t* p, unsigned len,
                    const std::uint8_t* guest_mac) {
            if (len < 17 || get16(p + 4) == 0) // qdcount 至少一
                return;
            unsigned name_end = 12;
            char name[256];
            unsigned n = 0;
            while (name_end < len) {
                const std::uint8_t l = p[name_end++];
                if (l == 0)
                    break;
                if (name_end + l > len || n + l + 2 > sizeof name) {
                    name_end = 0;
                    break;
                }
                if (n != 0)
                    name[n++] = '.';
                std::memcpy(name + n, p + name_end, l);
                n += l;
                name_end += l;
            }
            if (name_end == 0 || name_end + 4 > len)
                return;
            const std::uint16_t qtype = get16(p + name_end);
            name[n] = '\0';

            std::uint8_t out[frame_cap];
            std::uint8_t* d = out + eth_h + 20 + 8;
            std::memcpy(d, p, name_end + 4); // 回显 question
            const ip4 answer = qtype == 1 && host_.resolve != nullptr &&
                                       host_.resolve(host_.self, name, &answer_ip_)
                                   ? answer_ip_
                                   : 0;
            unsigned an = 0;
            unsigned at  = name_end + 4;
            if (answer != 0) {
                an = 1;
                put16(d + at, 0xC00C); // 指回 question 域名的指针
                put16(d + at + 2, 1);  // A
                put16(d + at + 4, 1);  // IN
                put32(d + at + 6, 60);
                put16(d + at + 10, 4);
                put32(d + at + 12, answer);
                at += 16;
            }
            // 响应 + 递归可用；A 查询解析失败按 NXDOMAIN 表达，让客户机
            // 的解析器立刻走下一台，别的类型（AAAA）回零条答案就好
            put16(d + 2, static_cast<std::uint16_t>(0x8180 | (answer == 0 && qtype == 1 ? 3 : 0)));
            put16(d + 6, static_cast<std::uint16_t>(an));
            put16(d + 8, 0);
            put16(d + 10, 0);
            udp_out(guest_mac, dns_ip, src, 53, sport, d, at);
        }

        // ---- TCP ----
        enum : std::uint8_t { f_fin = 1, f_syn = 2, f_rst = 4, f_psh = 8, f_ack = 16 };
        enum : int { st_connecting = 0, st_established = 1 };

        /// 每流发送序号从这起（SYN 占一个序号，数据从 +1 起）
        static constexpr std::uint32_t isn_base = 0xC0DE'0000u;

        struct flow {
            bool          used = false;
            ip4           dst  = 0;
            std::uint16_t dport = 0;
            std::uint16_t sport = 0;
            std::uint8_t  mac[6] = {};
            net_handle    h    = net_handle_none;
            int           state = st_connecting;

            std::uint32_t guest_isn = 0;
            std::uint32_t guest_nxt = 0;  ///< guest 已被确认发出的下一序号
            std::uint16_t guest_wnd = 0;  ///< guest 通告的接收窗口
            std::uint32_t last_ack  = 0;  ///< guest 最近一次 ACK 值
            unsigned      dup_ack   = 0;  ///< 重复 ACK 计数（三次触发重传）

            std::vector<std::uint8_t> txq; ///< 已收未确认的发送队列
            std::uint32_t tx_base  = isn_base + 1; ///< txq[0] 的序号
            std::uint32_t sent_off = 0;   ///< txq 中已发出未确认的字节数
            bool          host_fin = false; ///< 宿主套接字已关写
            bool          guest_fin = false; ///< guest 已关（收到 FIN）
            bool          fin_sent = false; ///< 我方 FIN 已发出
            std::uint32_t fin_seq = 0;

            std::uint64_t born_ms = 0;
            std::uint64_t last_ms = 0;
            std::uint64_t last_send_ms = 0;
            unsigned      retx = 0;
        };

        flow* find(ip4 dst, std::uint16_t dport, std::uint16_t sport) {
            for (auto& f : flows_)
                if (f.used && f.dst == dst && f.dport == dport && f.sport == sport)
                    return &f;
            return nullptr;
        }

        void kill(flow& f) {
            if (f.h != net_handle_none && host_.tcp_close != nullptr)
                host_.tcp_close(host_.self, f.h);
            f = flow{};
        }

        /// 发一个 TCP 段给 guest。出口满时返回 false——数据段调用方要
        /// 据此停手（数据还在 txq 里，下一轮重试）
        bool tcp_out(flow& f, std::uint8_t flags, std::uint32_t seq, std::uint32_t ack,
                     const std::uint8_t* payload, unsigned len,
                     const std::uint8_t* opt = nullptr, unsigned optlen = 0) {
            if (len > mss && (flags & f_syn) == 0)
                return false; // 超过 MSS 的段不该出现，防御性拦下
            std::uint8_t out[frame_cap];
            const unsigned hlen = 20 + optlen;
            if (eth_h + 20 + hlen + len > frame_cap)
                return false;
            // 回给 guest 的段必须伪装成「对端发来的」：源是对端、目的才是
            // guest。写成网关→对端会让客户机因目的 IP 不是自己而直接丢包
            std::uint8_t* t = ip_frame(out, f.mac, f.dst, guest_ip, 6,
                                       static_cast<std::uint16_t>(hlen + len));
            // 回帧是「对端 → guest」：源端口是服务端口、目的端口才是 guest
            // 的临时端口。写成 guest→对端的正序会让内核按四元组找不到
            // socket，SYN-ACK 被静默丢弃——表现是永远停在 connect
            put16(t, f.dport);
            put16(t + 2, f.sport);
            put32(t + 4, seq);
            put32(t + 8, ack);
            t[12] = static_cast<std::uint8_t>(hlen << 2);
            t[13] = flags;
            put16(t + 14, 0xFFFF); // 我方接收窗口恒满：guest → 宿主方向不限流
            put16(t + 16, 0);
            if (optlen != 0)
                std::memcpy(t + 20, opt, optlen);
            if (len != 0)
                std::memcpy(t + hlen, payload, len);
            put16(t + 16, l4_cksum(f.dst, guest_ip, 6, t, hlen + len));
            return emit(out, static_cast<std::uint32_t>(eth_h + 20 + hlen + len));
        }

        /// 纯 ACK 该用的发送序号：FIN 发过之后序号停在 FIN 之后
        std::uint32_t ack_seq(const flow& f) const noexcept {
            return f.fin_sent ? f.fin_seq + 1 : f.tx_base + f.sent_off;
        }

        void rst_guest(flow& f) {
            tcp_out(f, f_rst | f_ack, ack_seq(f), f.guest_nxt, nullptr, 0);
        }

        void syn_ack(flow& f) {
            std::uint8_t opt[4] = {2, 4, 0x05, 0xB4}; // MSS 1460
            tcp_out(f, f_syn | f_ack, isn_base, f.guest_isn + 1, nullptr, 0, opt, 4);
            f.tx_base = isn_base + 1;
        }

        flow* alloc_flow(ip4 dst, std::uint16_t dport, std::uint16_t sport,
                         const std::uint8_t* guest_mac) {
            for (auto& f : flows_)
                if (!f.used) {
                    f          = flow{};
                    f.used     = true;
                    f.dst      = dst;
                    f.dport    = dport;
                    f.sport    = sport;
                    std::memcpy(f.mac, guest_mac, 6);
                    return &f;
                }
            return nullptr;
        }

        void pump_tcp() {
            for (auto& f : flows_) {
                if (!f.used)
                    continue;
                if (f.state == st_connecting) {
                    const int s = host_.tcp_status(host_.self, f.h);
                    if (s == 0) {
                        if (now_ms_ - f.born_ms > connect_to) {
                            rst_guest(f);
                            kill(f);
                        }
                        continue;
                    }
                    if (s < 0) {
                        rst_guest(f);
                        kill(f);
                        continue;
                    }
                    f.state = st_established;
                    f.last_ms = now_ms_;
                    syn_ack(f);
                    continue;
                }

                // established：收宿主 → 排队 → 按窗口发出 → 超时重传
                if (!f.host_fin)
                    drain_host(f);
                flush_tx(f);
                if (f.sent_off != 0 && now_ms_ - f.last_send_ms >= rto) {
                    if (++f.retx > retx_max) {
                        rst_guest(f);
                        kill(f);
                        continue;
                    }
                    std::uint32_t n = f.sent_off;
                    if (n > mss)
                        n = mss;
                    tcp_out(f, f_psh | f_ack, f.tx_base, f.guest_nxt, f.txq.data(), n);
                    f.last_send_ms = now_ms_;
                }
                if (f.fin_sent && now_ms_ - f.last_send_ms >= rto) {
                    if (++f.retx > retx_max) {
                        kill(f);
                        continue;
                    }
                    tcp_out(f, f_fin | f_ack, f.fin_seq, f.guest_nxt, nullptr, 0);
                    f.last_send_ms = now_ms_;
                }
                // 宿主已关、队列发完：补发我方 FIN。两边都已关就直接收尾
                if (f.host_fin && !f.fin_sent && f.sent_off == f.txq.size()) {
                    f.fin_seq = f.tx_base + static_cast<std::uint32_t>(f.txq.size());
                    if (tcp_out(f, f_fin | f_ack, f.fin_seq, f.guest_nxt, nullptr, 0)) {
                        f.fin_sent = true;
                        f.last_send_ms = now_ms_;
                        if (f.guest_fin) {
                            kill(f);
                            continue;
                        }
                    }
                }
                if (now_ms_ - f.last_ms > tcp_idle_to)
                    kill(f); // 空闲流回收，静默
            }
        }

        /// 宿主套接字上有数据：读进发送队列。队列满就停手——内核发送
        /// 缓冲会替我们背，guest 窗口才是真正的节流阀
        void drain_host(flow& f) {
            std::uint8_t buf[4096];
            for (int i = 0; i < 16 && f.txq.size() < txq_cap; ++i) {
                const int n = host_.tcp_recv(host_.self, f.h, buf, sizeof buf);
                if (n < 0)
                    return; // 暂时没有
                if (n == 0) {
                    f.host_fin = true; // 对端关闭：数据发完再补 FIN
                    return;
                }
                f.txq.insert(f.txq.end(), buf, buf + n);
                f.last_ms = now_ms_;
            }
        }

        /// 把发送队列按 guest 窗口与 MSS 切段发出。发出的字节留在队列
        /// 里直到被 ACK——重传从队首取
        void flush_tx(flow& f) {
            if (f.fin_sent)
                return;
            while (f.sent_off < f.txq.size()) {
                const std::uint32_t snd_nxt = f.tx_base + f.sent_off;
                const std::uint32_t wnd_end = f.last_ack + f.guest_wnd;
                const std::int32_t  room    = static_cast<std::int32_t>(wnd_end - snd_nxt);
                if (room <= 0)
                    return; // guest 窗口用尽，等它的窗口更新
                std::uint32_t n = static_cast<std::uint32_t>(f.txq.size() - f.sent_off);
                if (n > mss)
                    n = mss;
                if (static_cast<std::uint32_t>(room) < n)
                    n = static_cast<std::uint32_t>(room);
                if (!tcp_out(f, f_psh | f_ack, snd_nxt, f.guest_nxt,
                             f.txq.data() + f.sent_off, n))
                    return; // 出口满，下一轮再发
                f.sent_off += n;
                f.last_send_ms = now_ms_;
            }
        }

        void tcp_in(ip4 /*src*/, ip4 dst, const std::uint8_t* t, unsigned len,
                    const std::uint8_t* guest_mac) {
            const unsigned      hlen = (t[12] >> 2) & 0x3C;
            if (hlen < 20 || hlen > len)
                return;
            const std::uint16_t sport = get16(t);
            const std::uint16_t dport = get16(t + 2);
            const std::uint32_t seq   = get32(t + 4);
            const std::uint32_t ackno = get32(t + 8);
            const std::uint8_t  flags = t[13];
            const std::uint16_t wnd   = get16(t + 14);
            const unsigned      plen  = len - hlen;
            const std::uint8_t* pay   = t + hlen;

            if ((flags & f_rst) != 0) {
                if (flow* f = find(dst, dport, sport))
                    kill(*f);
                return;
            }

            if ((flags & f_syn) != 0 && (flags & f_ack) == 0) {
                if (find(dst, dport, sport) != nullptr)
                    return; // 重传的 SYN：还没连上，等着
                flow* f = alloc_flow(dst, dport, sport, guest_mac);
                if (f == nullptr) {
                    flow tmp;
                    tmp.dst = dst; tmp.dport = dport; tmp.sport = sport;
                    tmp.guest_isn = seq; tmp.guest_nxt = seq + 1;
                    std::memcpy(tmp.mac, guest_mac, 6);
                    rst_guest(tmp); // 表满：直接拒
                    return;
                }
                f->guest_isn = seq;
                f->guest_nxt = seq + 1;
                f->last_ack  = isn_base; // guest 对 SYN 的确认从这里起算
                f->born_ms   = now_ms_;
                f->last_ms   = now_ms_;
                f->h         = host_.tcp_connect(host_.self, dst, dport);
                if (f->h == net_handle_none) {
                    rst_guest(*f);
                    kill(*f);
                }
                return;
            }

            flow* f = find(dst, dport, sport);
            if (f == nullptr)
                return;
            f->last_ms   = now_ms_;
            f->guest_wnd = wnd;

            // ---- guest → 宿主：只接受 guest_nxt 起的连续段，接受多少
            // 确认多少。发不进宿主套接字的部分不 ACK，guest 自己重传，
            // 这就是接收方向的全部流控——没有重排缓冲也不需要 ----
            bool need_ack = false;
            if (plen != 0) {
                if (static_cast<std::int32_t>(seq + plen - f->guest_nxt) <= 0) {
                    need_ack = true; // 纯重传段：宿主已收过，补个 ACK
                } else if (static_cast<std::int32_t>(seq - f->guest_nxt) > 0) {
                    // 超前的乱序段：不 ACK，guest 稍后重传
                } else {
                    const unsigned off  = f->guest_nxt - seq;
                    const unsigned want = plen - off;
                    const int sent = host_.tcp_send(host_.self, f->h, pay + off, want);
                    if (sent < 0) {
                        rst_guest(*f);
                        kill(*f);
                        return;
                    }
                    if (sent > 0) {
                        f->guest_nxt += static_cast<std::uint32_t>(sent);
                        need_ack = true;
                    }
                    // sent == 0：宿主发送缓冲满，不 ACK 就是背压
                }
            }

            // ---- guest 的 ACK：推进发送队列；重复 ACK 三次触发重传 ----
            if ((flags & f_ack) != 0) {
                if (seq_before(f->last_ack, ackno)) {
                    std::uint32_t done = ackno - f->tx_base;
                    if (done > f->txq.size())
                        done = static_cast<std::uint32_t>(f->txq.size());
                    f->txq.erase(f->txq.begin(), f->txq.begin() + done);
                    f->tx_base += done;
                    f->sent_off = f->sent_off > done ? f->sent_off - done : 0;
                    f->last_ack = ackno;
                    f->dup_ack  = 0;
                    f->retx     = 0;
                } else if (ackno == f->last_ack && plen == 0 &&
                           (flags & (f_syn | f_fin)) == 0 && f->sent_off != 0) {
                    if (++f->dup_ack >= 3) {
                        f->dup_ack = 0;
                        std::uint32_t n = f->sent_off;
                        if (n > mss)
                            n = mss;
                        tcp_out(*f, f_psh | f_ack, f->tx_base, f->guest_nxt,
                                f->txq.data(), n);
                        f->last_send_ms = now_ms_;
                    }
                }
            }

            // 我方 FIN 被确认：整条流收尾
            if (f->fin_sent && (flags & f_ack) != 0 &&
                static_cast<std::int32_t>(ackno - (f->fin_seq + 1)) >= 0) {
                kill(*f);
                return;
            }

            // guest 的 FIN：数据全部接受之后才认（否则 guest 会重传尾巴）
            if ((flags & f_fin) != 0 && !f->guest_fin &&
                static_cast<std::int32_t>(seq + plen - f->guest_nxt) == 0) {
                f->guest_fin = true;
                f->guest_nxt = seq + plen + 1;
                need_ack = true;
            }

            // 两边都已关、数据全部送出：发 FIN 直接收尾（虚拟链路不丢帧，
            // 最后一个 ACK 不值得为它留状态）
            if (f->host_fin && f->guest_fin && !f->fin_sent &&
                f->sent_off == f->txq.size()) {
                f->fin_seq = f->tx_base + static_cast<std::uint32_t>(f->txq.size());
                tcp_out(*f, f_fin | f_ack, f->fin_seq, f->guest_nxt, nullptr, 0);
                kill(*f);
                return;
            }
            // 我方 FIN 已发、guest 也关了：补最后一个 ACK 走人
            if (f->fin_sent && f->guest_fin) {
                tcp_out(*f, f_ack, f->fin_seq + 1, f->guest_nxt, nullptr, 0);
                kill(*f);
                return;
            }

            if (need_ack)
                tcp_out(*f, f_ack, ack_seq(*f), f->guest_nxt, nullptr, 0);
            flush_tx(*f); // guest 的 ACK 可能刚开了窗口
        }

        net_backend backend_{};
        net_host    host_{};

        std::array<flow,  flow_max>  flows_{};
        std::array<uflow, uflow_max> uflows_{};
        std::array<ping,  ping_max>  pings_{};
        std::array<frame_buf, outq_max> outq_{};
        unsigned out_head_ = 0;
        unsigned out_tail_ = 0;
        unsigned out_count_ = 0;
        std::uint16_t ip_id_ = 0;
        std::uint16_t next_seq_ = 1; ///< 代发 echo 的序号分配器
        ip4 answer_ip_ = 0; ///< resolve 的落点（单线程，一问一答）
        std::uint64_t now_ms_ = 0;

        std::uint64_t frames_out_ = 0;
        std::uint64_t frames_dropped_ = 0;
        std::uint64_t in_frames_ = 0;
        std::uint64_t in_arp_ = 0;
        std::uint64_t in_ip_ = 0;
        std::uint64_t in_other_ = 0;
        std::uint8_t  last_in_[14] = {};
        std::uint32_t last_in_len_ = 0;
    };

} // namespace cvm2
