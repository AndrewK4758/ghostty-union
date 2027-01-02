#include "WsClientCodec.h"

#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include "ghostty_union_net_ws/NativeSocket.h"

#ifndef _WIN32
#include <arpa/inet.h>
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
    net_ws::closeNativeSocket(static_cast<net_ws::NativeSocketHandle>(sock));
}

int dialNonBlockingTcp(const std::string &host, uint16_t port, bool &out_connected_now) {
    return net_ws::dialNonBlockingTcp(host, port, out_connected_now);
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
