#include "ghostty_union_daemon/RelayBridge.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include <sodium.h>

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/PairingUri.h"

namespace ghostty_union::daemon {

namespace {

std::string generateUuidV4() {
    auto res = proto::generateUuidV4();
    return res ? std::move(res.value()) : std::string{};
}

bool sendEncrypted(proto::NoisePeerSession &noise,
                   IWsConnection &ws,
                   const proto::FrameVariant &frame) {
    if (!noise.hasActiveTransport() || ws.state() != WsConnState::Open) return false;
    auto inner = proto::encodeFrame(frame);
    if (!inner) return false;
    auto outer = noise.encryptTransport(inner.value());
    return outer.ok() && ws.sendBinary(outer.value());
}

bool isConnActive(const std::unique_ptr<IWsConnection> &ws) noexcept {
    return ws && (ws->state() == WsConnState::Connecting || ws->state() == WsConnState::Open);
}

} // namespace

RelayBridge::RelayBridge(RelayBridgeConfig cfg,
                         const DaemonLogger *logger,
                         WsConnectionFactory ws_factory,
                         UtcClockFn clock_fn,
                         SteadyClockFn steady_clock_fn)
    : cfg_(std::move(cfg)),
      logger_(logger),
      ws_factory_(std::move(ws_factory)),
      clock_fn_(std::move(clock_fn)),
      steady_clock_fn_(std::move(steady_clock_fn)) {
    if (cfg_.idle_timeout_minutes < kMinIdleTimeoutMinutes ||
        cfg_.idle_timeout_minutes > kMaxIdleTimeoutMinutes) {
        cfg_.idle_timeout_minutes = kDefaultIdleTimeoutMinutes;
    }
    if (const char *env_u = std::getenv("GHOSTTY_UNION_RELAY_URL");
        env_u != nullptr && env_u[0] != '\0') {
        env_var_relay_url_ = env_u;
    }
    config_relay_url_ = cfg_.default_relay_url;
    // Enable automatic wake jump detection only when both clocks share the same
    // source (both real system clocks or both injected test clocks) so tests
    // that jump only a mocked UTC clock never trigger false wake disconnects.
    auto_wake_detect_enabled_ =
        (!clock_fn_ && !steady_clock_fn_) || (clock_fn_ && steady_clock_fn_);
    last_activity_utc_s_ = nowUtcSeconds();
    last_tick_wall_s_ = last_activity_utc_s_;
    last_tick_steady_s_ = nowSteadySeconds();
}

RelayBridge::~RelayBridge() {
    cancelPairing();
    stopHandoff();
    cfg_.host_keypair.wipe();
    cfg_.admission_key.clear();
}

void RelayBridge::setRemoteFrameCallback(RemoteFrameCallback cb) { remote_cb_ = std::move(cb); }
void RelayBridge::setCommitPairedCallback(CommitPairedCallback cb) { commit_cb_ = std::move(cb); }
void RelayBridge::setHandoffStoppedCallback(HandoffStoppedCallback cb) { handoff_stopped_cb_ = std::move(cb); }
void RelayBridge::setPeerReadyCallback(PeerReadyCallback cb) { peer_ready_cb_ = std::move(cb); }
void RelayBridge::setSystemWakeCallback(SystemWakeCallback cb) { wake_cb_ = std::move(cb); }
int64_t RelayBridge::nowUtcSeconds() const noexcept { return clock_fn_ ? clock_fn_() : static_cast<int64_t>(std::time(nullptr)); }
int64_t RelayBridge::nowSteadySeconds() const noexcept {
    if (steady_clock_fn_) return steady_clock_fn_();
    return static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

std::string RelayBridge::resolveEffectiveRelayUrl(std::string_view override_url) const {
    if (!override_url.empty()) return std::string(override_url);
    if (!env_var_relay_url_.empty()) return env_var_relay_url_;
    if (!config_relay_url_.empty()) return config_relay_url_;
    return env_file_relay_url_;
}

proto::Result<void> RelayBridge::updateConfig(std::string_view relay_url,
                                              uint32_t idle_timeout_minutes) {
    if (idle_timeout_minutes < kMinIdleTimeoutMinutes ||
        idle_timeout_minutes > kMaxIdleTimeoutMinutes) {
        return {proto::ErrorCode::InvalidArgument, "idle_timeout_minutes out of [1,240]"};
    }
    if (!relay_url.empty()) {
        if (auto ok = proto::validateRelayUrl(relay_url, {cfg_.allow_loopback_ws}); !ok) {
            return ok.error();
        }
        config_relay_url_ = std::string(relay_url);
    } else {
        config_relay_url_.clear();
    }
    cfg_.idle_timeout_minutes = idle_timeout_minutes;
    return {};
}

void RelayBridge::setRelayEnv(RelayEnvConfig env_cfg) {
    if (!env_cfg.relay_url.empty()) env_file_relay_url_ = std::move(env_cfg.relay_url);
    if (env_cfg.admission_key.size() == proto::kAdmitKeyBytes) {
        cfg_.admission_key = std::move(env_cfg.admission_key);
    }
}

proto::Result<void> RelayBridge::openRoomConn(RoomConn &rc,
                                              const std::string &relay_url,
                                              const proto::Key32 &room_secret,
                                              uint64_t epoch,
                                              std::vector<proto::Key32> allowed_statics,
                                              bool allow_xx_pairing) {
    if (cfg_.admission_key.size() != proto::kAdmitKeyBytes) {
        return {proto::ErrorCode::InvalidState, "missing relay admission key"};
    }
    auto bearer = proto::admitKeyToBearerHex(cfg_.admission_key.span());
    if (!bearer) return bearer.error();
    auto derived = proto::deriveRoom(room_secret, epoch);
    if (!derived) {
        proto::secureZero(bearer.value().data(), bearer.value().size());
        return derived.error();
    }

    auto event_cb = [this](const proto::ProtocolEvent &ev) {
        if (!logger_) return;
        if (ev.category == proto::EventCategory::AuthRejected) logger_->emitAuthRejected(ev.detail);
        else if (ev.category == proto::EventCategory::CodecLimitExceeded) {
            logger_->emitCodecLimit(ev.detail);
        }
    };
    auto noise = std::make_unique<proto::NoisePeerSession>(
        proto::NoiseRole::Responder, cfg_.host_keypair, std::move(allowed_statics), event_cb);
    noise->setAllowPairingXX(allow_xx_pairing);

    auto ws = ws_factory_ ? ws_factory_() : createOpenSslWsConnection();
    WsConnectParams p{relay_url, derived.value().room_id, derived.value().room_token,
                      std::move(bearer.value()), "host", cfg_.allow_loopback_ws};
    auto conn_res = ws->connect(std::move(p));
    proto::secureZero(derived.value().room_token.data(), derived.value().room_token.size());
    if (!conn_res) return conn_res.error();

    rc.epoch = epoch;
    rc.last_rx_utc_s = nowUtcSeconds();
    rc.pending_ping_utc_s = 0;
    rc.ping_seq = 0;
    rc.ws = std::move(ws);
    rc.noise = std::move(noise);
    return {};
}

proto::Result<proto::LocalPairControlFrame> RelayBridge::startPairing(
    const proto::LocalPairControlFrame &req) {
    if (auto init = proto::ensureCryptoInit(); !init) return init.error();
    if (!req.device_id.empty() &&
        (isReservedDesktopDeviceId(req.device_id) ||
         paired_devices_.findById(req.device_id) != nullptr)) {
        return {proto::ErrorCode::InvalidArgument, "reserved or duplicate device_id"};
    }
    const std::string url = resolveEffectiveRelayUrl(req.relay_url);
    if (auto uok = proto::validateRelayUrl(url, {cfg_.allow_loopback_ws}); !uok) return uok.error();

    proto::Key32 secret{};
    if (!req.room_secret_b64url.empty()) {
        auto dec = proto::base64UrlDecodeNoPad(req.room_secret_b64url, proto::kRoomSecretBytes);
        if (!dec) return dec.error();
        std::memcpy(secret.data(), dec.value().data(), proto::kRoomSecretBytes);
    } else {
        randombytes_buf(secret.data(), secret.size());
    }
    auto host_pub_b64 = proto::base64UrlEncodeNoPad(cfg_.host_keypair.public_key);
    auto sec_b64 = proto::base64UrlEncodeNoPad(secret);
    if (!host_pub_b64 || !sec_b64) {
        proto::secureZero(secret.data(), secret.size());
        return {proto::ErrorCode::InternalError, "base64url encode failed"};
    }

    cancelPairing();
    const int64_t now = nowUtcSeconds();
    const uint64_t epoch = proto::roomEpochForUtc(static_cast<uint64_t>(std::max<int64_t>(0, now)));

    PairingSlot ps;
    ps.device_id = req.device_id.empty() ? generateUuidV4() : req.device_id;
    ps.device_name = req.device_name.empty() ? "mobile-device" : req.device_name;
    ps.relay_url = url;
    ps.room_secret = secret;
    ps.expires_utc_s = now + static_cast<int64_t>(proto::kPairingUriTtlSeconds);
    proto::secureZero(secret.data(), secret.size());

    if (auto r = openRoomConn(ps.conn, ps.relay_url, ps.room_secret, epoch, {}, true); !r) {
        return r.error();
    }

    proto::LocalPairControlFrame reply{
        proto::PairControlOp::StartPair, ps.device_id, ps.device_name,
        ps.relay_url, std::move(host_pub_b64.value()), std::move(sec_b64.value())};
    pairing_slot_.emplace(std::move(ps));
    return reply;
}

void RelayBridge::cancelPairing() {
    if (pairing_slot_) {
        if (pairing_slot_->conn.ws) pairing_slot_->conn.ws->close();
        pairing_slot_.reset();
    }
}

void RelayBridge::reloadPairedDevices(PairedDevicesSnapshot snapshot) {
    paired_devices_ = std::move(snapshot);
    std::vector<std::string> to_remove;
    for (auto &[id, slot] : device_slots_) {
        const auto *rec = paired_devices_.findById(id);
        if (!rec || !proto::constantTimeEqual(rec->static_pubkey, slot.device.static_pubkey) ||
            !proto::constantTimeEqual(rec->room_derivation_secret, slot.device.room_derivation_secret) ||
            rec->relay_url != slot.device.relay_url) {
            to_remove.push_back(id);
        } else {
            slot.pending_commit = false;
            slot.device.device_name = rec->device_name;
        }
    }
    for (const auto &id : to_remove) {
        if (auto it = device_slots_.find(id); it != device_slots_.end()) {
            if (it->second.primary.ws) it->second.primary.ws->close();
            if (it->second.overlap && it->second.overlap->ws) it->second.overlap->ws->close();
            device_slots_.erase(it);
        }
    }
    if (handoff_active_) {
        (void)startHandoffInternal({}, false);
    } else if (standby_) {
        openPairedSlots({}, false);
        if (device_slots_.empty()) standby_ = false;
    }
}

void RelayBridge::revokeDevice(std::string_view device_id) {
    paired_devices_.devices.erase(
        std::remove_if(paired_devices_.devices.begin(), paired_devices_.devices.end(),
                       [&](const PairedDeviceRecord &r) { return r.device_id == device_id; }),
        paired_devices_.devices.end());
    if (auto it = device_slots_.find(std::string(device_id)); it != device_slots_.end()) {
        if (it->second.primary.ws) it->second.primary.ws->close();
        if (it->second.overlap && it->second.overlap->ws) it->second.overlap->ws->close();
        device_slots_.erase(it);
    }
    if (device_slots_.empty()) {
        handoff_active_ = false;
        standby_ = false;
    }
}

proto::Result<void> RelayBridge::startStandby(bool reset_retry_block) {
    if (handoff_active_) return {};
    if (cfg_.admission_key.size() != proto::kAdmitKeyBytes || paired_devices_.devices.empty()) {
        return {};
    }
    const bool was_standby = standby_;
    standby_ = true;
    handoff_active_ = false;
    openPairedSlots({}, reset_retry_block);
    if (device_slots_.empty()) {
        standby_ = false;
    } else if (!was_standby && logger_) {
        logger_->emitInfo("relay.startup_standby", "standby_listening");
    }
    return {};
}

proto::Result<void> RelayBridge::startHandoff(std::string_view target_device_id) {
    return startHandoffInternal(target_device_id, true);
}

void RelayBridge::openPairedSlots(std::string_view target_device_id, bool reset_retry_block) {
    const int64_t now = nowUtcSeconds();
    const uint64_t epoch = proto::roomEpochForUtc(static_cast<uint64_t>(std::max<int64_t>(0, now)));
    for (const auto &dev : paired_devices_.devices) {
        if (!target_device_id.empty() && dev.device_id != target_device_id) continue;
        if (auto ex = device_slots_.find(dev.device_id); ex != device_slots_.end()) {
            if (!ex->second.primary.ws && (reset_retry_block || !ex->second.retry_blocked)) {
                if (reset_retry_block) {
                    ex->second.retry_blocked = false;
                    ex->second.backoff_s = kMinReconnectBackoffSeconds;
                    ex->second.next_retry_utc_s = 0;
                }
                if (!openRoomConn(ex->second.primary, dev.relay_url, dev.room_derivation_secret,
                                  epoch, {dev.static_pubkey}, false)) {
                    ex->second.next_retry_utc_s = now + ex->second.backoff_s;
                }
            }
            continue;
        }
        if (device_slots_.size() >= kMaxConcurrentPairedRooms) break;
        DeviceSlot slot;
        slot.device = dev;
        if (!openRoomConn(slot.primary, dev.relay_url, dev.room_derivation_secret,
                          epoch, {dev.static_pubkey}, false)) {
            slot.next_retry_utc_s = now + slot.backoff_s;
        }
        device_slots_.emplace(dev.device_id, std::move(slot));
    }
}

proto::Result<void> RelayBridge::startHandoffInternal(std::string_view target_device_id,
                                                      bool reset_retry_block) {
    if (cfg_.admission_key.size() != proto::kAdmitKeyBytes) {
        return {proto::ErrorCode::InvalidState, "relay admission key not loaded"};
    }
    handoff_active_ = true;
    standby_ = false;
    last_activity_utc_s_ = nowUtcSeconds();
    openPairedSlots(target_device_id, reset_retry_block);
    return {};
}

void RelayBridge::enterStandby() {
    if (!handoff_active_) return;
    handoff_active_ = false;
    standby_ = !device_slots_.empty();
    for (auto &[id, slot] : device_slots_) {
        slot.subscribed_panes.clear();
    }
    if (logger_) logger_->emitInfo("relay.idle_timeout_standby", "standby_listening");
    if (handoff_stopped_cb_) handoff_stopped_cb_({});
}

void RelayBridge::stopHandoff(std::string_view target_device_id) {
    if (target_device_id.empty()) {
        const bool had_active = handoff_active_ || standby_ || !device_slots_.empty();
        handoff_active_ = false;
        standby_ = false;
        for (auto &[id, slot] : device_slots_) {
            if (slot.primary.ws) slot.primary.ws->close();
            if (slot.overlap && slot.overlap->ws) slot.overlap->ws->close();
        }
        device_slots_.clear();
        if (had_active && handoff_stopped_cb_) handoff_stopped_cb_({});
        return;
    }
    if (auto it = device_slots_.find(std::string(target_device_id)); it != device_slots_.end()) {
        if (it->second.primary.ws) it->second.primary.ws->close();
        if (it->second.overlap && it->second.overlap->ws) it->second.overlap->ws->close();
        device_slots_.erase(it);
    }
    if (device_slots_.empty()) {
        handoff_active_ = false;
        standby_ = false;
    }
    if (handoff_stopped_cb_) handoff_stopped_cb_(target_device_id);
}

bool RelayBridge::sendFrameToDevice(std::string_view device_id, const proto::FrameVariant &frame) {
    auto it = device_slots_.find(std::string(device_id));
    if (it == device_slots_.end() || !it->second.primary.ws || !it->second.primary.noise) return false;
    const bool ok = sendEncrypted(*it->second.primary.noise, *it->second.primary.ws, frame);
    if (ok && handoff_active_) last_activity_utc_s_ = nowUtcSeconds();
    return ok;
}

void RelayBridge::broadcastFrame(const proto::FrameVariant &frame) {
    if (!handoff_active_) return;
    for (auto &[id, slot] : device_slots_) {
        if (slot.primary.ws && slot.primary.noise &&
            sendEncrypted(*slot.primary.noise, *slot.primary.ws, frame)) {
            last_activity_utc_s_ = nowUtcSeconds();
        }
    }
}

void RelayBridge::broadcastFrameExcluding(
    const proto::FrameVariant &frame,
    const std::function<bool(std::string_view)> &should_skip) {
    if (!handoff_active_) return;
    for (auto &[id, slot] : device_slots_) {
        if (should_skip && should_skip(id)) continue;
        if (slot.primary.ws && slot.primary.noise &&
            sendEncrypted(*slot.primary.noise, *slot.primary.ws, frame)) {
            last_activity_utc_s_ = nowUtcSeconds();
        }
    }
}

void RelayBridge::broadcastToPaneSubscribers(std::string_view pane_id, const proto::FrameVariant &frame) {
    if (!handoff_active_) return;
    const std::string pid(pane_id);
    for (auto &[id, slot] : device_slots_) {
        if (slot.subscribed_panes.contains(pid) && slot.primary.ws && slot.primary.noise &&
            sendEncrypted(*slot.primary.noise, *slot.primary.ws, frame)) {
            last_activity_utc_s_ = nowUtcSeconds();
        }
    }
}

void RelayBridge::subscribeDeviceToPane(std::string_view device_id,
                                        std::string_view pane_id,
                                        bool allow_zlib) {
    if (auto it = device_slots_.find(std::string(device_id)); it != device_slots_.end()) {
        it->second.allow_zlib = allow_zlib;
        it->second.subscribed_panes[std::string(pane_id)] = true;
    }
}

bool RelayBridge::deviceSupportsZlib(std::string_view device_id) const noexcept {
    auto it = device_slots_.find(std::string(device_id));
    return it != device_slots_.end() && it->second.allow_zlib;
}

std::vector<std::string> RelayBridge::subscribersForPane(std::string_view pane_id) const {
    const std::string pid(pane_id);
    std::vector<std::string> out;
    for (const auto &[id, slot] : device_slots_) {
        if (slot.subscribed_panes.contains(pid)) out.push_back(id);
    }
    return out;
}

size_t RelayBridge::openConnectionCount() const noexcept {
    size_t n = (pairing_slot_ && isConnActive(pairing_slot_->conn.ws)) ? 1 : 0;
    for (const auto &[id, slot] : device_slots_) {
        n += (isConnActive(slot.primary.ws) ? 1 : 0) + ((slot.overlap && isConnActive(slot.overlap->ws)) ? 1 : 0);
    }
    return n;
}

size_t RelayBridge::readyConnectionCount() const noexcept {
    auto is_open = [](const std::unique_ptr<IWsConnection> &ws) noexcept { return ws && ws->state() == WsConnState::Open; };
    size_t n = (pairing_slot_ && is_open(pairing_slot_->conn.ws)) ? 1 : 0;
    for (const auto &[id, slot] : device_slots_) {
        n += (is_open(slot.primary.ws) ? 1 : 0) + ((slot.overlap && is_open(slot.overlap->ws)) ? 1 : 0);
    }
    return n;
}

bool RelayBridge::hasConnectedDevice(std::string_view device_id) const noexcept {
    if (!handoff_active_) return false;
    auto is_ready = [](const RoomConn &c) noexcept {
        return c.ws && c.ws->state() == WsConnState::Open &&
               c.noise && c.noise->hasActiveTransport();
    };
    const auto it = device_slots_.find(std::string(device_id));
    if (it == device_slots_.end()) return false;
    return is_ready(it->second.primary) ||
           (it->second.overlap && is_ready(*it->second.overlap));
}

bool RelayBridge::hasReadyDevice(std::string_view device_id) const noexcept {
    auto is_open = [](const std::unique_ptr<IWsConnection> &ws) noexcept {
        return ws && ws->state() == WsConnState::Open;
    };
    const auto it = device_slots_.find(std::string(device_id));
    if (it == device_slots_.end()) return false;
    return is_open(it->second.primary.ws) ||
           (it->second.overlap && is_open(it->second.overlap->ws));
}

std::vector<std::string> RelayBridge::connectedDeviceIds() const {
    auto is_ready = [](const RoomConn &c) noexcept {
        return c.ws && c.ws->state() == WsConnState::Open &&
               c.noise && c.noise->hasActiveTransport();
    };
    std::vector<std::string> out;
    for (const auto &[id, slot] : device_slots_) {
        if (is_ready(slot.primary) || (slot.overlap && is_ready(*slot.overlap))) {
            out.push_back(id);
        }
    }
    return out;
}

uint64_t RelayBridge::currentEpochForDevice(std::string_view device_id) const noexcept {
    auto it = device_slots_.find(std::string(device_id));
    return it == device_slots_.end() ? 0 : it->second.primary.epoch;
}

bool RelayBridge::isRetryBlockedForDevice(std::string_view device_id) const noexcept {
    auto it = device_slots_.find(std::string(device_id));
    return it != device_slots_.end() && it->second.retry_blocked;
}

std::vector<RelayPollEntry> RelayBridge::pollEntries() const {
    std::vector<RelayPollEntry> out;
    auto push_ws = [&](const IWsConnection *ws) {
        if (ws && ws->pollFd() >= 0) out.push_back({ws->pollFd(), ws->wantRead(), ws->wantWrite()});
    };
    if (pairing_slot_) push_ws(pairing_slot_->conn.ws.get());
    for (const auto &[id, slot] : device_slots_) {
        push_ws(slot.primary.ws.get());
        if (slot.overlap) push_ws(slot.overlap->ws.get());
    }
    return out;
}

} // namespace ghostty_union::daemon
