#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ghostty_union_daemon/DaemonLog.h"
#include "ghostty_union_daemon/ILocalIpcBackend.h"
#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/Error.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::daemon {

inline constexpr size_t kMaxLocalIpcClients = 32;
inline constexpr size_t kMaxLocalIpcSendQueueBytes = 8u * 1024u * 1024u;

using LocalFrameCallback =
    std::function<void(uint64_t client_id, const proto::FrameVariant &frame)>;
using LocalDisconnectCallback = std::function<void(uint64_t client_id)>;
using PeerUidVerifier = std::function<bool(int fd)>;

class LocalIpcServer {
public:
    explicit LocalIpcServer(const DaemonLogger *logger = nullptr,
                            std::unique_ptr<ILocalIpcBackend> backend = {});
    ~LocalIpcServer();

    LocalIpcServer(const LocalIpcServer &) = delete;
    LocalIpcServer &operator=(const LocalIpcServer &) = delete;

    void setPeerUidVerifierForTest(PeerUidVerifier verifier);
    void setFrameCallback(LocalFrameCallback cb);
    void setDisconnectCallback(LocalDisconnectCallback cb);

    proto::Result<void> listen(std::string_view endpoint_path);
    void close() noexcept;

    [[nodiscard]] bool isListening() const noexcept;
#ifdef _WIN32
    void serviceWindows(int timeout_ms);
#endif
    [[nodiscard]] const std::string &socketPath() const noexcept;
    [[nodiscard]] std::vector<LocalIpcPollEntry> pollEntries() const;
    [[nodiscard]] size_t clientCount() const noexcept { return clients_.size(); }

    void serviceReadyFds(const std::unordered_map<int, short> &revents);
    void acceptPending();

    bool sendFrame(uint64_t client_id, const proto::FrameVariant &frame);
    void broadcastFrame(const proto::FrameVariant &frame);
    void broadcastToPaneSubscribers(std::string_view pane_id,
                                    const proto::FrameVariant &frame);

    void subscribeClientToPane(uint64_t client_id, std::string_view pane_id,
                               bool allow_zlib);
    void unsubscribeClientFromPane(uint64_t client_id, std::string_view pane_id);
    [[nodiscard]] bool clientSupportsZlib(uint64_t client_id) const noexcept;
    [[nodiscard]] std::vector<uint64_t> subscribersForPane(
        std::string_view pane_id) const;

private:
    struct ClientSession {
        uint64_t id{0};
        proto::InnerFrameStreamDecoder rx_decoder;
        bool allow_zlib{true};
        std::unordered_set<std::string> subscribed_panes;
    };

    void onClientConnected(uint64_t client_id);
    void onClientBytes(uint64_t client_id, std::span<const uint8_t> bytes);
    void onClientDisconnectedFromBackend(uint64_t client_id);
    void dropClientAndNotify(uint64_t client_id);

    const DaemonLogger *logger_;
    std::unique_ptr<ILocalIpcBackend> backend_;
    PeerUidVerifier uid_verifier_;
    LocalFrameCallback frame_cb_;
    LocalDisconnectCallback disconnect_cb_;
    std::unordered_map<uint64_t, ClientSession> clients_;
};

// Compile-safe Windows Named Pipe server seam helpers.
#ifdef _WIN32
proto::Result<void *> createOwnerOnlyWindowsPipe(std::string_view pipe_name);
#endif

} // namespace ghostty_union::daemon
