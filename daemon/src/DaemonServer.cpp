#include "ghostty_union_daemon/DaemonServer.h"

#include <ctime>
#include <optional>
#include <unordered_map>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#include <poll.h>
#else
#include <algorithm>
#include <winsock2.h>
#endif

namespace ghostty_union::daemon {

DaemonServer::DaemonServer(DaemonServerOptions opts)
    : opts_(std::move(opts)),
      logger_(opts_.log_sink),
      sessions_(&logger_, opts_.pty_factory, opts_.ring_capacity_bytes),
      ipc_(&logger_) {}

DaemonServer::~DaemonServer() { stop(); }

proto::Result<void> DaemonServer::start() {
    if (auto init = proto::ensureCryptoInit(); !init) return init.error();

    auto sock_path = resolveSocketPath(opts_.paths.socket_path);
    if (!sock_path) return sock_path.error();
    auto pd_path = resolvePairedDevicesPath(opts_.paths.paired_devices_path);
    if (!pd_path) return pd_path.error();
    auto re_path = resolveRelayEnvPath(opts_.paths.relay_env_path);
    if (!re_path) return re_path.error();
    auto hk_path = resolveHostKeyPath(opts_.paths.host_key_path);
    if (!hk_path) return hk_path.error();

    paired_devices_path_ = std::move(pd_path.value());
    relay_env_path_ = std::move(re_path.value());
    host_key_path_ = std::move(hk_path.value());

    auto kp = loadOrCreateHostIdentityKey(host_key_path_);
    if (!kp) {
        logger_.emitStoreFailure("host_identity_key_load_failed");
        return kp.error();
    }
    proto::X25519Keypair direct_kp = kp.value();

    RelayBridgeConfig rcfg;
    rcfg.host_keypair = std::move(kp.value());
    rcfg.idle_timeout_minutes = opts_.idle_timeout_minutes;
    rcfg.allow_loopback_ws = opts_.allow_loopback_ws;
    allow_remote_pane_manage_ = opts_.allow_remote_pane_manage;
    allow_remote_file_open_ = opts_.allow_remote_file_open;

    relay_ = std::make_unique<RelayBridge>(std::move(rcfg), &logger_,
                                           opts_.ws_factory, opts_.clock_fn,
                                           opts_.steady_clock_fn);
    relay_->setRemoteFrameCallback(
        [this](const std::string &device_id, const proto::FrameVariant &frame) {
            handleRemoteFrame(device_id, frame);
        });
    relay_->setCommitPairedCallback([this](const proto::LocalPairControlFrame &commit) {
        ipc_.broadcastFrame(commit);
    });
    relay_->setHandoffStoppedCallback([this](std::string_view dev_id) {
        if (!dev_id.empty() &&
            remote_mux_.hasOtherConnectedTransport(dev_id, relay_.get())) {
            return;
        }
        if (!dev_id.empty()) {
            file_transfers_.clearDevice(dev_id);
        }
        for (const auto &u : sessions_.releaseMobileLeases(dev_id)) {
            broadcastFrameToPeers(u);
        }
    });
    relay_->setPeerReadyCallback([this](const std::string &device_id) {
        if (relay_ && !relay_->sendFrameToDevice(device_id, sessions_.buildRemoteWorkspaceState())) {
            logger_.emitSeam("DELTA_AUDIT_GAP", "handoff.workspace_state.push_failed",
                             "high", "initial_workspace_state_send_failed");
        }
    });
    relay_->setSystemWakeCallback([this]() {
        if (direct_) direct_->handleSystemWake();
    });

    direct_ = std::make_unique<DirectListener>(std::move(direct_kp), &logger_, opts_.clock_fn);
    direct_->setRemoteFrameCallback(
        [this](const std::string &device_id, const proto::FrameVariant &frame) {
            handleRemoteFrame(device_id, frame);
        });
    direct_->setPeerReadyCallback([this](const std::string &device_id) {
        if (direct_ && !direct_->sendFrameToDevice(device_id, sessions_.buildRemoteWorkspaceState())) {
            logger_.emitSeam("DELTA_AUDIT_GAP", "handoff.workspace_state.push_failed",
                             "high", "direct_initial_workspace_state_send_failed");
        }
    });
    direct_->setPeerDisconnectedCallback([this](const std::string &device_id) {
        if (remote_mux_.hasOtherConnectedTransport(device_id, direct_.get())) {
            return;
        }
        file_transfers_.clearDevice(device_id);
        for (const auto &u : sessions_.releaseMobileLeases(device_id)) {
            broadcastFrameToPeers(u);
        }
    });

    remote_mux_.clearTransports();
    remote_mux_.addTransport(direct_.get());
    remote_mux_.addTransport(relay_.get());

    reloadRelayEnvFromDisk();
    reloadPairedDevicesFromDisk();
    if (!opts_.direct_listen.empty()) {
        if (auto dr = direct_->start(opts_.direct_listen); !dr) {
            logger_.emitStoreFailure("direct_listen_start_failed");
            return dr.error();
        }
        direct_listen_addr_ = opts_.direct_listen;
    }

    ipc_.setFrameCallback([this](uint64_t cid, const proto::FrameVariant &f) {
        handleLocalFrame(cid, f);
    });
    if (auto lr = ipc_.listen(sock_path.value()); !lr) return lr.error();

    started_ = true;
    logger_.emitInfo("daemon.started", "listening");
    if (opts_.auto_standby_on_start && relay_) {
        (void)relay_->startStandby();
    }
    return {};
}

void DaemonServer::notifySystemWake() {
    remote_mux_.handleSystemWake();
}

void DaemonServer::stop() noexcept {
    if (!started_) return;
    started_ = false;
    remote_mux_.clearTransports();
    if (direct_) {
        direct_->stop();
    }
    if (relay_) {
        relay_->cancelPairing();
        relay_->stopHandoff();
    }
    ipc_.close();
    logger_.emitInfo("daemon.stopped", "shutdown");
}

void DaemonServer::reloadPairedDevicesFromDisk() {
    if (remote_mux_.transportCount() == 0 || paired_devices_path_.empty()) return;
    auto loaded = loadPairedDevicesReadOnly(paired_devices_path_, opts_.allow_loopback_ws);
    if (!loaded) {
        logger_.emitStoreFailure("paired_devices_reload_rejected");
        return;
    }
    remote_mux_.reloadPairedDevices(loaded.value());
}

void DaemonServer::reloadRelayEnvFromDisk() {
    if (!relay_ || relay_env_path_.empty()) return;
    auto env_res = loadRelayEnvReadOnly(relay_env_path_, opts_.allow_loopback_ws);
    if (!env_res) {
        logger_.emitStoreFailure("relay_env_reload_rejected");
        return;
    }
    if (env_res.value().has_value()) {
        relay_->setRelayEnv(std::move(*env_res.value()));
    }
}

bool DaemonServer::sendFrameToRemoteDevice(std::string_view device_id,
                                           const proto::FrameVariant &frame) {
    return remote_mux_.sendFrameToDevice(device_id, frame);
}

void DaemonServer::broadcastFrameToPeers(const proto::FrameVariant &frame) {
    ipc_.broadcastFrame(frame);
    if (std::holds_alternative<proto::WorkspaceStateFrame>(frame)) {
        remote_mux_.broadcastFrame(sessions_.buildRemoteWorkspaceState());
        return;
    }
    if (const auto *ls = std::get_if<proto::LeaseStateFrame>(&frame)) {
        if (!sessions_.isPaneRemoteVisible(ls->pane_id)) return;
    }
    remote_mux_.broadcastFrame(frame);
}

void DaemonServer::applyActionResult(uint64_t local_client_id,
                                     const std::string &remote_device_id,
                                     const SessionActionResult &res) {
    for (const auto &f : res.direct_replies) {
        if (local_client_id != 0) {
            (void)ipc_.sendFrame(local_client_id, f);
        } else if (!remote_device_id.empty()) {
            (void)sendFrameToRemoteDevice(remote_device_id, f);
        }
    }
    for (const auto &f : res.broadcast_frames) {
        broadcastFrameToPeers(f);
    }
}

void DaemonServer::handlePairControl(uint64_t client_id,
                                     const proto::LocalPairControlFrame &req) {
    if (!relay_) {
        ipc_.sendFrame(client_id, proto::ErrorFrame{proto::ErrorCode::InvalidState,
                                                    "relay_bridge_unavailable"});
        return;
    }
    switch (req.op) {
        case proto::PairControlOp::StartPair: {
            manual_stop_client_id_ = 0;
            reloadRelayEnvFromDisk();
            auto rep = relay_->startPairing(req);
            if (!rep) {
                ipc_.sendFrame(client_id, proto::ErrorFrame{rep.code(), rep.error().message});
            } else {
                ipc_.sendFrame(client_id, rep.value());
                proto::secureZero(rep.value().room_secret_b64url.data(),
                                  rep.value().room_secret_b64url.size());
            }
            break;
        }
        case proto::PairControlOp::CancelPair:
            relay_->cancelPairing();
            break;
        case proto::PairControlOp::RevokeDevice: {
            remote_mux_.revokeDevice(req.device_id);
            for (const auto &u : sessions_.revokeDevice(req.device_id)) {
                broadcastFrameToPeers(u);
            }
            break;
        }
        case proto::PairControlOp::ReloadDevices:
            reloadRelayEnvFromDisk();
            reloadPairedDevicesFromDisk();
            break;
        case proto::PairControlOp::StartHandoff: {
            manual_stop_client_id_ = 0;
            reloadRelayEnvFromDisk();
            reloadPairedDevicesFromDisk();
            if (auto r = relay_->startHandoff(req.device_id); !r) {
                ipc_.sendFrame(client_id, proto::ErrorFrame{r.code(), r.error().message});
            }
            break;
        }
        case proto::PairControlOp::StopHandoff:
            if (req.device_id.empty()) manual_stop_client_id_ = client_id;
            if (direct_) {
                if (req.device_id.empty()) direct_->stopAll();
                else direct_->revokeDevice(req.device_id);
            }
            relay_->stopHandoff(req.device_id);
            break;
        case proto::PairControlOp::CommitPairedDevice:
            // CommitPairedDevice is daemon -> desktop only; ignore unsolicited inbound.
            break;
    }
}

void DaemonServer::handleLocalFrame(uint64_t client_id, const proto::FrameVariant &frame) {
    if (const auto *sp = std::get_if<proto::LocalSpawnPaneFrame>(&frame)) {
        auto r = sessions_.spawnPane(*sp);
        if (!r) {
            ipc_.sendFrame(client_id, proto::ErrorFrame{r.code(), r.error().message});
            return;
        }
        ipc_.subscribeClientToPane(client_id, sp->pane_id, true);
        applyActionResult(client_id, {}, r.value());
        return;
    }
    if (const auto *att = std::get_if<proto::PaneAttachFrame>(&frame)) {
        const bool allow_zlib = (att->supported_codecs & proto::kCodecBitZlib) != 0;
        ipc_.subscribeClientToPane(client_id, att->pane_id, allow_zlib);
        applyActionResult(client_id, {},
                          sessions_.handlePaneAttach(*att, kReservedDesktopDeviceId, true));
        return;
    }
    if (const auto *in = std::get_if<proto::PaneInputFrame>(&frame)) {
        applyActionResult(client_id, {},
                          sessions_.handlePaneInput(*in, proto::LeaseHolder::Desktop,
                                                    kReservedDesktopDeviceId));
        return;
    }
    if (const auto *acq = std::get_if<proto::LeaseAcquireFrame>(&frame)) {
        applyActionResult(client_id, {},
                          sessions_.handleLeaseAcquire(*acq, proto::LeaseHolder::Desktop,
                                                       kReservedDesktopDeviceId));
        return;
    }
    if (const auto *rel = std::get_if<proto::LeaseReleaseFrame>(&frame)) {
        applyActionResult(client_id, {},
                          sessions_.handleLeaseRelease(*rel, proto::LeaseHolder::Desktop,
                                                       kReservedDesktopDeviceId));
        return;
    }
    if (const auto *det = std::get_if<proto::LocalDetachPaneFrame>(&frame)) {
        ipc_.unsubscribeClientFromPane(client_id, det->pane_id);
        applyActionResult(client_id, {}, sessions_.detachLocalPane(det->pane_id));
        return;
    }
    if (const auto *term = std::get_if<proto::LocalTerminatePaneFrame>(&frame)) {
        ipc_.unsubscribeClientFromPane(client_id, term->pane_id);
        applyActionResult(client_id, {}, sessions_.terminatePane(*term));
        return;
    }
    if (const auto *ws = std::get_if<proto::WorkspaceStateFrame>(&frame)) {
        broadcastFrameToPeers(sessions_.reorderFromLocalWorkspaceState(*ws));
        return;
    }
    if (const auto *layout = std::get_if<proto::LocalWorkspaceLayoutFrame>(&frame)) {
        if (auto canonical = sessions_.applyLocalWorkspaceLayout(*layout)) {
            broadcastFrameToPeers(*canonical);
        }
        return;
    }
    if (const auto *cfg = std::get_if<proto::LocalConfigUpdateFrame>(&frame)) {
        allow_remote_pane_manage_ = cfg->allow_remote_pane_manage;
        allow_remote_file_open_ = cfg->allow_remote_file_open;
        if (direct_ && cfg->direct_listen != direct_listen_addr_) {
            if (cfg->direct_listen.empty()) {
                direct_->stop();
                direct_listen_addr_.clear();
            } else {
                auto dr = direct_->start(cfg->direct_listen);
                if (!dr) {
                    ipc_.sendFrame(client_id, proto::ErrorFrame{dr.code(), dr.error().message});
                } else {
                    direct_listen_addr_ = cfg->direct_listen;
                }
            }
        }
        if (relay_) {
            if (auto r = relay_->updateConfig(cfg->relay_url, cfg->idle_timeout_minutes); !r) {
                ipc_.sendFrame(client_id, proto::ErrorFrame{r.code(), r.error().message});
            } else if (opts_.auto_standby_on_start && cfg->daemon_enabled &&
                       !relay_->isHandoffActive() && !relay_->isStandby() &&
                       (manual_stop_client_id_ == 0 || client_id != manual_stop_client_id_)) {
                manual_stop_client_id_ = 0;
                reloadRelayEnvFromDisk();
                reloadPairedDevicesFromDisk();
                (void)relay_->startStandby();
            }
        }
        return;
    }
    if (const auto *pc = std::get_if<proto::LocalPairControlFrame>(&frame)) {
        handlePairControl(client_id, *pc);
        return;
    }
    if (const auto *ping = std::get_if<proto::PingFrame>(&frame)) {
        ipc_.sendFrame(client_id, proto::PongFrame{ping->nonce});
        return;
    }
    if (const auto *sf = std::get_if<proto::LocalSendFileFrame>(&frame)) {
        std::string target_dev = sf->target_device_id;
        if (!target_dev.empty()) {
            if (!remote_mux_.hasConnectedDevice(target_dev)) {
                ipc_.sendFrame(client_id, proto::ErrorFrame{
                    proto::ErrorCode::InvalidState, "target_device_not_connected"});
                return;
            }
        } else {
            auto first = remote_mux_.firstConnectedDeviceId();
            if (!first) {
                ipc_.sendFrame(client_id, proto::ErrorFrame{
                    proto::ErrorCode::InvalidState, "no_mobile_device_connected"});
                return;
            }
            target_dev = std::move(*first);
        }
        auto offer = file_transfers_.startTransfer(target_dev, 0, sf->path, "", nowUtcSeconds());
        if (!offer) {
            ipc_.sendFrame(client_id, proto::ErrorFrame{offer.code(), offer.error().message});
            return;
        }
        if (!sendFrameToRemoteDevice(target_dev, offer.value())) {
            file_transfers_.cancelTransfer(offer.value().transfer_id);
            ipc_.sendFrame(client_id, proto::ErrorFrame{
                proto::ErrorCode::InvalidState, "failed_to_send_file_offer"});
            return;
        }
        ipc_.sendFrame(client_id, proto::LocalSendFileFrame{offer.value().filename, target_dev});
        return;
    }
}

int64_t DaemonServer::nowUtcSeconds() const noexcept {
    return opts_.clock_fn ? opts_.clock_fn() : static_cast<int64_t>(std::time(nullptr));
}

void DaemonServer::handleRemoteFrame(const std::string &device_id,
                                     const proto::FrameVariant &frame) {
    if (const auto *att = std::get_if<proto::PaneAttachFrame>(&frame)) {
        const bool allow_zlib = (att->supported_codecs & proto::kCodecBitZlib) != 0;
        if (sessions_.findPane(att->pane_id) != nullptr &&
            sessions_.isPaneRemoteVisible(att->pane_id)) {
            remote_mux_.subscribeDeviceToPane(device_id, att->pane_id, allow_zlib);
        }
        applyActionResult(0, device_id, sessions_.handlePaneAttach(*att, device_id, false));
        return;
    }
    if (const auto *in = std::get_if<proto::PaneInputFrame>(&frame)) {
        applyActionResult(0, device_id,
                          sessions_.handlePaneInput(*in, proto::LeaseHolder::Mobile, device_id));
        return;
    }
    if (const auto *acq = std::get_if<proto::LeaseAcquireFrame>(&frame)) {
        applyActionResult(0, device_id,
                          sessions_.handleLeaseAcquire(*acq, proto::LeaseHolder::Mobile, device_id));
        return;
    }
    if (const auto *rel = std::get_if<proto::LeaseReleaseFrame>(&frame)) {
        applyActionResult(0, device_id,
                          sessions_.handleLeaseRelease(*rel, proto::LeaseHolder::Mobile, device_id));
        return;
    }
    if (const auto *pm = std::get_if<proto::PaneManageFrame>(&frame)) {
        if (!allow_remote_pane_manage_) {
            (void)sendFrameToRemoteDevice(
                device_id, proto::ErrorFrame{proto::ErrorCode::AuthRejected,
                                             "remote_pane_manage_disabled"});
            return;
        }
        if (pm->op == proto::PaneManageOp::CloseExitedPane) {
            auto res = sessions_.handleRemoteCloseExitedPane(pm->target_pane_id);
            const bool failed = !res.direct_replies.empty() &&
                                std::holds_alternative<proto::ErrorFrame>(res.direct_replies[0]);
            applyActionResult(0, device_id, res);
            if (!failed && ipc_.clientCount() > 0) {
                ipc_.broadcastFrame(*pm);
            }
            return;
        }
        if (pm->op == proto::PaneManageOp::CreateTab ||
            pm->op == proto::PaneManageOp::SplitPane) {
            if (!isValidTerminalDimensions(pm->cols, pm->rows)) {
                (void)sendFrameToRemoteDevice(
                    device_id, proto::ErrorFrame{proto::ErrorCode::InvalidArgument,
                                                 "invalid_dimensions"});
                return;
            }
            if (pm->op == proto::PaneManageOp::SplitPane &&
                (!sessions_.findPane(pm->target_pane_id) ||
                 !sessions_.isPaneRemoteVisible(pm->target_pane_id))) {
                (void)sendFrameToRemoteDevice(
                    device_id, proto::ErrorFrame{proto::ErrorCode::InvalidArgument,
                                                 "pane_not_in_handoff_scope"});
                return;
            }
            if (ipc_.clientCount() > 0) {
                ipc_.broadcastFrame(*pm);
                return;
            }
            auto spawned = sessions_.spawnRemoteManagedPane(*pm);
            if (!spawned) {
                (void)sendFrameToRemoteDevice(
                    device_id, proto::ErrorFrame{spawned.code(), spawned.error().message});
                return;
            }
            applyActionResult(0, device_id, spawned.value());
            return;
        }
        (void)sendFrameToRemoteDevice(
            device_id, proto::ErrorFrame{proto::ErrorCode::InvalidArgument,
                                         "invalid_pane_manage_op"});
        return;
    }
    if (const auto *req = std::get_if<proto::FileOpenRequestFrame>(&frame)) {
        if (!allow_remote_file_open_) {
            (void)sendFrameToRemoteDevice(
                device_id, proto::ErrorFrame{proto::ErrorCode::AuthRejected,
                                             "remote_file_open_disabled"});
            return;
        }
        std::string pane_cwd;
        if (!req->pane_id.empty()) {
            auto *pane = sessions_.findPane(req->pane_id);
            if (!pane || !sessions_.isPaneRemoteVisible(req->pane_id)) {
                (void)sendFrameToRemoteDevice(
                    device_id, proto::ErrorFrame{proto::ErrorCode::InvalidArgument,
                                                 "pane_not_in_handoff_scope"});
                return;
            }
            pane_cwd = pane->buildSummary().cwd;
        }
        auto offer = file_transfers_.startTransfer(
            device_id, req->request_id, req->path, pane_cwd, nowUtcSeconds());
        if (!offer) {
            (void)sendFrameToRemoteDevice(
                device_id, proto::ErrorFrame{offer.code(), offer.error().message});
            return;
        }
        if (!sendFrameToRemoteDevice(device_id, offer.value())) {
            file_transfers_.cancelTransfer(offer.value().transfer_id);
        }
        return;
    }
    if (const auto *ack = std::get_if<proto::FileAckFrame>(&frame)) {
        if (auto reply = file_transfers_.handleAck(device_id, *ack, nowUtcSeconds())) {
            (void)sendFrameToRemoteDevice(device_id, *reply);
        }
        return;
    }
    (void)sendFrameToRemoteDevice(
        device_id, proto::ErrorFrame{proto::ErrorCode::AuthRejected,
                                     "frame_not_allowed_from_remote"});
}

void DaemonServer::fanOutPtyOutputs() {
    const auto outputs = sessions_.pollAllPtys();
    for (const auto &ev : outputs) {
        if (ev.raw_bytes.empty()) continue;
        std::optional<proto::FrameVariant> raw_delta;
        std::optional<proto::FrameVariant> zlib_delta;
        auto get_delta = [&](bool allow_zlib) -> const proto::FrameVariant & {
            auto &slot = allow_zlib ? zlib_delta : raw_delta;
            if (!slot) {
                slot = DaemonSessionStore::makeDeltaFrame(
                    ev.pane_id, ev.seq, ev.raw_bytes, allow_zlib);
            }
            return *slot;
        };
        const auto local_subs = ipc_.subscribersForPane(ev.pane_id);
        for (const uint64_t cid : local_subs) {
            (void)ipc_.sendFrame(cid, get_delta(ipc_.clientSupportsZlib(cid)));
        }
        if (sessions_.isPaneRemoteVisible(ev.pane_id)) {
            remote_mux_.fanOutPaneDelta(ev.pane_id, get_delta);
        }
    }
    const auto poll_res = sessions_.pollMetaAndWorkspaceChanges();
    for (const auto &m : poll_res.meta_updates) {
        ipc_.broadcastFrame(m);
    }
    if (poll_res.workspace_state_changed) {
        ipc_.broadcastFrame(sessions_.buildWorkspaceState());
    }
    if (poll_res.remote_workspace_state_changed) {
        remote_mux_.broadcastFrame(sessions_.buildRemoteWorkspaceState());
    }
    for (const auto &notif : poll_res.notifications) {
        if (!sessions_.isPaneRemoteVisible(notif.pane_id)) continue;
        remote_mux_.broadcastFrame(notif);
    }
}

void DaemonServer::runOnce(int poll_timeout_ms) {
#ifndef _WIN32
    std::vector<struct pollfd> pfds;
    auto ipc_entries = ipc_.pollEntries();
    auto pty_entries = sessions_.activePtyPollEntries();
    auto remote_entries = remote_mux_.pollEntries();

    pfds.reserve(ipc_entries.size() + pty_entries.size() + remote_entries.size());
    for (const auto &e : ipc_entries) {
        short ev = POLLIN;
        if (e.want_write) ev = static_cast<short>(ev | POLLOUT);
        pfds.push_back({e.fd, ev, 0});
    }
    for (const auto &e : pty_entries) {
        short ev = POLLIN;
        if (e.want_write) ev = static_cast<short>(ev | POLLOUT);
        pfds.push_back({e.fd, ev, 0});
    }
    for (const auto &e : remote_entries) {
        short ev = 0;
        if (e.want_read) ev = static_cast<short>(ev | POLLIN);
        if (e.want_write) ev = static_cast<short>(ev | POLLOUT);
        if (ev != 0) pfds.push_back({e.fd, ev, 0});
    }

    if (!pfds.empty()) {
        int rc = 0;
        do {
            rc = ::poll(pfds.data(), static_cast<nfds_t>(pfds.size()), poll_timeout_ms);
        } while (rc < 0 && errno == EINTR);
        if (rc > 0) {
            std::unordered_map<int, short> rev;
            rev.reserve(pfds.size());
            for (const auto &p : pfds) {
                if (p.revents != 0) rev[p.fd] = p.revents;
            }
            ipc_.serviceReadyFds(rev);
        }
    }
#else
    const bool has_net = !remote_mux_.pollEntries().empty();
    const int wait_ms = has_net ? std::min(poll_timeout_ms, 10) : poll_timeout_ms;
    ipc_.serviceWindows(wait_ms);
#endif
    sessions_.flushAllPtyWrites();
    fanOutPtyOutputs();
    file_transfers_.pruneExpired(nowUtcSeconds());
    remote_mux_.tick();
}

void DaemonServer::run(std::atomic<bool> &stop_flag) {
    while (!stop_flag.load(std::memory_order_relaxed)) {
        runOnce(50);
    }
    stop();
}

} // namespace ghostty_union::daemon
