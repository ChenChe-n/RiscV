// Windows 侧的 net_host 绑定（winsock2）。
//
// 与 sock_posix.cpp 实现同一组函数指针。三处平台差异都收在这里：
// 进程一次 WSAStartup（静态标记保证）、closesocket、ioctlsocket(FIONBIO)。
// 错误码统一翻译成接口约定的三态，调用方（NAT）看到的与 POSIX 完全一致。
//
// 编译：cl /std:c++20 /EHsc /I include /c examples/linux-console/net/sock_win.cpp

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>

#include <cstring>
#include <vector>

#include "cvm2/host/network.hpp"

// 只给 MSVC：MinGW 不认这条 pragma，警告即错误下会直接编译失败；
// 换编译器时导入库由命令行显式给出，链接结果不变
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "iphlpapi.lib")
#endif

namespace cvm2 {
namespace {

    /// WSAStartup 进程一次；放在首次 make_net_host 里而不是静态初始化，
    /// 避免静态顺序问题
    bool wsa_ready() {
        static const bool ok = [] {
            WSADATA d;
            return ::WSAStartup(MAKEWORD(2, 2), &d) == 0;
        }();
        return ok;
    }

    void fill_sa(sockaddr_in& sa, ip4 addr, std::uint16_t port) {
        std::memset(&sa, 0, sizeof sa);
        sa.sin_family = AF_INET;
        // 宿主序 → 网络序，用交换而不是 htons 的宏
        sa.sin_port = static_cast<USHORT>((port >> 8) | (port << 8));
        const std::uint32_t n = ((addr & 0xFF) << 24) | ((addr & 0xFF00) << 8) |
                                ((addr >> 8) & 0xFF00) | (addr >> 24);
        std::memcpy(&sa.sin_addr, &n, 4);
    }

    net_handle udp_open_impl(void*) {
        if (!wsa_ready())
            return net_handle_none;
        const SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET)
            return net_handle_none;
        u_long nonblock = 1;
        ::ioctlsocket(s, FIONBIO, &nonblock);
        sockaddr_in a{};
        fill_sa(a, 0, 0); // 绑随机端口
        if (::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
            ::closesocket(s);
            return net_handle_none;
        }
        return static_cast<net_handle>(s);
    }

    int udp_sendto_impl(void*, net_handle h, const std::uint8_t* data, std::uint32_t len,
                        ip4 dst, std::uint16_t dport) {
        sockaddr_in a{};
        fill_sa(a, dst, dport);
        const int n = ::sendto(static_cast<SOCKET>(h), reinterpret_cast<const char*>(data),
                               static_cast<int>(len), 0, reinterpret_cast<sockaddr*>(&a),
                               sizeof a);
        return n < 0 ? -1 : n;
    }

    int udp_recvfrom_impl(void*, net_handle h, std::uint8_t* buf, std::uint32_t cap,
                          ip4* src, std::uint16_t* sport) {
        sockaddr_in a{};
        int alen = sizeof a;
        const int n = ::recvfrom(static_cast<SOCKET>(h), reinterpret_cast<char*>(buf),
                                 static_cast<int>(cap), 0, reinterpret_cast<sockaddr*>(&a),
                                 &alen);
        if (n < 0)
            return -1;
        std::uint32_t raw = 0;
        std::memcpy(&raw, &a.sin_addr, 4);
        *src   = ((raw & 0xFF) << 24) | ((raw & 0xFF00) << 8) | ((raw >> 8) & 0xFF00) |
               (raw >> 24);
        const USHORT p = a.sin_port;
        *sport = static_cast<std::uint16_t>((p >> 8) | (p << 8));
        return n;
    }

    void udp_close_impl(void*, net_handle h) {
        ::closesocket(static_cast<SOCKET>(h));
    }

