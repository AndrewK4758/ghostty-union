#include "ghostty_union_net_ws/NativeSocket.h"

#include <algorithm>
#include <cerrno>
#include <limits>
#include <mutex>

#ifdef _WIN32
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace ghostty_union::net_ws {

#ifndef _WIN32
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#endif

void ensureWinsockInitialized() noexcept {
#ifdef _WIN32
    static std::once_flag flag;
    std::call_once(flag, []() {
        WSADATA wsa{};
        (void)::WSAStartup(MAKEWORD(2, 2), &wsa);
    });
#endif
}

bool setSocketNonBlockingCloexec(NativeSocketHandle s, bool tcp_nodelay) noexcept {
#ifdef _WIN32
    if (s == INVALID_SOCKET) return false;
    u_long mode = 1;
    if (::ioctlsocket(s, FIONBIO, &mode) != 0) return false;
    if (tcp_nodelay) {
        int one = 1;
        (void)::setsockopt(s, IPPROTO_TCP, TCP_NODELAY,
                           reinterpret_cast<const char *>(&one), sizeof(one));
    }
    return true;
#else
    if (s < 0) return false;
    const int flags = ::fcntl(s, F_GETFL, 0);
    if (flags < 0 || ::fcntl(s, F_SETFL, flags | O_NONBLOCK) != 0) {
        return false;
    }
    const int fd_flags = ::fcntl(s, F_GETFD, 0);
    if (fd_flags < 0 || ::fcntl(s, F_SETFD, fd_flags | FD_CLOEXEC) != 0) {
        return false;
    }
    int one = 1;
#if defined(SO_NOSIGPIPE)
    (void)::setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    if (tcp_nodelay) {
        (void)::setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    }
    return true;
#endif
}

bool isSocketWouldBlock() noexcept {
#ifdef _WIN32
    const int e = ::WSAGetLastError();
    return e == WSAEWOULDBLOCK;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK;
#endif
}

void closeNativeSocket(NativeSocketHandle s) noexcept {
#ifdef _WIN32
    if (s != INVALID_SOCKET) ::closesocket(s);
#else
    if (s >= 0) ::close(s);
#endif
}

ptrdiff_t nativeSocketSend(NativeSocketHandle s, const void *buf, size_t len) noexcept {
#ifdef _WIN32
    const size_t clamped =
        std::min<size_t>(len, static_cast<size_t>(std::numeric_limits<int>::max()));
    return static_cast<ptrdiff_t>(
        ::send(s, static_cast<const char *>(buf), static_cast<int>(clamped), 0));
#else
    return static_cast<ptrdiff_t>(::send(s, buf, len, MSG_NOSIGNAL));
#endif
}

ptrdiff_t nativeSocketRecv(NativeSocketHandle s, void *buf, size_t len) noexcept {
#ifdef _WIN32
    const size_t clamped =
        std::min<size_t>(len, static_cast<size_t>(std::numeric_limits<int>::max()));
    return static_cast<ptrdiff_t>(
        ::recv(s, static_cast<char *>(buf), static_cast<int>(clamped), 0));
#else
    return static_cast<ptrdiff_t>(::recv(s, buf, len, 0));
#endif
}

int dialNonBlockingTcp(const std::string &host, uint16_t port, bool &out_connected_now) {
    out_connected_now = false;
    ensureWinsockInitialized();

    struct addrinfo hints {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = nullptr;
    const std::string port_s = std::to_string(port);
    if (::getaddrinfo(host.c_str(), port_s.c_str(), &hints, &res) != 0 || !res) {
        return -1;
    }

    int sock = -1;
    for (struct addrinfo *it = res; it != nullptr; it = it->ai_next) {
#ifdef _WIN32
        const SOCKET raw = ::socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (raw == INVALID_SOCKET) continue;
        if (raw > static_cast<SOCKET>(std::numeric_limits<int>::max())) {
            ::closesocket(raw);
            continue;
        }
        if (!setSocketNonBlockingCloexec(raw, false)) {
            ::closesocket(raw);
            continue;
        }
        sock = static_cast<int>(raw);
        const int crc = ::connect(raw, it->ai_addr, static_cast<int>(it->ai_addrlen));
        if (crc == 0) {
            out_connected_now = true;
            break;
        }
        const int werr = ::WSAGetLastError();
        if (werr == WSAEWOULDBLOCK || werr == WSAEINPROGRESS) break;
        ::closesocket(raw);
        sock = -1;
#else
        const int raw = static_cast<int>(
            ::socket(it->ai_family, it->ai_socktype, it->ai_protocol));
        if (raw < 0) continue;
        if (!setSocketNonBlockingCloexec(raw, false)) {
            ::close(raw);
            continue;
        }
        sock = raw;
        const int crc = ::connect(sock, it->ai_addr, it->ai_addrlen);
        if (crc == 0) {
            out_connected_now = true;
            break;
        }
        if (errno == EINPROGRESS) break;
        ::close(sock);
        sock = -1;
#endif
    }
    ::freeaddrinfo(res);
    return sock;
}

} // namespace ghostty_union::net_ws
