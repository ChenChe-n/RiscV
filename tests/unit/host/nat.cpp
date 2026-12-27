// 用户态 NAT 验收：宿主 socket 用内存替身，帧从 net_backend 两个落点进出，
// 与真实链路（virtio-net 设备 → NAT → 宿主 socket）同一条路径。
//
// 覆盖：ARP 代答、DHCP 四步、DNS A 解析与 NXDOMAIN、TCP 握手与双向数据、
// 部分接受与重传、MSS 分段、RTO 重传、接收窗口、半关闭、UDP 通用转发、
// ICMP 网关 echo 与外网 echo 代发。校验和由 NAT 自己重算，进包不验——
// 测试因此可以填零，真实驱动不会填零，不影响判定。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include -I tests tests/unit/host/nat.cpp

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "cvm2/host/nat.hpp"

#include "framework/framework.hpp"

namespace {

    using cvm2test::check;
    using cvm2test::check_eq;

    using nat_t = cvm2::ip_nat;

    constexpr cvm2::ip4 kGuest = nat_t::guest_ip;
    constexpr cvm2::ip4 kGw    = nat_t::gw_ip;
    constexpr cvm2::ip4 kDns   = nat_t::dns_ip;

    // ---- 帧字段辅助（大端）----
    void put16(std::uint8_t* p, std::uint16_t v) {
        p[0] = static_cast<std::uint8_t>(v >> 8);
        p[1] = static_cast<std::uint8_t>(v);
    }
    void put32(std::uint8_t* p, std::uint32_t v) {
        for (int i = 0; i < 4; ++i)
            p[i] = static_cast<std::uint8_t>(v >> (24 - 8 * i));
    }
    std::uint16_t get16(const std::uint8_t* p) {
        return static_cast<std::uint16_t>(p[0] << 8 | p[1]);
    }
    std::uint32_t get32(const std::uint8_t* p) {
        return static_cast<std::uint32_t>(p[0]) << 24 | static_cast<std::uint32_t>(p[1]) << 16 |
               static_cast<std::uint32_t>(p[2]) << 8 | p[3];
    }

    constexpr std::uint8_t kGuestMac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
    constexpr std::uint8_t kGwMac[6]    = {0x52, 0x54, 0x00, 0x55, 0x44, 0x33};

    // ---- 宿主 socket 替身：应用层收发都落进内存 ----
    struct fake_host {
        struct conn {
            bool                      connecting = true;
            bool                      broken     = false;
            bool                      closed     = false; ///< 对端关写：读空了回 0
            int                       send_limit = -1;    ///< >=0 时单次只收这么多
            std::vector<std::uint8_t> to_app;             ///< guest 发来的数据
            std::vector<std::vector<std::uint8_t>> from_app; ///< 要发往 guest 的
        };

        struct udg {
            struct pkt {
                cvm2::ip4                  src = 0;
                std::uint16_t             sport = 0;
                std::vector<std::uint8_t> data;
            };
            std::vector<pkt> replies; ///< 测试注入的应答，recvfrom 弹出
        };
        struct sent_udp {
            cvm2::ip4                  dst = 0;
            std::uint16_t             dport = 0;
            std::vector<std::uint8_t> data;
        };

        struct pend_ping {
            cvm2::ip4                  dst = 0;
            std::uint16_t             seq = 0;
            std::vector<std::uint8_t> data;   ///< 请求载荷
            bool                      has = false; ///< 测试已填好回应
            std::vector<std::uint8_t> reply;
        };

        std::vector<udg*>      udps;
        std::vector<sent_udp>  udp_sent;
        std::vector<pend_ping> pings;
        std::vector<conn*>     conns;
        bool                   icmp_ok    = true;
        bool                   resolve_ok = true;
        cvm2::ip4               resolved   = 0x0808'0808;
        std::string            resolved_name;

        static cvm2::net_handle udp_open(void* self) {
            auto* h = static_cast<fake_host*>(self);
            h->udps.push_back(new udg);
            return reinterpret_cast<cvm2::net_handle>(h->udps.back());
        }
        static int udp_sendto(void* self, cvm2::net_handle, const std::uint8_t* d,
                              std::uint32_t n, cvm2::ip4 dst, std::uint16_t dport) {
            auto* h = static_cast<fake_host*>(self);
            h->udp_sent.push_back({dst, dport, std::vector<std::uint8_t>(d, d + n)});
            return static_cast<int>(n);
        }
        static int udp_recvfrom(void* self, cvm2::net_handle h, std::uint8_t* buf,
                                std::uint32_t cap, cvm2::ip4* src, std::uint16_t* sport) {
            auto* u = reinterpret_cast<udg*>(h);
            for (auto* e : static_cast<fake_host*>(self)->udps)
                if (e == u) {
                    if (e->replies.empty())
                        return -1;
                    auto& r = e->replies.front();
                    const std::uint32_t n =
                        static_cast<std::uint32_t>(r.data.size()) < cap
                            ? static_cast<std::uint32_t>(r.data.size())
                            : cap;
                    std::memcpy(buf, r.data.data(), n);
                    *src   = r.src;
                    *sport = r.sport;
                    e->replies.erase(e->replies.begin());
                    return static_cast<int>(n);
                }
            return -1;
        }
        static void udp_close(void* self, cvm2::net_handle h) {
            auto* u = reinterpret_cast<udg*>(h);
            auto& v = static_cast<fake_host*>(self)->udps;
            for (std::size_t i = 0; i < v.size(); ++i)
                if (v[i] == u) {
                    delete u;
                    v.erase(v.begin() + static_cast<long>(i));
                    return;
                }
        }