    net_handle tcp_connect_impl(void*, ip4 dst, std::uint16_t dport) {
        if (!wsa_ready())
            return net_handle_none;
        const SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET)
            return net_handle_none;
        u_long nonblock = 1;
        ::ioctlsocket(s, FIONBIO, &nonblock);
        sockaddr_in a{};
        fill_sa(a, dst, dport);
        if (::connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 &&
            ::WSAGetLastError() != WSAEWOULDBLOCK) {
            ::closesocket(s);
            return net_handle_none;
        }
        return static_cast<net_handle>(s);
    }

    int tcp_status_impl(void*, net_handle h) {
        fd_set w;
        FD_ZERO(&w);
        FD_SET(static_cast<SOCKET>(h), &w);
        timeval z{0, 0};
        if (::select(0, nullptr, &w, nullptr, &z) <= 0)
            return 0;
        // 非阻塞 connect 失败也会报可写，必须用 SO_ERROR 区分——
        // 这是 Windows 上出了名的坑
        int err = 0;
        int el  = sizeof err;
        ::getsockopt(static_cast<SOCKET>(h), SOL_SOCKET, SO_ERROR,
                     reinterpret_cast<char*>(&err), &el);
        return err == 0 ? 1 : -1;
    }

    int tcp_send_impl(void*, net_handle h, const std::uint8_t* data, std::uint32_t len) {
        const int n = ::send(static_cast<SOCKET>(h), reinterpret_cast<const char*>(data),
                             static_cast<int>(len), 0);
        if (n >= 0)
            return n;
        const int e = ::WSAGetLastError();
        return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS ? 0 : -1;
    }

    int tcp_recv_impl(void*, net_handle h, std::uint8_t* buf, std::uint32_t cap) {
        const int n = ::recv(static_cast<SOCKET>(h), reinterpret_cast<char*>(buf),
                             static_cast<int>(cap), 0);
        if (n > 0)
            return n;
        if (n == 0)
            return 0; // 对端关闭
        const int e = ::WSAGetLastError();
        return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS ? -1 : 0;
    }

    void tcp_close_impl(void*, net_handle h) {
        ::closesocket(static_cast<SOCKET>(h));
    }

    bool resolve_impl(void*, const char* name, ip4* out) {
        if (!wsa_ready())
            return false;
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

    // ---- ICMP：IcmpSendEcho2 异步事件。一次请求一个事件句柄与一份
    // 应答缓冲（IcmpSendEcho2 的应答缓冲必须活到完成），句柄就是请求
    // 结构指针；结果按 NAT 分配的 seq 由 NAT 侧匹配，这里只管收发。
    // IcmpCreateFile 的句柄留到进程结束，console 单实例可接受。----
    struct icmp_req {
        HANDLE               ev    = nullptr;
        std::vector<std::uint8_t> reply;
        bool                 done  = false;
    };

    net_handle icmp_ping_impl(void*, ip4 dst, std::uint16_t seq,
                              const std::uint8_t* data, std::uint32_t len) {
        (void)seq;
        const HANDLE h = ::IcmpCreateFile();
        if (h == INVALID_HANDLE_VALUE || h == nullptr)
            return net_handle_none;
        auto* r = new icmp_req;
        r->ev = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
        r->reply.resize(sizeof(ICMP_ECHO_REPLY) + len + 32);
        const std::uint32_t nbo = ((dst & 0xFF) << 24) | ((dst & 0xFF00) << 8) |
                                  ((dst >> 8) & 0xFF00) | (dst >> 24);
        const DWORD n = ::IcmpSendEcho2(h, r->ev, nullptr, nullptr, nbo,
                                        const_cast<std::uint8_t*>(data),
                                        static_cast<WORD>(len), nullptr,
                                        r->reply.data(),
                                        static_cast<DWORD>(r->reply.size()), 0);
        if (n != 0) {
            r->done = true; // 同步完成，不用等事件
        } else if (::GetLastError() != ERROR_IO_PENDING) {
            if (r->ev != nullptr)
                ::CloseHandle(r->ev);
            delete r;
            return net_handle_none;
        }
        return reinterpret_cast<net_handle>(r);
    }

    int icmp_result_impl(void*, net_handle req, std::uint16_t seq,
                         std::uint8_t* buf, std::uint32_t cap) {
        (void)seq;
        auto* r = reinterpret_cast<icmp_req*>(req);
        if (r == nullptr)
            return -1;
        if (!r->done) {
            if (::WaitForSingleObject(r->ev, 0) != WAIT_OBJECT_0)
                return 0; // 还在路上
            r->done = true;
        }
        if (::IcmpParseReplies(r->reply.data(), 0) == 0)
            return -1; // 超时或网络错误
        const auto* e = reinterpret_cast<const ICMP_ECHO_REPLY*>(r->reply.data());
        if (e->Status != IP_SUCCESS)
            return -1;
        const std::uint32_t n = e->DataSize;
        if (n > cap)
            return -1;
        if (n != 0)
            std::memcpy(buf, e->Data, n);
        return static_cast<int>(n);
    }

    void icmp_cancel_impl(void*, net_handle req) {
        auto* r = reinterpret_cast<icmp_req*>(req);
        if (r == nullptr)
            return;
        if (r->ev != nullptr)
            ::CloseHandle(r->ev);
        delete r;
    }

} // namespace

net_host make_net_host() {
    net_host h{};
    h.self         = nullptr;
    h.udp_open     = &udp_open_impl;
    h.udp_sendto   = &udp_sendto_impl;
    h.udp_recvfrom = &udp_recvfrom_impl;
    h.udp_close    = &udp_close_impl;
    h.tcp_connect  = &tcp_connect_impl;
    h.tcp_status   = &tcp_status_impl;
    h.tcp_send     = &tcp_send_impl;
    h.tcp_recv     = &tcp_recv_impl;
    h.tcp_close    = &tcp_close_impl;
    h.resolve      = &resolve_impl;
    h.icmp_ping    = &icmp_ping_impl;
    h.icmp_result  = &icmp_result_impl;
    h.icmp_cancel  = &icmp_cancel_impl;
    return h;
}

} // namespace cvm2
