#include "ghostty_union_daemon/LocalIpcServer.h"

#include <cerrno>
#include <cstring>

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "ghostty_union_daemon/DaemonPaths.h"
#include "ghostty_union_proto/Constants.h"

namespace ghostty_union::daemon {

namespace {

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

bool setNonBlockingCloexec(int fd) noexcept {
    if (::fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) return false;
#if defined(SO_NOSIGPIPE)
    int one = 1;
    (void)::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    const int flags = ::fcntl(fd, F_GETFL, 0);
    return flags >= 0 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

uint32_t readU32BE(const uint8_t *p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

bool probeExistingSocketActive(const std::string &path) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;
    setNonBlockingCloexec(fd);
    struct sockaddr_un addr {};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof(addr.sun_path)) { ::close(fd); return false; }
    std::memcpy(addr.sun_path, path.data(), path.size() + 1);
    const int rc = ::connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr));
    const int err = errno;
    ::close(fd);
    return rc == 0 || err == EINPROGRESS;
}

} // namespace

LocalIpcServer::LocalIpcServer(const DaemonLogger *logger) : logger_(logger) {}
LocalIpcServer::~LocalIpcServer() { close(); }

void LocalIpcServer::setPeerUidVerifierForTest(PeerUidVerifier v) { uid_verifier_ = std::move(v); }
void LocalIpcServer::setFrameCallback(LocalFrameCallback cb) { frame_cb_ = std::move(cb); }
void LocalIpcServer::setDisconnectCallback(LocalDisconnectCallback cb) {
    disconnect_cb_ = std::move(cb);
}

proto::Result<void> LocalIpcServer::listen(std::string_view endpoint_path) {
    close();
    if (auto valid = validateUnixSocketPath(endpoint_path); !valid) {
        if (logger_) logger_->emitAuthRejected("ipc_socket_path_invalid");
        return valid.error();
    }
    const std::string path(endpoint_path);
    if (auto dir_ok = ensureSecureOwnerDir(parentDirectoryOf(path)); !dir_ok) {
        if (logger_) logger_->emitAuthRejected("ipc_runtime_dir_insecure");
        return dir_ok.error();
    }

    struct stat st {};
    if (::lstat(path.c_str(), &st) == 0) {
        if (S_ISLNK(st.st_mode) || !S_ISSOCK(st.st_mode) || st.st_uid != ::geteuid()) {
            if (logger_) logger_->emitAuthRejected("ipc_socket_entry_untrusted");
            return {proto::ErrorCode::AuthRejected, "untrusted existing socket entry"};
        }
        if (probeExistingSocketActive(path)) {
            return {proto::ErrorCode::InvalidState, "daemon already listening on socket"};
        }
        if (::unlink(path.c_str()) != 0 && errno != ENOENT) {
            return {proto::ErrorCode::InternalError, "failed removing stale socket"};
        }
    }

    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0 || !setNonBlockingCloexec(fd)) {
        if (fd >= 0) ::close(fd);
        return {proto::ErrorCode::InternalError, "socket setup failed"};
    }

    struct sockaddr_un addr {};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.data(), path.size() + 1);

    const mode_t old_umask = ::umask(0077);
    const int bind_rc = ::bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr));
    ::umask(old_umask);
    if (bind_rc != 0 || ::chmod(path.c_str(), 0600) != 0 || ::listen(fd, 16) != 0) {
        ::close(fd);
        if (bind_rc == 0) ::unlink(path.c_str());
        return {proto::ErrorCode::InternalError, "bind/chmod/listen failed"};
    }

    listen_fd_ = fd;
    socket_path_ = path;
    owns_socket_file_ = true;
    return {};
}

void LocalIpcServer::close() noexcept {
    for (auto &[id, c] : clients_) {
        if (c.fd >= 0) ::close(c.fd);
    }
    clients_.clear();
    if (listen_fd_ >= 0) { ::close(listen_fd_); listen_fd_ = -1; }
    if (owns_socket_file_ && !socket_path_.empty()) ::unlink(socket_path_.c_str());
    owns_socket_file_ = false;
    socket_path_.clear();
}

bool LocalIpcServer::verifyPeerUid(int fd) const {
    if (uid_verifier_) return uid_verifier_(fd);
#if defined(__APPLE__)
    uid_t euid = static_cast<uid_t>(-1), egid = static_cast<uid_t>(-1);
    return ::getpeereid(fd, &euid, &egid) == 0 && euid == ::geteuid();
#else
    struct ucred cred {};
    socklen_t len = sizeof(cred);
    return ::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0 &&
           len == sizeof(cred) && cred.uid == ::geteuid();
#endif
}