        static cvm2::net_handle tcp_connect(void* self, cvm2::ip4, std::uint16_t) {
            auto* h = static_cast<fake_host*>(self);
            h->conns.push_back(new conn);
            return reinterpret_cast<cvm2::net_handle>(h->conns.back());
        }
        static int tcp_status(void* self, cvm2::net_handle h) {
            auto* c = reinterpret_cast<conn*>(h);
            (void)self;
            return c->broken ? -1 : (c->connecting ? 0 : 1);
        }
        static int tcp_send(void* self, cvm2::net_handle h, const std::uint8_t* d,
                            std::uint32_t n) {
            auto* c = reinterpret_cast<conn*>(h);
            (void)self;
            if (c->send_limit >= 0 && static_cast<std::uint32_t>(c->send_limit) < n)
                n = static_cast<std::uint32_t>(c->send_limit);
            c->to_app.insert(c->to_app.end(), d, d + n);
            return static_cast<int>(n);
        }
        static int tcp_recv(void* self, cvm2::net_handle h, std::uint8_t* buf,
                            std::uint32_t cap) {
            auto* c = reinterpret_cast<conn*>(h);
            (void)self;
            if (c->from_app.empty())
                return c->closed ? 0 : -1;
            auto& f = c->from_app.front();
            const std::uint32_t n =
                static_cast<std::uint32_t>(f.size()) < cap ? static_cast<std::uint32_t>(f.size()) : cap;
            std::memcpy(buf, f.data(), n);
            f.erase(f.begin(), f.begin() + n);
            if (f.empty())
                c->from_app.erase(c->from_app.begin()); // 读空的块要弹掉，否则下次误报关闭
            return static_cast<int>(n);
        }
        static void tcp_close(void* self, cvm2::net_handle h) {
            auto* c = reinterpret_cast<conn*>(h);
            (void)self;
            for (std::size_t i = 0; i < static_cast<fake_host*>(self)->conns.size(); ++i)
                if (static_cast<fake_host*>(self)->conns[i] == c)
                    static_cast<fake_host*>(self)->conns[i] = nullptr;
            delete c;
        }
        static bool resolve(void* self, const char* name, cvm2::ip4* out) {
            auto* h = static_cast<fake_host*>(self);
            h->resolved_name = name;
            if (!h->resolve_ok)
                return false;
            *out = h->resolved;
            return true;
        }

        static cvm2::net_handle icmp_ping(void* self, cvm2::ip4 dst, std::uint16_t seq,
                                         const std::uint8_t* d, std::uint32_t n) {
            auto* h = static_cast<fake_host*>(self);
            if (!h->icmp_ok)
                return cvm2::net_handle_none;
            h->pings.push_back({dst, seq, std::vector<std::uint8_t>(d, d + n), false, {}});
            return seq;
        }
        static int icmp_result(void* self, cvm2::net_handle, std::uint16_t seq,
                               std::uint8_t* buf, std::uint32_t cap) {
            auto* h = static_cast<fake_host*>(self);
            for (std::size_t i = 0; i < h->pings.size(); ++i) {
                auto& p = h->pings[i];
                if (p.seq == seq && p.has) {
                    const std::uint32_t n =
                        static_cast<std::uint32_t>(p.reply.size()) < cap
                            ? static_cast<std::uint32_t>(p.reply.size())
                            : cap;
                    std::memcpy(buf, p.reply.data(), n);
                    h->pings.erase(h->pings.begin() + static_cast<long>(i));
                    return static_cast<int>(n);
                }
            }
            return 0;
        }
        static void icmp_cancel(void* self, cvm2::net_handle req) {
            auto* h = static_cast<fake_host*>(self);
            const auto seq = static_cast<std::uint16_t>(req);
            for (std::size_t i = 0; i < h->pings.size(); ++i)
                if (h->pings[i].seq == seq) {
                    h->pings.erase(h->pings.begin() + static_cast<long>(i));
                    return;
                }
        }

        /// 填一个在途 echo 的回应载荷
        void set_ping_reply(std::uint16_t seq, const void* d, std::size_t n) {
            for (auto& p : pings)
                if (p.seq == seq && !p.has) {
                    p.has   = true;
                    p.reply.assign(static_cast<const std::uint8_t*>(d),
                                   static_cast<const std::uint8_t*>(d) + n);
                    return;
                }
        }

        cvm2::net_host view() {
            cvm2::net_host h{};
            h.self         = this;
            h.udp_open     = &udp_open;
            h.udp_sendto   = &udp_sendto;
            h.udp_recvfrom = &udp_recvfrom;
            h.udp_close    = &udp_close;
            h.tcp_connect  = &tcp_connect;
            h.tcp_status   = &tcp_status;
            h.tcp_send     = &tcp_send;
            h.tcp_recv     = &tcp_recv;
            h.tcp_close    = &tcp_close;
            h.resolve      = &resolve;
            h.icmp_ping    = icmp_ok ? &icmp_ping : nullptr;
            h.icmp_result  = icmp_ok ? &icmp_result : nullptr;
            h.icmp_cancel  = icmp_ok ? &icmp_cancel : nullptr;
            return h;
        }
    };

