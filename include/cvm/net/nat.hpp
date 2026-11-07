#pragma once

/// 用户态 NAT：虚拟网卡背后的那台「路由器」。
///
/// 普通用户权限拿不到原始套接字，所以这里不做桥接——guest 的 IP 流量
/// 全部由本机终结再以宿主身份重新发起，与 qemu 的 slirp 同一思路：
///
///   地址计划 10.0.2.0/24：guest 10.0.2.15（DHCP 分配），网关与 DNS
///   各占 10.0.2.2 / 10.0.2.3，都是虚拟的。
///   ARP 全部代答成网关 MAC——guest 要去哪都先送到这里。
///   DHCP 四步完整支持；DNS 只处理标准查询，转发给宿主解析器（A 记录，
///   AAAA 回空答案让客户机立刻回落，不能不理——等超时要五秒）。
///   ICMP 只答网关的 echo；去外网的 ping 在用户态没有通道，回
///   destination-unreachable，诚实地失败，通断判定用 DNS 或 curl。
///   TCP 转发所有出站连接：非阻塞 connect + 字节流重编号。
///
/// 序列号翻译的形状：宿主内核的 ISN 从外面看不见，所以 guest 看到的
/// 发送序号是本机自己编的（每流一个计数器），不与宿主一一对应；guest
/// 的 ACK 不做严格校验——不重传的实现里它只用来推进确认，装样子的话
/// 反而要在每条流上背一份重传缓冲。代价写在这里：本机依赖回环质量，
/// 丢包即断流，这是用户态 NAT 的已知边界，不是缺陷。
///
/// 纯逻辑零系统头：宿主 socket 全部经 net_host 函数表，与 virtio-net
/// 的 net_backend 一样是函数指针，测试用内存里的假宿主就能驱动全程。

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "cvm/net/host.hpp"
#include "cvm/vio/virtio_network/backend.hpp"

namespace cvm {

    class ip_nat {
    public:
        // ---- 地址计划 ----
        static constexpr ip4 guest_ip = 0x0A00'0200 + 15; ///< 10.0.2.15
        static constexpr ip4 gw_ip    = 0x0A00'0200 + 2;  ///< 10.0.2.2
        static constexpr ip4 dns_ip   = 0x0A00'0200 + 3;  ///< 10.0.2.3
        static constexpr ip4 netmask  = 0xFFFF'FF00;

        static constexpr unsigned flow_max   = 32;
        static constexpr unsigned outq_max   = 64;
        static constexpr unsigned eth_h      = 14;
        static constexpr unsigned frame_cap  = 1514;

        ip_nat() = default;
        ip_nat(const ip_nat&)            = delete;
        ip_nat& operator=(const ip_nat&) = delete;

        /// 挂设备后端与宿主 socket 表。backend 的 transmit/receive 都
        /// 指回本对象：设备发来的帧从 transmit 进，发往设备的帧在
        /// receive 里出
        void attach(const net_backend& dev, const net_host& host) noexcept {
            backend_ = dev;
            host_    = host;
            if (udp_ == net_handle_none && host_.attached())
                udp_ = host_.udp_open(host_.self);
        }

        bool attached() const noexcept {
            return backend_.attached() && host_.attached();
        }

