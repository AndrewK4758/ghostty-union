#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ghostty_union_daemon/DaemonLog.h"
#include "ghostty_union_daemon/PairedDevicesStore.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::daemon {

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
using RemoteDisconnectedCallback = std::function<void(const std::string &device_id)>;

struct RelayPollEntry {
    int fd{-1};
    bool want_read{false};
    bool want_write{false};
};

class IRemoteTransport {
public:
    virtual ~IRemoteTransport() = default;

    [[nodiscard]] virtual std::string_view transportName() const noexcept = 0;

    virtual void setRemoteFrameCallback(RemoteFrameCallback cb) = 0;
    virtual void setPeerReadyCallback(PeerReadyCallback cb) = 0;

    virtual void reloadPairedDevices(PairedDevicesSnapshot snapshot) = 0;
    virtual void revokeDevice(std::string_view device_id) = 0;

    [[nodiscard]] virtual bool hasConnectedDevice(std::string_view device_id) const noexcept = 0;
    [[nodiscard]] virtual std::vector<std::string> connectedDeviceIds() const = 0;

    virtual bool sendFrameToDevice(std::string_view device_id,
                                   const proto::FrameVariant &frame) = 0;
    virtual void broadcastFrame(const proto::FrameVariant &frame) = 0;
    virtual void broadcastFrameExcluding(
        const proto::FrameVariant &frame,
        const std::function<bool(std::string_view)> &should_skip) = 0;

    virtual void subscribeDeviceToPane(std::string_view device_id,
                                       std::string_view pane_id,
                                       bool allow_zlib) = 0;
    [[nodiscard]] virtual bool deviceSupportsZlib(std::string_view device_id) const noexcept = 0;
    [[nodiscard]] virtual std::vector<std::string> subscribersForPane(
        std::string_view pane_id) const = 0;

    virtual void handleSystemWake() = 0;
    virtual void tick() = 0;
    [[nodiscard]] virtual std::vector<RelayPollEntry> pollEntries() const = 0;
};

[[nodiscard]] bool isAllowedInboundRemoteFrame(const proto::FrameVariant &frame) noexcept;

// Canonical fail-closed security gate shared by RelayBridge and DirectListener.
// Emits <log_prefix>_local_ipc_frame_rejected, <log_prefix>_inner_frame_too_large,
// and <log_prefix>_workspace_state_rejected, auto-replies to Ping with Pong, and
// returns the decoded frame only if it passes the inbound remote allowlist.
std::optional<proto::FrameVariant> dispatchDecryptedRemoteInnerFrame(
    const std::vector<uint8_t> &inner_bytes,
    std::string_view log_prefix,
    const DaemonLogger *logger,
    const std::function<void(const proto::FrameVariant &)> &send_reply);

} // namespace ghostty_union::daemon
