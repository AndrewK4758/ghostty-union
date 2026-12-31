#include "ghostty_union_daemon/WsClient.h"
#include "WsClientCodec.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstddef>
#include <deque>

#include <openssl/ssl.h>
#include <openssl/x509.h>

#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/CryptoUtil.h"

#ifndef _WIN32
#include <poll.h>
#include <sys/socket.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#else
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

namespace ghostty_union::daemon {

namespace {

class OpenSslWsConnection final : public IWsConnection {
public:
    OpenSslWsConnection() = default;
    ~OpenSslWsConnection() override { cleanup(); }

    proto::Result<void> connect(WsConnectParams params) override {
        cleanup();
        auto wipe_params = [&]() {
            proto::secureZero(params.bearer_hex.data(), params.bearer_hex.size());
            proto::secureZero(params.room_token.data(), params.room_token.size());
        };
        auto ep = ws_detail::parseRelayEndpoint(params);
        if (!ep) { wipe_params(); return ep.error(); }

        ep_ = std::move(ep.value());
        std::string req = ws_detail::buildWsUpgradeRequest(ep_, params, expected_accept_);
        wipe_params();
        upgrade_tx_.assign(req.begin(), req.end());
        proto::secureZero(req.data(), req.size());
        upgrade_tx_off_ = 0;

        bool connected_now = false;
        fd_ = ws_detail::dialNonBlockingTcp(ep_.host, ep_.port, connected_now);
        if (fd_ < 0) {
            wipeUpgradeTx();
            return {proto::ErrorCode::InternalError, "TCP connect failed"};
        }
        state_ = WsConnState::Connecting;
        want_read_ = false;
        want_write_ = true;
        if (connected_now) {
            if (!enterPostTcpPhase()) return {};
            step();
        } else {
            phase_ = Phase::TcpConnect;
        }
        return {};
    }

    bool sendBinary(std::span<const uint8_t> payload) override {
        if (state_ != WsConnState::Open || payload.size() > proto::kRelayMaxOuterWsBytes) {
            return false;
        }
        return queueFrame(ws_detail::encodeMaskedClientFrame(0x2, payload));
    }

    bool sendPing(std::span<const uint8_t> payload) override {
        if (state_ != WsConnState::Open || payload.size() > 125u) {
            return false;
        }
        return queueFrame(ws_detail::encodeMaskedClientFrame(0x9, payload));
    }

    void close(uint16_t code, std::string_view reason) override {
        if (state_ == WsConnState::Open && fd_ >= 0) {
            (void)queueFrame(ws_detail::encodeMaskedCloseFrame(code, reason));
            flushTxQueue();
        }
        cleanup();
        state_ = WsConnState::Closed;
    }

