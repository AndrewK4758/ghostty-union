#include "ghostty_union_daemon/RemoteTransportMux.h"

#include <unordered_set>

#include "ghostty_union_proto/Constants.h"

namespace ghostty_union::daemon {

bool isAllowedInboundRemoteFrame(const proto::FrameVariant &frame) noexcept {
    return std::holds_alternative<proto::PaneAttachFrame>(frame) ||
           std::holds_alternative<proto::PaneInputFrame>(frame) ||
           std::holds_alternative<proto::LeaseAcquireFrame>(frame) ||
           std::holds_alternative<proto::LeaseReleaseFrame>(frame) ||
           std::holds_alternative<proto::PaneManageFrame>(frame) ||
           std::holds_alternative<proto::FileOpenRequestFrame>(frame) ||
           std::holds_alternative<proto::FileAckFrame>(frame);
}

std::optional<proto::FrameVariant> dispatchDecryptedRemoteInnerFrame(
    const std::vector<uint8_t> &inner_bytes,
    std::string_view log_prefix,
    const DaemonLogger *logger,
    const std::function<void(const proto::FrameVariant &)> &send_reply) {
    if (inner_bytes.empty()) return std::nullopt;
    const uint8_t raw_type = inner_bytes[0];
    if (!proto::isRemoteWireFrameType(raw_type)) {
        if (logger) {
            logger->emitAuthRejected(std::string(log_prefix) + "_local_ipc_frame_rejected");
        }
        if (send_reply) {
            send_reply(proto::ErrorFrame{
                proto::ErrorCode::AuthRejected, "local_frame_disallowed_on_wan"});
        }
        return std::nullopt;
    }

    auto decoded = proto::decodeFrame(inner_bytes);
    if (!decoded) {
        if (decoded.code() == proto::ErrorCode::FrameTooLarge && logger) {
            logger->emitCodecLimit(std::string(log_prefix) + "_inner_frame_too_large");
        }
        if (send_reply) {
            send_reply(proto::ErrorFrame{decoded.code(), decoded.error().message});
        }
        return std::nullopt;
    }

    if (std::holds_alternative<proto::WorkspaceStateFrame>(decoded.value())) {
        if (logger) {
            logger->emitAuthRejected(std::string(log_prefix) + "_workspace_state_rejected");
        }
        if (send_reply) {
            send_reply(proto::ErrorFrame{
                proto::ErrorCode::AuthRejected, "workspace_state_read_only"});
        }
        return std::nullopt;
    }

    if (const auto *ping = std::get_if<proto::PingFrame>(&decoded.value())) {
        if (send_reply) send_reply(proto::PongFrame{ping->nonce});
        return std::nullopt;
    }

    if (std::holds_alternative<proto::PongFrame>(decoded.value())) {
        return std::nullopt;
    }

    if (!isAllowedInboundRemoteFrame(decoded.value())) {
        return std::nullopt;
    }
    return std::move(decoded.value());
}

void RemoteTransportMux::addTransport(IRemoteTransport *transport) {
    if (transport) transports_.push_back(transport);
}

void RemoteTransportMux::clearTransports() noexcept {
    transports_.clear();
}

bool RemoteTransportMux::isConnectedOnHigherPriority(size_t transport_index,
                                                     std::string_view device_id) const noexcept {
    for (size_t i = 0; i < transport_index; ++i) {
        if (transports_[i] && transports_[i]->hasConnectedDevice(device_id)) {
            return true;
        }
    }
    return false;
}

bool RemoteTransportMux::hasConnectedDevice(std::string_view device_id) const noexcept {
    for (const auto *t : transports_) {
        if (t && t->hasConnectedDevice(device_id)) return true;
    }
    return false;
}

bool RemoteTransportMux::hasOtherConnectedTransport(
    std::string_view device_id,
    const IRemoteTransport *excluding) const noexcept {
    for (const auto *t : transports_) {
        if (t && t != excluding && t->hasConnectedDevice(device_id)) return true;
    }
    return false;
}

std::vector<std::string> RemoteTransportMux::connectedDeviceIds() const {
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    for (const auto *t : transports_) {
        if (!t) continue;
        for (auto &id : t->connectedDeviceIds()) {
            if (seen.insert(id).second) {
                out.push_back(std::move(id));
            }
        }
    }
    return out;
}

std::optional<std::string> RemoteTransportMux::firstConnectedDeviceId() const {
    for (const auto *t : transports_) {
        if (!t) continue;
        const auto devs = t->connectedDeviceIds();
        if (!devs.empty()) return devs.front();
    }
    return std::nullopt;
}

bool RemoteTransportMux::sendFrameToDevice(std::string_view device_id,
                                           const proto::FrameVariant &frame) {
    for (auto *t : transports_) {
        if (t && t->hasConnectedDevice(device_id)) {
            return t->sendFrameToDevice(device_id, frame);
        }
    }
    return false;
}

void RemoteTransportMux::broadcastFrame(const proto::FrameVariant &frame) {
    for (size_t i = 0; i < transports_.size(); ++i) {
        if (!transports_[i]) continue;
        if (i == 0) {
            transports_[i]->broadcastFrame(frame);
        } else {
            transports_[i]->broadcastFrameExcluding(
                frame, [this, i](std::string_view id) {
                    return isConnectedOnHigherPriority(i, id);
                });
        }
    }
}

void RemoteTransportMux::subscribeDeviceToPane(std::string_view device_id,
                                               std::string_view pane_id,
                                               bool allow_zlib) {
    for (auto *t : transports_) {
        if (t && t->hasConnectedDevice(device_id)) {
            t->subscribeDeviceToPane(device_id, pane_id, allow_zlib);
            return;
        }
    }
    for (auto it = transports_.rbegin(); it != transports_.rend(); ++it) {
        if (*it) {
            (*it)->subscribeDeviceToPane(device_id, pane_id, allow_zlib);
            return;
        }
    }
}

void RemoteTransportMux::fanOutPaneDelta(
    std::string_view pane_id,
    const std::function<const proto::FrameVariant &(bool allow_zlib)> &make_delta) {
    for (size_t i = 0; i < transports_.size(); ++i) {
        auto *t = transports_[i];
        if (!t) continue;
        for (const auto &did : t->subscribersForPane(pane_id)) {
            if (isConnectedOnHigherPriority(i, did)) continue;
            (void)t->sendFrameToDevice(did, make_delta(t->deviceSupportsZlib(did)));
        }
    }
}

void RemoteTransportMux::reloadPairedDevices(const PairedDevicesSnapshot &snapshot) {
    for (auto *t : transports_) {
        if (t) t->reloadPairedDevices(snapshot);
    }
}

void RemoteTransportMux::revokeDevice(std::string_view device_id) {
    for (auto *t : transports_) {
        if (t) t->revokeDevice(device_id);
    }
}

void RemoteTransportMux::handleSystemWake() {
    for (auto *t : transports_) {
        if (t) t->handleSystemWake();
    }
}

void RemoteTransportMux::tick() {
    for (auto *t : transports_) {
        if (t) t->tick();
    }
}

std::vector<RelayPollEntry> RemoteTransportMux::pollEntries() const {
    std::vector<RelayPollEntry> out;
    for (const auto *t : transports_) {
        if (!t) continue;
        auto entries = t->pollEntries();
        out.insert(out.end(), entries.begin(), entries.end());
    }
    return out;
}

} // namespace ghostty_union::daemon
