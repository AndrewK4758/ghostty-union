#include "relay_server.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sodium.h>
#include <sys/socket.h>
#include <unistd.h>

namespace ghostty_union::relay {
namespace {

constexpr std::string_view kHttp200Healthz =
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 15\r\nConnection: close\r\n\r\n{\"status\":\"ok\"}";
constexpr std::string_view kHttp400 =
    "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
constexpr std::string_view kHttp401 =
    "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Bearer\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
constexpr std::string_view kHttp404 =
    "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
constexpr std::string_view kHttp405 =
    "HTTP/1.1 405 Method Not Allowed\r\nAllow: GET\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
constexpr std::string_view kHttp503 =
    "HTTP/1.1 503 Service Unavailable\r\nRetry-After: 5\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";

constexpr int kSendFlags =
#ifdef MSG_NOSIGNAL
    MSG_NOSIGNAL | MSG_DONTWAIT;
#else
    MSG_DONTWAIT;
#endif

bool setSocketOptions(int fd) noexcept {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        return false;
    }
    const int fd_flags = ::fcntl(fd, F_GETFD, 0);
    if (fd_flags >= 0) {
        (void)::fcntl(fd, F_SETFD, fd_flags | FD_CLOEXEC);
    }
    int one = 1;
    (void)::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
    (void)::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    return true;
}

} // namespace

RelayServer::RelayServer(RelayConfig config, ClockFn clock_fn, LogSinkFn log_sink)
    : config_(std::move(config)),
      clock_fn_(std::move(clock_fn)),
      logger_(std::move(log_sink)),
      sodium_ok_(sodium_init() >= 0) {
    if (config_.max_rooms == 0 || config_.max_rooms > kMaxRooms) {
        config_.max_rooms = kMaxRooms;
    }
    if (config_.idle_unmatched_seconds < kMinIdleUnmatchedSeconds) {
        config_.idle_unmatched_seconds = kMinIdleUnmatchedSeconds;
    } else if (config_.idle_unmatched_seconds > kMaxIdleUnmatchedSeconds) {
        config_.idle_unmatched_seconds = kMaxIdleUnmatchedSeconds;
    }
}

RelayServer::~RelayServer() {
    stop();
    wipeString(config_.admission_key);
    for (auto& buf : header_bufs_) {
        sodium_memzero(buf.data(), buf.size());
    }
    for (auto& room : rooms_) {
        sodium_memzero(room.token_sha256.data(), room.token_sha256.size());
    }
}

int64_t RelayServer::nowMs() const noexcept {
    return clock_fn_ ? clock_fn_() : monotonicNowMs();
}

bool RelayServer::start() {
    if (!sodium_ok_) {
        logger_.emit("relay.start_failed", "UNSOUND_CONDITION", "sodium_init_failed");
        return false;
    }
    if (!isLowerHex(config_.admission_key, kAdmissionKeyHexLen)) {
        logger_.emit("relay.start_failed", "UNSOUND_CONDITION", "invalid_admission_key");
        return false;
    }
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ < 0) {
        logger_.emit("relay.start_failed", "UNSOUND_CONDITION", "socket_failed");
        return false;
    }
    int one = 1;
    (void)::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (!setSocketOptions(listen_fd_)) {
        stop();
        return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(config_.port);
    if (::inet_pton(AF_INET, config_.bind_host.c_str(), &addr.sin_addr) != 1) {
        logger_.emit("relay.start_failed", "UNSOUND_CONDITION", "invalid_bind_host");
        stop();
        return false;
    }
    if (::bind(listen_fd_, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0 ||
        ::listen(listen_fd_, 128) < 0) {
        logger_.emit("relay.start_failed", "UNSOUND_CONDITION", "bind_or_listen_failed");
        stop();
        return false;
    }
    sockaddr_in bound{};
    socklen_t blen = sizeof(bound);
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&bound), &blen) == 0) {
        bound_port_ = ntohs(bound.sin_port);
    }
    logger_.emit("relay.started");
    return true;
}

