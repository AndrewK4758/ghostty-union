#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "ghostty_union_daemon/DaemonLog.h"
#include "ghostty_union_daemon/PairedDevicesStore.h"
#include "ghostty_union_daemon/WsClient.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/Error.h"
#include "ghostty_union_proto/NoiseSession.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::daemon {

inline constexpr size_t kMaxConcurrentPairedRooms = 8;
inline constexpr uint32_t kDefaultIdleTimeoutMinutes = 30;
inline constexpr uint32_t kMinIdleTimeoutMinutes = 1;
inline constexpr uint32_t kMaxIdleTimeoutMinutes = 240;
inline constexpr int64_t kMinReconnectBackoffSeconds = 1;
inline constexpr int64_t kMaxReconnectBackoffSeconds = 30;
inline constexpr int64_t kWsKeepaliveIntervalSeconds = 30;
inline constexpr int64_t kWsKeepaliveTimeoutSeconds = 15;
inline constexpr int64_t kSleepWakeJumpThresholdSeconds = 15;

using UtcClockFn = std::function<int64_t()>;
using SteadyClockFn = std::function<int64_t()>;
using SystemWakeCallback = std::function<void()>;
using RemoteFrameCallback =
    std::function<void(const std::string &device_id, const proto::FrameVariant &frame)>;
using CommitPairedCallback =
    std::function<void(const proto::LocalPairControlFrame &commit_frame)>;
using HandoffStoppedCallback = std::function<void(std::string_view device_id)>;
using PeerReadyCallback = std::function<void(const std::string &device_id)>;

struct RelayPollEntry {
    int fd{-1};
    bool want_read{false};
    bool want_write{false};
};

struct RelayBridgeConfig {
    proto::X25519Keypair host_keypair;
    std::string default_relay_url;
    proto::SecureBytes admission_key;
    uint32_t idle_timeout_minutes{kDefaultIdleTimeoutMinutes};
    bool allow_loopback_ws{false};
};

class RelayBridge {
public:
    RelayBridge(RelayBridgeConfig cfg,
                const DaemonLogger *logger = nullptr,
                WsConnectionFactory ws_factory = {},
                UtcClockFn clock_fn = {},
                SteadyClockFn steady_clock_fn = {});
    ~RelayBridge();

    RelayBridge(const RelayBridge &) = delete;
    RelayBridge &operator=(const RelayBridge &) = delete;

    void setRemoteFrameCallback(RemoteFrameCallback cb);
    void setCommitPairedCallback(CommitPairedCallback cb);
    void setHandoffStoppedCallback(HandoffStoppedCallback cb);
    void setPeerReadyCallback(PeerReadyCallback cb);
    void setSystemWakeCallback(SystemWakeCallback cb);

    proto::Result<void> updateConfig(std::string_view relay_url,
                                     uint32_t idle_timeout_minutes);
    void setRelayEnv(RelayEnvConfig env_cfg);

    // Bidirectional LOCAL_PAIR_CONTROL (0x83) operations.
    proto::Result<proto::LocalPairControlFrame> startPairing(
        const proto::LocalPairControlFrame &req);
    void cancelPairing();
    void reloadPairedDevices(PairedDevicesSnapshot snapshot);
    void revokeDevice(std::string_view device_id);
    proto::Result<void> startStandby(bool reset_retry_block = true);
    proto::Result<void> startHandoff(std::string_view target_device_id = {});
    void stopHandoff(std::string_view target_device_id = {});

    bool sendFrameToDevice(std::string_view device_id, const proto::FrameVariant &frame);
    void broadcastFrame(const proto::FrameVariant &frame);
    void broadcastFrameExcluding(
        const proto::FrameVariant &frame,
        const std::function<bool(std::string_view)> &should_skip);
    void broadcastToPaneSubscribers(std::string_view pane_id,
                                    const proto::FrameVariant &frame);
    void subscribeDeviceToPane(std::string_view device_id, std::string_view pane_id,
                               bool allow_zlib);
    [[nodiscard]] bool deviceSupportsZlib(std::string_view device_id) const noexcept;
    [[nodiscard]] std::vector<std::string> subscribersForPane(
        std::string_view pane_id) const;

    void tick();
    void handleSystemWake();
    [[nodiscard]] std::vector<RelayPollEntry> pollEntries() const;

