#include "ghostty_union_daemon/ILocalIpcBackend.h"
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
#include "ghostty_union_net_ws/NativeSocket.h"
#include "ghostty_union_platform_fs/PrivateFileIo.h"

namespace ghostty_union::daemon {

namespace {

bool setNonBlockingCloexec(int fd) noexcept {
    return net_ws::setSocketNonBlockingCloexec(fd, false);
}

bool probeExistingSocketActive(const std::string &path) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;
    setNonBlockingCloexec(fd);
    struct sockaddr_un addr {};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof(addr.sun_path)) {
        ::close(fd);
        return false;
    }
    std::memcpy(addr.sun_path, path.data(), path.size() + 1);
    const int rc = ::connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr));
    const int err = errno;
    ::close(fd);
    return rc == 0 || err == EINPROGRESS;
}

class PosixLocalIpcBackend final : public ILocalIpcBackend {
public:
    explicit PosixLocalIpcBackend(const DaemonLogger *logger) : logger_(logger) {}
    ~PosixLocalIpcBackend() override { close(); }

    void setCallbacks(Callbacks callbacks) override { callbacks_ = std::move(callbacks); }

    proto::Result<void> listen(std::string_view endpoint_path) override {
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

    void close() noexcept override {
        for (auto &[id, c] : clients_) {
            if (c.fd >= 0) ::close(c.fd);
        }
        clients_.clear();
        if (listen_fd_ >= 0) {
            ::close(listen_fd_);
            listen_fd_ = -1;
        }
        if (owns_socket_file_ && !socket_path_.empty()) {
            ::unlink(socket_path_.c_str());
        }
        owns_socket_file_ = false;
        socket_path_.clear();
    }

    [[nodiscard]] bool isListening() const noexcept override { return listen_fd_ >= 0; }
    [[nodiscard]] const std::string &endpointPath() const noexcept override { return socket_path_; }

    [[nodiscard]] std::vector<LocalIpcPollEntry> pollEntries() const override {
        std::vector<LocalIpcPollEntry> out;
        if (listen_fd_ >= 0) out.push_back({listen_fd_, false});
        for (const auto &[id, c] : clients_) {
            out.push_back({c.fd, !c.tx_queue.empty()});
        }
        return out;
    }

    void acceptPending(size_t current_clients, size_t max_clients) override {
        if (listen_fd_ < 0) return;
        size_t count = current_clients;
        for (;;) {
            const int cfd = ::accept(listen_fd_, nullptr, nullptr);
            if (cfd < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (!setNonBlockingCloexec(cfd)) {
                ::close(cfd);
                continue;
            }
            if (!verifyPeerUid(cfd)) {
                if (logger_) logger_->emitAuthRejected("ipc_uid_mismatch");
                ::close(cfd);
                continue;
            }
            if (count >= max_clients) {
                ::close(cfd);
                continue;
            }
            const uint64_t id = next_client_id_++;
            clients_.emplace(id, ClientFdState{cfd, {}});
            ++count;
            if (callbacks_.on_client_connected) callbacks_.on_client_connected(id);
        }
    }

    void serviceReadyFds(const std::unordered_map<int, short> &revents) override {
        if (listen_fd_ >= 0) {
            if (auto it = revents.find(listen_fd_); it != revents.end() && (it->second & POLLIN)) {
                acceptPending(clients_.size(), kMaxLocalIpcClients);
            }
        }
        std::vector<uint64_t> ids;
        ids.reserve(clients_.size());
        for (const auto &[id, _] : clients_) ids.push_back(id);
        for (const uint64_t id : ids) {
            auto it = clients_.find(id);
            if (it == clients_.end()) continue;
            auto rev = revents.find(it->second.fd);
            if (rev == revents.end() || rev->second == 0) continue;
            if (rev->second & (POLLERR | POLLNVAL)) {
                dropAndNotify(id);
                continue;
            }
            if (rev->second & POLLOUT) flushWrite(id);
            if (clients_.contains(id) && (rev->second & (POLLIN | POLLHUP))) readClient(id);
        }
    }

    void serviceWait(int /*timeout_ms*/) override {}

    bool enqueueWrite(uint64_t client_id, std::vector<uint8_t> bytes) override {
        auto it = clients_.find(client_id);
        if (it == clients_.end()) return false;
        if (!it->second.tx_queue.enqueue(std::move(bytes), kMaxLocalIpcSendQueueBytes)) {
            return false;
        }
        flushWrite(client_id);
        return clients_.contains(client_id);
    }

    void dropClient(uint64_t client_id) override {
        auto it = clients_.find(client_id);
        if (it == clients_.end()) return;
        if (it->second.fd >= 0) ::close(it->second.fd);
        clients_.erase(it);
    }

private:
    struct ClientFdState {
        int fd{-1};
        LocalIpcTxQueue tx_queue;
    };

    bool verifyPeerUid(int fd) const {
        if (!platform_fs::verifyUnixPeerUidMatchesSelf(fd)) return false;
        return callbacks_.verify_peer_uid ? callbacks_.verify_peer_uid(fd) : true;
    }

    void dropAndNotify(uint64_t client_id) {
        dropClient(client_id);
        if (callbacks_.on_client_disconnected) callbacks_.on_client_disconnected(client_id);
    }

    void readClient(uint64_t client_id) {
        uint8_t tmp[16384];
        for (int turn = 0; turn < 8; ++turn) {
            auto it = clients_.find(client_id);
            if (it == clients_.end()) return;
            const ssize_t n = ::read(it->second.fd, tmp, sizeof(tmp));
            if (n > 0) {
                if (callbacks_.on_client_bytes) {
                    callbacks_.on_client_bytes(
                        client_id, std::span<const uint8_t>(tmp, static_cast<size_t>(n)));
                }
                if (!clients_.contains(client_id)) return;
            } else if (n == 0) {
                dropAndNotify(client_id);
                return;
            } else if (errno == EINTR) {
                continue;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            } else {
                dropAndNotify(client_id);
                return;
            }
        }
    }

    void flushWrite(uint64_t client_id) {
        auto it = clients_.find(client_id);
        if (it == clients_.end()) return;
        auto &c = it->second;
        while (!c.tx_queue.empty()) {
            const ssize_t w = net_ws::nativeSocketSend(
                c.fd, c.tx_queue.frontData(), c.tx_queue.frontRemaining());
            if (w > 0) {
                c.tx_queue.consume(static_cast<size_t>(w));
                continue;
            }
            if (w < 0 && errno == EINTR) continue;
            if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
            dropAndNotify(client_id);
            return;
        }
    }

    const DaemonLogger *logger_;
    Callbacks callbacks_;
    int listen_fd_{-1};
    std::string socket_path_;
    bool owns_socket_file_{false};
    uint64_t next_client_id_{1};
    std::unordered_map<uint64_t, ClientFdState> clients_;
};

} // namespace

std::unique_ptr<ILocalIpcBackend> createPlatformLocalIpcBackend(const DaemonLogger *logger) {
    return std::make_unique<PosixLocalIpcBackend>(logger);
}

} // namespace ghostty_union::daemon
