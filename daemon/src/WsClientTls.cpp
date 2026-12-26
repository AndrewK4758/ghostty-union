#include "WsClientCodec.h"

#include <cerrno>

#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#else
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

namespace ghostty_union::daemon::ws_detail {

namespace {

bool isIpLiteral(const std::string &host) noexcept {
    in_addr v4{};
    in6_addr v6{};
    return ::inet_pton(AF_INET, host.c_str(), &v4) == 1 ||
           ::inet_pton(AF_INET6, host.c_str(), &v6) == 1;
}

} // namespace

void closePlatformSocket(int sock) noexcept {
    if (sock < 0) return;
#ifndef _WIN32
    ::close(sock);
#else
    ::closesocket(sock);
#endif
}

int dialNonBlockingTcp(const std::string &host, uint16_t port, bool &out_connected_now) {
    out_connected_now = false;
    struct addrinfo hints {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = nullptr;
    const std::string port_s = std::to_string(port);
    if (::getaddrinfo(host.c_str(), port_s.c_str(), &hints, &res) != 0 || !res) return -1;

    int sock = -1;
    for (struct addrinfo *it = res; it != nullptr; it = it->ai_next) {
        sock = static_cast<int>(::socket(it->ai_family, it->ai_socktype, it->ai_protocol));
        if (sock < 0) continue;
#ifndef _WIN32
        ::fcntl(sock, F_SETFD, FD_CLOEXEC);
#if defined(SO_NOSIGPIPE)
        int one = 1;
        (void)::setsockopt(sock, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
        const int flags = ::fcntl(sock, F_GETFL, 0);
        if (flags >= 0) ::fcntl(sock, F_SETFL, flags | O_NONBLOCK);
#endif
        const int crc = ::connect(sock, it->ai_addr, it->ai_addrlen);
        if (crc == 0) { out_connected_now = true; break; }
        if (errno == EINPROGRESS) break;
        closePlatformSocket(sock);
        sock = -1;
    }
    ::freeaddrinfo(res);
    return sock;
}

bool initVerifiedTlsSocket(int fd,
                           const std::string &host,
                           SSL_CTX *&out_ctx,
                           SSL *&out_ssl) {
    out_ctx = SSL_CTX_new(TLS_client_method());
    if (!out_ctx || SSL_CTX_set_min_proto_version(out_ctx, TLS1_2_VERSION) != 1 ||
        SSL_CTX_set_default_verify_paths(out_ctx) != 1) {
        return false;
    }
    SSL_CTX_set_verify(out_ctx, SSL_VERIFY_PEER, nullptr);
    out_ssl = SSL_new(out_ctx);
    if (!out_ssl || SSL_set_fd(out_ssl, fd) != 1) return false;
    X509_VERIFY_PARAM *param = SSL_get0_param(out_ssl);
    if (!param) return false;
    if (isIpLiteral(host)) {
        return X509_VERIFY_PARAM_set1_ip_asc(param, host.c_str()) == 1;
    }
    X509_VERIFY_PARAM_set_hostflags(param, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
    return X509_VERIFY_PARAM_set1_host(param, host.c_str(), host.size()) == 1 &&
           SSL_set_tlsext_host_name(out_ssl, host.c_str()) == 1;
}

} // namespace ghostty_union::daemon::ws_detail
