#include "ghostty_union_daemon/DirectListener.h"

#include <algorithm>
#include <cstring>
#include <ctime>

#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/PairingUri.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace ghostty_union::daemon {

namespace {

#ifdef _WIN32
using NativeSock = SOCKET;
constexpr NativeSock kInvalidNativeSock = INVALID_SOCKET;

void ensureWinsock() {
    static const bool ok = []() {
        WSADATA wsa{};
        return ::WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    (void)ok;
}

bool setNonBlocking(NativeSock s) noexcept {
    u_long mode = 1;
    return ::ioctlsocket(s, FIONBIO, &mode) == 0;
}

bool isWouldBlock() noexcept {
    const int e = ::WSAGetLastError();
    return e == WSAEWOULDBLOCK;
}

void nativeClose(NativeSock s) noexcept {
    if (s != INVALID_SOCKET) ::closesocket(s);
}

int nativeSend(NativeSock s, const void *buf, size_t len) noexcept {
    return ::send(s, static_cast<const char *>(buf), static_cast<int>(len), 0);
}

int nativeRecv(NativeSock s, void *buf, size_t len) noexcept {
    return ::recv(s, static_cast<char *>(buf), static_cast<int>(len), 0);
}
#else
using NativeSock = int;
constexpr NativeSock kInvalidNativeSock = -1;

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

void ensureWinsock() {}

bool setNonBlocking(NativeSock s) noexcept {
    if (::fcntl(s, F_SETFD, FD_CLOEXEC) != 0) return false;
#if defined(SO_NOSIGPIPE)
    int one = 1;
    (void)::setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    const int flags = ::fcntl(s, F_GETFL, 0);
    return flags >= 0 && ::fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool isWouldBlock() noexcept {
    return errno == EAGAIN || errno == EWOULDBLOCK;
}

void nativeClose(NativeSock s) noexcept {
    if (s >= 0) ::close(s);
}

ssize_t nativeSend(NativeSock s, const void *buf, size_t len) noexcept {
    return ::send(s, buf, len, MSG_NOSIGNAL);
}

ssize_t nativeRecv(NativeSock s, void *buf, size_t len) noexcept {
    return ::recv(s, buf, len, 0);
}
#endif

uint32_t readBe32(const uint8_t *p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

void writeBe32(uint8_t *p, uint32_t v) noexcept {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<uint8_t>(v & 0xFFu);
}

bool splitHostPortAllowZero(std::string_view ep, std::string &host_out, std::string &port_out) {
    if (ep.empty() || ep.size() > proto::kMaxDirectEndpointBytes) return false;
    for (const unsigned char ch : ep) {
        if (ch <= 0x20 || ch >= 0x7F || ch == '/' || ch == '?' || ch == '#' ||
            ch == '@' || ch == '\\' || ch == '"' || ch == '<' || ch == '>') {
            return false;
        }
    }
    if (ep.front() == '[') {
        const size_t close = ep.find(']');
        if (close == std::string_view::npos || close <= 1 ||
            close + 1 >= ep.size() || ep[close + 1] != ':') {
            return false;
        }
        host_out = std::string(ep.substr(1, close - 1));
        port_out = std::string(ep.substr(close + 2));
    } else {
        const size_t colon = ep.rfind(':');
        if (colon == std::string_view::npos || colon == 0) return false;
        host_out = std::string(ep.substr(0, colon));
        if (host_out.find(':') != std::string::npos ||
            host_out.find('[') != std::string::npos ||
            host_out.find(']') != std::string::npos) {
            return false;
        }
        port_out = std::string(ep.substr(colon + 1));
    }
    if (host_out.empty() || port_out.empty() || port_out.size() > 5) return false;
    uint32_t port = 0;
    for (const char c : port_out) {
        if (c < '0' || c > '9') return false;
        port = port * 10u + static_cast<uint32_t>(c - '0');
    }
    return port <= 65535u;
}

} // namespace

DirectListener::DirectListener(proto::X25519Keypair host_keypair,
                               const DaemonLogger *logger,
                               UtcClockFn clock_fn)
    : host_keypair_(std::move(host_keypair)),
      logger_(logger),
      clock_fn_(std::move(clock_fn)) {}

DirectListener::~DirectListener() {
    stop();
    host_keypair_.wipe();
}

void DirectListener::setRemoteFrameCallback(RemoteFrameCallback cb) { remote_cb_ = std::move(cb); }
void DirectListener::setPeerReadyCallback(PeerReadyCallback cb) { peer_ready_cb_ = std::move(cb); }
void DirectListener::setPeerDisconnectedCallback(DirectDisconnectedCallback cb) {
    disconnected_cb_ = std::move(cb);
}

int64_t DirectListener::nowUtcSeconds() const noexcept {
    return clock_fn_ ? clock_fn_() : static_cast<int64_t>(std::time(nullptr));
}

void DirectListener::closeFd(int &fd) const noexcept {
    if (fd >= 0) {
        nativeClose(static_cast<NativeSock>(fd));
        fd = -1;
    }
}

std::vector<proto::Key32> DirectListener::allowedStaticKeys() const {
    std::vector<proto::Key32> keys;
    keys.reserve(paired_devices_.devices.size());
    for (const auto &d : paired_devices_.devices) {
        keys.push_back(d.static_pubkey);
    }
    return keys;
}

std::string DirectListener::matchDeviceIdByPubkey(const proto::Key32 &pub) const {
    for (const auto &d : paired_devices_.devices) {
        if (proto::constantTimeEqual(d.static_pubkey, pub)) {
            return d.device_id;
        }
    }
    return {};
}

void DirectListener::reloadPairedDevices(PairedDevicesSnapshot snapshot) {
    paired_devices_ = std::move(snapshot);
    std::vector<std::string> stale;
    for (const auto &[id, peer] : peers_by_device_) {
        const auto *rec = paired_devices_.findById(id);
        if (!rec || !peer->noise || !peer->noise->activeRemoteStatic().has_value() ||
            !proto::constantTimeEqual(rec->static_pubkey, *peer->noise->activeRemoteStatic())) {
            stale.push_back(id);
        }
    }
    for (const auto &id : stale) {
        removeDeviceSocket(id, /*notify_disconnect=*/true);
    }
    const auto allowed = allowedStaticKeys();
    for (auto &p : pending_) {
        if (p->noise) p->noise->setAllowedRemoteStatics(allowed);
    }
}

proto::Result<void> DirectListener::start(std::string_view bind_endpoint) {
    stop();
    if (bind_endpoint.empty()) return {};

    std::string host;
    std::string port_str;
    if (!splitHostPortAllowZero(bind_endpoint, host, port_str)) {
        return {proto::ErrorCode::InvalidUri, "invalid direct_listen endpoint"};
    }
    ensureWinsock();

    struct addrinfo hints {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    struct addrinfo *res = nullptr;
    if (::getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res) != 0 || !res) {
        return {proto::ErrorCode::InvalidUri, "failed resolving direct_listen address"};
    }

    NativeSock listen_sock = kInvalidNativeSock;
    for (struct addrinfo *it = res; it != nullptr; it = it->ai_next) {
        NativeSock s = ::socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (s == kInvalidNativeSock) continue;
        int reuse = 1;
        (void)::setsockopt(s, SOL_SOCKET, SO_REUSEADDR,
                           reinterpret_cast<const char *>(&reuse), sizeof(reuse));
        if (!setNonBlocking(s)) {
            nativeClose(s);
            continue;
        }
        if (::bind(s, it->ai_addr, static_cast<int>(it->ai_addrlen)) == 0 &&
            ::listen(s, 8) == 0) {
            listen_sock = s;
            break;
        }
        nativeClose(s);
    }
    ::freeaddrinfo(res);
    if (listen_sock == kInvalidNativeSock) {
        return {proto::ErrorCode::InternalError, "failed binding direct_listen TCP socket"};
    }

    struct sockaddr_storage ss {};
    socklen_t slen = sizeof(ss);
    uint16_t actual_port = 0;
    if (::getsockname(listen_sock, reinterpret_cast<struct sockaddr *>(&ss), &slen) == 0) {
        if (ss.ss_family == AF_INET) {
            actual_port = ntohs(reinterpret_cast<const struct sockaddr_in *>(&ss)->sin_port);
        } else if (ss.ss_family == AF_INET6) {
            actual_port = ntohs(reinterpret_cast<const struct sockaddr_in6 *>(&ss)->sin6_port);
        }
    }

    listen_fd_ = static_cast<int>(listen_sock);
    bound_endpoint_ = std::string(bind_endpoint);
    bound_port_ = actual_port;
    if (logger_) logger_->emitInfo("direct.listening", bound_endpoint_);
    return {};
}

void DirectListener::stop() noexcept {
    stopAll();
    closeFd(listen_fd_);
    bound_endpoint_.clear();
    bound_port_ = 0;
}

void DirectListener::stopAll() {
    for (auto &p : pending_) {
        closeFd(p->fd);
    }
    pending_.clear();

    std::vector<std::string> ids;
    ids.reserve(peers_by_device_.size());
    for (const auto &[id, _] : peers_by_device_) ids.push_back(id);
    for (const auto &id : ids) {
        removeDeviceSocket(id, /*notify_disconnect=*/true);
    }
}

void DirectListener::removeDeviceSocket(const std::string &device_id, bool notify_disconnect) {
    auto it = peers_by_device_.find(device_id);
    if (it == peers_by_device_.end()) return;
    closeFd(it->second->fd);
    peers_by_device_.erase(it);
    if (notify_disconnect && disconnected_cb_) {
        disconnected_cb_(device_id);
    }
}

void DirectListener::revokeDevice(std::string_view device_id) {
    removeDeviceSocket(std::string(device_id), /*notify_disconnect=*/false);
}

void DirectListener::handleSystemWake() {
    const int64_t now = nowUtcSeconds();
    std::vector<std::string> stale;
    for (const auto &[id, peer] : peers_by_device_) {
        if (peer->last_rx_utc_s > 0 &&
            (now - peer->last_rx_utc_s) >= kSleepWakeJumpThresholdSeconds) {
            stale.push_back(id);
        }
    }
    for (const auto &id : stale) {
        if (logger_) logger_->emitInfo("direct.system_wake_disconnect", id);
        removeDeviceSocket(id, /*notify_disconnect=*/true);
    }
}

bool DirectListener::hasConnectedDevice(std::string_view device_id) const noexcept {
    return peers_by_device_.contains(std::string(device_id));
}

bool DirectListener::queueOuterFrame(PeerConn &peer, const std::vector<uint8_t> &outer) {
    if (peer.fd < 0 || outer.empty() || outer.size() > proto::kMaxValidTransportOuterBytes) {
        return false;
    }
    if (peer.tx_queued_bytes + 4u + outer.size() > kMaxDirectSendQueueBytes) {
        return false;
    }
    std::vector<uint8_t> packet(4u + outer.size());
    writeBe32(packet.data(), static_cast<uint32_t>(outer.size()));
    std::memcpy(packet.data() + 4u, outer.data(), outer.size());
    peer.tx_queued_bytes += packet.size();
    peer.tx_queue.push_back(std::move(packet));
    return true;
}

bool DirectListener::sendEncrypted(PeerConn &peer, const proto::FrameVariant &frame) {
    if (!peer.noise || !peer.noise->hasActiveTransport()) return false;
    auto inner = proto::encodeFrame(frame);
    if (!inner) return false;
    auto outer = peer.noise->encryptTransport(inner.value());
    return outer.ok() && queueOuterFrame(peer, outer.value());
}

bool DirectListener::sendFrameToDevice(std::string_view device_id,
                                       const proto::FrameVariant &frame) {
    auto it = peers_by_device_.find(std::string(device_id));
    if (it == peers_by_device_.end()) return false;
    return sendEncrypted(*it->second, frame);
}

void DirectListener::broadcastFrame(const proto::FrameVariant &frame) {
    for (auto &[id, peer] : peers_by_device_) {
        (void)sendEncrypted(*peer, frame);
    }
}

void DirectListener::subscribeDeviceToPane(std::string_view device_id,
                                           std::string_view pane_id,
                                           bool allow_zlib) {
    if (auto it = peers_by_device_.find(std::string(device_id)); it != peers_by_device_.end()) {
        it->second->allow_zlib = allow_zlib;
        it->second->subscribed_panes.insert(std::string(pane_id));
    }
}

bool DirectListener::deviceSupportsZlib(std::string_view device_id) const noexcept {
    auto it = peers_by_device_.find(std::string(device_id));
    return it != peers_by_device_.end() && it->second->allow_zlib;
}

std::vector<std::string> DirectListener::subscribersForPane(std::string_view pane_id) const {
    const std::string pid(pane_id);
    std::vector<std::string> out;
    for (const auto &[id, peer] : peers_by_device_) {
        if (peer->subscribed_panes.contains(pid)) out.push_back(id);
    }
    return out;
}

void DirectListener::acceptPending() {
    if (listen_fd_ < 0) return;
    while (true) {
        NativeSock client = ::accept(static_cast<NativeSock>(listen_fd_), nullptr, nullptr);
        if (client == kInvalidNativeSock) break;
        if (pending_.size() >= kMaxDirectPendingPeers || !setNonBlocking(client)) {
            nativeClose(client);
            continue;
        }
        int one = 1;
        (void)::setsockopt(client, IPPROTO_TCP, TCP_NODELAY,
                           reinterpret_cast<const char *>(&one), sizeof(one));

        auto peer = std::make_unique<PeerConn>();
        peer->fd = static_cast<int>(client);
        peer->created_utc_s = nowUtcSeconds();
        peer->last_rx_utc_s = peer->created_utc_s;
        auto event_cb = [this](const proto::ProtocolEvent &ev) {
            if (!logger_) return;
            if (ev.category == proto::EventCategory::AuthRejected) {
                logger_->emitAuthRejected(ev.detail);
            } else if (ev.category == proto::EventCategory::CodecLimitExceeded) {
                logger_->emitCodecLimit(ev.detail);
            }
        };
        peer->noise = std::make_unique<proto::NoisePeerSession>(
            proto::NoiseRole::Responder, host_keypair_, allowedStaticKeys(), event_cb);
        peer->noise->setAllowPairingXX(false);
        pending_.push_back(std::move(peer));
    }
}

void DirectListener::dispatchDecryptedInner(PeerConn &peer,
                                            const std::vector<uint8_t> &inner_bytes) {
    if (inner_bytes.empty()) return;
    const uint8_t raw_type = inner_bytes[0];
    if (!proto::isRemoteWireFrameType(raw_type)) {
        if (logger_) logger_->emitAuthRejected("direct_local_ipc_frame_rejected");
        (void)sendEncrypted(
            peer,
            proto::ErrorFrame{proto::ErrorCode::AuthRejected, "local_frame_disallowed_on_wan"});
        return;
    }
    auto decoded = proto::decodeFrame(inner_bytes);
    if (!decoded) {
        if (decoded.code() == proto::ErrorCode::FrameTooLarge && logger_) {
            logger_->emitCodecLimit("direct_inner_frame_too_large");
        }
        (void)sendEncrypted(peer, proto::ErrorFrame{decoded.code(), decoded.error().message});
        return;
    }
    if (std::holds_alternative<proto::WorkspaceStateFrame>(decoded.value())) {
        if (logger_) logger_->emitAuthRejected("direct_workspace_state_rejected");
        (void)sendEncrypted(
            peer,
            proto::ErrorFrame{proto::ErrorCode::AuthRejected, "workspace_state_read_only"});
        return;
    }
    if (const auto *ping = std::get_if<proto::PingFrame>(&decoded.value())) {
        (void)sendEncrypted(peer, proto::PongFrame{ping->nonce});
        return;
    }
    if (std::holds_alternative<proto::PongFrame>(decoded.value())) return;

    if (!std::holds_alternative<proto::PaneAttachFrame>(decoded.value()) &&
        !std::holds_alternative<proto::PaneInputFrame>(decoded.value()) &&
        !std::holds_alternative<proto::LeaseAcquireFrame>(decoded.value()) &&
        !std::holds_alternative<proto::LeaseReleaseFrame>(decoded.value()) &&
        !std::holds_alternative<proto::PaneManageFrame>(decoded.value())) {
        return;
    }
    if (remote_cb_) remote_cb_(peer.device_id, decoded.value());
}

void DirectListener::handleOuterMessage(PeerConn &peer,
                                        std::span<const uint8_t> outer,
                                        bool &alive,
                                        bool &promoted_to_auth) {
    if (outer.empty() || !peer.noise) {
        alive = false;
        return;
    }
    // Strictly reject Noise_XX pairing frames on the direct TCP port.
    const uint8_t outer_tag = outer[0];
    if (outer_tag == static_cast<uint8_t>(proto::OuterMessageType::NoiseXX)) {
        if (logger_) logger_->emitAuthRejected("direct_noise_xx_rejected");
        alive = false;
        return;
    }
    auto hr = peer.noise->handleOuterMessage(outer);
    if (!hr) {
        if (hr.code() == proto::ErrorCode::FrameTooLarge && logger_) {
            logger_->emitCodecLimit("direct_frame_too_large");
        }
        alive = false;
        return;
    }
    if (hr.value().outbound_outer_frame.has_value()) {
        if (!queueOuterFrame(peer, *hr.value().outbound_outer_frame)) {
            alive = false;
            return;
        }
    }
    if (hr.value().handshake_completed || hr.value().promoted_pending_transport) {
        if (!peer.noise->activeRemoteStatic().has_value()) {
            alive = false;
            return;
        }
        const std::string dev_id = matchDeviceIdByPubkey(*peer.noise->activeRemoteStatic());
        if (dev_id.empty()) {
            if (logger_) logger_->emitAuthRejected("direct_unknown_device_key");
            alive = false;
            return;
        }
        if (!peer.authenticated) {
            peer.device_id = dev_id;
            peer.authenticated = true;
            promoted_to_auth = true;
        }
    }
    if (hr.value().inner_frame_bytes.has_value()) {
        if (promoted_to_auth) {
            peer.deferred_inner = *hr.value().inner_frame_bytes;
        } else if (peer.authenticated &&
                   outer_tag == static_cast<uint8_t>(proto::OuterMessageType::NoiseTransport)) {
            dispatchDecryptedInner(peer, *hr.value().inner_frame_bytes);
        }
    }
}

void DirectListener::servicePeer(PeerConn &peer, bool &alive) {
    alive = true;
    bool dummy_promoted = false;
    uint8_t buf[65536];
    while (peer.fd >= 0 && alive) {
        const auto n = nativeRecv(static_cast<NativeSock>(peer.fd), buf, sizeof(buf));
        if (n > 0) {
            if (peer.rx_buf.size() - peer.rx_off + static_cast<size_t>(n) >
                proto::kMaxValidTransportOuterBytes + 131072u) {
                if (logger_) logger_->emitCodecLimit("direct_rx_buffer_exceeded");
                alive = false;
                return;
            }
            peer.rx_buf.insert(peer.rx_buf.end(), buf, buf + n);
            peer.last_rx_utc_s = nowUtcSeconds();
        } else if (n == 0) {
            alive = false;
            return;
        } else {
            if (!isWouldBlock()) {
                alive = false;
                return;
            }
            break;
        }
    }

    while (alive && peer.rx_buf.size() - peer.rx_off >= 4u) {
        const uint32_t frame_len = readBe32(peer.rx_buf.data() + peer.rx_off);
        if (frame_len == 0u || frame_len > proto::kMaxValidTransportOuterBytes) {
            if (logger_) logger_->emitCodecLimit("direct_outer_frame_length_invalid");
            alive = false;
            return;
        }
        if (peer.rx_buf.size() - peer.rx_off < 4u + frame_len) break;
        std::span<const uint8_t> outer(peer.rx_buf.data() + peer.rx_off + 4u, frame_len);
        peer.rx_off += 4u + frame_len;
        handleOuterMessage(peer, outer, alive, dummy_promoted);
        if (dummy_promoted) break; // Caller moves peer from pending_ to peers_by_device_.
    }
    if (peer.rx_off > 0) {
        if (peer.rx_off >= peer.rx_buf.size()) {
            peer.rx_buf.clear();
            peer.rx_off = 0;
        } else if (peer.rx_off >= 65536u) {
            peer.rx_buf.erase(peer.rx_buf.begin(),
                              peer.rx_buf.begin() + static_cast<ptrdiff_t>(peer.rx_off));
            peer.rx_off = 0;
        }
    }

    while (alive && !peer.tx_queue.empty()) {
        auto &front = peer.tx_queue.front();
        const size_t rem = front.size() - peer.tx_front_off;
        const auto sent = nativeSend(static_cast<NativeSock>(peer.fd),
                                     front.data() + peer.tx_front_off, rem);
        if (sent > 0) {
            peer.tx_front_off += static_cast<size_t>(sent);
            peer.tx_queued_bytes -= static_cast<size_t>(sent);
            if (peer.tx_front_off >= front.size()) {
                peer.tx_queue.pop_front();
                peer.tx_front_off = 0;
            }
        } else if (sent < 0 && isWouldBlock()) {
            break;
        } else {
            alive = false;
            return;
        }
    }
}

void DirectListener::tick() {
    acceptPending();
    const int64_t now = nowUtcSeconds();

    // Service pending unauthenticated peers.
    for (size_t i = 0; i < pending_.size();) {
        auto &p = pending_[i];
        if ((now - p->created_utc_s) >= kDirectHandshakeTimeoutSeconds) {
            closeFd(p->fd);
            pending_.erase(pending_.begin() + static_cast<ptrdiff_t>(i));
            continue;
        }
        bool alive = true;
        servicePeer(*p, alive);
        if (!alive) {
            closeFd(p->fd);
            pending_.erase(pending_.begin() + static_cast<ptrdiff_t>(i));
            continue;
        }
        if (p->authenticated) {
            std::unique_ptr<PeerConn> promoted = std::move(p);
            pending_.erase(pending_.begin() + static_cast<ptrdiff_t>(i));
            const std::string dev_id = promoted->device_id;
            // Replace any prior direct connection for this device without triggering disconnect lease drop.
            if (auto old = peers_by_device_.find(dev_id); old != peers_by_device_.end()) {
                closeFd(old->second->fd);
                peers_by_device_.erase(old);
            }
            auto [ins_it, _] = peers_by_device_.emplace(dev_id, std::move(promoted));
            std::vector<uint8_t> deferred = std::move(ins_it->second->deferred_inner);
            ins_it->second->deferred_inner.clear();
            bool flush_alive = true;
            servicePeer(*ins_it->second, flush_alive);
            if (!flush_alive) {
                removeDeviceSocket(dev_id, /*notify_disconnect=*/true);
            } else {
                if (peer_ready_cb_) peer_ready_cb_(dev_id);
                if (!deferred.empty()) {
                    if (auto cur = peers_by_device_.find(dev_id); cur != peers_by_device_.end()) {
                        dispatchDecryptedInner(*cur->second, deferred);
                    }
                }
                if (auto cur = peers_by_device_.find(dev_id); cur != peers_by_device_.end()) {
                    bool post_alive = true;
                    servicePeer(*cur->second, post_alive);
                    if (!post_alive) removeDeviceSocket(dev_id, /*notify_disconnect=*/true);
                }
            }
            continue;
        }
        ++i;
    }

    // Service authenticated peers.
    std::vector<std::string> ids;
    ids.reserve(peers_by_device_.size());
    for (const auto &[id, _] : peers_by_device_) ids.push_back(id);
    std::vector<std::string> dead;
    for (const auto &id : ids) {
        auto it = peers_by_device_.find(id);
        if (it == peers_by_device_.end()) continue;
        bool alive = true;
        servicePeer(*it->second, alive);
        if (!alive) dead.push_back(id);
    }
    for (const auto &id : dead) {
        removeDeviceSocket(id, /*notify_disconnect=*/true);
    }
}

std::vector<RelayPollEntry> DirectListener::pollEntries() const {
    std::vector<RelayPollEntry> out;
    if (listen_fd_ >= 0) {
        out.push_back({listen_fd_, true, false});
    }
    for (const auto &p : pending_) {
        if (p->fd >= 0) out.push_back({p->fd, true, !p->tx_queue.empty()});
    }
    for (const auto &[_, p] : peers_by_device_) {
        if (p->fd >= 0) out.push_back({p->fd, true, !p->tx_queue.empty()});
    }
    return out;
}

} // namespace ghostty_union::daemon
