// POSIX 侧的 net_host 绑定：一个文件覆盖 Linux/macOS/WSL。
//
// 与 Windows 侧的 sock_win.cpp 实现同一组函数指针，差异只有句柄类型、
// 非阻塞开关与错误码，全部收在这里，库与 NAT 都看不到。
//
// 编译：g++ -std=c++23 -I include -c examples/linux-console/net/sock_posix.cpp

#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstring>
#include <vector>

#include "cvm2/host/network.hpp"

namespace cvm2 {
namespace {

    /// 文件级单例：ICMP ping socket 一进程一条。console 单实例，够用；
    /// 真要多实例时把它挪进 self 指着的状态结构即可
    struct icmp_state {
        int  fd    = -1;
        bool tried = false;
        bool has_stash = false;
        std::uint16_t stash_seq = 0;
        std::vector<std::uint8_t> stash; ///< 回应载荷（剥掉 ICMP 头）
    };
    icmp_state g_icmp;

    void fill_sa(sockaddr_in& sa, ip4 addr, std::uint16_t port) {
        std::memset(&sa, 0, sizeof sa);
        sa.sin_family      = AF_INET;
        sa.sin_port        = static_cast<std::uint16_t>((port >> 8) | (port << 8));
        const std::uint32_t n = ((addr & 0xFF) << 24) | ((addr & 0xFF00) << 8) |
                                ((addr >> 8) & 0xFF00) | (addr >> 24);
        std::memcpy(&sa.sin_addr, &n, 4);
    }

    net_handle udp_open_impl(void*) {
        const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
        if (fd < 0)
            return net_handle_none;
        sockaddr_in a{};
        fill_sa(a, 0, 0); // 绑随机端口：DNS 转发之外还要收应答
        if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
            ::close(fd);
            return net_handle_none;
        }
        return static_cast<net_handle>(fd);
    }

    int udp_sendto_impl(void*, net_handle h, const std::uint8_t* data, std::uint32_t len,
                        ip4 dst, std::uint16_t dport) {
        sockaddr_in a{};
        fill_sa(a, dst, dport);
        const ssize_t n =
            ::sendto(static_cast<int>(h), data, len, 0, reinterpret_cast<sockaddr*>(&a), sizeof a);
        return n < 0 ? -1 : static_cast<int>(n);
    }

    int udp_recvfrom_impl(void*, net_handle h, std::uint8_t* buf, std::uint32_t cap,
                          ip4* src, std::uint16_t* sport) {
        sockaddr_in a{};
        socklen_t   alen = sizeof a;
        const ssize_t n  = ::recvfrom(static_cast<int>(h), buf, cap, 0,
                                      reinterpret_cast<sockaddr*>(&a), &alen);
        if (n < 0)
            return -1;
        std::uint32_t raw = 0;
        std::memcpy(&raw, &a.sin_addr, 4);
        *src   = ((raw & 0xFF) << 24) | ((raw & 0xFF00) << 8) | ((raw >> 8) & 0xFF00) |
               (raw >> 24);
        const std::uint16_t p = static_cast<std::uint16_t>(a.sin_port);
        *sport = static_cast<std::uint16_t>((p >> 8) | (p << 8));
        return static_cast<int>(n);
    }

    void udp_close_impl(void*, net_handle h) {
        ::close(static_cast<int>(h));
    }

