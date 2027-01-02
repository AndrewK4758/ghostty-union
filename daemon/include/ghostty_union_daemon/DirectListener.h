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
#include "ghostty_union_daemon/IRemoteTransport.h"
#include "ghostty_union_daemon/PairedDevicesStore.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/Error.h"
#include "ghostty_union_proto/NoiseSession.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::daemon {

inline constexpr size_t kMaxDirectPendingPeers = 8;
inline constexpr size_t kMaxDirectSendQueueBytes = 8u * 1024u * 1024u;
inline constexpr int64_t kDirectHandshakeTimeoutSeconds = 5;

using DirectDisconnectedCallback = RemoteDisconnectedCallback;

/**
 * Optional direct LAN / WireGuard TCP listener carrying raw length-prefixed
 * Noise_IK envelopes ([u32be len][outer envelope]).
 *
 * Disabled by default unless start(bind_addr_port) is called. Strictly rejects
 * Noise_XX pairing frames and unknown static keys; requires an already-paired
 * peer identity from paired-devices.json.
 */
class DirectListener : public IRemoteTransport {
public:
    DirectListener(proto::X25519Keypair host_keypair,
                   const DaemonLogger *logger = nullptr,
                   UtcClockFn clock_fn = {});
    ~DirectListener() override;

    DirectListener(const DirectListener &) = delete;
    DirectListener &operator=(const DirectListener &) = delete;

    [[nodiscard]] std::string_view transportName() const noexcept override { return "direct"; }
    void setRemoteFrameCallback(RemoteFrameCallback cb) override;
    void setPeerReadyCallback(PeerReadyCallback cb) override;
    void setPeerDisconnectedCallback(DirectDisconnectedCallback cb);

    void reloadPairedDevices(PairedDevicesSnapshot snapshot) override;
    proto::Result<void> start(std::string_view bind_endpoint);
    void stop() noexcept;

    [[nodiscard]] bool isListening() const noexcept { return listen_fd_ >= 0; }
    [[nodiscard]] std::string boundEndpoint() const { return bound_endpoint_; }
    [[nodiscard]] uint16_t boundPort() const noexcept { return bound_port_; }

    [[nodiscard]] bool hasConnectedDevice(std::string_view device_id) const noexcept override;
    [[nodiscard]] std::vector<std::string> connectedDeviceIds() const override;
    [[nodiscard]] size_t connectedDeviceCount() const noexcept { return peers_by_device_.size(); }
    [[nodiscard]] size_t pendingPeerCount() const noexcept { return pending_.size(); }

    bool sendFrameToDevice(std::string_view device_id, const proto::FrameVariant &frame) override;
    void broadcastFrame(const proto::FrameVariant &frame) override;
    void broadcastFrameExcluding(
        const proto::FrameVariant &frame,
        const std::function<bool(std::string_view)> &should_skip) override;
    void subscribeDeviceToPane(std::string_view device_id, std::string_view pane_id,
                               bool allow_zlib) override;
    [[nodiscard]] bool deviceSupportsZlib(std::string_view device_id) const noexcept override;
    [[nodiscard]] std::vector<std::string> subscribersForPane(
        std::string_view pane_id) const override;

    void revokeDevice(std::string_view device_id) override;
    void stopAll();
    void handleSystemWake() override;

    void tick() override;
    [[nodiscard]] std::vector<RelayPollEntry> pollEntries() const override;

private:
    struct PeerConn {
        int fd{-1};
        int64_t created_utc_s{0};
        int64_t last_rx_utc_s{0};
        bool authenticated{false};
        std::string device_id;
        bool allow_zlib{true};
        std::unordered_set<std::string> subscribed_panes;
        std::vector<uint8_t> rx_buf;
        size_t rx_off{0};
        std::deque<std::vector<uint8_t>> tx_queue;
        size_t tx_front_off{0};
        size_t tx_queued_bytes{0};
        std::vector<uint8_t> deferred_inner;
        std::unique_ptr<proto::NoisePeerSession> noise;
    };

    int64_t nowUtcSeconds() const noexcept;
    void acceptPending();
    void servicePeer(PeerConn &peer, bool &alive);
    bool queueOuterFrame(PeerConn &peer, const std::vector<uint8_t> &outer);
    bool sendEncrypted(PeerConn &peer, const proto::FrameVariant &frame);
    void handleOuterMessage(PeerConn &peer, std::span<const uint8_t> outer, bool &alive,
                            bool &promoted_to_auth);
    void dispatchDecryptedInner(PeerConn &peer, const std::vector<uint8_t> &inner);
    void closeFd(int &fd) const noexcept;
    void removeDeviceSocket(const std::string &device_id, bool notify_disconnect);
    [[nodiscard]] std::vector<proto::Key32> allowedStaticKeys() const;
    [[nodiscard]] std::string matchDeviceIdByPubkey(const proto::Key32 &pub) const;

    proto::X25519Keypair host_keypair_;
    const DaemonLogger *logger_{nullptr};
    UtcClockFn clock_fn_;
    PairedDevicesSnapshot paired_devices_;

    RemoteFrameCallback remote_cb_;
    PeerReadyCallback peer_ready_cb_;
    DirectDisconnectedCallback disconnected_cb_;

    int listen_fd_{-1};
    std::string bound_endpoint_;
    uint16_t bound_port_{0};

    std::vector<std::unique_ptr<PeerConn>> pending_;
    std::unordered_map<std::string, std::unique_ptr<PeerConn>> peers_by_device_;
};

} // namespace ghostty_union::daemon