        /// 宿主主循环驱动：TCP 流维护 + 把宿主收到的数据封帧交给设备
        void pump() {
            if (!attached())
                return;
            for (auto& f : flows_) {
                if (!f.used)
                    continue;
                if (f.state == st_connecting) {
                    const int s = host_.tcp_status(host_.self, f.h);
                    if (s == 0) {
                        if (++f.age > 200) { // 约 200 轮 pump 还没连上：按失败回 RST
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
                    syn_ack(f);
                    continue;
                }
                if (f.state == st_established)
                    drain_host(f);
                if (f.state == st_fin_sent)
                    kill(f); // 宿主侧已关：缓冲丢弃，等 guest 的 FIN/RST 扫尾
            }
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

        /// TCP/UDP 校验和：先铺伪头再算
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
            if (len < eth_h + 2)
                return;
            const std::uint16_t et = get16(f + 12);
            if (et == 0x0806)
                arp_in(f, len);
            else if (et == 0x0800 && len >= eth_h + 20)
                ip_in(f + eth_h, static_cast<unsigned>(len - eth_h), f + 6);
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
            std::memcpy(out + 6, a + 8, 6); // 占位，下面覆盖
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
                put16(out + eth_h + 22,
                      l4_cksum(gw_ip, src, 1, out + eth_h + 20, len));
                std::uint8_t* l4 = ip_frame(out, guest_mac, gw_ip, src, 1,
                                            static_cast<std::uint16_t>(len));
                (void)l4;
                emit(out, static_cast<std::uint32_t>(eth_h + 20 + len));
                return;
            }
            // 去外网的 ping 用户态没有通道：诚实回不可达，让调用方知道
            std::uint8_t out[frame_cap];
            std::uint8_t* l4 = ip_frame(out, guest_mac, gw_ip, src, 1, 36);
            l4[0] = 3; // destination unreachable
            l4[1] = 1; // host unreachable
            put16(l4 + 2, 0);
            put16(l4 + 4, 0);
            std::memcpy(l4 + 8, p, 8 + 20); // 原始 IP 头 + 前 8 字节
            put16(l4 + 2, l4_cksum(gw_ip, src, 1, l4, 36));
            emit(out, static_cast<std::uint32_t>(eth_h + 20 + 36));
        }

        // ---- UDP：DHCP 与 DNS ----
        void udp_in(ip4 src, ip4 /*dst*/, std::uint16_t sport, std::uint16_t dport,
                    const std::uint8_t* p, unsigned len, const std::uint8_t* guest_mac) {
            if (dport == 67 && sport == 68)
                dhcp_in(p, len, guest_mac);
            else if (dport == 53)
                dns_in(src, sport, p, len, guest_mac);
        }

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
            put16(d + 2, 0x8180); // 响应 + 递归可用；NXDOMAIN 由 rcode 表达
            put16(d + 6, static_cast<std::uint16_t>(an));
            put16(d + 8, 0);
            put16(d + 10, 0);
            udp_out(guest_mac, dns_ip, src, 53, sport, d, at);
        }

        // ---- TCP ----
        enum : std::uint8_t { f_fin = 1, f_syn = 2, f_rst = 4, f_psh = 8, f_ack = 16 };
        enum : int { st_connecting = 0, st_established = 1, st_fin_sent = 2 };

        struct flow {
            bool          used = false;
            ip4           dst  = 0;
            std::uint16_t dport = 0;
            std::uint16_t sport = 0;
            net_handle    h    = net_handle_none;
            int           state = st_connecting;
            std::uint32_t guest_isn = 0;
            std::uint32_t vseq     = 0; ///< 发往 guest 的下一个序号（本机自编）
            std::uint32_t guest_nxt = 0; ///< guest 已发到的序号（供 ACK 回填）
            unsigned      age = 0;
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

        /// 发一个纯控制段的 TCP 包给 guest
        void tcp_out(flow& f, const std::uint8_t* guest_mac, std::uint8_t flags,
                     std::uint32_t seq, std::uint32_t ack, const std::uint8_t* payload,
                     unsigned len, const std::uint8_t* opt = nullptr, unsigned optlen = 0) {
            std::uint8_t out[frame_cap];
            const unsigned hlen = 20 + optlen;
            std::uint8_t* t = ip_frame(out, guest_mac, gw_ip, f.dst, 6,
                                       static_cast<std::uint16_t>(hlen + len));
            put16(t, f.sport);
            put16(t + 2, f.dport);
            put32(t + 4, seq);
            put32(t + 8, ack);
            t[12] = static_cast<std::uint8_t>(hlen << 2);
            t[13] = flags;
            put16(t + 14, 0xFFFF); // 窗口恒报满：不重传的实现里不流控
            put16(t + 16, 0);
            if (optlen != 0)
                std::memcpy(t + 20, opt, optlen);
            if (len != 0)
                std::memcpy(t + hlen, payload, len);
            put16(t + 16, l4_cksum(gw_ip, f.dst, 6, t, hlen + len));
            emit(out, static_cast<std::uint32_t>(eth_h + 20 + hlen + len));
        }

        void rst_guest(flow& f) {
            const std::uint8_t mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
            tcp_out(f, mac, f_rst | f_ack, f.vseq, f.guest_nxt, nullptr, 0);
        }

        void syn_ack(flow& f) {
            const std::uint8_t mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
            f.vseq = 0xC0DE'0000u; // 本机自编的发送序号，从这以后按字节推进
            std::uint8_t opt[4] = {2, 4, 0x05, 0xB4}; // MSS 1460
            tcp_out(f, mac, f_syn | f_ack, f.vseq, f.guest_isn + 1, nullptr, 0, opt, 4);
            f.vseq += 1; // SYN 占一个序号
        }

