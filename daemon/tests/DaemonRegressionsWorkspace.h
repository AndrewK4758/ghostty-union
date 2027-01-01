#pragma once

#include "DaemonTestUtil.h"

#include <memory>
#include <string>
#include <vector>

#include "ghostty_union_daemon/DaemonServer.h"
#include "ghostty_union_daemon/PairedDevicesStore.h"
#include "ghostty_union_daemon/RelayBridge.h"
#include "ghostty_union_proto/NoiseSession.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::daemon::test {

class ToggleFailSendWsConnection final : public IWsConnection {
public:
    ToggleFailSendWsConnection(std::shared_ptr<MockWsState> st, std::shared_ptr<bool> fail_send)
        : inner_(std::move(st)), fail_send_(std::move(fail_send)) {}
    proto::Result<void> connect(WsConnectParams p) override { return inner_.connect(std::move(p)); }
    bool sendBinary(std::span<const uint8_t> p) override {
        return (!fail_send_ || !*fail_send_) && inner_.sendBinary(p);
    }
    bool sendPing(std::span<const uint8_t> p) override {
        return (!fail_send_ || !*fail_send_) && inner_.sendPing(p);
    }
    void close(uint16_t c, std::string_view r) override { inner_.close(c, r); }
    void step() override { inner_.step(); }
    std::vector<WsEvent> drainEvents() override { return inner_.drainEvents(); }
    WsConnState state() const noexcept override { return inner_.state(); }
    int pollFd() const noexcept override { return inner_.pollFd(); }
    bool wantRead() const noexcept override { return inner_.wantRead(); }
    bool wantWrite() const noexcept override { return inner_.wantWrite(); }
private:
    MockWsConnection inner_;
    std::shared_ptr<bool> fail_send_;
};

inline PairedDeviceRecord makePairedRecord(std::string id, std::string name,
                                           const proto::Key32 &pub, const proto::Key32 &sec) {
    PairedDeviceRecord r;
    r.device_id = std::move(id);
    r.device_name = std::move(name);
    r.static_pubkey = pub;
    r.room_derivation_secret = sec;
    r.relay_url = "wss://relay.example.com/v1/relay";
    return r;
}

inline void injectEncrypted(MockWsState &ws, proto::NoisePeerSession &peer,
                            const proto::FrameVariant &frame) {
    auto enc = proto::encodeFrame(frame);
    DAEMON_CHECK(enc.ok());
    if (!enc) return;
    auto out = peer.encryptTransport(enc.value());
    DAEMON_CHECK(out.ok());
    if (out) ws.injectBinary(std::move(out.value()));
}

inline std::vector<proto::FrameVariant> decryptOutboundFrames(
    MockWsState &ws, proto::NoisePeerSession &peer) {
    std::vector<proto::FrameVariant> out;
    while (!ws.outbound.empty()) {
        auto raw = std::move(ws.outbound.front());
        ws.outbound.pop_front();
        auto hr = peer.handleOuterMessage(raw);
        DAEMON_CHECK(hr.ok());
        if (hr.ok() && hr.value().inner_frame_bytes.has_value()) {
            auto dec = proto::decodeFrame(*hr.value().inner_frame_bytes);
            DAEMON_CHECK(dec.ok());
            if (dec.ok()) out.push_back(std::move(dec.value()));
        }
    }
    return out;
}

inline void completeIkHandshake(DaemonServer &server, MockWsState &ws,
                                proto::NoisePeerSession &mob, const proto::Key32 &host_pub) {
    ws.injectBinary(mob.startIK(host_pub).value());
    server.runOnce(0);
    DAEMON_CHECK(!ws.outbound.empty());
    if (ws.outbound.empty()) return;
    auto m2 = std::move(ws.outbound.front());
    ws.outbound.pop_front();
    DAEMON_CHECK(mob.handleOuterMessage(m2).ok());
}

