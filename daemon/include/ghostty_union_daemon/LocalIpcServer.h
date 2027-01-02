#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ghostty_union_daemon/DaemonLog.h"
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

struct LocalIpcPollEntry {
    int fd{-1};
    bool want_write{false};
};

class LocalIpcServer {
public:
    explicit LocalIpcServer(const DaemonLogger *logger = nullptr);
    ~LocalIpcServer();

    LocalIpcServer(const LocalIpcServer &) = delete;
    LocalIpcServer &operator=(const LocalIpcServer &) = delete;

    void setPeerUidVerifierForTest(PeerUidVerifier verifier);
    void setFrameCallback(LocalFrameCallback cb);
    void setDisconnectCallback(LocalDisconnectCallback cb);

    proto::Result<void> listen(std::string_view endpoint_path);
    void close() noexcept;

#ifdef _WIN32
    [[nodiscard]] bool isListening() const noexcept;
    void serviceWindows(int timeout_ms);
#else
    [[nodiscard]] bool isListening() const noexcept { return listen_fd_ >= 0; }
#endif
    [[nodiscard]] const std::string &socketPath() const noexcept { return socket_path_; }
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
    struct ClientConn {
        uint64_t id{0};
        int fd{-1};
        proto::InnerFrameStreamDecoder rx_decoder;
        std::deque<std::vector<uint8_t>> tx_queue;
        size_t tx_front_off{0};
        size_t tx_queued_bytes{0};
        bool allow_zlib{true};
        std::unordered_set<std::string> subscribed_panes;
    };

    bool verifyPeerUid(int fd) const;
    void handleClientRead(uint64_t client_id);
    void handleClientWrite(uint64_t client_id);
    void dropClient(uint64_t client_id);
    bool queueEncodedBytes(ClientConn &c, std::vector<uint8_t> encoded);

    const DaemonLogger *logger_;
    PeerUidVerifier uid_verifier_;
    LocalFrameCallback frame_cb_;
    LocalDisconnectCallback disconnect_cb_;

    int listen_fd_{-1};
    std::string socket_path_;
    bool owns_socket_file_{false};
    uint64_t next_client_id_{1};
    std::unordered_map<uint64_t, ClientConn> clients_;
#ifdef _WIN32
    struct WinState;
    std::unique_ptr<WinState> win_;
#endif
};

// Compile-safe Windows Named Pipe server seam helpers.
#ifdef _WIN32
proto::Result<void *> createOwnerOnlyWindowsPipe(std::string_view pipe_name);
#endif

} // namespace ghostty_union::daemon