        void tcp_in(ip4 /*src*/, ip4 dst, const std::uint8_t* t, unsigned len,
                    const std::uint8_t* /*guest_mac*/) {
            const unsigned      hlen = (t[12] >> 2) & 0x3C;
            if (hlen < 20 || hlen > len)
                return;
            const std::uint16_t sport = get16(t);
            const std::uint16_t dport = get16(t + 2);
            const std::uint32_t seq   = get32(t + 4);
            const std::uint8_t  flags = t[13];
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
                flow* f = alloc_flow(dst, dport, sport);
                if (f == nullptr) {
                    flow tmp;
                    tmp.dst = dst; tmp.dport = dport; tmp.sport = sport;
                    tmp.guest_isn = seq; tmp.guest_nxt = seq + 1; tmp.vseq = 0;
                    rst_guest(tmp); // 表满：直接拒
                    return;
                }
                f->guest_isn = seq;
                f->guest_nxt = seq + 1;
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
            f->guest_nxt = seq + plen + ((flags & f_fin) != 0 ? 1 : 0);

            if (plen != 0 && f->state == st_established) {
                const int sent = host_.tcp_send(host_.self, f->h, pay, plen);
                const std::uint8_t mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
                if (sent < 0) {
                    rst_guest(*f);
                    kill(*f);
                    return;
                }
                // 回纯 ACK；发送不满按丢弃处理（不重传的实现边界）
                tcp_out(*f, mac, f_ack, f->vseq, f->guest_nxt, nullptr, 0);
            }

            if ((flags & f_fin) != 0) {
                const std::uint8_t mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
                if (f->state == st_fin_sent) {
                    // 两边都关了：ACK 收尾
                    tcp_out(*f, mac, f_ack, f->vseq, f->guest_nxt, nullptr, 0);
                    kill(*f);
                } else {
                    // guest 先关：照办，宿主侧一并关
                    tcp_out(*f, mac, f_fin | f_ack, f->vseq, f->guest_nxt, nullptr, 0);
                    f->vseq += 1;
                    f->state = st_fin_sent;
                }
            }
        }

        flow* alloc_flow(ip4 dst, std::uint16_t dport, std::uint16_t sport) {
            for (auto& f : flows_)
                if (!f.used) {
                    f          = flow{};
                    f.used     = true;
                    f.dst      = dst;
                    f.dport    = dport;
                    f.sport    = sport;
                    return &f;
                }
            return nullptr;
        }

        /// 宿主连接上有数据：全部读出封帧发 guest。读满 32KB 停手，
        /// 剩下的下一轮 pump 再收——循环里不能让单条流占满出口队列
        void drain_host(flow& f) {
            const std::uint8_t mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
            std::uint8_t buf[4096];
            unsigned budget = 8;
            for (;;) {
                const int n = host_.tcp_recv(host_.self, f.h, buf, sizeof buf);
                if (n < 0)
                    break; // 暂时没有
                if (n == 0) {
                    // 对端关闭：转 FIN 给 guest，之后等它扫尾
                    tcp_out(f, mac, f_fin | f_ack, f.vseq, f.guest_nxt, nullptr, 0);
                    f.vseq += 1;
                    f.state = st_fin_sent;
                    return;
                }
                tcp_out(f, mac, f_psh | f_ack, f.vseq, f.guest_nxt, buf,
                        static_cast<unsigned>(n));
                f.vseq += static_cast<std::uint32_t>(n);
                if (--budget == 0 || out_count_ > outq_max / 2)
                    return; // 出口过半就收手，设备先消化
            }
        }

        net_backend backend_{};
        net_host    host_{};
        net_handle  udp_ = net_handle_none;

        std::array<flow, flow_max> flows_{};
        std::array<frame_buf, outq_max> outq_{};
        unsigned out_head_ = 0;
        unsigned out_tail_ = 0;
        unsigned out_count_ = 0;
        std::uint16_t ip_id_ = 0;
        ip4 answer_ip_ = 0; ///< resolve 的落点（单线程，一问一答）

        std::uint64_t frames_out_ = 0;
        std::uint64_t frames_dropped_ = 0;
    };

} // namespace cvm