    [[nodiscard]] bool isHandoffActive() const noexcept { return handoff_active_; }
    [[nodiscard]] bool isStandby() const noexcept { return standby_; }
    [[nodiscard]] bool isPairingActive() const noexcept { return pairing_slot_.has_value(); }
    [[nodiscard]] size_t openConnectionCount() const noexcept;
    [[nodiscard]] size_t readyConnectionCount() const noexcept;
    [[nodiscard]] bool hasReadyDevice(std::string_view device_id) const noexcept;
    [[nodiscard]] std::vector<std::string> connectedDeviceIds() const;
    [[nodiscard]] size_t activeRoomSlotCount() const noexcept { return device_slots_.size(); }
    [[nodiscard]] uint64_t currentEpochForDevice(std::string_view device_id) const noexcept;
    [[nodiscard]] bool isRetryBlockedForDevice(std::string_view device_id) const noexcept;

private:
    struct RoomConn {
        uint64_t epoch{0};
        int64_t last_rx_utc_s{0};
        int64_t pending_ping_utc_s{0};
        uint64_t ping_seq{0};
        std::unique_ptr<IWsConnection> ws;
        std::unique_ptr<proto::NoisePeerSession> noise;
    };

    struct DeviceSlot {
        PairedDeviceRecord device;
        bool pending_commit{false};
        bool retry_blocked{false};
        int64_t next_retry_utc_s{0};
        int64_t backoff_s{kMinReconnectBackoffSeconds};
        bool rotate_sent{false};
        bool allow_zlib{true};
        std::unordered_map<std::string, bool> subscribed_panes;
        RoomConn primary;
        std::optional<RoomConn> overlap;
    };

    struct PairingSlot {
        std::string device_id;
        std::string device_name;
        std::string relay_url;
        proto::Key32 room_secret{};
        int64_t expires_utc_s{0};
        RoomConn conn;

        PairingSlot() = default;
        PairingSlot(const PairingSlot &) = delete;
        PairingSlot &operator=(const PairingSlot &) = delete;
        PairingSlot(PairingSlot &&other) noexcept
            : device_id(std::move(other.device_id)),
              device_name(std::move(other.device_name)),
              relay_url(std::move(other.relay_url)),
              room_secret(other.room_secret),
              expires_utc_s(other.expires_utc_s),
              conn(std::move(other.conn)) {
            proto::secureZero(other.room_secret.data(), other.room_secret.size());
        }
        PairingSlot &operator=(PairingSlot &&other) noexcept {
            if (this != &other) {
                proto::secureZero(room_secret.data(), room_secret.size());
                device_id = std::move(other.device_id);
                device_name = std::move(other.device_name);
                relay_url = std::move(other.relay_url);
                room_secret = other.room_secret;
                expires_utc_s = other.expires_utc_s;
                conn = std::move(other.conn);
                proto::secureZero(other.room_secret.data(), other.room_secret.size());
            }
            return *this;
        }
        ~PairingSlot() { proto::secureZero(room_secret.data(), room_secret.size()); }
    };

    int64_t nowUtcSeconds() const noexcept;
    int64_t nowSteadySeconds() const noexcept;
    proto::Result<void> openRoomConn(RoomConn &rc,
                                     const std::string &relay_url,
                                     const proto::Key32 &room_secret,
                                     uint64_t epoch,
                                     std::vector<proto::Key32> allowed_statics,
                                     bool allow_xx_pairing);
    void processRoomEvents(const std::string &device_id, bool is_overlap);
    void processPairingEvents();
    void dispatchDecryptedInner(const std::string &device_id,
                                RoomConn &rc,
                                const std::vector<uint8_t> &inner_bytes);
    void handleDisconnectPolicy(DeviceSlot &slot, const WsEvent &ev);
    void promoteOverlap(DeviceSlot &slot);
    void enterStandby();
    void openPairedSlots(std::string_view target_device_id, bool reset_retry_block);
    bool serviceKeepalive(RoomConn &rc, int64_t now);
    proto::Result<void> startHandoffInternal(std::string_view target_device_id,
                                             bool reset_retry_block);
    std::string resolveEffectiveRelayUrl(std::string_view override_url = {}) const;

    RelayBridgeConfig cfg_;
    std::string env_var_relay_url_;
    std::string config_relay_url_;
    std::string env_file_relay_url_;
    const DaemonLogger *logger_;
    WsConnectionFactory ws_factory_;
    UtcClockFn clock_fn_;
    SteadyClockFn steady_clock_fn_;
    bool auto_wake_detect_enabled_{false};
    int64_t last_tick_wall_s_{0};
    int64_t last_tick_steady_s_{0};
    RemoteFrameCallback remote_cb_;
    CommitPairedCallback commit_cb_;
    HandoffStoppedCallback handoff_stopped_cb_;
    PeerReadyCallback peer_ready_cb_;
    SystemWakeCallback wake_cb_;

    PairedDevicesSnapshot paired_devices_;
    std::unordered_map<std::string, DeviceSlot> device_slots_;
    std::optional<PairingSlot> pairing_slot_;
    bool handoff_active_{false};
    bool standby_{false};
    int64_t last_activity_utc_s_{0};
};

} // namespace ghostty_union::daemon