std::vector<LocalIpcPollEntry> LocalIpcServer::pollEntries() const {
    std::vector<LocalIpcPollEntry> out;
    if (listen_fd_ >= 0) out.push_back({listen_fd_, false});
    for (const auto &[id, c] : clients_) out.push_back({c.fd, !c.tx_queue.empty()});
    return out;
}

void LocalIpcServer::acceptPending() {
    if (listen_fd_ < 0) return;
    for (;;) {
        const int cfd = ::accept(listen_fd_, nullptr, nullptr);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (!setNonBlockingCloexec(cfd)) { ::close(cfd); continue; }
        if (!verifyPeerUid(cfd)) {
            if (logger_) logger_->emitAuthRejected("ipc_uid_mismatch");
            ::close(cfd);
            continue;
        }
        if (clients_.size() >= kMaxLocalIpcClients) { ::close(cfd); continue; }
        ClientConn conn;
        conn.id = next_client_id_++;
        conn.fd = cfd;
        clients_.emplace(conn.id, std::move(conn));
    }
}

void LocalIpcServer::serviceReadyFds(const std::unordered_map<int, short> &revents) {
    if (listen_fd_ >= 0) {
        if (auto it = revents.find(listen_fd_); it != revents.end() && (it->second & POLLIN)) {
            acceptPending();
        }
    }
    std::vector<uint64_t> ids;
    ids.reserve(clients_.size());
    for (const auto &[id, c] : clients_) ids.push_back(id);
    for (const uint64_t id : ids) {
        auto it = clients_.find(id);
        if (it == clients_.end()) continue;
        auto rev = revents.find(it->second.fd);
        if (rev == revents.end() || rev->second == 0) continue;
        if (rev->second & (POLLERR | POLLNVAL)) { dropClient(id); continue; }
        if (rev->second & POLLOUT) handleClientWrite(id);
        if (clients_.contains(id) && (rev->second & (POLLIN | POLLHUP))) handleClientRead(id);
    }
}

void LocalIpcServer::handleClientRead(uint64_t client_id) {
    auto it = clients_.find(client_id);
    if (it == clients_.end()) return;
    auto compact_rx = [](ClientConn &c) {
        if (c.rx_off == 0) return;
        if (c.rx_off >= c.rx_buf.size()) {
            c.rx_buf.clear();
            c.rx_off = 0;
            if (c.rx_buf.capacity() > 65536) std::vector<uint8_t>{}.swap(c.rx_buf);
            return;
        }
        if (c.rx_off >= 65536 || c.rx_off * 2 >= c.rx_buf.size()) {
            const size_t rem = c.rx_buf.size() - c.rx_off;
            std::memmove(c.rx_buf.data(), c.rx_buf.data() + c.rx_off, rem);
            c.rx_buf.resize(rem);
            c.rx_off = 0;
            if (c.rx_buf.capacity() > 131072 && rem < 65536) c.rx_buf.shrink_to_fit();
        }
    };
    uint8_t tmp[16384];
    for (int turn = 0; turn < 8; ++turn) {
        const ssize_t n = ::read(it->second.fd, tmp, sizeof(tmp));
        if (n > 0) {
            compact_rx(it->second);
            auto &rx = it->second.rx_buf;
            if ((rx.size() - it->second.rx_off) + static_cast<size_t>(n) >
                proto::kMaxInnerFrameBytes + 131072) {
                if (logger_) logger_->emitCodecLimit("ipc_rx_buffer_exceeded");
                dropClient(client_id);
                return;
            }
            rx.insert(rx.end(), tmp, tmp + n);
        } else if (n == 0) {
            dropClient(client_id);
            return;
        } else if (errno == EINTR) {
            continue;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        } else {
            dropClient(client_id);
            return;
        }
    }

    while (clients_.contains(client_id)) {
        auto &c = clients_.at(client_id);
        const size_t avail = c.rx_buf.size() - c.rx_off;
        if (avail < proto::kInnerHeaderBytes) break;
        const uint8_t *hdr = c.rx_buf.data() + c.rx_off;
        const uint32_t payload_len = readU32BE(hdr + 1);
        if (payload_len > proto::kMaxInnerPayloadBytes) {
            if (logger_) logger_->emitCodecLimit("ipc_frame_too_large");
            sendFrame(client_id, proto::ErrorFrame{proto::ErrorCode::FrameTooLarge,
                                                   "ipc_frame_too_large"});
            handleClientWrite(client_id);
            dropClient(client_id);
            return;
        }
        const size_t total = proto::kInnerHeaderBytes + payload_len;
        if (avail < total) break;

        std::vector<uint8_t> frame_bytes(hdr, hdr + total);
        c.rx_off += total;
        compact_rx(c);

        auto decoded = proto::decodeFrame(frame_bytes);
        if (!decoded) {
            if (decoded.code() == proto::ErrorCode::FrameTooLarge && logger_) {
                logger_->emitCodecLimit("ipc_inner_decode_too_large");
            }
            sendFrame(client_id, proto::ErrorFrame{decoded.code(), decoded.error().message});
            continue;
        }
        if (frame_cb_) frame_cb_(client_id, decoded.value());
    }
}