void RelayServer::run() {
    std::vector<pollfd> pfds;
    std::vector<int> pfd_to_conn;
    pfds.reserve(kMaxTotalConnections + 1);
    pfd_to_conn.reserve(kMaxTotalConnections + 1);

    while (!stop_requested_.load(std::memory_order_acquire)) {
        pfds.clear();
        pfd_to_conn.clear();
        pfds.push_back({listen_fd_, POLLIN, 0});
        pfd_to_conn.push_back(-1);

        for (size_t i = 0; i < conns_.size(); ++i) {
            const auto& c = conns_[i];
            if (c.state == ConnState::Free || c.fd < 0) continue;
            short events = 0;
            if (c.state == ConnState::PreUpgrade || c.state == ConnState::Upgraded ||
                (c.state == ConnState::Closing && c.is_ws_close &&
                 c.static_resp == nullptr && c.send_queue.empty())) {
                events |= POLLIN;
            }
            if (c.static_resp != nullptr || !c.send_queue.empty()) {
                events |= POLLOUT;
            }
            pfds.push_back({c.fd, events, 0});
            pfd_to_conn.push_back(static_cast<int>(i));
        }

        const int rc = ::poll(pfds.data(), static_cast<nfds_t>(pfds.size()), kPollTimeoutMs);
        if (rc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (rc > 0) {
            if (pfds[0].revents & POLLIN) {
                acceptPending();
            }
            for (size_t k = 1; k < pfds.size(); ++k) {
                const int idx = pfd_to_conn[k];
                const short rev = pfds[k].revents;
                if (conns_[idx].state == ConnState::Free) continue;
                if (rev & (POLLERR | POLLNVAL)) {
                    closeConnNow(idx);
                    continue;
                }
                if ((rev & POLLOUT) && conns_[idx].state != ConnState::Free) {
                    handleWritable(idx);
                }
                if ((rev & (POLLIN | POLLHUP)) && conns_[idx].state != ConnState::Free) {
                    handleReadable(idx);
                }
            }
        }
        sweepTimers(nowMs());
    }

    drainShutdown();
    stop();
    logger_.emit("relay.stopped");
}

void RelayServer::stop() noexcept {
    for (size_t i = 0; i < conns_.size(); ++i) {
        if (conns_[i].fd >= 0) {
            closeConnNow(static_cast<int>(i));
        }
    }
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
    bound_port_ = 0;
}

void RelayServer::sendImmediate503(int fd) noexcept {
    (void)::send(fd, kHttp503.data(), kHttp503.size(), kSendFlags);
}

void RelayServer::acceptPending() {
    while (true) {
        const int cfd = ::accept(listen_fd_, nullptr, nullptr);
        if (cfd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;
            if (errno == EINTR) continue;
            return;
        }
        if (!setSocketOptions(cfd)) {
            ::close(cfd);
            continue;
        }
        if (preUpgradeCount() >= kMaxPreUpgradeConnections) {
            sendImmediate503(cfd);
            ::close(cfd);
            continue;
        }
        const int hslot = allocateHeaderSlot();
        const int idx = allocateConnSlot(ConnState::PreUpgrade);
        if (hslot < 0 || idx < 0) {
            releaseHeaderSlot(hslot);
            if (idx >= 0) conns_[idx].state = ConnState::Free;
            sendImmediate503(cfd);
            ::close(cfd);
            continue;
        }
        auto& c = conns_[idx];
        c.fd = cfd;
        c.header_slot = hslot;
        c.header_len = 0;
        c.accept_time_ms = nowMs();
        c.room_slot = -1;
        c.room_prefix[0] = '\0';
        c.decoder.reset();
    }
}

void RelayServer::handleReadable(int conn_idx) {
    const auto st = conns_[conn_idx].state;
    if (st == ConnState::PreUpgrade) {
        handlePreUpgradeRead(conn_idx);
    } else if (st == ConnState::Upgraded) {
        handleUpgradedRead(conn_idx);
    } else if (st == ConnState::Closing) {
        uint8_t drain[256];
        const ssize_t n = ::recv(conns_[conn_idx].fd, drain, sizeof(drain), 0);
        if (n <= 0 && (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))) {
            closeConnNow(conn_idx);
        }
    }
}