    void step() override {
        if (state_ == WsConnState::Disconnected || state_ == WsConnState::Closed || fd_ < 0) return;
        if (phase_ == Phase::TcpConnect) {
#ifndef _WIN32
            struct pollfd pfd { fd_, POLLOUT, 0 };
            const int prc = ::poll(&pfd, 1, 0);
            if (prc == 0) { want_read_ = false; want_write_ = true; return; }
            if (prc < 0) {
                if (errno != EINTR) failClosed(0, 0, false, "tcp_poll_error");
                return;
            }
            int err = 0;
            socklen_t len = sizeof(err);
            if (::getsockopt(fd_, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&err), &len) != 0 ||
                err != 0) {
                failClosed(0, 0, false, "tcp_connect_error");
                return;
            }
#else
            fd_set wfds;
            fd_set efds;
            FD_ZERO(&wfds);
            FD_ZERO(&efds);
            const auto sock = static_cast<SOCKET>(fd_);
            FD_SET(sock, &wfds);
            FD_SET(sock, &efds);
            struct timeval tv { 0, 0 };
            const int src = ::select(0, nullptr, &wfds, &efds, &tv);
            if (src == 0) { want_read_ = false; want_write_ = true; return; }
            if (src == SOCKET_ERROR) {
                if (::WSAGetLastError() != WSAEINTR) failClosed(0, 0, false, "tcp_poll_error");
                return;
            }
            int err = 0;
            socklen_t len = sizeof(err);
            if (::getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&err), &len) != 0 ||
                err != 0) {
                failClosed(0, 0, false, "tcp_connect_error");
                return;
            }
#endif
            if (!enterPostTcpPhase()) return;
        }
        if (phase_ == Phase::TlsHandshake) {
            const int rc = SSL_connect(ssl_);
            if (rc == 1) {
                X509 *peer_cert = SSL_get1_peer_certificate(ssl_);
                const bool cert_ok = (peer_cert != nullptr) &&
                                     (SSL_get_verify_result(ssl_) == X509_V_OK);
                if (peer_cert) X509_free(peer_cert);
                if (!cert_ok) {
                    failClosed(0, 0, false, "tls_cert_verify_failed");
                    return;
                }
                phase_ = Phase::HttpSend;
                want_read_ = false;
                want_write_ = true;
            } else {
                const int ssl_err = SSL_get_error(ssl_, rc);
                if (ssl_err == SSL_ERROR_WANT_READ) { want_read_ = true; want_write_ = false; return; }
                if (ssl_err == SSL_ERROR_WANT_WRITE) { want_read_ = false; want_write_ = true; return; }
                failClosed(0, 0, false, "tls_handshake_failed");
                return;
            }
        }
        if (phase_ == Phase::HttpSend) {
            while (upgrade_tx_off_ < upgrade_tx_.size()) {
                const IoSize w = transportWrite(upgrade_tx_.data() + upgrade_tx_off_,
                                                upgrade_tx_.size() - upgrade_tx_off_);
                if (w > 0) { upgrade_tx_off_ += static_cast<size_t>(w); continue; }
                if (w == kIoWantRead || w == kIoWantWrite) return;
                failClosed(0, 0, false, "http_upgrade_write_failed");
                return;
            }
            wipeUpgradeTx();
            phase_ = Phase::HttpRecv;
            want_write_ = false;
            want_read_ = true;
        }
        if (phase_ == Phase::HttpRecv) {
            uint8_t buf[4096];
            for (;;) {
                const IoSize r = transportRead(buf, sizeof(buf));
                if (r > 0) {
                    http_rx_.insert(http_rx_.end(), buf, buf + r);
                    auto pr = ws_detail::parseHttpUpgradeResponse(http_rx_, expected_accept_);
                    if (!pr.complete) continue;
                    if (pr.status_code != 101 || !pr.accept_valid) {
                        failClosed(0, pr.status_code, false,
                                   pr.error.empty() ? "http_upgrade_rejected" : pr.error);
                        return;
                    }
                    if (pr.consumed_bytes < http_rx_.size()) {
                        decoder_.append(std::span<const uint8_t>(
                            http_rx_.data() + pr.consumed_bytes,
                            http_rx_.size() - pr.consumed_bytes));
                    }
                    http_rx_.clear();
                    phase_ = Phase::Open;
                    state_ = WsConnState::Open;
                    events_.push_back(WsEvent{WsEvent::Kind::Opened, {}, 0, 101, false, {}});
                    break;
                }
                if (r == kIoWantRead || r == kIoWantWrite) return;
                failClosed(0, 0, false, "http_upgrade_eof");
                return;
            }
        }
        if (phase_ == Phase::Open) {
            flushTxQueue();
            if (state_ == WsConnState::Open) readWsFrames();
        }
    }

    std::vector<WsEvent> drainEvents() override {
        auto out = std::move(events_);
        events_.clear();
        return out;
    }

    WsConnState state() const noexcept override { return state_; }
    int pollFd() const noexcept override { return fd_; }
    bool wantRead() const noexcept override { return fd_ >= 0 && want_read_; }
    bool wantWrite() const noexcept override {
        return fd_ >= 0 &&
               (want_write_ || !tx_queue_.empty() ||
                (phase_ == Phase::HttpSend && upgrade_tx_off_ < upgrade_tx_.size()));
    }

private:
    enum class Phase : uint8_t { Idle, TcpConnect, TlsHandshake, HttpSend, HttpRecv, Open };
#ifdef _WIN32
    using IoSize = ptrdiff_t;
#else
    using IoSize = ssize_t;