    // ---- 测试夹具：一台 NAT，帧进 from_guest、帧出 pull ----
    struct fixture {
        // NAT 的出口帧队列按「突发不丢」给足，夹具自身留在栈上、对象放堆
        std::unique_ptr<nat_t> nat_owner = std::make_unique<nat_t>();
        nat_t&                 nat       = *nat_owner;
        fake_host              host;
        std::uint64_t          ms = 100;

        explicit fixture(bool icmp = true) {
            host.icmp_ok = icmp; // view() 在这里捕获绑定，之后再改无效
            nat.attach(nat.device_view(), host.view());
            nat.tick(ms);
        }

        void tick(std::uint64_t delta) {
            ms += delta;
            nat.tick(ms);
        }

        /// 把一帧送进 NAT（设备发来的方向）
        void feed(std::vector<std::uint8_t> f) {
            check(nat_t::on_transmit(&nat, f.data(), static_cast<std::uint32_t>(f.size())),
                  "NAT 应收下帧");
        }

        /// 从 NAT 取一帧（发往设备的方向）
        std::vector<std::uint8_t> pull() {
            std::uint8_t buf[nat_t::frame_cap];
            const std::uint32_t n = nat_t::on_receive(&nat, buf, nat_t::frame_cap);
            return std::vector<std::uint8_t>(buf, buf + n);
        }

        bool has_frame() {
            return nat.has_output();
        }

        /// 就地改帧的以太网目的地址（回帧应答给 guest）
        static void eth_hdr(std::uint8_t* f, const std::uint8_t* dst, std::uint16_t et) {
            std::memcpy(f, dst, 6);
            std::memcpy(f + 6, kGuestMac, 6);
            put16(f + 12, et);
        }
    };

    std::uint8_t* ip_udp(std::vector<std::uint8_t>& f, cvm2::ip4 src, cvm2::ip4 dst,
                         std::uint16_t sport, std::uint16_t dport,
                         const std::uint8_t* payload, unsigned n) {
        const unsigned ip_len = 20 + 8 + n;
        f.resize(14 + ip_len);
        std::uint8_t* h = f.data() + 14;
        h[0] = 0x45;
        h[1] = 0;
        put16(h + 2, static_cast<std::uint16_t>(ip_len));
        put16(h + 4, 1);
        put16(h + 6, 0);
        h[8] = 64;
        h[9] = 17;
        put16(h + 10, 0);
        put32(h + 12, src);
        put32(h + 16, dst);
        std::uint8_t* u = h + 20;
        put16(u, sport);
        put16(u + 2, dport);
        put16(u + 4, static_cast<std::uint16_t>(8 + n));
        put16(u + 6, 0);
        std::memcpy(u + 8, payload, n);
        return u + 8;
    }

    /// 造一条 guest 发出的 TCP 帧
    std::vector<std::uint8_t> tcp_frame(cvm2::ip4 dst, std::uint16_t sport,
                                        std::uint16_t dport, std::uint32_t seq,
                                        std::uint32_t ack, std::uint8_t flags,
                                        std::uint16_t wnd, const std::uint8_t* data,
                                        unsigned n) {
        std::vector<std::uint8_t> f(14 + 40 + n, 0);
        std::memcpy(f.data(), kGwMac, 6);
        std::memcpy(f.data() + 6, kGuestMac, 6);
        put16(f.data() + 12, 0x0800);
        std::uint8_t* h = f.data() + 14;
        h[0] = 0x45;
        put16(h + 2, static_cast<std::uint16_t>(40 + n));
        h[8] = 64;
        h[9] = 6;
        put32(h + 12, kGuest);
        put32(h + 16, dst);
        std::uint8_t* t = h + 20;
        put16(t, sport);
        put16(t + 2, dport);
        put32(t + 4, seq);
        put32(t + 8, ack);
        t[12] = 0x50;
        t[13] = flags;
        put16(t + 14, wnd);
        if (n != 0)
            std::memcpy(t + 20, data, n);
        return f;
    }

    /// 解析 NAT 回帧的以太网/IP 头，返回 IP 载荷起点与长度
    std::pair<const std::uint8_t*, unsigned> ip_payload(const std::vector<std::uint8_t>& f) {
        check(f.size() >= 34, "回帧至少有以太网与 IP 头");
        check_eq(get16(f.data() + 12), 0x0800u, "以太网类型应为 IPv4");
        const std::uint8_t* h = f.data() + 14;
        const unsigned total = get16(h + 2);
        return {h + 20, total - 20};
    }

    std::uint16_t ones_sum(const std::uint8_t* p, unsigned n, std::uint32_t s = 0) {
        for (unsigned i = 0; i + 1 < n; i += 2)
            s += get16(p + i);
        if (n & 1)
            s += static_cast<std::uint16_t>(p[n - 1] << 8);
        while (s >> 16)
            s = (s & 0xFFFF) + (s >> 16);
        return static_cast<std::uint16_t>(s);
    }

