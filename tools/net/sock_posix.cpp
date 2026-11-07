// POSIX 侧的 net_host 绑定：一个文件覆盖 Linux/macOS/WSL。
//
// 与 Windows 侧的 sock_win.cpp 实现同一组函数指针，差异只有句柄类型、
// 非阻塞开关与错误码，全部收在这里，库与 NAT 都看不到。
//
// 编译：g++ -std=c++23 -I include -c tools/net/sock_posix.cpp

#include <arpa/inet.h>
#include <cerrno>
#include <poll.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstring>

#include "cvm/net/host.hpp"

namespace cvm {
namespace {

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
    return h;
}

} // namespace cvm
