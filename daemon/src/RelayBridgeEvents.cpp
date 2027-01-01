#include "ghostty_union_daemon/RelayBridge.h"

#include <algorithm>
#include <cstring>

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/PairingUri.h"

namespace ghostty_union::daemon {

namespace {

bool sendEncryptedFrame(proto::NoisePeerSession &noise,
                        IWsConnection &ws,
                        const proto::FrameVariant &frame) {
    if (!noise.hasActiveTransport() || ws.state() != WsConnState::Open) return false;
    auto inner = proto::encodeFrame(frame);
    if (!inner) return false;
    auto outer = noise.encryptTransport(inner.value());
    if (!outer) return false;
    return ws.sendBinary(outer.value());
}

} // namespace

void RelayBridge::dispatchDecryptedInner(const std::string &device_id,
                                         RoomConn &rc,
                                         const std::vector<uint8_t> &inner_bytes) {
    if (inner_bytes.empty()) return;
    const uint8_t raw_type = inner_bytes[0];
    if (!proto::isRemoteWireFrameType(raw_type)) {
        if (logger_) logger_->emitAuthRejected("wan_local_ipc_frame_rejected");
        if (rc.noise && rc.ws) {
            (void)sendEncryptedFrame(
                *rc.noise, *rc.ws,
                proto::ErrorFrame{proto::ErrorCode::AuthRejected, "local_frame_disallowed_on_wan"});
        }
        return;
    }
    auto decoded = proto::decodeFrame(inner_bytes);
    if (!decoded) {
        if (decoded.code() == proto::ErrorCode::FrameTooLarge && logger_) {
            logger_->emitCodecLimit("wan_inner_frame_too_large");
        }
        if (rc.noise && rc.ws) {
            (void)sendEncryptedFrame(
                *rc.noise, *rc.ws,
                proto::ErrorFrame{decoded.code(), decoded.error().message});
        }
        return;
    }
    if (std::holds_alternative<proto::WorkspaceStateFrame>(decoded.value())) {
        if (logger_) logger_->emitAuthRejected("wan_workspace_state_rejected");
        if (rc.noise && rc.ws) {
            (void)sendEncryptedFrame(
                *rc.noise, *rc.ws,
                proto::ErrorFrame{proto::ErrorCode::AuthRejected, "workspace_state_read_only"});
        }
        return;
    }
    if (const auto *ping = std::get_if<proto::PingFrame>(&decoded.value())) {
        if (rc.noise && rc.ws) {
            (void)sendEncryptedFrame(*rc.noise, *rc.ws, proto::PongFrame{ping->nonce});
        }
        return;
    }
    if (std::holds_alternative<proto::PongFrame>(decoded.value())) {
        return;
    }
    if (!std::holds_alternative<proto::PaneAttachFrame>(decoded.value()) &&
        !std::holds_alternative<proto::PaneInputFrame>(decoded.value()) &&
        !std::holds_alternative<proto::LeaseAcquireFrame>(decoded.value()) &&
        !std::holds_alternative<proto::LeaseReleaseFrame>(decoded.value()) &&
        !std::holds_alternative<proto::PaneManageFrame>(decoded.value())) {
        return;
    }
    handoff_active_ = true;
    standby_ = false;
    last_activity_utc_s_ = nowUtcSeconds();
    if (remote_cb_) remote_cb_(device_id, decoded.value());
}

void RelayBridge::handleDisconnectPolicy(DeviceSlot &slot, const WsEvent &ev) {
    if (ev.codec_limit_exceeded && logger_) {
        logger_->emitCodecLimit("ws_outer_frame_exceeded_cap");
    }
    if (ev.http_status == 401 || ev.http_status == 403) {
        if (logger_) {
            logger_->emitAuthRejected("relay_http_" + std::to_string(ev.http_status));
        }
        slot.retry_blocked = true;
        slot.next_retry_utc_s = 0;
        return;
    }
    if (ev.close_code == kWsCloseRoleReplaced) {
        if (logger_) logger_->emitInfo("relay.role_replaced", slot.device.device_id);
        slot.retry_blocked = true;
        slot.next_retry_utc_s = 0;
        return;
    }
    if ((handoff_active_ || standby_) && !slot.retry_blocked) {
        const int64_t now = nowUtcSeconds();
        slot.next_retry_utc_s = now + slot.backoff_s;
        slot.backoff_s = std::min(slot.backoff_s * 2, kMaxReconnectBackoffSeconds);
    }
}

void RelayBridge::promoteOverlap(DeviceSlot &slot) {
    if (!slot.overlap.has_value()) return;
    if (slot.primary.ws) slot.primary.ws->close();
    slot.primary = std::move(*slot.overlap);
    slot.overlap.reset();
    slot.rotate_sent = false;
    slot.backoff_s = kMinReconnectBackoffSeconds;
    slot.next_retry_utc_s = 0;
}

bool RelayBridge::serviceKeepalive(RoomConn &rc, int64_t now) {
    if (!rc.ws || rc.ws->state() != WsConnState::Open) return true;
    if (rc.last_rx_utc_s == 0 || now < rc.last_rx_utc_s) {
        rc.last_rx_utc_s = now;
        rc.pending_ping_utc_s = 0;
        return true;
    }
    if (rc.pending_ping_utc_s > 0) {
        if (now < rc.pending_ping_utc_s) {
            rc.pending_ping_utc_s = now;
            return true;
        }
        return (now - rc.pending_ping_utc_s) < kWsKeepaliveTimeoutSeconds;
    }
    if ((now - rc.last_rx_utc_s) >= kWsKeepaliveIntervalSeconds) {
        const uint64_t seq = ++rc.ping_seq;
        uint8_t payload[8]{};
        for (int i = 0; i < 8; ++i) {
            payload[i] = static_cast<uint8_t>((seq >> ((7 - i) * 8)) & 0xFFu);
        }
        if (!rc.ws->sendPing(payload)) return false;
        rc.pending_ping_utc_s = now;
    }
    return true;
}

void RelayBridge::processPairingEvents() {
    if (!pairing_slot_.has_value()) return;
    const int64_t now = nowUtcSeconds();
    if (now >= pairing_slot_->expires_utc_s) {
        if (logger_) logger_->emitInfo("relay.pairing_expired", pairing_slot_->device_id);
        cancelPairing();
        return;
    }
    auto &rc = pairing_slot_->conn;
    if (!rc.ws || !rc.noise) return;
    rc.ws->step();
    for (const auto &ev : rc.ws->drainEvents()) {
        if (ev.kind == WsEvent::Kind::Opened || ev.kind == WsEvent::Kind::Pong) {
            rc.last_rx_utc_s = nowUtcSeconds();
            rc.pending_ping_utc_s = 0;
            continue;
        }
        if (ev.kind == WsEvent::Kind::Closed) {
            if (ev.http_status == 401 || ev.http_status == 403) {
                if (logger_) logger_->emitAuthRejected("pairing_relay_auth_rejected");
            }
            cancelPairing();
            return;
        }
        if (ev.kind != WsEvent::Kind::BinaryMessage) continue;
        rc.last_rx_utc_s = nowUtcSeconds();
        rc.pending_ping_utc_s = 0;
        auto hr = rc.noise->handleOuterMessage(ev.payload);
        if (!hr) {
            if (hr.code() == proto::ErrorCode::FrameTooLarge && logger_) {
                logger_->emitCodecLimit("pairing_frame_too_large");
            }
            continue;
        }
        if (hr.value().outbound_outer_frame.has_value()) {
            (void)rc.ws->sendBinary(*hr.value().outbound_outer_frame);
        }
        if (hr.value().handshake_completed && rc.noise->activeRemoteStatic().has_value()) {
            const proto::Key32 peer_pub = *rc.noise->activeRemoteStatic();
            auto pub_b64 = proto::base64UrlEncodeNoPad(peer_pub);
            auto sec_b64 = proto::base64UrlEncodeNoPad(pairing_slot_->room_secret);
            if (!pub_b64 || !sec_b64) {
                cancelPairing();
                return;
            }
            PairingSlot done = std::move(*pairing_slot_);
            pairing_slot_.reset();

            proto::LocalPairControlFrame commit;
            commit.op = proto::PairControlOp::CommitPairedDevice;
            commit.device_id = done.device_id;
            commit.device_name = done.device_name;
            commit.relay_url = done.relay_url;
            commit.static_pubkey_b64url = std::move(pub_b64.value());
            commit.room_secret_b64url = std::move(sec_b64.value());

            PairedDeviceRecord rec;
            rec.device_id = done.device_id;
            rec.device_name = done.device_name;
            rec.static_pubkey = peer_pub;
            rec.room_derivation_secret = done.room_secret;
            rec.relay_url = done.relay_url;

            const std::string dev_id = done.device_id;
            const bool can_promote =
                device_slots_.contains(dev_id) || device_slots_.size() < kMaxConcurrentPairedRooms;
            if (can_promote) {
                done.conn.noise->setAllowedRemoteStatics({peer_pub});
                DeviceSlot promoted;
                promoted.device = std::move(rec);
                promoted.pending_commit = true;
                promoted.primary = std::move(done.conn);
                device_slots_.insert_or_assign(dev_id, std::move(promoted));
                handoff_active_ = true;
                standby_ = false;
                last_activity_utc_s_ = nowUtcSeconds();
            } else if (done.conn.ws) {
                done.conn.ws->close();
            }

            if (commit_cb_) commit_cb_(commit);
            proto::secureZero(commit.room_secret_b64url.data(), commit.room_secret_b64url.size());
            if (can_promote && peer_ready_cb_) {
                auto it = device_slots_.find(dev_id);
                if (it != device_slots_.end() && it->second.primary.noise &&
                    it->second.primary.noise->hasActiveTransport()) {
                    peer_ready_cb_(dev_id);
                }
            }
            if (can_promote && hr.value().inner_frame_bytes.has_value()) {
                auto it = device_slots_.find(dev_id);
                if (it != device_slots_.end()) {
                    dispatchDecryptedInner(dev_id, it->second.primary,
                                           *hr.value().inner_frame_bytes);
                }
            }
            return;
        }
    }
    if (pairing_slot_.has_value() && !serviceKeepalive(pairing_slot_->conn, nowUtcSeconds())) {
        if (logger_) logger_->emitInfo("relay.ws_keepalive_timeout", pairing_slot_->device_id);
        cancelPairing();
    }
}

void RelayBridge::processRoomEvents(const std::string &device_id, bool is_overlap) {
    const std::string dev_id = device_id;
    auto find_slot = [&]() -> DeviceSlot * {
        auto it = device_slots_.find(dev_id);
        return it == device_slots_.end() ? nullptr : &it->second;
    };
    DeviceSlot *slot = find_slot();
    if (!slot) return;
    RoomConn *initial = is_overlap ? (slot->overlap ? &(*slot->overlap) : nullptr) : &slot->primary;
    if (!initial || !initial->ws || !initial->noise) return;
    initial->ws->step();
    const auto events = initial->ws->drainEvents();
    bool promoted_here = false;

    for (const auto &ev : events) {
        slot = find_slot();
        if (!slot) return;
        const bool on_overlap = is_overlap && !promoted_here;
        RoomConn *rc = on_overlap ? (slot->overlap ? &(*slot->overlap) : nullptr) : &slot->primary;
        if (!rc || !rc->ws || !rc->noise) return;

        if (ev.kind == WsEvent::Kind::Opened) {
            rc->last_rx_utc_s = nowUtcSeconds();
            rc->pending_ping_utc_s = 0;
            if (!on_overlap) {
                slot->backoff_s = kMinReconnectBackoffSeconds;
                slot->next_retry_utc_s = 0;
            }
            continue;
        }
        if (ev.kind == WsEvent::Kind::Pong) {
            rc->last_rx_utc_s = nowUtcSeconds();
            rc->pending_ping_utc_s = 0;
            continue;
        }
        if (ev.kind == WsEvent::Kind::Closed) {
            if (on_overlap) {
                if (ev.codec_limit_exceeded && logger_) {
                    logger_->emitCodecLimit("overlap_ws_frame_too_large");
                }
                if (ev.http_status == 401 || ev.http_status == 403) {
                    if (logger_) logger_->emitAuthRejected("overlap_relay_http_auth");
                    slot->retry_blocked = true;
                }
                slot->overlap.reset();
                slot->rotate_sent = false;
                return;
            }
            rc->ws.reset();
            rc->noise.reset();
            handleDisconnectPolicy(*slot, ev);
            return;
        }
        if (ev.kind != WsEvent::Kind::BinaryMessage) continue;
        rc->last_rx_utc_s = nowUtcSeconds();
        rc->pending_ping_utc_s = 0;
        const uint8_t outer_tag = ev.payload.empty() ? 0 : ev.payload[0];
        auto hr = rc->noise->handleOuterMessage(ev.payload);
        if (!hr) {
            if (hr.code() == proto::ErrorCode::FrameTooLarge) {
                if (logger_) logger_->emitCodecLimit("wan_transport_frame_too_large");
                if (rc->noise->hasActiveTransport()) {
                    (void)sendEncryptedFrame(
                        *rc->noise, *rc->ws,
                        proto::ErrorFrame{proto::ErrorCode::FrameTooLarge,
                                          "transport_frame_exceeds_ceiling"});
                }
            }
            continue;
        }
        if (hr.value().outbound_outer_frame.has_value()) {
            (void)rc->ws->sendBinary(*hr.value().outbound_outer_frame);
        }
        if (hr.value().handshake_completed || hr.value().promoted_pending_transport) {
            const bool was_standby = standby_;
            handoff_active_ = true;
            standby_ = false;
            last_activity_utc_s_ = nowUtcSeconds();
            if (on_overlap) {
                promoteOverlap(*slot);
                promoted_here = true;
            } else if (rc->noise->hasActiveTransport() && peer_ready_cb_) {
                peer_ready_cb_(dev_id);
                slot = find_slot();
                if (!slot) return;
                rc = &slot->primary;
                if (!rc->ws || !rc->noise) return;
            }
            if (was_standby && logger_) {
                logger_->emitInfo("relay.standby_woken", dev_id);
            }
        }
        // Only dispatch inner frames from confirmed NOISE_TRANSPORT (never unconfirmed Noise_IK Msg 1).
        if (outer_tag == static_cast<uint8_t>(proto::OuterMessageType::NoiseTransport) &&
            hr.value().inner_frame_bytes.has_value()) {
            RoomConn &target_rc = promoted_here ? slot->primary : *rc;
            dispatchDecryptedInner(dev_id, target_rc, *hr.value().inner_frame_bytes);
        }
    }
}

void RelayBridge::handleSystemWake() {
    const int64_t now = nowUtcSeconds();
    last_tick_wall_s_ = now;
    last_tick_steady_s_ = nowSteadySeconds();
    if ((!handoff_active_ && !standby_) || device_slots_.empty()) {
        return;
    }
    if (logger_) {
        logger_->emitInfo("relay.system_wake_reconnect", "reconnecting_slots");
    }
    const uint64_t cur_epoch =
        proto::roomEpochForUtc(static_cast<uint64_t>(std::max<int64_t>(0, now)));
    for (auto &[id, slot] : device_slots_) {
        if (slot.retry_blocked) {
            continue;
        }
        if (slot.primary.ws) {
            slot.primary.ws->close(kWsCloseGoingAway, "system_wake");
            slot.primary.ws.reset();
            slot.primary.noise.reset();
        }
        if (slot.overlap.has_value()) {
            if (slot.overlap->ws) {
                slot.overlap->ws->close(kWsCloseGoingAway, "system_wake");
            }
            slot.overlap.reset();
        }
        slot.rotate_sent = false;
        slot.backoff_s = kMinReconnectBackoffSeconds;
        slot.next_retry_utc_s = 0;
        auto r = openRoomConn(slot.primary, slot.device.relay_url,
                              slot.device.room_derivation_secret, cur_epoch,
                              {slot.device.static_pubkey}, false);
        if (!r) {
            slot.next_retry_utc_s = now + slot.backoff_s;
        }
    }
}

void RelayBridge::tick() {
    processPairingEvents();
    const int64_t now = nowUtcSeconds();
    const int64_t steady_now = nowSteadySeconds();
    const int64_t idle_limit_s = static_cast<int64_t>(cfg_.idle_timeout_minutes) * 60;
    if (handoff_active_ && (now - last_activity_utc_s_) >= idle_limit_s) {
        enterStandby();
    }

    if (auto_wake_detect_enabled_ && last_tick_wall_s_ > 0) {
        const int64_t wall_delta = now - last_tick_wall_s_;
        const int64_t steady_delta = steady_now - last_tick_steady_s_;
        if (wall_delta < 0) {
            last_tick_wall_s_ = now;
            last_tick_steady_s_ = steady_now;
        } else if (wall_delta >= kSleepWakeJumpThresholdSeconds ||
                   (wall_delta - steady_delta) >= kSleepWakeJumpThresholdSeconds) {
            handleSystemWake();
            if (wake_cb_) wake_cb_();
        } else {
            last_tick_wall_s_ = now;
            last_tick_steady_s_ = steady_now;
        }
    }

    std::vector<std::string> ids;
    ids.reserve(device_slots_.size());
    for (const auto &[id, s] : device_slots_) ids.push_back(id);

    for (const auto &id : ids) {
        auto it = device_slots_.find(id);
        if (it == device_slots_.end()) continue;
        if (it->second.primary.ws) processRoomEvents(id, false);
        it = device_slots_.find(id);
        if (it == device_slots_.end()) continue;
        if (it->second.primary.ws && !serviceKeepalive(it->second.primary, now)) {
            if (logger_) logger_->emitInfo("relay.ws_keepalive_timeout", id);
            it->second.primary.ws->close(kWsCloseGoingAway, "keepalive_timeout");
            it->second.primary.ws.reset();
            it->second.primary.noise.reset();
            handleDisconnectPolicy(
                it->second,
                WsEvent{WsEvent::Kind::Closed, {}, kWsCloseGoingAway, 0, false, "keepalive_timeout"});
        }
        it = device_slots_.find(id);
        if (it == device_slots_.end()) continue;
        if (it->second.overlap.has_value() && it->second.overlap->ws) {
            processRoomEvents(id, true);
        }
        it = device_slots_.find(id);
        if (it == device_slots_.end()) continue;
        if (it->second.overlap.has_value() && it->second.overlap->ws &&
            !serviceKeepalive(*it->second.overlap, now)) {
            if (logger_) logger_->emitInfo("relay.ws_keepalive_timeout", id);
            it->second.overlap->ws->close(kWsCloseGoingAway, "keepalive_timeout");
            it->second.overlap.reset();
            it->second.rotate_sent = false;
        }
        it = device_slots_.find(id);
        if (it == device_slots_.end()) continue;
        DeviceSlot &slot = it->second;

        // Reconnect primary on transient drops / WS 1000 / 1001 / 4002 while active or in standby.
        if ((handoff_active_ || standby_) && !slot.retry_blocked && !slot.primary.ws &&
            slot.next_retry_utc_s > 0 && now >= slot.next_retry_utc_s) {
            const uint64_t epoch =
                proto::roomEpochForUtc(static_cast<uint64_t>(std::max<int64_t>(0, now)));
            auto r = openRoomConn(slot.primary, slot.device.relay_url,
                                  slot.device.room_derivation_secret, epoch,
                                  {slot.device.static_pubkey}, false);
            if (!r) {
                slot.next_retry_utc_s = now + slot.backoff_s;
                slot.backoff_s = std::min(slot.backoff_s * 2, kMaxReconnectBackoffSeconds);
            } else {
                slot.next_retry_utc_s = 0;
            }
        }

        // Proactive 3300s epoch rollover with <= 60s dual-slot overlap (also keeps standby listening).
        if ((handoff_active_ || standby_) && !slot.retry_blocked && slot.primary.ws &&
            slot.primary.ws->state() == WsConnState::Open) {
            const uint64_t now_u = static_cast<uint64_t>(std::max<int64_t>(0, now));
            const uint64_t cur_epoch = proto::roomEpochForUtc(now_u);
            if (cur_epoch > slot.primary.epoch &&
                (!slot.overlap.has_value() || slot.overlap->epoch != cur_epoch)) {
                slot.primary.ws->close(kWsCloseGoingAway, "epoch_jump");
                slot.primary.ws.reset();
                slot.primary.noise.reset();
                if (slot.overlap.has_value()) {
                    if (slot.overlap->ws) {
                        slot.overlap->ws->close(kWsCloseGoingAway, "epoch_jump");
                    }
                    slot.overlap.reset();
                }
                slot.rotate_sent = false;
                slot.backoff_s = kMinReconnectBackoffSeconds;
                auto r = openRoomConn(slot.primary, slot.device.relay_url,
                                      slot.device.room_derivation_secret, cur_epoch,
                                      {slot.device.static_pubkey}, false);
                if (!r) {
                    slot.next_retry_utc_s = now + slot.backoff_s;
                } else {
                    slot.next_retry_utc_s = 0;
                }
                continue;
            }
            if (!slot.overlap.has_value() &&
                proto::shouldRotatePrepare(now_u, slot.primary.epoch)) {
                auto rot = proto::buildRotatePrepare(
                    slot.device.room_derivation_secret, slot.primary.epoch);
                if (rot) {
                    RoomConn next_rc;
                    auto r = openRoomConn(next_rc, slot.device.relay_url,
                                          slot.device.room_derivation_secret,
                                          rot.value().next_epoch,
                                          {slot.device.static_pubkey}, false);
                    if (r) {
                        slot.overlap.emplace(std::move(next_rc));
                        if (handoff_active_ && slot.primary.noise &&
                            slot.primary.noise->hasActiveTransport()) {
                            slot.rotate_sent = sendEncryptedFrame(
                                *slot.primary.noise, *slot.primary.ws, rot.value());
                        }
                    }
                }
            }
            if (slot.overlap.has_value()) {
                if (handoff_active_ && !slot.rotate_sent && slot.primary.noise &&
                    slot.primary.noise->hasActiveTransport()) {
                    auto rot = proto::buildRotatePrepare(
                        slot.device.room_derivation_secret, slot.primary.epoch);
                    if (rot) {
                        slot.rotate_sent = sendEncryptedFrame(
                            *slot.primary.noise, *slot.primary.ws, rot.value());
                    }
                }
                const uint64_t boundary =
                    (slot.primary.epoch + 1u) * proto::kRoomEpochSeconds;
                if (now_u >= boundary) {
                    promoteOverlap(slot);
                }
            }
        }
    }
}

} // namespace ghostty_union::daemon