    net_handle tcp_connect_impl(void*, ip4 dst, std::uint16_t dport) {
        const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
        if (fd < 0)
            return net_handle_none;
        sockaddr_in a{};
        fill_sa(a, dst, dport);
        if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 && errno != EINPROGRESS) {
            ::close(fd);
            return net_handle_none;
        }
        return static_cast<net_handle>(fd);
    }

    int tcp_status_impl(void*, net_handle h) {
        pollfd p{static_cast<int>(h), POLLOUT, 0};
        if (::poll(&p, 1, 0) <= 0)
            return 0;
        int       err = 0;
        socklen_t el  = sizeof err;
        ::getsockopt(static_cast<int>(h), SOL_SOCKET, SO_ERROR, &err, &el);
        return err == 0 ? 1 : -1;
    }

    int tcp_send_impl(void*, net_handle h, const std::uint8_t* data, std::uint32_t len) {
        const ssize_t n = ::send(static_cast<int>(h), data, len, MSG_NOSIGNAL);
        if (n >= 0)
            return static_cast<int>(n);
        return errno == EAGAIN || errno == EWOULDBLOCK ? 0 : -1;
    }

    int tcp_recv_impl(void*, net_handle h, std::uint8_t* buf, std::uint32_t cap) {
        const ssize_t n = ::recv(static_cast<int>(h), buf, cap, 0);
        if (n > 0)
            return static_cast<int>(n);
        if (n == 0)
            return 0; // 对端关闭
        return errno == EAGAIN || errno == EWOULDBLOCK ? -1 : 0;
    }

    void tcp_close_impl(void*, net_handle h) {
        ::close(static_cast<int>(h));
    }

    bool resolve_impl(void*, const char* name, ip4* out) {
        addrinfo hint{};
        hint.ai_family = AF_INET;
        addrinfo* res  = nullptr;
        if (::getaddrinfo(name, nullptr, &hint, &res) != 0 || res == nullptr)
            return false;
        std::uint32_t raw = 0;
        std::memcpy(&raw, &reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr, 4);
        ::freeaddrinfo(res);
        *out = ((raw & 0xFF) << 24) | ((raw & 0xFF00) << 8) | ((raw >> 8) & 0xFF00) |
               (raw >> 24);
        return true;
    }

    // ---- ICMP：Linux 的 ping socket（SOCK_DGRAM + IPPROTO_ICMP）。----
    // 无特权可用，前提是 net.ipv4.ping_group_range 覆盖当前用户组；
    // 内核不给就开不出来，icmp_ping 返回 0，NAT 回退到不可达应答。
    // 回应按 seq 匹配：ping socket 会收到发给本进程的所有 echo 回应，
    // 杂音按序号滤掉或暂存，不冲掉正在等的那个。
    std::uint16_t get16h(const std::uint8_t* p) {
        return static_cast<std::uint16_t>(p[0] << 8 | p[1]);
    }

    net_handle icmp_ping_impl(void*, ip4 dst, std::uint16_t seq,
                              const std::uint8_t* data, std::uint32_t len) {
        if (!g_icmp.tried) {
            g_icmp.tried = true;
            g_icmp.fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, IPPROTO_ICMP);
        }
        if (g_icmp.fd < 0)
            return net_handle_none;
        // 自己铺 echo 包：type 8 code 0，校验和现场算（内核若重算也是
        // 同一个值，两边都对）
        std::vector<std::uint8_t> pkt(8 + len, 0);
        pkt[0] = 8;
        pkt[4] = static_cast<std::uint8_t>(seq >> 8);
        pkt[5] = static_cast<std::uint8_t>(seq);
        std::memcpy(pkt.data() + 8, data, len);
        std::uint32_t s = 0;
        for (std::size_t i = 0; i + 1 < pkt.size(); i += 2)
            s += get16h(pkt.data() + i);
        if (pkt.size() & 1)
            s += static_cast<std::uint16_t>(pkt.back() << 8);
        while (s >> 16)
            s = (s & 0xFFFF) + (s >> 16);
        const std::uint16_t sum = static_cast<std::uint16_t>(~s);
        pkt[2] = static_cast<std::uint8_t>(sum >> 8);
        pkt[3] = static_cast<std::uint8_t>(sum);
        sockaddr_in a{};
        fill_sa(a, dst, 0);
        if (::sendto(g_icmp.fd, pkt.data(), pkt.size(), 0,
                     reinterpret_cast<sockaddr*>(&a), sizeof a) < 0)
            return net_handle_none;
        return static_cast<net_handle>(seq);
    }

    int icmp_result_impl(void*, net_handle req, std::uint16_t seq,
                         std::uint8_t* buf, std::uint32_t cap) {
        if (req == net_handle_none)
            return -1;
        // 上回暂存的杂音恰好就是这一单的回应
        if (g_icmp.has_stash && g_icmp.stash_seq == seq) {
            g_icmp.has_stash = false;
            const std::uint32_t n = static_cast<std::uint32_t>(g_icmp.stash.size());
            if (n > cap)
                return -1;
            std::memcpy(buf, g_icmp.stash.data(), n);
            return static_cast<int>(n);
        }
        std::uint8_t tmp[2048];
        const ssize_t n = ::recvfrom(g_icmp.fd, tmp, sizeof tmp, 0, nullptr, nullptr);
        if (n <= 0)
            return errno == EAGAIN || errno == EWOULDBLOCK ? 0 : -1;
        // ping socket 的回包带着 IP 头，剥到 ICMP 头
        const std::uint8_t* p = tmp;
        unsigned m = static_cast<unsigned>(n);
        if (m >= 24 && (p[0] >> 4) == 4 && p[9] == 1) {
            const unsigned ihl = (p[0] & 0xF) * 4;
            if (ihl + 8 > m)
                return 0;
            p += ihl;
            m -= ihl;
        }
        if (m < 8 || p[0] != 0)
            return 0; // 不是 echo reply（可能是对端报错），忽略
        const std::uint16_t rseq = get16h(p + 6);
        const unsigned      dl   = m - 8;
        if (rseq != seq) {
            // 别人在等的回应：暂存一份（单槽，在途请求本来就不多）
            g_icmp.has_stash = true;
            g_icmp.stash_seq = rseq;
            g_icmp.stash.assign(p + 8, p + 8 + dl);
            return 0;
        }
        if (dl > cap)
            return -1;
        std::memcpy(buf, p + 8, dl);
        return static_cast<int>(dl);
    }

    void icmp_cancel_impl(void*, net_handle) {
        // ping socket 无在途对象，句柄只是序号本身
    }

} // namespace

net_host make_net_host() {
    net_host h{};
    h.self        = nullptr;
    h.udp_open    = &udp_open_impl;
    h.udp_sendto  = &udp_sendto_impl;
    h.udp_recvfrom = &udp_recvfrom_impl;
    h.udp_close   = &udp_close_impl;
    h.tcp_connect = &tcp_connect_impl;
    h.tcp_status  = &tcp_status_impl;
    h.tcp_send    = &tcp_send_impl;
    h.tcp_recv    = &tcp_recv_impl;
    h.tcp_close   = &tcp_close_impl;
    h.resolve     = &resolve_impl;
    h.icmp_ping   = &icmp_ping_impl;
    h.icmp_result = &icmp_result_impl;
    h.icmp_cancel = &icmp_cancel_impl;
    return h;
}

} // namespace cvm2