void RelayServer::handlePreUpgradeRead(int conn_idx) {
    auto& c = conns_[conn_idx];
    auto& hbuf = header_bufs_[c.header_slot];
    while (c.header_len < kMaxHttpHeaderBytes) {
        const ssize_t n = ::recv(c.fd, hbuf.data() + c.header_len, kMaxHttpHeaderBytes - c.header_len, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;
            closeConnNow(conn_idx);
            return;
        }
        if (n == 0) {
            closeConnNow(conn_idx);
            return;
        }
        c.header_len += static_cast<size_t>(n);
        const std::string_view sv(hbuf.data(), c.header_len);
        const size_t hdr_end = findHttpHeaderEnd(sv);
        if (hdr_end == std::string_view::npos) {
            if (c.header_len == kMaxHttpHeaderBytes) {
                releaseHeaderSlot(c.header_slot);
                c.header_slot = -1;
                sendRawHttpAndClose(conn_idx, kHttp400);
                return;
            }
            continue;
        }
        ParsedRequest req;
        parseHttpUpgradeRequest(sv.substr(0, hdr_end), c.header_len - hdr_end, config_.admission_key, req);
        // Zero header_buf immediately after parsing on both success and error paths.
        releaseHeaderSlot(c.header_slot);
        c.header_slot = -1;
        c.header_len = 0;

        switch (req.status) {
        case ParseStatus::Healthz: sendRawHttpAndClose(conn_idx, kHttp200Healthz); return;
        case ParseStatus::MethodNotAllowed: sendRawHttpAndClose(conn_idx, kHttp405); return;
        case ParseStatus::NotFound: sendRawHttpAndClose(conn_idx, kHttp404); return;
        case ParseStatus::Unauthorized:
            logger_.emit("handoff.auth.rejected", "UNSOUND_CONDITION", req.reason, 401);
            sendRawHttpAndClose(conn_idx, kHttp401);
            return;
        case ParseStatus::BadRequest: sendRawHttpAndClose(conn_idx, kHttp400); return;
        case ParseStatus::UpgradeOk: handleUpgradeRequest(conn_idx, req); return;
        }
    }
}

void RelayServer::handleUpgradedRead(int conn_idx) {
    uint8_t rx_buf[65536];
    for (size_t reads = 0; reads < kMaxReadsPerPollTurn && conns_[conn_idx].state == ConnState::Upgraded; ++reads) {
        const ssize_t n = ::recv(conns_[conn_idx].fd, rx_buf, sizeof(rx_buf), 0);
        if (n < 0) {
            if (errno == EINTR) { --reads; continue; }
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;
            closeConnNow(conn_idx);
            return;
        }
        if (n == 0) {
            closeConnNow(conn_idx);
            return;
        }
        auto& c = conns_[conn_idx];
        c.decoder.appendInput(rx_buf, static_cast<size_t>(n));
        while (conns_[conn_idx].state == ConnState::Upgraded) {
            const WsDecodedEvent ev = c.decoder.drainNext();
            if (ev.kind == WsEventKind::NeedMoreData) break;
            if (ev.kind == WsEventKind::Ping) {
                auto pong = encodeWsFrame(0xA, reinterpret_cast<const uint8_t*>(ev.payload.data()), ev.payload.size());
                enqueueFrame(conn_idx, std::move(pong), false);
                continue;
            }
            if (ev.kind == WsEventKind::Close) { beginWsClose(conn_idx, ev.close_code, {}); return; }
            if (ev.kind == WsEventKind::ProtocolError || ev.kind == WsEventKind::UnsupportedData) {
                beginWsClose(conn_idx, ev.close_code, ev.reason);
                return;
            }
            if (ev.kind == WsEventKind::MessageTooBig) {
                logger_.emit("relay.frame.too_large", "BOUNDARY_FAULT", ev.reason,
                             0, kWsCloseMessageTooBig, c.room_prefix, roleToString(c.role));
                beginWsClose(conn_idx, kWsCloseMessageTooBig, ev.reason);
                return;
            }
            if (ev.kind == WsEventKind::BinaryMessage) {
                const int r = c.room_slot;
                if (r >= 0) {
                    const int other_idx = (c.role == PeerRole::Host) ? rooms_[r].client_conn : rooms_[r].host_conn;
                    if (other_idx >= 0 && conns_[other_idx].state == ConnState::Upgraded) {
                        auto out_frame = encodeWsFrame(
                            0x2, reinterpret_cast<const uint8_t*>(ev.payload.data()), ev.payload.size());
                        enqueueFrame(other_idx, std::move(out_frame), false);
                    }
                }
                c.decoder.releaseMessageBufferIfLarge();
            }
        }
    }
}

} // namespace ghostty_union::relay
