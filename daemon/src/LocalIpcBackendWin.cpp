#include "ghostty_union_daemon/ILocalIpcBackend.h"
#include "ghostty_union_daemon/LocalIpcServer.h"

#include "ghostty_union_daemon/DaemonPaths.h"
#include "ghostty_union_platform_fs/PlatformPaths.h"

#ifdef _WIN32
#include <algorithm>
#include <cstring>
#include <vector>

#include <windows.h>
#include <sddl.h>
#endif

namespace ghostty_union::daemon {

#ifdef _WIN32

namespace {

constexpr DWORD kPipeBufferBytes = 65536;
constexpr size_t kReadBufBytes = 16384;
constexpr size_t kMaxWriteChunkBytes = 65536;

std::string queryCurrentUserSid() {
    return platform_fs::queryCurrentUserWindowsSid();
}

proto::Result<void *> createOwnerOnlyPipeInstance(std::string_view pipe_name,
                                                  bool first_instance) {
    if (!isValidWindowsPipeName(pipe_name)) {
        return proto::Result<void *>(proto::ErrorCode::InvalidArgument,
                                     "invalid Windows pipe name");
    }
    const std::string_view sid = pipe_name.substr(kWindowsPipePrefix.size());
    const std::string sddl = "D:P(A;;GA;;;" + std::string(sid) + ")";

    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorA(
            sddl.c_str(), SDDL_REVISION_1, &sd, nullptr)) {
        return proto::Result<void *>(proto::ErrorCode::AuthRejected,
                                     "failed building owner-only SID DACL");
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;

    DWORD open_mode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
    if (first_instance) open_mode |= FILE_FLAG_FIRST_PIPE_INSTANCE;

    const std::string name(pipe_name);
    HANDLE pipe = ::CreateNamedPipeA(
        name.c_str(),
        open_mode,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        PIPE_UNLIMITED_INSTANCES,
        kPipeBufferBytes,
        kPipeBufferBytes,
        0,
        &sa);
    ::LocalFree(sd);
    if (pipe == INVALID_HANDLE_VALUE) {
        const DWORD err = ::GetLastError();
        if (first_instance && err == ERROR_ACCESS_DENIED) {
            return proto::Result<void *>(proto::ErrorCode::InvalidState,
                                         "daemon already listening on pipe");
        }
        return proto::Result<void *>(proto::ErrorCode::InternalError,
                                     "CreateNamedPipeA failed");
    }
    return static_cast<void *>(pipe);
}

struct WinClientState {
    HANDLE pipe{INVALID_HANDLE_VALUE};
    HANDLE read_event{nullptr};
    OVERLAPPED read_ov{};
    bool read_pending{false};
    uint8_t read_buf[kReadBufBytes]{};
    HANDLE write_event{nullptr};
    OVERLAPPED write_ov{};
    bool write_pending{false};
    std::vector<uint8_t> write_buf;
    LocalIpcTxQueue tx_queue;

    ~WinClientState() {
        if (pipe != INVALID_HANDLE_VALUE) {
            if (read_pending || write_pending) {
                ::CancelIoEx(pipe, nullptr);
                DWORD ignored = 0;
                if (read_pending) (void)::GetOverlappedResult(pipe, &read_ov, &ignored, TRUE);
                if (write_pending) (void)::GetOverlappedResult(pipe, &write_ov, &ignored, TRUE);
            }
            ::DisconnectNamedPipe(pipe);
            ::CloseHandle(pipe);
        }
        if (read_event) ::CloseHandle(read_event);
        if (write_event) ::CloseHandle(write_event);
    }

    WinClientState() = default;
    WinClientState(const WinClientState &) = delete;
    WinClientState &operator=(const WinClientState &) = delete;
};

class WinLocalIpcBackend final : public ILocalIpcBackend {
public:
    explicit WinLocalIpcBackend(const DaemonLogger *logger) : logger_(logger) {}
    ~WinLocalIpcBackend() override {
        close();
        if (connect_event_) {
            ::CloseHandle(connect_event_);
            connect_event_ = nullptr;
        }
    }

    void setCallbacks(Callbacks callbacks) override { callbacks_ = std::move(callbacks); }

