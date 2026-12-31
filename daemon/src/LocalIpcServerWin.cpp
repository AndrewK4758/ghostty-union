#include "ghostty_union_daemon/LocalIpcServer.h"

#include "ghostty_union_daemon/DaemonPaths.h"
#include "ghostty_union_proto/Constants.h"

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
constexpr size_t kMaxRxBufferBytes = proto::kMaxInnerFrameBytes + 131072u;

uint32_t readU32BE(const uint8_t *p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

std::string queryCurrentUserSid() {
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return {};
    }
    DWORD needed = 0;
    ::GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    if (needed == 0) {
        ::CloseHandle(token);
        return {};
    }
    std::vector<uint8_t> buf(needed);
    if (!::GetTokenInformation(token, TokenUser, buf.data(), needed, &needed)) {
        ::CloseHandle(token);
        return {};
    }
    ::CloseHandle(token);
    auto *tu = reinterpret_cast<TOKEN_USER *>(buf.data());
    LPSTR sid_str = nullptr;
    if (!::ConvertSidToStringSidA(tu->User.Sid, &sid_str) || !sid_str) {
        return {};
    }
    std::string out(sid_str);
    ::LocalFree(sid_str);
    return out;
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

} // namespace

struct LocalIpcServer::WinState {
    HANDLE listen_pipe{INVALID_HANDLE_VALUE};
    HANDLE connect_event{nullptr};
    OVERLAPPED connect_ov{};
    bool connect_pending{false};
    bool listening{false};
    std::unordered_map<uint64_t, std::unique_ptr<WinClientState>> clients;

    void cancelListenPipe() noexcept {
        if (listen_pipe != INVALID_HANDLE_VALUE) {
            if (connect_pending) {
                ::CancelIoEx(listen_pipe, nullptr);
                DWORD ignored = 0;
                (void)::GetOverlappedResult(listen_pipe, &connect_ov, &ignored, TRUE);
                connect_pending = false;
            }
            ::CloseHandle(listen_pipe);
            listen_pipe = INVALID_HANDLE_VALUE;
        }
    }

    bool armConnect(std::string_view pipe_name, bool first_instance) {
        cancelListenPipe();
        if (!connect_event) {
            connect_event = ::CreateEventA(nullptr, TRUE, FALSE, nullptr);
            if (!connect_event) return false;
        }
        ::ResetEvent(connect_event);
        std::memset(&connect_ov, 0, sizeof(connect_ov));
        connect_ov.hEvent = connect_event;

        auto created = createOwnerOnlyPipeInstance(pipe_name, first_instance);
        if (!created) return false;
        listen_pipe = static_cast<HANDLE>(created.value());

        const BOOL ok = ::ConnectNamedPipe(listen_pipe, &connect_ov);
        if (ok) {
            // Client connected synchronously; signal event for immediate accept.
            connect_pending = false;
            ::SetEvent(connect_event);
            return true;
        }
        const DWORD err = ::GetLastError();
        if (err == ERROR_IO_PENDING) {
            connect_pending = true;
            return true;
        }
        if (err == ERROR_PIPE_CONNECTED) {
            connect_pending = false;
            ::SetEvent(connect_event);
            return true;
        }
        cancelListenPipe();
        return false;
    }

    ~WinState() {
        clients.clear();
        cancelListenPipe();
        if (connect_event) {
            ::CloseHandle(connect_event);
            connect_event = nullptr;
        }
    }
};

proto::Result<void *> createOwnerOnlyWindowsPipe(std::string_view pipe_name) {
    return createOwnerOnlyPipeInstance(pipe_name, true);
}

LocalIpcServer::LocalIpcServer(const DaemonLogger *logger)
    : logger_(logger), win_(std::make_unique<WinState>()) {}

LocalIpcServer::~LocalIpcServer() { close(); }

void LocalIpcServer::setPeerUidVerifierForTest(PeerUidVerifier v) { uid_verifier_ = std::move(v); }
void LocalIpcServer::setFrameCallback(LocalFrameCallback cb) { frame_cb_ = std::move(cb); }
void LocalIpcServer::setDisconnectCallback(LocalDisconnectCallback cb) {
    disconnect_cb_ = std::move(cb);
}

bool LocalIpcServer::isListening() const noexcept {
    return win_ && win_->listening;
}

