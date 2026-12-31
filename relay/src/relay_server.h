#pragma once

#include "relay_log.h"
#include "relay_types.h"
#include "ws_frame.h"
#include "ws_handshake.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string_view>
#include <vector>

namespace ghostty_union::relay {

class RelayServer {
public:
    RelayServer(RelayConfig config, ClockFn clock_fn = {}, LogSinkFn log_sink = {});
    ~RelayServer();

    RelayServer(const RelayServer&) = delete;
    RelayServer& operator=(const RelayServer&) = delete;

    bool start();
    void run();
    void stop() noexcept;
    void requestStop() noexcept { stop_requested_.store(true, std::memory_order_release); }

    uint16_t boundPort() const noexcept { return bound_port_; }
    size_t activeRoomCount() const noexcept;
    size_t globalSendQueueBytes() const noexcept { return global_send_queue_bytes_; }

private:
    enum class ConnState : uint8_t {
        Free,
        PreUpgrade,
        Upgraded,
        Closing,
    };

    struct RoomSlot {
        bool active = false;
        std::array<char, kRoomIdHexLen> room_id{};
        std::array<uint8_t, 32> token_sha256{};
        int host_conn = -1;
        int client_conn = -1;
        int64_t created_at_ms = 0;
        int64_t single_peer_since_ms = 0;
    };

    struct QueuedFrame {
        std::vector<uint8_t> bytes;
    };

    struct Connection {
        int fd = -1;
        ConnState state = ConnState::Free;
        int header_slot = -1;
        size_t header_len = 0;
        int64_t accept_time_ms = 0;
        int room_slot = -1;
        PeerRole role = PeerRole::Host;
        WsDecoder decoder;
        std::deque<QueuedFrame> send_queue;
        size_t in_flight_frame_offset = 0;
        size_t send_queue_bytes = 0;
        const char* static_resp = nullptr;
        size_t static_resp_len = 0;
        size_t static_resp_off = 0;
        int64_t close_deadline_ms = 0;
        bool is_ws_close = false;
        char room_prefix[kRoomPrefixLen + 1]{};
    };

    int64_t nowMs() const noexcept;
    int allocateHeaderSlot() noexcept;
    void releaseHeaderSlot(int slot) noexcept;
    int allocateConnSlot(ConnState initial_state) noexcept;
    size_t preUpgradeCount() const noexcept;
    void acceptPending();
    void handleReadable(int conn_idx);
    void handlePreUpgradeRead(int conn_idx);
    void handleUpgradeRequest(int conn_idx, const ParsedRequest& req);
    void handleUpgradedRead(int conn_idx);
    void handleWritable(int conn_idx);
    void sendRawHttpAndClose(int conn_idx, std::string_view response);
    void enqueueFrame(int conn_idx, std::vector<uint8_t> frame, bool is_control_close);
    void detachFromRoom(int conn_idx, int64_t now_ms) noexcept;
    void beginWsClose(int conn_idx, uint16_t code, std::string_view reason);
    void closeConnNow(int conn_idx) noexcept;
    void sweepTimers(int64_t now_ms);
    void drainShutdown();
    int findRoom(const std::array<char, kRoomIdHexLen>& room_id) const noexcept;
    int findFreeRoom() const noexcept;
    void sendImmediate503(int fd) noexcept;
    void clearSendQueue(Connection& c) noexcept;

    RelayConfig config_;
    ClockFn clock_fn_;
    RelayLogger logger_;
    int listen_fd_ = -1;
    uint16_t bound_port_ = 0;
    std::atomic<bool> stop_requested_{false};
    size_t global_send_queue_bytes_ = 0;
    bool sodium_ok_ = false;

    std::array<RoomSlot, kMaxRooms> rooms_{};
    std::array<Connection, kMaxTotalConnections> conns_{};
    std::array<std::array<char, kMaxHttpHeaderBytes>, kMaxPreUpgradeConnections> header_bufs_{};
    std::array<bool, kMaxPreUpgradeConnections> header_in_use_{};
};

} // namespace ghostty_union::relay
