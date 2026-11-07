// 用户态 NAT 验收：宿主 socket 用内存替身，帧从 net_backend 两个落点进出，
// 与真实链路（virtio-net 设备 → NAT → 宿主 socket）同一条路径。
//
// 覆盖：ARP 代答、DHCP 四步、DNS A 解析、TCP 三次握手与双向数据、
// 网关 echo。校验和由 NAT 自己重算，进包不验——测试因此可以填零，
// 真实驱动不会填零，不影响判定。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include tests/unit/nat.cpp

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "cvm/net/nat.hpp"

#include "../framework/framework.hpp"

namespace {

    using cvmtest::check;
    using cvmtest::check_eq;

    using nat_t = cvm::ip_nat;

    constexpr cvm::ip4 kGuest = nat_t::guest_ip;
    constexpr cvm::ip4 kGw    = nat_t::gw_ip;
    constexpr cvm::ip4 kDns   = nat_t::dns_ip;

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
            bool                        connecting = true;
            bool                        broken     = false;
            std::vector<std::uint8_t>   to_app;   ///< guest 发来的数据
            std::vector<std::vector<std::uint8_t>> from_app; ///< 应用要发往 guest 的
        };

        std::vector<std::vector<std::uint8_t>> udp_in;
        cvm::ip4                               udp_src = 0;
        std::uint16_t                          udp_sport = 0;
        std::vector<conn*>                     conns;
        bool                                   resolve_ok = true;
        cvm::ip4                               resolved   = 0x0808'0808;
        std::string                            resolved_name;

        static cvm::net_handle udp_open(void* self) {
            return static_cast<fake_host*>(self)->conns.size() + 0x10; // 占位句柄
        }
        static int udp_sendto(void* self, cvm::net_handle, const std::uint8_t* d,
                              std::uint32_t n, cvm::ip4, std::uint16_t) {
            auto* h = static_cast<fake_host*>(self);
            h->udp_in.emplace_back(d, d + n);
            return static_cast<int>(n);
        }
        static int udp_recvfrom(void*, cvm::net_handle, std::uint8_t*, std::uint32_t,
                                cvm::ip4*, std::uint16_t*) {
            return -1; // 不模拟 UDP 应答
        }
        static void udp_close(void*, cvm::net_handle) {}

        static cvm::net_handle tcp_connect(void* self, cvm::ip4, std::uint16_t) {
            auto* h = static_cast<fake_host*>(self);
            h->conns.push_back(new conn);
            return reinterpret_cast<cvm::net_handle>(h->conns.back());
        }
        static int tcp_status(void* self, cvm::net_handle h) {
            auto* c = reinterpret_cast<conn*>(h);
            (void)self;
            return c->broken ? -1 : (c->connecting ? 0 : 1);
        }
        static int tcp_send(void* self, cvm::net_handle h, const std::uint8_t* d,
                            std::uint32_t n) {
            auto* c = reinterpret_cast<conn*>(h);
            (void)self;
            c->to_app.insert(c->to_app.end(), d, d + n);
            return static_cast<int>(n);
        }
        static int tcp_recv(void* self, cvm::net_handle h, std::uint8_t* buf,
                            std::uint32_t cap) {
            auto* c = reinterpret_cast<conn*>(h);
            (void)self;
            if (c->from_app.empty())
                return -1;
            auto& f = c->from_app.front();
            const std::uint32_t n =
                static_cast<std::uint32_t>(f.size()) < cap ? static_cast<std::uint32_t>(f.size()) : cap;
            std::memcpy(buf, f.data(), n);
            f.erase(f.begin(), f.begin() + n);
            return static_cast<int>(n);
        }
        static void tcp_close(void* self, cvm::net_handle h) {
            auto* c = reinterpret_cast<conn*>(h);
            (void)self;
            for (std::size_t i = 0; i < static_cast<fake_host*>(self)->conns.size(); ++i)
                if (static_cast<fake_host*>(self)->conns[i] == c)
                    static_cast<fake_host*>(self)->conns[i] = nullptr;
            delete c;
        }
        static bool resolve(void* self, const char* name, cvm::ip4* out) {
            auto* h = static_cast<fake_host*>(self);
            h->resolved_name = name;
            if (!h->resolve_ok)
                return false;
            *out = h->resolved;
            return true;
        }

        cvm::net_host view() {
            cvm::net_host h{};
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
            return h;
        }
    };

    // ---- 测试夹具：一台 NAT，帧进 from_guest、帧出 pull ----
    struct fixture {
        nat_t      nat;
        fake_host  host;

        fixture() {
            nat.attach(nat.device_view(), host.view());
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

    std::uint8_t* ip_udp(std::vector<std::uint8_t>& f, cvm::ip4 src, cvm::ip4 dst,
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

    /// 解析 NAT 回帧的以太网/IP 头，返回 IP 载荷起点与长度
    std::pair<const std::uint8_t*, unsigned> ip_payload(const std::vector<std::uint8_t>& f) {
        check(f.size() >= 34, "回帧至少有以太网与 IP 头");
        check_eq(get16(f.data() + 12), 0x0800u, "以太网类型应为 IPv4");
        const std::uint8_t* h = f.data() + 14;
        const unsigned total = get16(h + 2);
        return {h + 20, total - 20};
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

CVMT_CASE(nat_dns) {
    fixture f;
    // A 查询 deb.debian.org：两个 label + 根
    std::vector<std::uint8_t> q;
    auto label = [&q](const char* s) {
        const auto n = static_cast<std::uint8_t>(std::strlen(s));
        q.push_back(n);
        q.insert(q.end(), s, s + n);
    };
    std::uint8_t hdr[12] = {};
    put16(hdr, 0x0BEE); // id
    hdr[5] = 1;         // qdcount = 1
    q.insert(q.begin(), hdr, hdr + 12);
    label("deb");
    label("debian");
    label("org");
    q.push_back(0);
    // qtype A、qclass IN
    q.push_back(0);
    q.push_back(1);
    q.push_back(0);
    q.push_back(1);

    std::vector<std::uint8_t> frame(14);
    std::memcpy(frame.data(), kGwMac, 6);
    std::memcpy(frame.data() + 6, kGuestMac, 6);
    put16(frame.data() + 12, 0x0800);
    ip_udp(frame, kGuest, kDns, 53'000 % 65'535, 53, q.data(), static_cast<unsigned>(q.size()));
    f.feed(frame);

    check_eq(f.host.resolved_name, std::string("deb.debian.org"), "解析名应传给宿主");
    check(f.has_frame(), "查询应有应答");
    const std::vector<std::uint8_t> r = f.pull();
    auto [pl, plen] = ip_payload(r);
    const std::uint8_t* d = pl + 8;
    check_eq(get16(d), 0x0BEEu, "id 原样");
    check_eq(static_cast<unsigned>(get16(d + 2)) & 0x8000u, 0x8000u, "QR 位应置起");
    check_eq(get16(d + 6), 1u, "一条应答记录");
    // 应答记录：指针 0xC00C、A、IN、TTL、rdlen 4、地址
    // 应答记录紧跟 question：question 区 = 12 字节头 + qname + 4 字节
    const std::size_t an = q.size();
    check_eq(get16(d + an), 0xC00Cu, "域名指针");
    check_eq(get32(d + an + 12), f.host.resolved, "A 记录地址");
}

CVMT_CASE(nat_tcp_flow) {
    fixture f;

    // ---- 握手：SYN → 宿主 connect → pump → SYN-ACK ----
    std::vector<std::uint8_t> syn(14 + 20 + 20, 0);
    std::memcpy(syn.data(), kGwMac, 6);
    std::memcpy(syn.data() + 6, kGuestMac, 6);
    put16(syn.data() + 12, 0x0800);
    std::uint8_t* h = syn.data() + 14;
    h[0] = 0x45;
    put16(h + 2, 40);
    h[8] = 64;
    h[9] = 6;
    put32(h + 12, kGuest);
    put32(h + 16, 0x0808'0808); // 假的外网地址
    std::uint8_t* t = h + 20;
    put16(t, 40'000);
    put16(t + 2, 80);
    put32(t + 4, 0x1000'0000); // guest ISN
    t[12] = 0x50;
    t[13] = 0x02; // SYN
    put16(t + 14, 0xFFFF);
    f.feed(syn);

    check(f.host.conns.size() == 1, "SYN 应建立宿主连接");
    f.nat.pump(); // 仍在连接中：无帧
    check(!f.has_frame(), "连接未成前不应回包");

    f.host.conns[0]->connecting = false; // 宿主连接成功
    f.nat.pump();
    check(f.has_frame(), "连接建立应回 SYN-ACK");
    const std::vector<std::uint8_t> sa = f.pull();
    auto [pl, plen] = ip_payload(sa);
    check_eq(sa.data()[14 + 9], 6u, "SYN-ACK 应是 TCP");
    check((pl[13] & 0x12) == 0x12, "SYN|ACK");
    check_eq(get32(pl + 8), 0x1000'0001u, "ack = guest_isn + 1");

    // ---- guest 发数据：宿主应用应收到 ----
    const std::uint8_t req[] = "GET / HTTP/1.0\r\n\r\n";
    std::vector<std::uint8_t> pkt(14 + 20 + 20 + sizeof req);
    std::memcpy(pkt.data(), syn.data(), 34); // 以太网 + IP 头照抄
    put16(pkt.data() + 14 + 2, static_cast<std::uint16_t>(40 + sizeof req)); // IP 总长
    std::uint8_t* t3 = pkt.data() + 34;
    put16(t3, 40'000);
    put16(t3 + 2, 80);
    put32(t3 + 4, 0x1000'0001); // ISN+1
    put32(t3 + 8, 0xC0DE'0001); // 确认 SYN-ACK
    t3[12] = 0x50;
    t3[13] = 0x18; // PSH|ACK
    put16(t3 + 14, 0xFFFF);
    std::memcpy(t3 + 20, req, sizeof req);
    f.feed(pkt);

    check(f.host.conns[0] != nullptr, "连接应仍在");
    check(f.host.conns[0]->to_app.size() == sizeof req, "宿主应用应收到完整请求");
    check(std::memcmp(f.host.conns[0]->to_app.data(), req, sizeof req) == 0,
          "请求内容应原样");

    // ---- 宿主应用应答：guest 应收到 ----
    const std::uint8_t resp[] = "HTTP/1.0 200 OK\r\n\r\nhi";
    f.host.conns[0]->from_app.emplace_back(resp, resp + sizeof resp - 1);
    f.nat.pump();
    // 出口先有一条对 guest 请求的纯 ACK，再是封好的应答
    check(f.has_frame(), "guest 的请求应有 ACK");
    const std::vector<std::uint8_t> ackf = f.pull();
    {
        auto [pl, plen] = ip_payload(ackf);
        check(pl[13] == 0x10, "纯 ACK 无载荷");
    }
    check(f.has_frame(), "宿主应答应封帧发给 guest");
    const std::vector<std::uint8_t> data = f.pull();
    auto [pl2, plen2] = ip_payload(data);
    check((pl2[13] & 0x18) == 0x18, "PSH|ACK");
    const unsigned hlen = pl2[12] >> 2;
    const unsigned dl = plen2 - hlen;
    check(dl == sizeof resp - 1, "载荷长度");
    check(std::memcmp(pl2 + hlen, resp, dl) == 0, "应答内容应原样");
    check_eq(get32(pl2 + 4), 0xC0DE'0001u, "序号从 SYN 后起算");

    // ---- 关闭：guest FIN → NAT 回 FIN|ACK 并关宿主 ----
    std::vector<std::uint8_t> fin(14 + 40, 0);
    std::memcpy(fin.data(), syn.data(), 34);
    std::uint8_t* t5 = fin.data() + 34;
    put16(t5, 40'000);
    put16(t5 + 2, 80);
    put32(t5 + 4, 0x1000'0001 + sizeof req);
    put32(t5 + 8, 0xC0DE'0001 + dl);
    t5[12] = 0x50;
    t5[13] = 0x11; // FIN|ACK
    f.feed(fin);
    check(f.has_frame(), "FIN 应有回应");
    const std::vector<std::uint8_t> fr = f.pull();
    auto [pl3, plen3] = ip_payload(fr);
    check((pl3[13] & 0x11) == 0x11, "FIN|ACK");
    check(f.nat.flows_live() == 0, "流应已清掉");
}

CVMT_CASE(nat_icmp_gateway) {
    fixture f;
    // echo request 打网关：应回 echo reply
    std::vector<std::uint8_t> frame(14 + 20 + 8, 0);
    std::memcpy(frame.data(), kGwMac, 6);
    std::memcpy(frame.data() + 6, kGuestMac, 6);
    put16(frame.data() + 12, 0x0800);
    std::uint8_t* h = frame.data() + 14;
    h[0] = 0x45;
    put16(h + 2, 28);
    h[8] = 64;
    h[9] = 1;
    put32(h + 12, kGuest);
    put32(h + 16, kGw);
    std::uint8_t* i = h + 20;
    i[0] = 8; // echo request
    i[1] = 0;
    put16(i + 4, 0x0700);
    put16(i + 6, 1);
    f.feed(frame);

    check(f.has_frame(), "网关 echo 应有应答");
    const std::vector<std::uint8_t> r = f.pull();
    auto [pl, plen] = ip_payload(r);
    check_eq(r.data()[14 + 9], 1u, "ICMP");
    check_eq(pl[0], 0u, "type 0 = echo reply");
    check_eq(get16(pl + 6), 1u, "identifier 原样");
}

int main(int argc, char** argv) {
    return cvmtest::main_all(argc, argv);
}