#endif
    static constexpr IoSize kIoWantRead = -2;
    static constexpr IoSize kIoWantWrite = -3;

    bool enterPostTcpPhase() {
        if (!ep_.use_tls) { phase_ = Phase::HttpSend; return true; }
        if (!ws_detail::initVerifiedTlsSocket(fd_, ep_.host, ssl_ctx_, ssl_)) {
            failClosed(0, 0, false, "tls_init_failed");
            return false;
        }
        phase_ = Phase::TlsHandshake;
        return true;
    }

    IoSize transportWrite(const uint8_t *data, size_t len) {
        if (ssl_) {
            const int w = SSL_write(ssl_, data, static_cast<int>(len));
            if (w > 0) return w;
            const int err = SSL_get_error(ssl_, w);
            if (err == SSL_ERROR_WANT_READ) { want_read_ = true; want_write_ = false; return kIoWantRead; }
            if (err == SSL_ERROR_WANT_WRITE) { want_read_ = false; want_write_ = true; return kIoWantWrite; }
            return -1;
        }
#ifdef _WIN32
        const int chunk = static_cast<int>(std::min<size_t>(len, static_cast<size_t>(INT_MAX)));
        const int w = ::send(static_cast<SOCKET>(fd_), reinterpret_cast<const char *>(data), chunk, 0);
        if (w > 0) return w;
        const int werr = ::WSAGetLastError();
        if (w == SOCKET_ERROR && werr == WSAEINTR) return kIoWantWrite;
        if (w == SOCKET_ERROR && werr == WSAEWOULDBLOCK) { want_write_ = true; return kIoWantWrite; }
        return -1;
#else
        const IoSize w = ::send(fd_, reinterpret_cast<const char *>(data), len, MSG_NOSIGNAL);
        if (w > 0) return w;
        if (w < 0 && errno == EINTR) return kIoWantWrite;
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) { want_write_ = true; return kIoWantWrite; }
        return -1;
#endif
    }

    IoSize transportRead(uint8_t *buf, size_t len) {
        if (ssl_) {
            const int r = SSL_read(ssl_, buf, static_cast<int>(len));
            if (r > 0) return r;
            const int err = SSL_get_error(ssl_, r);
            if (err == SSL_ERROR_WANT_READ) {
                want_read_ = true;
                if (tx_queue_.empty()) want_write_ = false;
                return kIoWantRead;
            }
            if (err == SSL_ERROR_WANT_WRITE) { want_write_ = true; return kIoWantWrite; }
            return -1;
        }
#ifdef _WIN32
        const int chunk = static_cast<int>(std::min<size_t>(len, static_cast<size_t>(INT_MAX)));
        const int r = ::recv(static_cast<SOCKET>(fd_), reinterpret_cast<char *>(buf), chunk, 0);
        if (r > 0) return r;
        if (r == 0) return -1;
        const int werr = ::WSAGetLastError();
        if (werr == WSAEINTR) return kIoWantRead;
        if (werr == WSAEWOULDBLOCK) {
            want_read_ = true;
            if (tx_queue_.empty()) want_write_ = false;
            return kIoWantRead;
        }
        return -1;
#else
        const IoSize r = ::recv(fd_, reinterpret_cast<char *>(buf), len, 0);
        if (r > 0) return r;
        if (r == 0) return -1;
        if (errno == EINTR) return kIoWantRead;
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            want_read_ = true;
            if (tx_queue_.empty()) want_write_ = false;
            return kIoWantRead;
        }
        return -1;