    /// ICMPv4 校验和只覆盖报文本身，绝不铺伪首部。含校验和字段一起
    /// 求反码和应为全 1；用带伪首部的和会让客户机静默丢掉每个回应
    bool icmp_cksum_ok(const std::uint8_t* p, unsigned n) {
        return ones_sum(p, n) == 0xFFFF;
    }

    /// TCP/UDP 校验和：伪首部 + 报文一起求反码和应为全 1
    bool l4_cksum_ok(cvm2::ip4 src, cvm2::ip4 dst, std::uint8_t proto,
                     const std::uint8_t* p, unsigned n) {
        std::uint8_t hdr[12];
        put32(hdr, src);
        put32(hdr + 4, dst);
        hdr[8] = 0;
        hdr[9] = proto;
        put16(hdr + 10, static_cast<std::uint16_t>(n));
        return ones_sum(p, n, ones_sum(hdr, 12)) == 0xFFFF;
    }

    struct tcp_view {
        std::uint32_t        seq = 0;
        std::uint32_t        ack = 0;
        std::uint8_t         flags = 0;
        const std::uint8_t*  payload = nullptr;
        unsigned             plen = 0;
    };

    tcp_view parse_tcp(const std::vector<std::uint8_t>& f) {
        check_eq(static_cast<unsigned>(f.data()[14 + 9]), 6u, "应是 TCP");
        auto [pl, plen] = ip_payload(f);
        tcp_view v;
        v.seq     = get32(pl + 4);
        v.ack     = get32(pl + 8);
        v.flags   = pl[13];
        const unsigned hl = pl[12] >> 2;
        v.payload = pl + hl;
        v.plen    = plen - hl;
        return v;
    }

    /// 造一条 guest 发出的 ICMP echo request 帧
    std::vector<std::uint8_t> icmp_frame(cvm2::ip4 dst, std::uint16_t id,
                                         std::uint16_t seq, const void* data,
                                         unsigned n) {
        std::vector<std::uint8_t> f(14 + 20 + 8 + n, 0);
        std::memcpy(f.data(), kGwMac, 6);
        std::memcpy(f.data() + 6, kGuestMac, 6);
        put16(f.data() + 12, 0x0800);
        std::uint8_t* h = f.data() + 14;
        h[0] = 0x45;
        put16(h + 2, static_cast<std::uint16_t>(20 + 8 + n));
        h[8] = 64;
        h[9] = 1;
        put32(h + 12, kGuest);
        put32(h + 16, dst);
        std::uint8_t* i = h + 20;
        i[0] = 8;
        put16(i + 4, id);
        put16(i + 6, seq);
        std::memcpy(i + 8, data, n);
        return f;
    }

} // namespace