    proto::Result<void> listen(std::string_view endpoint_path) override {
        close();
        if (!isValidWindowsPipeName(endpoint_path)) {
            if (logger_) logger_->emitAuthRejected("ipc_pipe_name_invalid");
            return {proto::ErrorCode::InvalidArgument, "invalid Windows pipe name"};
        }
        const std::string cur_sid = queryCurrentUserSid();
        const std::string_view req_sid = endpoint_path.substr(kWindowsPipePrefix.size());
        if (cur_sid.empty() || req_sid != cur_sid) {
            if (logger_) logger_->emitAuthRejected("ipc_pipe_sid_mismatch");
            return {proto::ErrorCode::AuthRejected, "Windows pipe SID must match current user"};
        }

        if (!connect_event_) {
            connect_event_ = ::CreateEventA(nullptr, TRUE, FALSE, nullptr);
            if (!connect_event_) {
                return {proto::ErrorCode::InternalError, "CreateEventA failed"};
            }
        }
        ::ResetEvent(connect_event_);
        std::memset(&connect_ov_, 0, sizeof(connect_ov_));
        connect_ov_.hEvent = connect_event_;

        auto first = createOwnerOnlyPipeInstance(endpoint_path, true);
        if (!first) {
            if (logger_ && first.code() == proto::ErrorCode::AuthRejected) {
                logger_->emitAuthRejected("ipc_pipe_dacl_failed");
            }
            return first.error();
        }
        listen_pipe_ = static_cast<HANDLE>(first.value());

        const BOOL ok = ::ConnectNamedPipe(listen_pipe_, &connect_ov_);
        if (ok) {
            connect_pending_ = false;
            ::SetEvent(connect_event_);
        } else {
            const DWORD err = ::GetLastError();
            if (err == ERROR_IO_PENDING) {
                connect_pending_ = true;
            } else if (err == ERROR_PIPE_CONNECTED) {
                connect_pending_ = false;
                ::SetEvent(connect_event_);
            } else {
                cancelListenPipe();
                return {proto::ErrorCode::InternalError, "ConnectNamedPipe failed"};
            }
        }

        endpoint_path_ = std::string(endpoint_path);
        listening_ = true;
        return {};
    }

    void close() noexcept override {
        clients_.clear();
        cancelListenPipe();
        listening_ = false;
        endpoint_path_.clear();
    }

    [[nodiscard]] bool isListening() const noexcept override { return listening_; }
    [[nodiscard]] const std::string &endpointPath() const noexcept override {
        return endpoint_path_;
    }

    [[nodiscard]] std::vector<LocalIpcPollEntry> pollEntries() const override { return {}; }
    void serviceReadyFds(const std::unordered_map<int, short> &) override {}

    void acceptPending(size_t current_clients, size_t max_clients) override {
        if (!listening_ || listen_pipe_ == INVALID_HANDLE_VALUE) return;
        size_t count = current_clients;
        for (int turn = 0; turn < 8; ++turn) {
            if (!listening_ || listen_pipe_ == INVALID_HANDLE_VALUE) break;
            if (connect_pending_) {
                DWORD ignored = 0;
                if (!::GetOverlappedResult(listen_pipe_, &connect_ov_, &ignored, FALSE)) {
                    const DWORD err = ::GetLastError();
                    if (err == ERROR_IO_INCOMPLETE) break;
                    if (!armConnect(endpoint_path_, false)) {
                        listening_ = false;
                        if (logger_) logger_->emitStoreFailure("ipc_pipe_rearm_failed");
                    }
                    break;
                }
                connect_pending_ = false;
            } else {
                if (::WaitForSingleObject(connect_event_, 0) != WAIT_OBJECT_0) break;
            }

            HANDLE accepted = listen_pipe_;
            listen_pipe_ = INVALID_HANDLE_VALUE;
            connect_pending_ = false;

            if (!armConnect(endpoint_path_, false)) {
                listening_ = false;
                if (logger_) logger_->emitStoreFailure("ipc_pipe_rearm_failed");
            }

            if (callbacks_.verify_peer_uid && !callbacks_.verify_peer_uid(-1)) {
                if (logger_) logger_->emitAuthRejected("ipc_uid_mismatch");
                ::DisconnectNamedPipe(accepted);
                ::CloseHandle(accepted);
                continue;
            }
            if (count >= max_clients) {
                ::DisconnectNamedPipe(accepted);
                ::CloseHandle(accepted);
                continue;
            }

            auto wc = std::make_unique<WinClientState>();
            wc->pipe = accepted;
            wc->read_event = ::CreateEventA(nullptr, TRUE, FALSE, nullptr);
            wc->write_event = ::CreateEventA(nullptr, TRUE, FALSE, nullptr);
            if (!wc->read_event || !wc->write_event) {
                continue;
            }

            const uint64_t cid = next_client_id_++;
            clients_.emplace(cid, std::move(wc));
            ++count;
            if (callbacks_.on_client_connected) callbacks_.on_client_connected(cid);
            serviceClientRead(cid);
        }
    }