inline std::vector<proto::FrameVariant> runIkPing(DaemonServer &server, MockWsState &ws,
                                                  const proto::X25519Keypair &mob_kp,
                                                  const proto::Key32 &host_pub, uint64_t nonce) {
    proto::NoisePeerSession mob(proto::NoiseRole::Initiator, mob_kp, {host_pub});
    completeIkHandshake(server, ws, mob, host_pub);
    injectEncrypted(ws, mob, proto::PingFrame{nonce});
    server.runOnce(0);
    return decryptOutboundFrames(ws, mob);
}

struct WorkspaceDaemonFixture {
    TempDir td;
    std::string admit_hex;
    proto::X25519Keypair mob_kp{}, host_kp{};
    proto::Key32 room_sec{};
    MockPtyHost *raw_pty{nullptr};
    std::vector<std::shared_ptr<MockWsState>> sockets;
    std::vector<std::string> logs;
    std::shared_ptr<bool> fail_send{std::make_shared<bool>(false)};
    int64_t clock_s{3200};
    std::unique_ptr<DaemonServer> server;

    WorkspaceDaemonFixture(std::string_view prefix, char admit_ch, const std::string &dev_id = {})
        : td(prefix), admit_hex(64, admit_ch) {
        mob_kp = proto::generateX25519Keypair().value();
        randombytes_buf(room_sec.data(), room_sec.size());
        DAEMON_CHECK(writeFileWithMode(
            td.path() + "/relay.env",
            "GHOSTTY_UNION_RELAY_URL=wss://relay.example.com/v1/relay\n"
            "GHOSTTY_UNION_RELAY_ADMISSION_KEY=" + admit_hex + "\n", 0600));
        if (!dev_id.empty()) {
            auto rec = makePairedRecord(dev_id, "Phone", mob_kp.public_key, room_sec);
            DAEMON_CHECK(writeFileWithMode(
                td.path() + "/paired.json", makePairedDevicesJson({rec}, 1), 0600));
        }
        DaemonServerOptions opts;
        opts.paths = {td.path() + "/daemon.sock", td.path() + "/paired.json",
                      td.path() + "/relay.env", td.path() + "/host.key"};
        opts.pty_factory = [this]() {
            auto m = std::make_unique<MockPtyHost>();
            raw_pty = m.get();
            return m;
        };
        opts.ws_factory = [this]() {
            auto st = std::make_shared<MockWsState>();
            sockets.push_back(st);
            return std::make_unique<ToggleFailSendWsConnection>(st, fail_send);
        };
        opts.clock_fn = [this]() { return clock_s; };
        opts.log_sink = [this](std::string_view line) { logs.emplace_back(line); };
        server = std::make_unique<DaemonServer>(std::move(opts));
        DAEMON_CHECK(server->start().ok());
        host_kp = loadOrCreateHostIdentityKey(td.path() + "/host.key").value();
    }
    ~WorkspaceDaemonFixture() { if (server) server->stop(); }
};

inline void testNoiseXxPairingPushesWorkspaceState() {
    WorkspaceDaemonFixture fx("gu-xx-ws", 'd');
    DAEMON_CHECK(fx.server->sessionStore().spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    DAEMON_CHECK(fx.server->sessionStore().spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid2), "/bin/sh", {}, {}, "/tmp", {}, 90, 30}).ok());
    DAEMON_CHECK(fx.server->relayBridge()->startPairing(proto::LocalPairControlFrame{
        proto::PairControlOp::StartPair, "dev-xx", "Phone XX", "", "", ""}).ok());
    auto ws = fx.sockets[0];

    proto::NoisePeerSession mob(proto::NoiseRole::Initiator, fx.mob_kp);
    ws->injectBinary(mob.startXX(fx.host_kp.public_key).value());
    fx.server->runOnce(0);
    auto step2 = mob.handleOuterMessage(ws->outbound.front());
    ws->outbound.pop_front();
    DAEMON_CHECK(step2.ok() && step2.value().outbound_outer_frame.has_value());
    if (step2.ok() && step2.value().outbound_outer_frame) ws->injectBinary(*step2.value().outbound_outer_frame);
    fx.server->runOnce(0);

    // Immediately after Noise_XX Msg 3 promotion, mobile receives WORKSPACE_STATE (0x01).
    auto frames = decryptOutboundFrames(*ws, mob);
    DAEMON_CHECK_EQ(frames.size(), 1u);
    if (!frames.empty()) {
        const auto *w = std::get_if<proto::WorkspaceStateFrame>(&frames[0]);
        DAEMON_CHECK(w != nullptr && w->panes.size() == 2u);
        if (w && w->panes.size() == 2u) {
            DAEMON_CHECK(w->panes[0].pane_id == kTestPaneUuid1 && w->panes[1].pane_id == kTestPaneUuid2);
            DAEMON_CHECK(w->panes[0].alive && w->panes[1].alive &&
                         w->panes[0].lease_holder == proto::LeaseHolder::Desktop);
        }
    }
    // Subsequent confirming PING after Noise_XX returns only PONG (no duplicate push).
    injectEncrypted(*ws, mob, proto::PingFrame{100});
    fx.server->runOnce(0);
    auto pf = decryptOutboundFrames(*ws, mob);
    DAEMON_CHECK(pf.size() == 1u && std::holds_alternative<proto::PongFrame>(pf[0]) &&
                 std::get<proto::PongFrame>(pf[0]).nonce == 100u);
    for (const auto &l : fx.logs) DAEMON_CHECK(l.find("handoff.workspace_state.push_failed") == std::string::npos);
}