CVMT_CASE(nat_arp) {
    fixture f;
    std::uint8_t req[14 + 28] = {};
    fixture::eth_hdr(req, kGwMac, 0x0806);
    std::uint8_t* a = req + 14;
    put16(a, 1); // request
    put16(a + 2, 0x0800);
    a[4] = 6;
    a[5] = 4;
    put16(a + 6, 1);
    std::memcpy(a + 8, kGuestMac, 6);
    put32(a + 14, kGuest);
    put32(a + 24, 0x0808'0808); // 问一个外网地址
    f.feed(std::vector<std::uint8_t>(req, req + sizeof req));

    check(f.has_frame(), "ARP 请求应有应答");
    const std::vector<std::uint8_t> r = f.pull();
    check_eq(get16(r.data() + 12), 0x0806u, "应答是 ARP");
    const std::uint8_t* p = r.data() + 14;
    check_eq(get16(p + 6), 2u, "opcode reply");
    check(std::memcmp(p + 8, kGwMac, 6) == 0, "代答成网关 MAC");
    check_eq(get32(p + 14), 0x0808'0808u, "请求的 IP 由网关代答");
    check(std::memcmp(r.data(), kGuestMac, 6) == 0, "应答发给 guest");
}

CVMT_CASE(nat_dhcp) {
    fixture f;
    // DHCP discover：UDP 68→67 广播，payload 240 字节头 + option 53=1
    std::vector<std::uint8_t> dhcp(240 + 3 + 1, 0);
    dhcp[0] = 1; // bootrequest
    dhcp[1] = 1;
    dhcp[2] = 6;
    put32(dhcp.data() + 4, 0x1234'5678); // xid
    put32(dhcp.data() + 236, 0x6382'5363);
    dhcp[240] = 53;
    dhcp[241] = 1;
    dhcp[242] = 1; // DISCOVER
    dhcp[243] = 255;

    std::vector<std::uint8_t> frame(14, 0);
    std::memset(frame.data(), 0xFF, 6); // 广播
    std::memcpy(frame.data() + 6, kGuestMac, 6);
    put16(frame.data() + 12, 0x0800);
    const std::uint8_t* payload = ip_udp(frame, 0, 0xFFFF'FFFF, 68, 67,
                                         dhcp.data(), static_cast<unsigned>(dhcp.size()));

    (void)payload;
    f.feed(frame);

    check(f.has_frame(), "discover 应有 offer");
    const std::vector<std::uint8_t> r = f.pull();
    auto [pl, plen] = ip_payload(r);
    check_eq(get16(pl), 67u, "源端口 67");
    check_eq(get16(pl + 2), 68u, "目的端口 68");
    const std::uint8_t* d = pl + 8;
    check_eq(d[0], 2u, "bootreply");
    check_eq(get32(d + 4), 0x1234'5678u, "xid 原样");
    check_eq(get32(d + 16), kGuest, "yiaddr = 10.0.2.15");
    check_eq(get32(d + 20), kGw, "siaddr = 网关");
    bool offer = false, router = false;
    for (unsigned i = 240; i + 2 <= plen - 8;) {
        const std::uint8_t o = d[i];
        if (o == 255)
            break;
        if (o == 0) { ++i; continue; }
        if (o == 53 && d[i + 2] == 2)
            offer = true;
        if (o == 3)
            router = get32(d + i + 2) == kGw;
        i += 2u + d[i + 1];
    }
    check(offer, "option 53 应为 OFFER");
    check(router, "option 3 应为网关");
}

// 一条 A 查询的 DNS 报文
std::vector<std::uint8_t> dns_query(const char* a, const char* b, const char* c,
                                    std::uint16_t qtype) {
    std::vector<std::uint8_t> q;
    auto label = [&q](const char* s) {
        const auto n = static_cast<std::uint8_t>(std::strlen(s));
        q.push_back(n);
        q.insert(q.end(), s, s + n);
    };
    std::uint8_t hdr[12] = {};
    put16(hdr, 0x0BEE);
    hdr[5] = 1; // qdcount
    q.insert(q.begin(), hdr, hdr + 12);
    label(a);
    label(b);
    label(c);
    q.push_back(0);
    // qtype + qclass：A(1) / IN(1)
    q.push_back(static_cast<std::uint8_t>(qtype >> 8));
    q.push_back(static_cast<std::uint8_t>(qtype));
    q.push_back(0);
    q.push_back(1);
    return q;
}

CVMT_CASE(nat_dns) {
    fixture f;
    std::vector<std::uint8_t> q = dns_query("deb", "debian", "org", 1);

    std::vector<std::uint8_t> frame(14);
    std::memcpy(frame.data(), kGwMac, 6);
    std::memcpy(frame.data() + 6, kGuestMac, 6);
    put16(frame.data() + 12, 0x0800);
    ip_udp(frame, kGuest, kDns, 40'000, 53, q.data(), static_cast<unsigned>(q.size()));
    f.feed(frame);

    check_eq(f.host.resolved_name, std::string("deb.debian.org"), "解析名应传给宿主");
    check(f.has_frame(), "查询应有应答");
    const std::vector<std::uint8_t> r = f.pull();
    auto [pl, plen] = ip_payload(r);
    const std::uint8_t* d = pl + 8;
    check_eq(get16(d), 0x0BEEu, "id 原样");
    check_eq(static_cast<unsigned>(get16(d + 2)) & 0x8000u, 0x8000u, "QR 位应置起");
    check_eq(get16(d + 6), 1u, "一条应答记录");
    // 应答记录紧跟 question：question 区 = 12 字节头 + qname + 4 字节
    const std::size_t an = q.size();
    check_eq(get16(d + an), 0xC00Cu, "域名指针");
    check_eq(get32(d + an + 12), f.host.resolved, "A 记录地址");
    (void)plen;
}

CVMT_CASE(nat_dns_nx) {
    fixture f;
    f.host.resolve_ok = false;
    std::vector<std::uint8_t> q = dns_query("no", "such", "host", 1);
    std::vector<std::uint8_t> frame(14);
    std::memcpy(frame.data(), kGwMac, 6);
    std::memcpy(frame.data() + 6, kGuestMac, 6);
    put16(frame.data() + 12, 0x0800);
    ip_udp(frame, kGuest, kDns, 40'001, 53, q.data(), static_cast<unsigned>(q.size()));
    f.feed(frame);

    check(f.has_frame(), "解析失败也要应答");
    const std::vector<std::uint8_t> r = f.pull();
    auto [pl, plen] = ip_payload(r);
    const std::uint8_t* d = pl + 8;
    check_eq(get16(d + 2) & 0xFu, 3u, "rcode 应为 NXDOMAIN");
    check_eq(get16(d + 6), 0u, "零条答案");
    (void)plen;
}

// 握手辅助：SYN → pump → SYN-ACK → guest 确认。返回 guest 侧期望的
// 发送基址；最后一步确认把 guest 的接收窗口开到 64K，宿主数据才流得动
std::uint32_t handshake(fixture& f, cvm2::ip4 dst, std::uint16_t sport,
                        std::uint16_t dport, std::uint32_t isn) {
    f.feed(tcp_frame(dst, sport, dport, isn, 0, 0x02, 0xFFFF, nullptr, 0));
    check(f.host.conns.size() == 1, "SYN 应建立宿主连接");
    f.tick(1);
    f.nat.pump(); // 连接中：无帧
    check(!f.has_frame(), "连接未成前不应回包");
    f.host.conns[0]->connecting = false;
    f.tick(1);
    f.nat.pump();
    check(f.has_frame(), "连接建立应回 SYN-ACK");
    const std::vector<std::uint8_t> synack = f.pull();
    const std::uint8_t* ip                = synack.data() + 14;
    check_eq(get32(ip + 12), dst, "源 IP 必须是真实对端而非网关");
    check_eq(get32(ip + 16), kGuest, "目的 IP 必须是 guest 自己");
    check(l4_cksum_ok(dst, kGuest, 6, ip + 20, get16(ip + 2) - 20),
          "TCP 校验和伪首部要与 IP 头一致");
    // 回帧四元组：源=服务端口、目的=guest 临时端口。写反了 guest 内核
    // 找不到 socket，connect 会永远挂着
    check_eq(get16(ip + 20), dport, "回帧源端口应为服务端口");
    check_eq(get16(ip + 22), sport, "回帧目的端口应为 guest 临时端口");
    const tcp_view v = parse_tcp(synack);
    check((v.flags & 0x12) == 0x12, "SYN|ACK");
    check_eq(v.ack, isn + 1, "ack = guest_isn + 1");
    check_eq(v.seq, 0xC0DE'0000u, "本机自编 ISN");
    const std::uint32_t base = v.seq + 1; // 数据从这起
    f.feed(tcp_frame(dst, sport, dport, isn + 1, base, 0x10, 0xFFFF, nullptr, 0));
    check(!f.has_frame(), "guest 的纯 ACK 无回应");
    return base;
}

CVMT_CASE(nat_tcp_flow) {
    fixture f;
    constexpr std::uint32_t isn = 0x1000'0000;
    const std::uint32_t base = handshake(f, 0x0808'0808, 40'000, 80, isn);

    // ---- guest 发数据：宿主应用应收到，NAT 补纯 ACK ----
    const std::uint8_t req[] = "GET / HTTP/1.0\r\n\r\n";
    f.feed(tcp_frame(0x0808'0808, 40'000, 80, isn + 1, base, 0x18, 0xFFFF,
                     req, sizeof req));
    check(f.host.conns[0] != nullptr, "连接应仍在");
    check(f.host.conns[0]->to_app.size() == sizeof req, "宿主应用应收到完整请求");
    check(std::memcmp(f.host.conns[0]->to_app.data(), req, sizeof req) == 0,
          "请求内容应原样");
    check(f.has_frame(), "guest 的请求应有 ACK");
    {
        const tcp_view v = parse_tcp(f.pull());
        check(v.flags == 0x10, "纯 ACK 无载荷");
        check_eq(v.ack, isn + 1 + sizeof req, "确认到请求末尾");
    }

    // ---- 宿主应用应答：guest 应收到 ----
    const std::uint8_t resp[] = "HTTP/1.0 200 OK\r\n\r\nhi";
    f.host.conns[0]->from_app.emplace_back(resp, resp + sizeof resp - 1);
    f.tick(1);
    f.nat.pump();
    check(f.has_frame(), "宿主应答应封帧发给 guest");
    const tcp_view dv = parse_tcp(f.pull());
    check((dv.flags & 0x18) == 0x18, "PSH|ACK");
    check(dv.plen == sizeof resp - 1, "载荷长度");
    check(std::memcmp(dv.payload, resp, dv.plen) == 0, "应答内容应原样");
    check_eq(dv.seq, base, "序号从 SYN 后起算");

    // ---- guest 半关闭：只回纯 ACK，流保持（guest 还要读）----
    f.feed(tcp_frame(0x0808'0808, 40'000, 80, isn + 1 + sizeof req, base + dv.plen,
                     0x11, 0xFFFF, nullptr, 0));
    check(f.has_frame(), "FIN 应有回应");
    {
        const tcp_view v = parse_tcp(f.pull());
        check(v.flags == 0x10, "半关闭只回纯 ACK");
    }
    check(f.nat.flows_live() == 1, "流应保持，等宿主关闭");

    // ---- 宿主也关：补 FIN，guest 确认后清表 ----
    f.host.conns[0]->closed = true;
    f.tick(1);
    f.nat.pump();
    check(f.has_frame(), "宿主关闭应补 FIN");
    const tcp_view fv = parse_tcp(f.pull());
    check((fv.flags & 0x11) == 0x11, "FIN|ACK");
    check_eq(fv.seq, base + dv.plen, "FIN 序号在全部数据之后");
    f.feed(tcp_frame(0x0808'0808, 40'000, 80, isn + 2 + sizeof req, fv.seq + 1,
                     0x10, 0xFFFF, nullptr, 0));
    check(f.nat.flows_live() == 0, "流应已清掉");
}

CVMT_CASE(nat_tcp_partial) {
    fixture f;
    constexpr std::uint32_t isn = 0x2000'0000;
    const std::uint32_t base = handshake(f, 0x0808'0808, 40'000, 80, isn);
    f.host.conns[0]->send_limit = 10; // 宿主套接字一次只收得下 10 字节

    const std::uint8_t req[] = "0123456789abcdefghij";
    f.feed(tcp_frame(0x0808'0808, 40'000, 80, isn + 1, base, 0x18, 0xFFFF, req, sizeof req));
    check_eq(f.host.conns[0]->to_app.size(), std::size_t{10}, "只收下前 10 字节");
    check(f.has_frame(), "部分接受也要 ACK");
    {
        const tcp_view v = parse_tcp(f.pull());
        check_eq(v.ack, isn + 11, "只确认收下的部分");
    }

    // guest 重传原段：重叠部分被跳过，尾巴送达（先解除限速）
    f.host.conns[0]->send_limit = -1;
    f.feed(tcp_frame(0x0808'0808, 40'000, 80, isn + 1, base, 0x18, 0xFFFF, req, sizeof req));
    check_eq(f.host.conns[0]->to_app.size(), sizeof req, "重传补齐剩余字节");
    check(std::memcmp(f.host.conns[0]->to_app.data(), req, sizeof req) == 0, "内容原样");
    {
        const tcp_view v = parse_tcp(f.pull());
        check_eq(v.ack, isn + 1 + sizeof req, "确认到全段末尾");
    }
}

CVMT_CASE(nat_tcp_dup) {
    fixture f;
    constexpr std::uint32_t isn = 0x3000'0000;
    const std::uint32_t base = handshake(f, 0x0808'0808, 40'000, 80, isn);

    const std::uint8_t req[] = "hello";
    for (int i = 0; i < 2; ++i) // 同一段喂两遍
        f.feed(tcp_frame(0x0808'0808, 40'000, 80, isn + 1, base, 0x18, 0xFFFF,
                         req, sizeof req));
    check_eq(f.host.conns[0]->to_app.size(), sizeof req, "重复段只收一次");
    check(f.has_frame(), "第一遍有 ACK");
    f.pull();
    check(f.has_frame(), "第二遍也补 ACK");
    const tcp_view v = parse_tcp(f.pull());
    check_eq(v.ack, isn + 1 + sizeof req, "确认值一致");
}

CVMT_CASE(nat_tcp_segments) {
    fixture f;
    constexpr std::uint32_t isn = 0x4000'0000;
    const std::uint32_t base = handshake(f, 0x0808'0808, 40'000, 80, isn);

    // 宿主一口气给 4096 字节：必须按 MSS 切段，一段都不能丢
    std::vector<std::uint8_t> blob(4096);
    for (std::size_t i = 0; i < blob.size(); ++i)
        blob[i] = static_cast<std::uint8_t>(i * 7 + i / 251);
    f.host.conns[0]->from_app.push_back(blob);
    f.tick(1);
    f.nat.pump();

    std::vector<std::uint8_t> got;
    std::uint32_t expect_seq = base;
    while (f.has_frame()) {
        const std::vector<std::uint8_t> fr = f.pull();
        check(fr.size() <= nat_t::frame_cap, "帧长不得超限");
        const tcp_view v = parse_tcp(fr);
        check_eq(v.seq, expect_seq, "段序号连续");
        check(v.plen <= nat_t::mss, "段长不得超 MSS");
        got.insert(got.end(), v.payload, v.payload + v.plen);
        expect_seq += v.plen;
    }
    check_eq(got.size(), blob.size(), "字节总数一致");
    check(std::memcmp(got.data(), blob.data(), blob.size()) == 0, "内容逐字节一致");
}

CVMT_CASE(nat_tcp_retx) {
    fixture f;
    constexpr std::uint32_t isn = 0x5000'0000;
    const std::uint32_t base = handshake(f, 0x0808'0808, 40'000, 80, isn);

    std::vector<std::uint8_t> blob(3000, 0xAB);
    f.host.conns[0]->from_app.push_back(blob);
    f.tick(1);
    f.nat.pump();
    check(f.has_frame(), "数据应发出");
    const tcp_view first = parse_tcp(f.pull());
    while (f.has_frame()) // 其余段清掉，只留重传要看的
        f.pull();

    // guest 不确认，RTO 到点重传队首
    f.tick(nat_t::rto);
    f.nat.pump();
    check(f.has_frame(), "RTO 应触发重传");
    const tcp_view rt = parse_tcp(f.pull());
    check_eq(rt.seq, first.seq, "重传从队首起");
    check_eq(rt.seq, base, "队首即发送基址");

    // guest 确认全部：重传停止
    f.feed(tcp_frame(0x0808'0808, 40'000, 80, isn + 1,
                     base + static_cast<std::uint32_t>(blob.size()),
                     0x10, 0xFFFF, nullptr, 0));
    f.tick(nat_t::rto);
    f.nat.pump();
    check(!f.has_frame(), "确认之后不应再重传");
}

CVMT_CASE(nat_tcp_window) {
    fixture f;
    constexpr std::uint32_t isn = 0x6000'0000;
    const std::uint32_t base = handshake(f, 0x0808'0808, 40'000, 80, isn);

    std::vector<std::uint8_t> blob(1000, 0xCD);

    // 先把窗口压到 100，再让宿主出数据
    f.feed(tcp_frame(0x0808'0808, 40'000, 80, isn + 1, base, 0x10, 100, nullptr, 0));
    check(!f.has_frame(), "无数据无回应");
    f.host.conns[0]->from_app.push_back(blob);
    f.tick(1);
    f.nat.pump();
    check(f.has_frame(), "窗口内数据应发出");
    {
        const tcp_view v = parse_tcp(f.pull());
        check_eq(v.plen, 100u, "只发窗口允许的量");
        check_eq(v.seq, base, "从基址起");
    }
    f.tick(1);
    f.nat.pump();
    check(!f.has_frame(), "窗口用尽不应再发");

    // 窗口为零：等着
    f.feed(tcp_frame(0x0808'0808, 40'000, 80, isn + 1, base + 100, 0x10, 0, nullptr, 0));
    f.tick(1);
    f.nat.pump();
    check(!f.has_frame(), "零窗口不应发");

    // 窗口重开：剩余 900 一次走
    f.feed(tcp_frame(0x0808'0808, 40'000, 80, isn + 1, base + 100, 0x10, 900, nullptr, 0));
    check(f.has_frame(), "窗口重开应继续发");
    const tcp_view v = parse_tcp(f.pull());
    check_eq(v.plen, 900u, "剩余字节全部发出");
    check_eq(v.seq, base + 100, "序号衔接");
}

CVMT_CASE(nat_udp_forward) {
    fixture f;
    // guest → 1.2.3.4:5353 的 UDP：应转给宿主套接字
    const std::uint8_t msg[] = "query";
    std::vector<std::uint8_t> frame(14);
    std::memcpy(frame.data(), kGwMac, 6);
    std::memcpy(frame.data() + 6, kGuestMac, 6);
    put16(frame.data() + 12, 0x0800);
    ip_udp(frame, kGuest, 0x0102'0304, 5000, 5353, msg, sizeof msg);
    f.feed(frame);

    check_eq(f.host.udp_sent.size(), std::size_t{1}, "应有一个宿主套接字转发");
    check_eq(f.host.udp_sent[0].dst, 0x0102'0304u, "目的地原样");
    check_eq(f.host.udp_sent[0].dport, 5353u, "端口原样");
    check(std::memcmp(f.host.udp_sent[0].data.data(), msg, sizeof msg) == 0,
          "载荷原样");
    check(!f.has_frame(), "转发方向无回帧");

    // 宿主收到应答：按流反查封帧发回 guest
    f.host.udps[0]->replies.push_back({0x0102'0304, 5353,
                                       std::vector<std::uint8_t>({'y', 'o'})});
    f.tick(1);
    f.nat.pump();
    check(f.has_frame(), "应答应封帧发回");
    const std::vector<std::uint8_t> r = f.pull();
    const std::uint8_t* h = r.data() + 14;
    check_eq(get32(h + 12), 0x0102'0304u, "源 IP 是真实对端");
    check_eq(get32(h + 16), kGuest, "目的 IP 是 guest");
    const std::uint8_t* u = h + 20;
    check_eq(get16(u), 5353u, "源端口");
    check_eq(get16(u + 2), 5000u, "目的端口回 guest");
    check(std::memcmp(u + 8, "yo", 2) == 0, "载荷原样");
}

CVMT_CASE(nat_icmp_gateway) {
    fixture f;
    f.feed(icmp_frame(kGw, 0x0700, 1, "", 0));
    check(f.has_frame(), "网关 echo 应有应答");
    const std::vector<std::uint8_t> r = f.pull();
    auto [pl, plen] = ip_payload(r);
    check_eq(r.data()[14 + 9], 1u, "ICMP");
    check_eq(pl[0], 0u, "type 0 = echo reply");
    check_eq(get16(pl + 6), 1u, "identifier 原样");
    check(icmp_cksum_ok(pl, plen), "ICMP 校验和不带伪首部且自洽");
}

CVMT_CASE(nat_icmp_forward) {
    fixture f;
    // 外网 echo：经平台通道代发，回应还原 guest 的 id/seq 照回
    const char pay[] = "abcd";
    f.feed(icmp_frame(0x0808'0808, 0x1234, 7, pay, 4));
    check_eq(f.host.pings.size(), std::size_t{1}, "应有一次代发");
    check_eq(f.host.pings[0].dst, 0x0808'0808u, "代发目的地");
    check(std::memcmp(f.host.pings[0].data.data(), pay, 4) == 0, "载荷原样");
    check(!f.has_frame(), "回应未到前无帧");

    f.host.set_ping_reply(f.host.pings[0].seq, "EFGH", 4);
    f.tick(1);
    f.nat.pump();
    check(f.has_frame(), "回应应转回 guest");
    const std::vector<std::uint8_t> r = f.pull();
    const std::uint8_t* h = r.data() + 14;
    check_eq(get32(h + 12), 0x0808'0808u, "源 IP 是被 ping 的地址");
    check_eq(h[20], 0u, "type 0");
    check_eq(get16(h + 24), 0x1234u, "guest 的 identifier 原样");
    check_eq(get16(h + 26), 7u, "guest 的序号原样");
    check(std::memcmp(h + 28, "EFGH", 4) == 0, "回应载荷");
    check(icmp_cksum_ok(h + 20, 8 + 4), "代发 echo 的校验和不带伪首部");
}

CVMT_CASE(nat_icmp_unreachable) {
    fixture f{false}; // 平台没有 ICMP 通道
    f.feed(icmp_frame(0x0808'0808, 1, 1, "", 0));
    check(f.has_frame(), "通道不可用应回显式报错");
    const std::vector<std::uint8_t> r = f.pull();
    auto [pl, plen] = ip_payload(r);
    check_eq(pl[0], 3u, "type 3 = destination unreachable");
    check_eq(pl[1], 1u, "code 1 = host unreachable");
    check(icmp_cksum_ok(pl, plen), "unreachable 校验和不带伪首部");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
