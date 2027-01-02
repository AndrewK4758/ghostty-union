#include "ghostty_union_daemon/LocalIpcServer.h"

#include <utility>

namespace ghostty_union::daemon {

LocalIpcServer::LocalIpcServer(const DaemonLogger *logger,
                               std::unique_ptr<ILocalIpcBackend> backend)
    : logger_(logger),
      backend_(backend ? std::move(backend) : createPlatformLocalIpcBackend(logger)) {
    if (backend_) {
        ILocalIpcBackend::Callbacks cbs;
        cbs.verify_peer_uid = [this](int fd) {
            return uid_verifier_ ? uid_verifier_(fd) : true;
        };
        cbs.on_client_connected = [this](uint64_t id) { onClientConnected(id); };
        cbs.on_client_bytes = [this](uint64_t id, std::span<const uint8_t> bytes) {
            onClientBytes(id, bytes);
        };
        cbs.on_client_disconnected = [this](uint64_t id) {
            onClientDisconnectedFromBackend(id);
        };
        backend_->setCallbacks(std::move(cbs));
    }
}

LocalIpcServer::~LocalIpcServer() { close(); }

void LocalIpcServer::setPeerUidVerifierForTest(PeerUidVerifier verifier) {
    uid_verifier_ = std::move(verifier);
    if (backend_) {
        ILocalIpcBackend::Callbacks cbs;
        cbs.verify_peer_uid = [this](int fd) {
            return uid_verifier_ ? uid_verifier_(fd) : true;
        };
        cbs.on_client_connected = [this](uint64_t id) { onClientConnected(id); };
        cbs.on_client_bytes = [this](uint64_t id, std::span<const uint8_t> bytes) {
            onClientBytes(id, bytes);
        };
        cbs.on_client_disconnected = [this](uint64_t id) {
            onClientDisconnectedFromBackend(id);
        };
        backend_->setCallbacks(std::move(cbs));
    }
}

void LocalIpcServer::setFrameCallback(LocalFrameCallback cb) {
    frame_cb_ = std::move(cb);
}

void LocalIpcServer::setDisconnectCallback(LocalDisconnectCallback cb) {
    disconnect_cb_ = std::move(cb);
}

proto::Result<void> LocalIpcServer::listen(std::string_view endpoint_path) {
    close();
    if (!backend_) {
        return {proto::ErrorCode::InternalError, "local_ipc_backend_unavailable"};
    }
    return backend_->listen(endpoint_path);
}

void LocalIpcServer::close() noexcept {
    if (backend_) backend_->close();
    clients_.clear();
}

bool LocalIpcServer::isListening() const noexcept {
    return backend_ && backend_->isListening();
}

#ifdef _WIN32
void LocalIpcServer::serviceWindows(int timeout_ms) {
    if (backend_) backend_->serviceWait(timeout_ms);
}
#endif

const std::string &LocalIpcServer::socketPath() const noexcept {
    static const std::string kEmpty;
    return backend_ ? backend_->endpointPath() : kEmpty;
}

std::vector<LocalIpcPollEntry> LocalIpcServer::pollEntries() const {
    return backend_ ? backend_->pollEntries() : std::vector<LocalIpcPollEntry>{};
}

void LocalIpcServer::serviceReadyFds(const std::unordered_map<int, short> &revents) {
    if (backend_) backend_->serviceReadyFds(revents);
}

void LocalIpcServer::acceptPending() {
    if (backend_) backend_->acceptPending(clients_.size(), kMaxLocalIpcClients);
}

void LocalIpcServer::onClientConnected(uint64_t client_id) {
    ClientSession session;
    session.id = client_id;
    clients_.emplace(client_id, std::move(session));
}

void LocalIpcServer::onClientBytes(uint64_t client_id, std::span<const uint8_t> bytes) {
    auto it = clients_.find(client_id);
    if (it == clients_.end()) return;
    if (!it->second.rx_decoder.append(bytes)) {
        if (logger_) logger_->emitCodecLimit("ipc_rx_buffer_exceeded");
        dropClientAndNotify(client_id);
        return;
    }

    std::vector<uint8_t> frame_bytes;
    while (clients_.contains(client_id)) {
        auto &c = clients_.at(client_id);
        const auto st = c.rx_decoder.nextRawFrame(frame_bytes);
        if (st == proto::InnerFrameStreamDecoder::NextStatus::NeedMoreData) break;
        if (st == proto::InnerFrameStreamDecoder::NextStatus::BufferOverflow) {
            if (logger_) logger_->emitCodecLimit("ipc_rx_buffer_exceeded");
            dropClientAndNotify(client_id);
            return;
        }
        if (st == proto::InnerFrameStreamDecoder::NextStatus::FrameTooLarge) {
            if (logger_) logger_->emitCodecLimit("ipc_frame_too_large");
            (void)sendFrame(client_id, proto::ErrorFrame{
                proto::ErrorCode::FrameTooLarge, "ipc_frame_too_large"});
            dropClientAndNotify(client_id);
            return;
        }

        auto decoded = proto::decodeFrame(frame_bytes);
        if (!decoded) {
            if (decoded.code() == proto::ErrorCode::FrameTooLarge && logger_) {
                logger_->emitCodecLimit("ipc_inner_decode_too_large");
            }
            (void)sendFrame(client_id, proto::ErrorFrame{
                decoded.code(), decoded.error().message});
            continue;
        }
        if (frame_cb_) frame_cb_(client_id, decoded.value());
    }
}

void LocalIpcServer::onClientDisconnectedFromBackend(uint64_t client_id) {
    auto it = clients_.find(client_id);
    if (it == clients_.end()) return;
    clients_.erase(it);
    if (disconnect_cb_) disconnect_cb_(client_id);
}

void LocalIpcServer::dropClientAndNotify(uint64_t client_id) {
    auto it = clients_.find(client_id);
    if (it == clients_.end()) return;
    clients_.erase(it);
    if (backend_) backend_->dropClient(client_id);
    if (disconnect_cb_) disconnect_cb_(client_id);
}

bool LocalIpcServer::sendFrame(uint64_t client_id, const proto::FrameVariant &frame) {
    if (!backend_ || !clients_.contains(client_id)) return false;
    auto enc = proto::encodeFrame(frame);
    if (!enc) return false;
    if (!backend_->enqueueWrite(client_id, std::move(enc.value()))) {
        dropClientAndNotify(client_id);
        return false;
    }
    return clients_.contains(client_id);
}

void LocalIpcServer::broadcastFrame(const proto::FrameVariant &frame) {
    if (!backend_) return;
    auto enc = proto::encodeFrame(frame);
    if (!enc) return;
    std::vector<uint64_t> ids;
    ids.reserve(clients_.size());
    for (const auto &[id, _] : clients_) ids.push_back(id);
    for (const uint64_t id : ids) {
        if (!clients_.contains(id)) continue;
        if (!backend_->enqueueWrite(id, enc.value())) {
            dropClientAndNotify(id);
        }
    }
}

void LocalIpcServer::broadcastToPaneSubscribers(std::string_view pane_id,
                                                const proto::FrameVariant &frame) {
    if (!backend_) return;
    auto enc = proto::encodeFrame(frame);
    if (!enc) return;
    for (const uint64_t id : subscribersForPane(pane_id)) {
        if (!clients_.contains(id)) continue;
        if (!backend_->enqueueWrite(id, enc.value())) {
            dropClientAndNotify(id);
        }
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