proto::Result<void> LocalIpcServer::listen(std::string_view endpoint_path) {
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

    if (!win_->connect_event) {
        win_->connect_event = ::CreateEventA(nullptr, TRUE, FALSE, nullptr);
        if (!win_->connect_event) {
            return {proto::ErrorCode::InternalError, "CreateEventA failed"};
        }
    }
    ::ResetEvent(win_->connect_event);
    std::memset(&win_->connect_ov, 0, sizeof(win_->connect_ov));
    win_->connect_ov.hEvent = win_->connect_event;

    auto first = createOwnerOnlyPipeInstance(endpoint_path, true);
    if (!first) {
        if (logger_ && first.code() == proto::ErrorCode::AuthRejected) {
            logger_->emitAuthRejected("ipc_pipe_dacl_failed");
        }
        return first.error();
    }
    win_->listen_pipe = static_cast<HANDLE>(first.value());

    const BOOL ok = ::ConnectNamedPipe(win_->listen_pipe, &win_->connect_ov);
    if (ok) {
        win_->connect_pending = false;
        ::SetEvent(win_->connect_event);
    } else {
        const DWORD err = ::GetLastError();
        if (err == ERROR_IO_PENDING) {
            win_->connect_pending = true;
        } else if (err == ERROR_PIPE_CONNECTED) {
            win_->connect_pending = false;
            ::SetEvent(win_->connect_event);
        } else {
            win_->cancelListenPipe();
            return {proto::ErrorCode::InternalError, "ConnectNamedPipe failed"};
        }
    }

    socket_path_ = std::string(endpoint_path);
    owns_socket_file_ = true;
    win_->listening = true;
    return {};
}

void LocalIpcServer::close() noexcept {
    if (win_) {
        win_->clients.clear();
        win_->cancelListenPipe();
        win_->listening = false;
    }
    clients_.clear();
    owns_socket_file_ = false;
    socket_path_.clear();
}

bool LocalIpcServer::verifyPeerUid(int fd) const {
    if (uid_verifier_) return uid_verifier_(fd);
    return true; // Owner-only SID DACL + PIPE_REJECT_REMOTE_CLIENTS enforce peer identity.
}

std::vector<LocalIpcPollEntry> LocalIpcServer::pollEntries() const {
    return {};
}

void LocalIpcServer::serviceReadyFds(const std::unordered_map<int, short> &) {}

