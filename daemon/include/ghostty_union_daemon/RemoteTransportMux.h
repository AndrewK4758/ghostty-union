#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ghostty_union_daemon/IRemoteTransport.h"

namespace ghostty_union::daemon {

// Priority-ordered multiplexer over non-owning IRemoteTransport backends (e.g. [direct, relay]).
// Earlier transports take routing precedence so direct LAN connections are preferred over relay
// without duplicating broadcast frames or pane deltas.
class RemoteTransportMux {
public:
    void addTransport(IRemoteTransport *transport);
    void clearTransports() noexcept;
    [[nodiscard]] size_t transportCount() const noexcept { return transports_.size(); }

    [[nodiscard]] bool hasConnectedDevice(std::string_view device_id) const noexcept;
    [[nodiscard]] bool hasOtherConnectedTransport(
        std::string_view device_id,
        const IRemoteTransport *excluding) const noexcept;
    [[nodiscard]] std::vector<std::string> connectedDeviceIds() const;
    [[nodiscard]] std::optional<std::string> firstConnectedDeviceId() const;

    bool sendFrameToDevice(std::string_view device_id, const proto::FrameVariant &frame);
    void broadcastFrame(const proto::FrameVariant &frame);
    void subscribeDeviceToPane(std::string_view device_id,
                               std::string_view pane_id,
                               bool allow_zlib);
    void fanOutPaneDelta(
        std::string_view pane_id,
        const std::function<const proto::FrameVariant &(bool allow_zlib)> &make_delta);

    void reloadPairedDevices(const PairedDevicesSnapshot &snapshot);
    void revokeDevice(std::string_view device_id);
    void handleSystemWake();
    void tick();
    [[nodiscard]] std::vector<RelayPollEntry> pollEntries() const;

private:
    [[nodiscard]] bool isConnectedOnHigherPriority(size_t transport_index,
                                                   std::string_view device_id) const noexcept;

    std::vector<IRemoteTransport *> transports_;
};

} // namespace ghostty_union::daemon