#endif
    }

    bool queueFrame(std::vector<uint8_t> raw) {
        if (tx_queued_bytes_ + raw.size() > kMaxWsClientSendQueueBytes) {
            failClosed(kWsCloseSlowReader, 0, false, "tx_queue_overflow");
            return false;
        }
        tx_queued_bytes_ += raw.size();
        tx_queue_.push_back(std::move(raw));
        flushTxQueue();
        return state_ == WsConnState::Open;
    }

    void flushTxQueue() {
        while (!tx_queue_.empty() && state_ == WsConnState::Open) {
            const auto &front = tx_queue_.front();
            const IoSize w = transportWrite(front.data() + tx_front_off_,
                                            front.size() - tx_front_off_);
            if (w > 0) {
                tx_front_off_ += static_cast<size_t>(w);
                tx_queued_bytes_ -= static_cast<size_t>(w);
                if (tx_front_off_ >= front.size()) { tx_queue_.pop_front(); tx_front_off_ = 0; }
                continue;
            }
            if (w == kIoWantRead || w == kIoWantWrite) return;
            failClosed(0, 0, false, "ws_write_error");
            return;
        }
        want_write_ = !tx_queue_.empty();
        want_read_ = (state_ == WsConnState::Open);
    }

    void readWsFrames() {
        uint8_t buf[16384];
        for (int turn = 0; turn < 8 && state_ == WsConnState::Open; ++turn) {
            const IoSize r = transportRead(buf, sizeof(buf));
            if (r > 0) decoder_.append(std::span<const uint8_t>(buf, static_cast<size_t>(r)));
            else if (r == kIoWantRead || r == kIoWantWrite) break;
            else { failClosed(0, 0, false, "ws_peer_eof"); return; }
        }
        while (state_ == WsConnState::Open) {
            auto d = decoder_.drainNext();
            using SK = ws_detail::WsClientFrameDecoder::StepKind;
            if (d.kind == SK::NeedMoreData) break;
            if (d.kind == SK::BinaryMessage) {
                events_.push_back(WsEvent{WsEvent::Kind::BinaryMessage, std::move(d.payload),
                                          0, 0, false, {}});
            } else if (d.kind == SK::Ping) {
                (void)queueFrame(ws_detail::encodeMaskedClientFrame(0xA, d.payload));
            } else if (d.kind == SK::Pong) {
                events_.push_back(WsEvent{WsEvent::Kind::Pong, std::move(d.payload),
                                          0, 0, false, {}});
            } else if (d.kind == SK::Close) {
                (void)queueFrame(ws_detail::encodeMaskedCloseFrame(d.close_code, {}));
                failClosed(d.close_code, 0, false, "peer_close");
                return;
            } else {
                const bool too_big = (d.kind == SK::MessageTooBig);
                (void)queueFrame(ws_detail::encodeMaskedCloseFrame(
                    d.close_code, too_big ? "too_big" : "proto_err"));
                failClosed(d.close_code, 0, too_big,
                           too_big ? "ws_message_too_big" : "ws_protocol_error");
                return;
            }
        }
    }

    void failClosed(uint16_t close_code, int http_status, bool codec_limit, std::string detail) {
        cleanup();
        state_ = WsConnState::Closed;
        events_.push_back(WsEvent{WsEvent::Kind::Closed, {}, close_code, http_status,
                                  codec_limit, std::move(detail)});
    }

    void wipeUpgradeTx() noexcept {
        if (!upgrade_tx_.empty()) proto::secureZero(upgrade_tx_.data(), upgrade_tx_.size());
        upgrade_tx_.clear();
        upgrade_tx_off_ = 0;
    }

    void cleanup() noexcept {
        wipeUpgradeTx();
        if (ssl_) { SSL_shutdown(ssl_); SSL_free(ssl_); ssl_ = nullptr; }
        if (ssl_ctx_) { SSL_CTX_free(ssl_ctx_); ssl_ctx_ = nullptr; }
        if (fd_ >= 0) { ws_detail::closePlatformSocket(fd_); fd_ = -1; }
        tx_queue_.clear();
        tx_front_off_ = 0;
        tx_queued_bytes_ = 0;
        http_rx_.clear();
        decoder_.reset();
        phase_ = Phase::Idle;
        want_read_ = false;
        want_write_ = false;
    }

    ws_detail::ParsedRelayEndpoint ep_;
    std::string expected_accept_;
    std::vector<uint8_t> upgrade_tx_;
    size_t upgrade_tx_off_{0};
    std::vector<uint8_t> http_rx_;
    ws_detail::WsClientFrameDecoder decoder_;
    std::deque<std::vector<uint8_t>> tx_queue_;
    size_t tx_front_off_{0};
    size_t tx_queued_bytes_{0};
    std::vector<WsEvent> events_;
    int fd_{-1};
    SSL_CTX *ssl_ctx_{nullptr};
    SSL *ssl_{nullptr};
    WsConnState state_{WsConnState::Disconnected};
    Phase phase_{Phase::Idle};
    bool want_read_{false};
    bool want_write_{false};
};

} // namespace

std::unique_ptr<IWsConnection> createOpenSslWsConnection() {
    return std::make_unique<OpenSslWsConnection>();
}

} // namespace ghostty_union::daemon