    void serviceWait(int timeout_ms) override {
        if (!listening_) {
            if (timeout_ms > 0) ::Sleep(static_cast<DWORD>(timeout_ms));
            return;
        }

        acceptPending(clients_.size(), kMaxLocalIpcClients);

        bool any_write_pending = false;
        std::vector<HANDLE> wait_handles;
        wait_handles.reserve(std::min<size_t>(MAXIMUM_WAIT_OBJECTS, 1 + clients_.size()));
        if (connect_event_) wait_handles.push_back(connect_event_);

        std::vector<uint64_t> ids;
        ids.reserve(clients_.size());
        for (const auto &[id, _] : clients_) ids.push_back(id);

        for (const uint64_t id : ids) {
            auto wit = clients_.find(id);
            if (wit == clients_.end()) continue;
            if (wit->second->write_pending) {
                any_write_pending = true;
                if (wait_handles.size() < MAXIMUM_WAIT_OBJECTS && wit->second->write_event) {
                    wait_handles.push_back(wit->second->write_event);
                }
            }
            if (wait_handles.size() < MAXIMUM_WAIT_OBJECTS && wit->second->read_event) {
                wait_handles.push_back(wit->second->read_event);
            }
        }

        if (!wait_handles.empty() && timeout_ms > 0) {
            const DWORD wait_ms = any_write_pending
                ? static_cast<DWORD>(std::min(timeout_ms, 10))
                : static_cast<DWORD>(timeout_ms);
            (void)::WaitForMultipleObjects(static_cast<DWORD>(wait_handles.size()),
                                           wait_handles.data(), FALSE, wait_ms);
        }

        acceptPending(clients_.size(), kMaxLocalIpcClients);

        ids.clear();
        ids.reserve(clients_.size());
        for (const auto &[id, _] : clients_) ids.push_back(id);
        for (const uint64_t id : ids) {
            if (clients_.contains(id)) serviceClientWrite(id);
            if (clients_.contains(id)) serviceClientRead(id);
        }
    }

    bool enqueueWrite(uint64_t client_id, std::vector<uint8_t> bytes) override {
        auto wit = clients_.find(client_id);
        if (wit == clients_.end()) return false;
        if (!wit->second->tx_queue.enqueue(std::move(bytes), kMaxLocalIpcSendQueueBytes)) {
            return false;
        }
        serviceClientWrite(client_id);
        return clients_.contains(client_id);
    }

    void dropClient(uint64_t client_id) override {
        clients_.erase(client_id);
    }

private:
    void cancelListenPipe() noexcept {
        if (listen_pipe_ != INVALID_HANDLE_VALUE) {
            if (connect_pending_) {
                ::CancelIoEx(listen_pipe_, nullptr);
                DWORD ignored = 0;
                (void)::GetOverlappedResult(listen_pipe_, &connect_ov_, &ignored, TRUE);
                connect_pending_ = false;
            }
            ::CloseHandle(listen_pipe_);
            listen_pipe_ = INVALID_HANDLE_VALUE;
        }
    }

    bool armConnect(std::string_view pipe_name, bool first_instance) {
        cancelListenPipe();
        if (!connect_event_) {
            connect_event_ = ::CreateEventA(nullptr, TRUE, FALSE, nullptr);
            if (!connect_event_) return false;
        }
        ::ResetEvent(connect_event_);
        std::memset(&connect_ov_, 0, sizeof(connect_ov_));
        connect_ov_.hEvent = connect_event_;

        auto created = createOwnerOnlyPipeInstance(pipe_name, first_instance);
        if (!created) return false;
        listen_pipe_ = static_cast<HANDLE>(created.value());

        const BOOL ok = ::ConnectNamedPipe(listen_pipe_, &connect_ov_);
        if (ok) {
            connect_pending_ = false;
            ::SetEvent(connect_event_);
            return true;
        }
        const DWORD err = ::GetLastError();
        if (err == ERROR_IO_PENDING) {
            connect_pending_ = true;
            return true;
        }
        if (err == ERROR_PIPE_CONNECTED) {
            connect_pending_ = false;
            ::SetEvent(connect_event_);
            return true;
        }
        cancelListenPipe();
        return false;
    }

    void dropAndNotify(uint64_t client_id) {
        clients_.erase(client_id);
        if (callbacks_.on_client_disconnected) callbacks_.on_client_disconnected(client_id);
    }