void LocalIpcServer::acceptPending() {
    if (!win_ || !win_->listening || win_->listen_pipe == INVALID_HANDLE_VALUE) return;
    for (int turn = 0; turn < 8; ++turn) {
        if (!win_->listening || win_->listen_pipe == INVALID_HANDLE_VALUE) break;
        if (win_->connect_pending) {
            DWORD ignored = 0;
            if (!::GetOverlappedResult(win_->listen_pipe, &win_->connect_ov, &ignored, FALSE)) {
                const DWORD err = ::GetLastError();
                if (err == ERROR_IO_INCOMPLETE) break;
                if (!win_->armConnect(socket_path_, false)) {
                    win_->listening = false;
                    if (logger_) logger_->emitStoreFailure("ipc_pipe_rearm_failed");
                }
                break;
            }
            win_->connect_pending = false;
        } else {
            if (::WaitForSingleObject(win_->connect_event, 0) != WAIT_OBJECT_0) break;
        }

        HANDLE accepted = win_->listen_pipe;
        win_->listen_pipe = INVALID_HANDLE_VALUE;
        win_->connect_pending = false;

        if (!win_->armConnect(socket_path_, false)) {
            win_->listening = false;
            if (logger_) logger_->emitStoreFailure("ipc_pipe_rearm_failed");
        }

        if (!verifyPeerUid(-1)) {
            if (logger_) logger_->emitAuthRejected("ipc_uid_mismatch");
            ::DisconnectNamedPipe(accepted);
            ::CloseHandle(accepted);
            continue;
        }
        if (clients_.size() >= kMaxLocalIpcClients) {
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

        ClientConn conn;
        conn.id = next_client_id_++;
        conn.fd = -1;
        const uint64_t cid = conn.id;
        clients_.emplace(cid, std::move(conn));
        win_->clients.emplace(cid, std::move(wc));
        handleClientRead(cid);
    }
}

void LocalIpcServer::serviceWindows(int timeout_ms) {
    if (!win_ || !win_->listening) {
        if (timeout_ms > 0) ::Sleep(static_cast<DWORD>(timeout_ms));
        return;
    }

    acceptPending();

    bool any_write_pending = false;
    std::vector<HANDLE> wait_handles;
    wait_handles.reserve(std::min<size_t>(MAXIMUM_WAIT_OBJECTS, 1 + win_->clients.size()));
    if (win_->connect_event) wait_handles.push_back(win_->connect_event);

    std::vector<uint64_t> ids;
    ids.reserve(win_->clients.size());
    for (const auto &[id, _] : win_->clients) ids.push_back(id);

    for (const uint64_t id : ids) {
        auto wit = win_->clients.find(id);
        if (wit == win_->clients.end()) continue;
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

    acceptPending();

    ids.clear();
    ids.reserve(win_->clients.size());
    for (const auto &[id, _] : win_->clients) ids.push_back(id);
    for (const uint64_t id : ids) {
        if (clients_.contains(id)) handleClientWrite(id);
        if (clients_.contains(id)) handleClientRead(id);
    }
}

void LocalIpcServer::handleClientRead(uint64_t client_id) {
    if (!win_) return;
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

    auto append_and_parse = [&](const uint8_t *data, size_t n) -> bool {
        auto it = clients_.find(client_id);
        if (it == clients_.end()) return false;
        compact_rx(it->second);
        auto &rx = it->second.rx_buf;
        if ((rx.size() - it->second.rx_off) + n > kMaxRxBufferBytes) {
            if (logger_) logger_->emitCodecLimit("ipc_rx_buffer_exceeded");
            dropClient(client_id);
            return false;
        }
        rx.insert(rx.end(), data, data + n);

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
                return false;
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
        return clients_.contains(client_id);
    };

    for (int turn = 0; turn < 8; ++turn) {
        auto wit = win_->clients.find(client_id);
        if (wit == win_->clients.end()) return;
        auto &wc = *wit->second;
        if (wc.read_pending) {
            DWORD nread = 0;
            if (!::GetOverlappedResult(wc.pipe, &wc.read_ov, &nread, FALSE)) {
                const DWORD err = ::GetLastError();
                if (err == ERROR_IO_INCOMPLETE) return;
                if (err == ERROR_MORE_DATA && nread > 0) {
                    wc.read_pending = false;
                    if (!append_and_parse(wc.read_buf, nread)) return;
                    continue;
                }
                dropClient(client_id);
                return;
            }
            wc.read_pending = false;
            if (nread == 0) {
                dropClient(client_id);
                return;
            }
            if (!append_and_parse(wc.read_buf, nread)) return;
            continue;
        }

        ::ResetEvent(wc.read_event);
        std::memset(&wc.read_ov, 0, sizeof(wc.read_ov));
        wc.read_ov.hEvent = wc.read_event;
        DWORD nread = 0;
        const BOOL ok = ::ReadFile(wc.pipe, wc.read_buf, kReadBufBytes, &nread, &wc.read_ov);
        if (ok) {
            if (nread == 0) {
                dropClient(client_id);
                return;
            }
            if (!append_and_parse(wc.read_buf, nread)) return;
            continue;
        }
        const DWORD err = ::GetLastError();
        if (err == ERROR_IO_PENDING) {
            wc.read_pending = true;
            return;
        }
        if (err == ERROR_MORE_DATA && nread > 0) {
            if (!append_and_parse(wc.read_buf, nread)) return;
            continue;
        }
        dropClient(client_id);
        return;
    }
}

void LocalIpcServer::handleClientWrite(uint64_t client_id) {
    if (!win_) return;
    auto consume_tx = [&](ClientConn &c, size_t count) {
        size_t rem = count;
        while (rem > 0 && !c.tx_queue.empty()) {
            const auto &front = c.tx_queue.front();
            const size_t avail = front.size() - c.tx_front_off;
            const size_t take = std::min(rem, avail);
            c.tx_front_off += take;
            c.tx_queued_bytes -= take;
            rem -= take;
            if (c.tx_front_off >= front.size()) {
                c.tx_queue.pop_front();
                c.tx_front_off = 0;
            }
        }
    };

    for (;;) {
        auto it = clients_.find(client_id);
        auto wit = win_->clients.find(client_id);
        if (it == clients_.end() || wit == win_->clients.end()) return;
        auto &c = it->second;
        auto &wc = *wit->second;

        if (wc.write_pending) {
            DWORD written = 0;
            if (!::GetOverlappedResult(wc.pipe, &wc.write_ov, &written, FALSE)) {
                const DWORD err = ::GetLastError();
                if (err == ERROR_IO_INCOMPLETE) return;
                dropClient(client_id);
                return;
            }
            wc.write_pending = false;
            wc.write_buf.clear();
            consume_tx(c, written);
            continue;
        }
        if (c.tx_queue.empty()) return;

        const auto &front = c.tx_queue.front();
        const size_t avail = front.size() - c.tx_front_off;
        const size_t chunk = std::min(avail, kMaxWriteChunkBytes);
        wc.write_buf.assign(front.data() + c.tx_front_off,
                            front.data() + c.tx_front_off + chunk);
        ::ResetEvent(wc.write_event);
        std::memset(&wc.write_ov, 0, sizeof(wc.write_ov));
        wc.write_ov.hEvent = wc.write_event;

        DWORD written = 0;
        const BOOL ok = ::WriteFile(wc.pipe, wc.write_buf.data(),
                                    static_cast<DWORD>(wc.write_buf.size()),
                                    &written, &wc.write_ov);
        if (ok) {
            wc.write_buf.clear();
            consume_tx(c, written);
            continue;
        }
        const DWORD err = ::GetLastError();
        if (err == ERROR_IO_PENDING) {
            wc.write_pending = true;
            return;
        }
        dropClient(client_id);
        return;
    }
}

void LocalIpcServer::dropClient(uint64_t client_id) {
    if (win_) win_->clients.erase(client_id);
    auto it = clients_.find(client_id);
    if (it == clients_.end()) return;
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
    for (const auto &[id, _] : clients_) ids.push_back(id);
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

#endif

} // namespace ghostty_union::daemon