void LocalIpcServer::handleClientWrite(uint64_t client_id) {
    auto it = clients_.find(client_id);
    if (it == clients_.end()) return;
    auto &c = it->second;
    while (!c.tx_queue.empty()) {
        const auto &front = c.tx_queue.front();
        const ssize_t w = ::send(c.fd, front.data() + c.tx_front_off,
                                 front.size() - c.tx_front_off, MSG_NOSIGNAL);
        if (w > 0) {
            c.tx_front_off += static_cast<size_t>(w);
            c.tx_queued_bytes -= static_cast<size_t>(w);
            if (c.tx_front_off >= front.size()) {
                c.tx_queue.pop_front();
                c.tx_front_off = 0;
            }
            continue;
        }
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        dropClient(client_id);
        return;
    }
}

void LocalIpcServer::dropClient(uint64_t client_id) {
    auto it = clients_.find(client_id);
    if (it == clients_.end()) return;
    if (it->second.fd >= 0) ::close(it->second.fd);
    clients_.erase(it);
    if (disconnect_cb_) disconnect_cb_(client_id);
}

bool LocalIpcServer::queueEncodedBytes(ClientConn &c, std::vector<uint8_t> encoded) {
    if (c.tx_queued_bytes + encoded.size() > kMaxLocalIpcSendQueueBytes) return false;
    c.tx_queued_bytes += encoded.size();
    c.tx_queue.push_back(std::move(encoded));
    return true;
}

bool LocalIpcServer::sendFrame(uint64_t client_id, const proto::FrameVariant &frame) {
    auto it = clients_.find(client_id);
    if (it == clients_.end()) return false;
    auto enc = proto::encodeFrame(frame);
    if (!enc) return false;
    if (!queueEncodedBytes(it->second, std::move(enc.value()))) {
        dropClient(client_id);
        return false;
    }
    handleClientWrite(client_id);
    return clients_.contains(client_id);
}

void LocalIpcServer::broadcastFrame(const proto::FrameVariant &frame) {
    auto enc = proto::encodeFrame(frame);
    if (!enc) return;
    std::vector<uint64_t> ids;
    ids.reserve(clients_.size());
    for (const auto &[id, c] : clients_) ids.push_back(id);
    for (const uint64_t id : ids) {
        auto it = clients_.find(id);
        if (it == clients_.end()) continue;
        if (!queueEncodedBytes(it->second, enc.value())) dropClient(id);
        else handleClientWrite(id);
    }
}

void LocalIpcServer::broadcastToPaneSubscribers(std::string_view pane_id,
                                                const proto::FrameVariant &frame) {
    auto enc = proto::encodeFrame(frame);
    if (!enc) return;
    for (const uint64_t id : subscribersForPane(pane_id)) {
        auto it = clients_.find(id);
        if (it == clients_.end()) continue;
        if (!queueEncodedBytes(it->second, enc.value())) dropClient(id);
        else handleClientWrite(id);
    }
}

void LocalIpcServer::subscribeClientToPane(uint64_t client_id,
                                           std::string_view pane_id,
                                           bool allow_zlib) {
    if (auto it = clients_.find(client_id); it != clients_.end()) {
        it->second.allow_zlib = allow_zlib;
        it->second.subscribed_panes.emplace(pane_id);
    }
}

void LocalIpcServer::unsubscribeClientFromPane(uint64_t client_id,
                                               std::string_view pane_id) {
    if (auto it = clients_.find(client_id); it != clients_.end()) {
        it->second.subscribed_panes.erase(std::string(pane_id));
    }
}

bool LocalIpcServer::clientSupportsZlib(uint64_t client_id) const noexcept {
    auto it = clients_.find(client_id);
    return it != clients_.end() && it->second.allow_zlib;
}

std::vector<uint64_t> LocalIpcServer::subscribersForPane(std::string_view pane_id) const {
    const std::string pid(pane_id);
    std::vector<uint64_t> ids;
    for (const auto &[id, c] : clients_) {
        if (c.subscribed_panes.contains(pid)) ids.push_back(id);
    }
    return ids;
}

} // namespace ghostty_union::daemon