    void serviceClientRead(uint64_t client_id) {
        for (int turn = 0; turn < 8; ++turn) {
            auto wit = clients_.find(client_id);
            if (wit == clients_.end()) return;
            auto &wc = *wit->second;
            if (wc.read_pending) {
                DWORD nread = 0;
                if (!::GetOverlappedResult(wc.pipe, &wc.read_ov, &nread, FALSE)) {
                    const DWORD err = ::GetLastError();
                    if (err == ERROR_IO_INCOMPLETE) return;
                    if (err == ERROR_MORE_DATA && nread > 0) {
                        wc.read_pending = false;
                        if (callbacks_.on_client_bytes) {
                            callbacks_.on_client_bytes(
                                client_id, std::span<const uint8_t>(wc.read_buf, nread));
                        }
                        if (!clients_.contains(client_id)) return;
                        continue;
                    }
                    dropAndNotify(client_id);
                    return;
                }
                wc.read_pending = false;
                if (nread == 0) {
                    dropAndNotify(client_id);
                    return;
                }
                if (callbacks_.on_client_bytes) {
                    callbacks_.on_client_bytes(
                        client_id, std::span<const uint8_t>(wc.read_buf, nread));
                }
                if (!clients_.contains(client_id)) return;
                continue;
            }

            ::ResetEvent(wc.read_event);
            std::memset(&wc.read_ov, 0, sizeof(wc.read_ov));
            wc.read_ov.hEvent = wc.read_event;
            DWORD nread = 0;
            const BOOL ok = ::ReadFile(wc.pipe, wc.read_buf, kReadBufBytes, &nread, &wc.read_ov);
            if (ok) {
                if (nread == 0) {
                    dropAndNotify(client_id);
                    return;
                }
                if (callbacks_.on_client_bytes) {
                    callbacks_.on_client_bytes(
                        client_id, std::span<const uint8_t>(wc.read_buf, nread));
                }
                if (!clients_.contains(client_id)) return;
                continue;
            }
            const DWORD err = ::GetLastError();
            if (err == ERROR_IO_PENDING) {
                wc.read_pending = true;
                return;
            }
            if (err == ERROR_MORE_DATA && nread > 0) {
                if (callbacks_.on_client_bytes) {
                    callbacks_.on_client_bytes(
                        client_id, std::span<const uint8_t>(wc.read_buf, nread));
                }
                if (!clients_.contains(client_id)) return;
                continue;
            }
            dropAndNotify(client_id);
            return;
        }
    }

    void serviceClientWrite(uint64_t client_id) {
        for (;;) {
            auto wit = clients_.find(client_id);
            if (wit == clients_.end()) return;
            auto &wc = *wit->second;

            if (wc.write_pending) {
                DWORD written = 0;
                if (!::GetOverlappedResult(wc.pipe, &wc.write_ov, &written, FALSE)) {
                    const DWORD err = ::GetLastError();
                    if (err == ERROR_IO_INCOMPLETE) return;
                    dropAndNotify(client_id);
                    return;
                }
                wc.write_pending = false;
                wc.write_buf.clear();
                wc.tx_queue.consume(written);
                continue;
            }
            if (wc.tx_queue.empty()) return;

            const size_t chunk = std::min(wc.tx_queue.frontRemaining(), kMaxWriteChunkBytes);
            const uint8_t *src = wc.tx_queue.frontData();
            wc.write_buf.assign(src, src + chunk);
            ::ResetEvent(wc.write_event);
            std::memset(&wc.write_ov, 0, sizeof(wc.write_ov));
            wc.write_ov.hEvent = wc.write_event;

            DWORD written = 0;
            const BOOL ok = ::WriteFile(wc.pipe, wc.write_buf.data(),
                                        static_cast<DWORD>(wc.write_buf.size()),
                                        &written, &wc.write_ov);
            if (ok) {
                wc.write_buf.clear();
                wc.tx_queue.consume(written);
                continue;
            }
            const DWORD err = ::GetLastError();
            if (err == ERROR_IO_PENDING) {
                wc.write_pending = true;
                return;
            }
            dropAndNotify(client_id);
            return;
        }
    }

    const DaemonLogger *logger_;
    Callbacks callbacks_;
    HANDLE listen_pipe_{INVALID_HANDLE_VALUE};
    HANDLE connect_event_{nullptr};
    OVERLAPPED connect_ov_{};
    bool connect_pending_{false};
    bool listening_{false};
    std::string endpoint_path_;
    uint64_t next_client_id_{1};
    std::unordered_map<uint64_t, std::unique_ptr<WinClientState>> clients_;
};

} // namespace

proto::Result<void *> createOwnerOnlyWindowsPipe(std::string_view pipe_name) {
    return createOwnerOnlyPipeInstance(pipe_name, true);
}

std::unique_ptr<ILocalIpcBackend> createPlatformLocalIpcBackend(const DaemonLogger *logger) {
    return std::make_unique<WinLocalIpcBackend>(logger);
}

#endif

} // namespace ghostty_union::daemon