inline void testNoiseIkColdConnectOrderAndFullHandoffFlow() {
    WorkspaceDaemonFixture fx("gu-ik-ws", 'e', "dev-ik-flow");
    DAEMON_CHECK(fx.server->sessionStore().spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    DAEMON_CHECK(fx.raw_pty != nullptr && fx.server->relayBridge()->startHandoff().ok());
    auto ws = fx.sockets[0];

    proto::NoisePeerSession mob(proto::NoiseRole::Initiator, fx.mob_kp, {fx.host_kp.public_key});
    const auto msg1 = mob.startIK(fx.host_kp.public_key).value();
    // Unconfirmed Noise_IK Msg 1 replays emit only Msg 2 envelopes (zero WORKSPACE_STATE).
    for (int i = 0; i < 3; ++i) { ws->injectBinary(msg1); fx.server->runOnce(0); }
    DAEMON_CHECK_EQ(ws->outbound.size(), 3u);
    for (const auto &raw : ws->outbound) {
        DAEMON_CHECK(!raw.empty() && raw[0] == static_cast<uint8_t>(proto::OuterMessageType::NoiseIK));
    }
    auto msg2 = ws->outbound.back();
    ws->outbound.clear();
    DAEMON_CHECK(mob.handleOuterMessage(msg2).ok());

    // Confirming PING yields WORKSPACE_STATE (0x01) strictly BEFORE PONG (0x0D).
    injectEncrypted(*ws, mob, proto::PingFrame{42});
    fx.server->runOnce(0);
    auto init = decryptOutboundFrames(*ws, mob);
    DAEMON_CHECK_EQ(init.size(), 2u);
    std::string pane_id;
    uint64_t lease_epoch = 0;
    if (init.size() == 2u) {
        const auto *w = std::get_if<proto::WorkspaceStateFrame>(&init[0]);
        const auto *p = std::get_if<proto::PongFrame>(&init[1]);
        DAEMON_CHECK(w != nullptr && w->panes.size() == 1u && p != nullptr && p->nonce == 42u);
        if (w && !w->panes.empty()) {
            pane_id = w->panes[0].pane_id;
            lease_epoch = w->panes[0].lease_epoch;
            DAEMON_CHECK(w->panes[0].lease_holder == proto::LeaseHolder::Desktop && w->panes[0].alive);
        }
    }
    DAEMON_CHECK_EQ(pane_id, std::string(kTestPaneUuid1));

    // Full flow discovering pane_id solely from WORKSPACE_STATE: ATTACH + LEASE(force) + INPUT -> PTY.
    injectEncrypted(*ws, mob, proto::PaneAttachFrame{
        pane_id, 0, GHOSTTY_VT_VERSION, proto::kCodecBitRaw, std::string(kTestClientInst1), false, 0});
    injectEncrypted(*ws, mob, proto::LeaseAcquireFrame{pane_id, lease_epoch, 60, 24, true});
    const std::string cmd = "echo hello\r";
    injectEncrypted(*ws, mob, proto::PaneInputFrame{
        pane_id, std::string(kTestClientInst1), 1, {cmd.begin(), cmd.end()}});
    fx.server->runOnce(0);

    auto *pane_ptr = fx.server->sessionStore().findPane(pane_id);
    DAEMON_CHECK(pane_ptr != nullptr && pane_ptr->leaseHolder() == proto::LeaseHolder::Mobile);
    DAEMON_CHECK_EQ(std::string(fx.raw_pty->written_bytes.begin(), fx.raw_pty->written_bytes.end()), cmd);

    fx.raw_pty->pushOutput("hello\r\n");
    fx.server->runOnce(0);
    bool saw_lease = false, saw_ack = false, saw_delta = false;
    for (const auto &f : decryptOutboundFrames(*ws, mob)) {
        if (const auto *ls = std::get_if<proto::LeaseStateFrame>(&f)) saw_lease |= (ls->holder == proto::LeaseHolder::Mobile);
        else if (const auto *ack = std::get_if<proto::InputAckFrame>(&f)) saw_ack |= (ack->last_applied_input_seq == 1u);
        else if (const auto *d = std::get_if<proto::PaneDeltaFrame>(&f)) {
            saw_delta |= (std::string(d->data.begin(), d->data.end()).find("hello\r\n") != std::string::npos);
        }
    }
    DAEMON_CHECK(saw_lease && saw_ack && saw_delta);

    // Zero-pane workspace still pushes empty WORKSPACE_STATE (panes=[]) before PONG.
    if (!pane_id.empty()) {
        DAEMON_CHECK(fx.server->sessionStore().terminatePane(
            proto::LocalTerminatePaneFrame{pane_id, 15}).direct_replies.empty());
    }
    ws->outbound.clear();
    auto ef = runIkPing(*fx.server, *ws, fx.mob_kp, fx.host_kp.public_key, 55);
    DAEMON_CHECK(ef.size() == 2u && std::holds_alternative<proto::WorkspaceStateFrame>(ef[0]) &&
                 std::get<proto::WorkspaceStateFrame>(ef[0]).panes.empty() &&
                 std::holds_alternative<proto::PongFrame>(ef[1]) &&
                 std::get<proto::PongFrame>(ef[1]).nonce == 55u);
    for (const auto &l : fx.logs) DAEMON_CHECK(l.find("handoff.workspace_state.push_failed") == std::string::npos);
}

inline void testOverlapRolloverSkipsWorkspaceStateAndFailureSeam() {
    WorkspaceDaemonFixture fx("gu-ov-ws", 'f', "dev-ov-ws");
    DAEMON_CHECK(fx.server->sessionStore().spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    DAEMON_CHECK(fx.server->relayBridge()->startHandoff().ok());
    auto ws0 = fx.sockets[0];
    DAEMON_CHECK_EQ(runIkPing(*fx.server, *ws0, fx.mob_kp, fx.host_kp.public_key, 1).size(), 2u);

    // Overlap rollover (on_overlap == true) must NOT send redundant WORKSPACE_STATE.
    fx.clock_s = 3250;
    fx.server->runOnce(0);
    DAEMON_CHECK_EQ(fx.sockets.size(), 2u);
    auto ws1 = fx.sockets[1];
    auto ov = runIkPing(*fx.server, *ws1, fx.mob_kp, fx.host_kp.public_key, 2);
    DAEMON_CHECK(ws0->closed_by_local && fx.server->relayBridge()->currentEpochForDevice("dev-ov-ws") == 1u);
    DAEMON_CHECK(ov.size() == 1u && std::holds_alternative<proto::PongFrame>(ov[0]) &&
                 std::get<proto::PongFrame>(ov[0]).nonce == 2u);

    // Post-rollover cold Noise_IK reconnect on promoted primary resumes WORKSPACE_STATE push.
    auto rec = runIkPing(*fx.server, *ws1, fx.mob_kp, fx.host_kp.public_key, 3);
    DAEMON_CHECK(rec.size() == 2u && std::holds_alternative<proto::WorkspaceStateFrame>(rec[0]) &&
                 std::holds_alternative<proto::PongFrame>(rec[1]) &&
                 std::get<proto::PongFrame>(rec[1]).nonce == 3u);

    // Injected sendBinary failure during peer-ready push emits DELTA_AUDIT_GAP without secrets.
    proto::NoisePeerSession mob3(proto::NoiseRole::Initiator, fx.mob_kp, {fx.host_kp.public_key});
    completeIkHandshake(*fx.server, *ws1, mob3, fx.host_kp.public_key);
    *fx.fail_send = true;
    injectEncrypted(*ws1, mob3, proto::PingFrame{8});
    fx.server->runOnce(0);
    bool saw_seam = false;
    for (const auto &l : fx.logs) {
        DAEMON_CHECK(l.find(fx.admit_hex) == std::string::npos);
        saw_seam |= (l.find("DELTA_AUDIT_GAP") != std::string::npos &&
                     l.find("handoff.workspace_state.push_failed") != std::string::npos);
    }
    DAEMON_CHECK(saw_seam);
}

inline void testPeerReadyCapReentrancyAndXxTrailingOrder() {
    const auto host_kp = proto::generateX25519Keypair().value();
    std::vector<std::shared_ptr<MockWsState>> sockets;
    RelayBridgeConfig cfg{host_kp, "wss://relay.example.com/v1/relay",
                          proto::SecureBytes(proto::kAdmitKeyBytes), kDefaultIdleTimeoutMinutes, false};
    randombytes_buf(cfg.admission_key.data(), cfg.admission_key.size());
    RelayBridge bridge(
        std::move(cfg), nullptr,
        [&]() {
            auto st = std::make_shared<MockWsState>();
            sockets.push_back(st);
            return std::make_unique<MockWsConnection>(st);
        },
        []() -> int64_t { return 1000; });

    // 1. Pairing at kMaxConcurrentPairedRooms cap (can_promote == false) must NOT fire peer_ready_cb_.
    PairedDevicesSnapshot full_snap;
    std::vector<proto::X25519Keypair> dev_kps;
    for (size_t i = 0; i < kMaxConcurrentPairedRooms; ++i) {
        auto kp = proto::generateX25519Keypair().value();
        proto::Key32 sec{};
        randombytes_buf(sec.data(), sec.size());
        full_snap.devices.push_back(makePairedRecord("slot-" + std::to_string(i), "Dev", kp.public_key, sec));
        dev_kps.push_back(std::move(kp));
    }
    bridge.reloadPairedDevices(std::move(full_snap));
    DAEMON_CHECK(bridge.startHandoff().ok());
    size_t ready_calls = 0;
    bridge.setPeerReadyCallback([&](const std::string &) { ++ready_calls; });
    DAEMON_CHECK(bridge.startPairing(proto::LocalPairControlFrame{
        proto::PairControlOp::StartPair, "dev-cap", "Cap", "", "", ""}).ok());
    auto cap_ws = sockets.back();
    proto::NoisePeerSession cap_mob(proto::NoiseRole::Initiator, proto::generateX25519Keypair().value());
    cap_ws->injectBinary(cap_mob.startXX(host_kp.public_key).value());
    bridge.tick();
    auto cap_s2 = cap_mob.handleOuterMessage(cap_ws->outbound.front());
    cap_ws->outbound.pop_front();
    DAEMON_CHECK(cap_s2.ok() && cap_s2.value().outbound_outer_frame.has_value());
    if (cap_s2.ok() && cap_s2.value().outbound_outer_frame) cap_ws->injectBinary(*cap_s2.value().outbound_outer_frame);
    bridge.tick();
    DAEMON_CHECK(cap_ws->closed_by_local && ready_calls == 0u);

    // 2. Re-entrant PeerReadyCallback calling stopHandoff(id) during Noise_IK must not UAF or send PONG.
    bridge.stopHandoff();
    const size_t ws0_idx = sockets.size();
    DAEMON_CHECK(bridge.startHandoff("slot-0").ok());
    auto re_ws = sockets[ws0_idx];
    size_t re_calls = 0;
    bridge.setPeerReadyCallback([&](const std::string &id) { ++re_calls; bridge.stopHandoff(id); });
    proto::NoisePeerSession re_mob(proto::NoiseRole::Initiator, dev_kps[0], {host_kp.public_key});
    re_ws->injectBinary(re_mob.startIK(host_kp.public_key).value());
    bridge.tick();
    DAEMON_CHECK(re_mob.handleOuterMessage(re_ws->outbound.front()).ok());
    re_ws->outbound.pop_front();
    injectEncrypted(*re_ws, re_mob, proto::PingFrame{7});
    bridge.tick();
    DAEMON_CHECK(re_calls == 1u && bridge.activeRoomSlotCount() == 0u && re_ws->outbound.empty());

    // 3. Noise_XX Msg 3 with trailing non-mutating PING pushes WORKSPACE_STATE BEFORE PONG.
    bridge.setPeerReadyCallback([&](const std::string &id) {
        (void)bridge.sendFrameToDevice(id, proto::WorkspaceStateFrame{});
    });
    DAEMON_CHECK(bridge.startPairing(proto::LocalPairControlFrame{
        proto::PairControlOp::StartPair, "dev-xx-order", "Order", "", "", ""}).ok());
    auto ord_ws = sockets.back();
    proto::NoiseHandshake raw_xx(proto::NoisePattern::XX, proto::NoiseRole::Initiator);
    DAEMON_CHECK(raw_xx.initialize(proto::generateX25519Keypair().value()).ok());
    ord_ws->injectBinary(proto::encodeOuterEnvelope(
        proto::OuterMessageType::NoiseXX, raw_xx.writeMessage({}).value()).value());
    bridge.tick();
    auto m2 = std::move(ord_ws->outbound.front());
    ord_ws->outbound.pop_front();
    DAEMON_CHECK(raw_xx.readMessage(std::span<const uint8_t>(m2.data() + 1, m2.size() - 1)).ok());
    auto m3 = proto::encodeOuterEnvelope(
        proto::OuterMessageType::NoiseXX,
        raw_xx.writeMessage(proto::encodeFrame(proto::PingFrame{99}).value()).value()).value();
    auto split_pair = raw_xx.split().value();
    ord_ws->injectBinary(m3);
    bridge.tick();
    DAEMON_CHECK_EQ(ord_ws->outbound.size(), 2u);
    if (ord_ws->outbound.size() == 2u) {
        auto f0_pt = split_pair.recv.decryptWithAd({}, std::span<const uint8_t>(
            ord_ws->outbound[0].data() + 1, ord_ws->outbound[0].size() - 1));
        auto f1_pt = split_pair.recv.decryptWithAd({}, std::span<const uint8_t>(
            ord_ws->outbound[1].data() + 1, ord_ws->outbound[1].size() - 1));
        DAEMON_CHECK(f0_pt.ok() && f1_pt.ok());
        if (f0_pt.ok() && f1_pt.ok()) {
            auto f0 = proto::decodeFrame(f0_pt.value());
            auto f1 = proto::decodeFrame(f1_pt.value());
            DAEMON_CHECK(f0.ok() && std::holds_alternative<proto::WorkspaceStateFrame>(f0.value()));
            DAEMON_CHECK(f1.ok() && std::holds_alternative<proto::PongFrame>(f1.value()) &&
                         std::get<proto::PongFrame>(f1.value()).nonce == 99u);
        }
    }
}

inline void testInitialWorkspaceStatePushRegressions() {
    testNoiseXxPairingPushesWorkspaceState();
    testNoiseIkColdConnectOrderAndFullHandoffFlow();
    testOverlapRolloverSkipsWorkspaceStateAndFailureSeam();
    testPeerReadyCapReentrancyAndXxTrailingOrder();
}

} // namespace ghostty_union::daemon::test
