#include "DaemonChaosLive.h"
#include "DaemonTestUtil.h"

#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "ghostty_union_daemon/DaemonServer.h"
#include "ghostty_union_daemon/RelayBridge.h"
#include "ghostty_union_proto/NoiseSession.h"
#include "ghostty_union_proto/PairingUri.h"
#include "ghostty_union_proto/SnapshotCodec.h"
#include "ghostty_union_proto/ZlibCodec.h"

namespace {

using namespace ghostty_union;
using namespace ghostty_union::daemon;
using namespace ghostty_union::daemon::test;

void testDetachDeltaReplayOverflowSnapshotAndFormatterFallback() {
    std::vector<std::string> logs;
    DaemonLogger logger([&](std::string_view l) { logs.emplace_back(l); });
    MockPtyHost *raw_pty = nullptr;
    // Use real 4 MiB ring buffer to prove true >4 MiB overflow snapshot transition.
    DaemonSessionStore store(&logger, [&]() -> std::unique_ptr<IPtyHost> {
        auto m = std::make_unique<MockPtyHost>();
        raw_pty = m.get();
        return m;
    });

    DAEMON_CHECK(store.spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    raw_pty->pushOutput("ALPHA_LINE\r\n");
    (void)store.pollAllPtys();
    const uint64_t seq1 = store.findPane(kTestPaneUuid1)->latestSeq();
    DAEMON_CHECK(seq1 >= 1);

    // Detach, emit short delta, reattach -> delta_replay.
    (void)store.detachLocalPane(kTestPaneUuid1);
    raw_pty->pushOutput("BETA_LINE\r\n");
    (void)store.pollAllPtys();
    auto r_delta = store.handlePaneAttach(
        proto::PaneAttachFrame{std::string(kTestPaneUuid1), seq1, GHOSTTY_VT_VERSION,
                               proto::kCodecBitRaw | proto::kCodecBitZlib,
                               std::string(kTestClientInst1), false, 0},
        kReservedDesktopDeviceId);
    bool got_beta = false;
    for (const auto &f : r_delta.direct_replies) {
        if (const auto *d = std::get_if<proto::PaneDeltaFrame>(&f)) {
            auto plain = proto::decompressSingleFrame(d->data, static_cast<uint8_t>(d->codec));
            DAEMON_CHECK(plain.ok());
            const std::string s(plain.value().begin(), plain.value().end());
            if (s.find("BETA_LINE") != std::string::npos) got_beta = true;
        }
    }
    DAEMON_CHECK(got_beta);

    // Overflow 4 MiB ring (>4.2 MiB) -> compressed ghostty_snapshot restore.
    const std::string chunk(65536, 'X');
    for (int i = 0; i < 68; ++i) {
        raw_pty->pushOutput(chunk);
        (void)store.pollAllPtys();
    }
    raw_pty->pushOutput("\r\nFINAL_SURVIVOR_MARKER\r\n");
    (void)store.pollAllPtys();

    auto r_snap = store.handlePaneAttach(
        proto::PaneAttachFrame{std::string(kTestPaneUuid1), seq1, GHOSTTY_VT_VERSION,
                               proto::kCodecBitRaw | proto::kCodecBitZlib,
                               std::string(kTestClientInst2), false, 0},
        "pixel-9");
    proto::StreamingSnapshotInflater inflater;
    bool saw_begin = false, saw_end = false;
    proto::Sha256Digest expected_sha{};
    uint64_t expected_sz = 0;
    for (const auto &f : r_snap.direct_replies) {
        if (const auto *b = std::get_if<proto::PaneSnapshotBeginFrame>(&f)) {
            saw_begin = true;
            DAEMON_CHECK(b->format == proto::SnapshotFormat::GhosttySnapshot);
            DAEMON_CHECK(b->codec == proto::CompressionCodec::Zlib);
            DAEMON_CHECK(inflater.begin(static_cast<uint8_t>(b->codec)).ok());
        } else if (const auto *c = std::get_if<proto::PaneSnapshotChunkFrame>(&f)) {
            DAEMON_CHECK(inflater.feedChunk(c->data).ok());
        } else if (const auto *e = std::get_if<proto::PaneSnapshotEndFrame>(&f)) {
            saw_end = true;
            expected_sha = e->uncompressed_sha256;
            expected_sz = e->uncompressed_size;
        }
    }
    DAEMON_CHECK(saw_begin && saw_end);
    auto inflated = inflater.finish(expected_sha, expected_sz);
    DAEMON_CHECK(inflated.ok());
    auto decoded = proto::decodeTerminalSnapshot(inflated.value());
    DAEMON_CHECK(decoded.ok());
    auto vt_check = proto::encodeTerminalFormatterVt(decoded.value().terminal.get());
    DAEMON_CHECK(vt_check.ok());
    const std::string restored(vt_check.value().begin(), vt_check.value().end());
    DAEMON_CHECK(restored.find("FINAL_SURVIVOR_MARKER") != std::string::npos);

    // Version skew triggers formatter.h fallback (TRIM=false, EXTRAS_ALL).
    auto r_fmt = store.handlePaneAttach(
        proto::PaneAttachFrame{std::string(kTestPaneUuid1), 0, "0.9.0",
                               proto::kCodecBitRaw | proto::kCodecBitZlib,
                               std::string(kTestClientInst2), false, 0},
        "pixel-9");
    bool saw_fmt = false;
    for (const auto &f : r_fmt.direct_replies) {
        if (const auto *b = std::get_if<proto::PaneSnapshotBeginFrame>(&f)) {
            saw_fmt = (b->format == proto::SnapshotFormat::FormatterVt);
        }
    }
    DAEMON_CHECK(saw_fmt);
}

void testLeaseDedupMidStreamKillAndRevocation() {
    std::vector<std::string> logs;
    DaemonLogger logger([&](std::string_view l) { logs.emplace_back(l); });
    MockPtyHost *raw_pty = nullptr;
    DaemonSessionStore store(&logger, [&]() -> std::unique_ptr<IPtyHost> {
        auto m = std::make_unique<MockPtyHost>();
        raw_pty = m.get();
        return m;
    });

    DAEMON_CHECK(store.spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());

    // Stale expected_epoch CAS fails with InvalidState + current LEASE_STATE.
    auto bad_cas = store.handleLeaseAcquire(
        proto::LeaseAcquireFrame{std::string(kTestPaneUuid1), 99, 52, 30, false},
        proto::LeaseHolder::Mobile, "dev-a");
    DAEMON_CHECK(bad_cas.direct_replies.size() == 2 &&
                 std::get<proto::ErrorFrame>(bad_cas.direct_replies[0]).code ==
                     proto::ErrorCode::InvalidState);
    DAEMON_CHECK(raw_pty->resize_history.empty());

    // Mobile dev-a acquires lease at 52x30 -> TIOCSWINSZ fires once.
    auto ok_acq = store.handleLeaseAcquire(
        proto::LeaseAcquireFrame{std::string(kTestPaneUuid1), 1, 52, 30, false},
        proto::LeaseHolder::Mobile, "dev-a");
    DAEMON_CHECK(ok_acq.direct_replies.empty());
    DAEMON_CHECK_EQ(raw_pty->resize_history.size(), 1u);
    DAEMON_CHECK_EQ(raw_pty->resize_history[0].first, 52);
    DAEMON_CHECK_EQ(raw_pty->resize_history[0].second, 30);

    // Non-holder (Desktop and dev-b) PANE_INPUT rejected with 0 PTY bytes written.
    auto rej_d = store.handlePaneInput(
        proto::PaneInputFrame{std::string(kTestPaneUuid1), std::string(kTestClientInst1), 1, {'x'}},
        proto::LeaseHolder::Desktop, kReservedDesktopDeviceId);
    DAEMON_CHECK_EQ(std::get<proto::ErrorFrame>(rej_d.direct_replies[0]).code,
                    proto::ErrorCode::AuthRejected);
    auto rej_b = store.handlePaneInput(
        proto::PaneInputFrame{std::string(kTestPaneUuid1), std::string(kTestClientInst2), 1, {'y'}},
        proto::LeaseHolder::Mobile, "dev-b");
    DAEMON_CHECK_EQ(std::get<proto::ErrorFrame>(rej_b.direct_replies[0]).code,
                    proto::ErrorCode::AuthRejected);
    DAEMON_CHECK(raw_pty->written_bytes.empty());

    // dev-a sends seq=1, then simulates mid-stream kill and replays seq=1 + sends seq=2.
    auto a1 = store.handlePaneInput(
        proto::PaneInputFrame{std::string(kTestPaneUuid1), std::string(kTestClientInst1), 1, {'h', 'i'}},
        proto::LeaseHolder::Mobile, "dev-a");
    DAEMON_CHECK_EQ(std::get<proto::InputAckFrame>(a1.direct_replies[0]).last_applied_input_seq, 1u);
    auto a1_dup = store.handlePaneInput(
        proto::PaneInputFrame{std::string(kTestPaneUuid1), std::string(kTestClientInst1), 1, {'h', 'i'}},
        proto::LeaseHolder::Mobile, "dev-a");
    DAEMON_CHECK_EQ(std::get<proto::InputAckFrame>(a1_dup.direct_replies[0]).last_applied_input_seq, 1u);
    auto a2 = store.handlePaneInput(
        proto::PaneInputFrame{std::string(kTestPaneUuid1), std::string(kTestClientInst1), 2, {'!'}},
        proto::LeaseHolder::Mobile, "dev-a");
    DAEMON_CHECK_EQ(std::get<proto::InputAckFrame>(a2.direct_replies[0]).last_applied_input_seq, 2u);
    DAEMON_CHECK_EQ(std::string(raw_pty->written_bytes.begin(), raw_pty->written_bytes.end()), "hi!");

    // Revoking dev-a releases dev-a's lease cleanly.
    auto rev_updates = store.revokeDevice("dev-a");
    DAEMON_CHECK(!rev_updates.empty());
    DAEMON_CHECK(store.findPane(kTestPaneUuid1)->leaseHolder() == proto::LeaseHolder::None);
}

void testRelayBridgeOnDemandRolloverNoiseSecurityAndRevocation() {
    std::vector<std::string> logs;
    DaemonLogger logger([&](std::string_view l) { logs.emplace_back(l); });

    const auto host_kp = proto::generateX25519Keypair().value();
    const auto dev_a_kp = proto::generateX25519Keypair().value();
    const auto dev_b_kp = proto::generateX25519Keypair().value();

    proto::SecureBytes admit(32);
    randombytes_buf(admit.data(), admit.size());

    int64_t fake_now = 1700000000;
    std::vector<std::shared_ptr<MockWsState>> ws_created;
    RelayBridgeConfig cfg;
    cfg.host_keypair = host_kp;
    cfg.default_relay_url = "wss://relay.example.com/v1/relay";
    cfg.admission_key = admit;
    cfg.idle_timeout_minutes = 30;

    RelayBridge bridge(
        std::move(cfg), &logger,
        [&]() -> std::unique_ptr<IWsConnection> {
            auto st = std::make_shared<MockWsState>();
            ws_created.push_back(st);
            return std::make_unique<MockWsConnection>(std::move(st));
        },
        [&]() { return fake_now; });

    // Zero sockets open while idle.
    DAEMON_CHECK_EQ(bridge.openConnectionCount(), 0u);

    // Bidirectional StartPair -> Noise_XX -> CommitPairedDevice -> ReloadDevices.
    std::vector<proto::LocalPairControlFrame> commits;
    bridge.setCommitPairedCallback([&](const proto::LocalPairControlFrame &c) { commits.push_back(c); });

    auto pair_reply = bridge.startPairing(proto::LocalPairControlFrame{
        proto::PairControlOp::StartPair, "dev-a", "Pixel A", "", "", ""});
    DAEMON_CHECK(pair_reply.ok());
    DAEMON_CHECK_EQ(pair_reply.value().static_pubkey_b64url,
                    proto::base64UrlEncodeNoPad(host_kp.public_key).value());
    DAEMON_CHECK_EQ(bridge.openConnectionCount(), 1u);

    auto pair_ws = ws_created.back();
    proto::NoisePeerSession mob_xx(proto::NoiseRole::Initiator, dev_a_kp);
    auto xx1 = mob_xx.startXX(host_kp.public_key);
    DAEMON_CHECK(xx1.ok());
    pair_ws->injectBinary(xx1.value());
    bridge.tick();
    DAEMON_CHECK(!pair_ws->outbound.empty());
    auto xx2_res = mob_xx.handleOuterMessage(pair_ws->outbound.front());
    pair_ws->outbound.pop_front();
    DAEMON_CHECK(xx2_res.ok() && xx2_res.value().outbound_outer_frame.has_value());
    pair_ws->injectBinary(*xx2_res.value().outbound_outer_frame);
    bridge.tick();
    DAEMON_CHECK_EQ(commits.size(), 1u);
    DAEMON_CHECK_EQ(commits[0].static_pubkey_b64url,
                    proto::base64UrlEncodeNoPad(dev_a_kp.public_key).value());

    // WAN LOCAL_SPAWN_PANE (0x80) rejected fail-closed on promoted transport.
    std::vector<proto::FrameVariant> remote_rx;
    bridge.setRemoteFrameCallback([&](const std::string &, const proto::FrameVariant &f) {
        remote_rx.push_back(f);
    });
    auto bad_local = proto::encodeFrame(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).value();
    // Bypass initiator send guard by encrypting raw local frame directly over Noise_IK Msg 1 or transport check.
    proto::NoisePeerSession raw_sender(proto::NoiseRole::Initiator, dev_a_kp);
    auto ik_mut_res = proto::encodeFrame(proto::PaneInputFrame{
        std::string(kTestPaneUuid1), std::string(kTestClientInst1), 1, {'x'}});
    DAEMON_CHECK(ik_mut_res.ok());
    DAEMON_CHECK_EQ(raw_sender.startIK(host_kp.public_key, ik_mut_res.value()).code(),
                    proto::ErrorCode::HandshakeRequired);
    // Construct raw 1,048,620 B NOISE_TRANSPORT frame (in 1,048,599..1,048,640 B range) -> ERROR 0x0E + BOUNDARY_FAULT.
    std::vector<uint8_t> oversize_outer(1048620, 0xAB);
    oversize_outer[0] = static_cast<uint8_t>(proto::OuterMessageType::NoiseTransport);
    pair_ws->injectBinary(oversize_outer);
    bridge.tick();
    DAEMON_CHECK(!pair_ws->outbound.empty());
    auto ov_dec = mob_xx.handleOuterMessage(pair_ws->outbound.back());
    pair_ws->outbound.pop_front();
    DAEMON_CHECK(ov_dec.ok() && ov_dec.value().inner_frame_bytes.has_value());
    auto ov_frame = proto::decodeFrame(*ov_dec.value().inner_frame_bytes);
    DAEMON_CHECK(ov_frame.ok() &&
                 std::get<proto::ErrorFrame>(ov_frame.value()).code == proto::ErrorCode::FrameTooLarge);

    // Inject raw Noise_IK Msg 1 carrying LOCAL_SPAWN_PANE directly to host responder -> rejected!
    proto::NoiseHandshake raw_ik(proto::NoisePattern::IK, proto::NoiseRole::Initiator);
    DAEMON_CHECK(raw_ik.initialize(dev_a_kp, host_kp.public_key).ok());
    auto raw_ik_msg1 = raw_ik.writeMessage(bad_local).value();
    auto raw_ik_outer = proto::encodeOuterEnvelope(proto::OuterMessageType::NoiseIK, raw_ik_msg1).value();
    pair_ws->injectBinary(raw_ik_outer);
    bridge.tick();
    DAEMON_CHECK(remote_rx.empty());
    DAEMON_CHECK(!pair_ws->outbound.empty());
    pair_ws->outbound.pop_front();

    // Reload paired devices with dev-a and dev-b; dev-a keeps live socket, dev-b connects.
    PairedDevicesSnapshot snap;
    PairedDeviceRecord ra;
    ra.device_id = "dev-a";
    ra.device_name = "Pixel A";
    ra.static_pubkey = dev_a_kp.public_key;
    auto sec_a = proto::base64UrlDecodeNoPad(commits[0].room_secret_b64url, 32).value();
    std::memcpy(ra.room_derivation_secret.data(), sec_a.data(), 32);
    ra.relay_url = "wss://relay.example.com/v1/relay";
    PairedDeviceRecord rb;
    rb.device_id = "dev-b";
    rb.device_name = "Pixel B";
    rb.static_pubkey = dev_b_kp.public_key;
    randombytes_buf(rb.room_derivation_secret.data(), 32);
    rb.relay_url = "wss://relay.example.com/v1/relay";
    snap.devices.push_back(ra);
    snap.devices.push_back(rb);
    bridge.reloadPairedDevices(std::move(snap));
    DAEMON_CHECK_EQ(bridge.openConnectionCount(), 2u);

    // Revoking dev-a closes ONLY dev-a while dev-b remains open.
    bridge.revokeDevice("dev-a");
    DAEMON_CHECK_EQ(bridge.openConnectionCount(), 1u);

    // WS 1000 unmatched relay reap reconnects via backoff; 3300s x20 rollovers show zero drift.
    auto b_ws = ws_created.back();
    b_ws->injectClosed(kWsCloseNormal, 0, false);
    bridge.tick();
    DAEMON_CHECK(!bridge.isRetryBlockedForDevice("dev-b"));
    fake_now += 2;
    bridge.tick();
    DAEMON_CHECK_EQ(bridge.openConnectionCount(), 1u);

    // Drive 20 consecutive 3300s epoch rollovers while active mobile traffic resets idle timer.
    const uint64_t start_ep = bridge.currentEpochForDevice("dev-b");
    for (uint64_t i = 0; i < 20; ++i) {
        const uint64_t ep = start_ep + i;
        const int64_t boundary = static_cast<int64_t>((ep + 1) * proto::kRoomEpochSeconds);
        // Establish Noise_IK and send active mobile frames every 20m (<30m idle cutoff).
        auto cur_ws = ws_created.back();
        proto::NoisePeerSession mob_b(proto::NoiseRole::Initiator, dev_b_kp);
        auto m1 = mob_b.startIK(host_kp.public_key).value();
        cur_ws->injectBinary(m1);
        bridge.tick();
        if (!cur_ws->outbound.empty()) {
            (void)mob_b.handleOuterMessage(cur_ws->outbound.front());
            cur_ws->outbound.pop_front();
        }
        auto send_activity = [&]() {
            auto f = proto::encodeFrame(proto::PaneAttachFrame{
                std::string(kTestPaneUuid1), 0, GHOSTTY_VT_VERSION,
                proto::kCodecBitRaw, std::string(kTestClientInst1), false, 0}).value();
            auto o = mob_b.encryptTransport(f).value();
            cur_ws->injectBinary(o);
            bridge.tick();
        };
        while (fake_now + 1200 < boundary - 55) {
            fake_now += 1200;
            send_activity();
        }
        fake_now = boundary - 55;
        send_activity();
        DAEMON_CHECK_EQ(bridge.openConnectionCount(), 2u); // primary + overlap
        // Verify ROTATE_PREPARE frame was encrypted and sent on primary.
        bool saw_rotate = false;
        while (!cur_ws->outbound.empty()) {
            auto dec = mob_b.handleOuterMessage(cur_ws->outbound.front());
            cur_ws->outbound.pop_front();
            if (dec.ok() && dec.value().inner_frame_bytes.has_value()) {
                auto pf = proto::decodeFrame(*dec.value().inner_frame_bytes);
                if (pf.ok() && std::holds_alternative<proto::RotatePrepareFrame>(pf.value())) {
                    const auto &rot = std::get<proto::RotatePrepareFrame>(pf.value());
                    DAEMON_CHECK(proto::verifyRotatePrepare(
                        rb.room_derivation_secret, ep, rot).ok());
                    saw_rotate = true;
                }
            }
        }
        DAEMON_CHECK(saw_rotate);
        fake_now = boundary;
        bridge.tick();
        DAEMON_CHECK_EQ(bridge.currentEpochForDevice("dev-b"), ep + 1);
        DAEMON_CHECK_EQ(bridge.openConnectionCount(), 1u);
    }
    DAEMON_CHECK_EQ(bridge.currentEpochForDevice("dev-b"), start_ep + 20);

    // WS 4001 role_replaced and HTTP 401 never retry.
    ws_created.back()->injectClosed(kWsCloseRoleReplaced, 0, false);
    bridge.tick();
    DAEMON_CHECK(bridge.isRetryBlockedForDevice("dev-b"));
    fake_now += 60;
    bridge.tick();
    DAEMON_CHECK_EQ(bridge.openConnectionCount(), 0u);

    // Restart handoff, verify 30m idle cutoff enters standby so mobile can wake it back up.
    bridge.stopHandoff();
    DAEMON_CHECK(bridge.startHandoff("dev-b").ok());
    DAEMON_CHECK_EQ(bridge.openConnectionCount(), 1u);
    int stopped_callbacks = 0;
    int ready_callbacks = 0;
    bridge.setHandoffStoppedCallback([&](std::string_view) { ++stopped_callbacks; });
    bridge.setPeerReadyCallback([&](const std::string &) { ++ready_callbacks; });
    bridge.subscribeDeviceToPane("dev-b", std::string(kTestPaneUuid1), true);
    DAEMON_CHECK_EQ(bridge.subscribersForPane(std::string(kTestPaneUuid1)).size(), 1u);

    fake_now += 30 * 60;
    bridge.tick();
    DAEMON_CHECK(!bridge.isHandoffActive());
    DAEMON_CHECK(bridge.isStandby());
    DAEMON_CHECK_EQ(bridge.openConnectionCount(), 1u);
    DAEMON_CHECK_EQ(stopped_callbacks, 1);
    DAEMON_CHECK(bridge.subscribersForPane(std::string(kTestPaneUuid1)).empty());

    // Zero outbound traffic streamed while in standby.
    auto sb_ws = ws_created.back();
    sb_ws->outbound.clear();
    bridge.broadcastFrame(proto::WorkspaceStateFrame{});
    bridge.broadcastToPaneSubscribers(std::string(kTestPaneUuid1), proto::PongFrame{1});
    DAEMON_CHECK(sb_ws->outbound.empty());

    // Standby survives transient drop and epoch rollover without sending unsolicited RotatePrepare.
    sb_ws->injectClosed(kWsCloseNormal, 0, false);
    bridge.tick();
    fake_now += 2;
    bridge.tick();
    DAEMON_CHECK(bridge.isStandby());
    DAEMON_CHECK_EQ(bridge.openConnectionCount(), 1u);
    const uint64_t sb_ep = bridge.currentEpochForDevice("dev-b");
    fake_now = static_cast<int64_t>((sb_ep + 1) * proto::kRoomEpochSeconds - 30);
    bridge.tick();
    DAEMON_CHECK_EQ(bridge.openConnectionCount(), 2u);
    fake_now = static_cast<int64_t>((sb_ep + 1) * proto::kRoomEpochSeconds);
    bridge.tick();
    DAEMON_CHECK_EQ(bridge.currentEpochForDevice("dev-b"), sb_ep + 1);
    DAEMON_CHECK_EQ(bridge.openConnectionCount(), 1u);
    DAEMON_CHECK(bridge.isStandby());

    // Mobile-initiated authenticated Noise_IK + confirming NOISE_TRANSPORT Ping wakes standby.
    proto::NoisePeerSession wake_mob(proto::NoiseRole::Initiator, dev_b_kp);
    auto wake_ws = ws_created.back();
    wake_ws->outbound.clear();
    wake_ws->injectBinary(wake_mob.startIK(host_kp.public_key).value());
    bridge.tick();
    // Unconfirmed Msg 1 must NOT wake standby yet (waits for confirming NOISE_TRANSPORT).
    DAEMON_CHECK(bridge.isStandby());
    DAEMON_CHECK(!bridge.isHandoffActive());
    DAEMON_CHECK(!wake_ws->outbound.empty());
    auto wake_m2 = wake_mob.handleOuterMessage(wake_ws->outbound.front());
    wake_ws->outbound.pop_front();
    DAEMON_CHECK(wake_m2.ok() && wake_m2.value().handshake_completed);
    auto wake_ping = proto::encodeFrame(proto::PingFrame{42}).value();
    wake_ws->injectBinary(wake_mob.encryptTransport(wake_ping).value());
    bridge.tick();
    DAEMON_CHECK(bridge.isHandoffActive());
    DAEMON_CHECK(!bridge.isStandby());
    DAEMON_CHECK_EQ(ready_callbacks, 1);
    DAEMON_CHECK(!wake_ws->outbound.empty());

    // Explicit stopHandoff closes standby/active sockets completely.
    bridge.stopHandoff();
    DAEMON_CHECK(!bridge.isHandoffActive());
    DAEMON_CHECK(!bridge.isStandby());
    DAEMON_CHECK_EQ(bridge.openConnectionCount(), 0u);
}

void testAutoStandbyAndWsKeepaliveTimeoutReconnect() {
    // 1. auto_standby_on_start without paired devices / relay.env stays cleanly idle.
    {
        TempDir td("gu-sb-empty");
        DaemonServerOptions opts;
        opts.paths = {td.path() + "/daemon.sock", td.path() + "/paired.json",
                      td.path() + "/relay.env", td.path() + "/host.key"};
        opts.auto_standby_on_start = true;
        opts.log_sink = [](std::string_view) {};
        DaemonServer srv(std::move(opts));
        DAEMON_CHECK(srv.start().ok());
        DAEMON_CHECK(!srv.relayBridge()->isStandby());
        DAEMON_CHECK(!srv.relayBridge()->isHandoffActive());
        DAEMON_CHECK_EQ(srv.relayBridge()->openConnectionCount(), 0u);
        srv.stop();
    }

    // 2. auto_standby_on_start with paired device + relay.env enters standby, wakes cleanly on
    // confirmed Noise_IK + Ping, respects manual StopHandoff per client, and restores on new client.
    {
        TempDir td("gu-sb-live");
        const std::string admit_hex(64, '7');
        const auto mob_kp = proto::generateX25519Keypair().value();
        proto::Key32 room_sec{};
        randombytes_buf(room_sec.data(), room_sec.size());

        PairedDeviceRecord dev;
        dev.device_id = "dev-sb";
        dev.device_name = "Standby Phone";
        dev.static_pubkey = mob_kp.public_key;
        dev.room_derivation_secret = room_sec;
        dev.relay_url = "wss://relay.example.com/v1/relay";
        DAEMON_CHECK(writeFileWithMode(td.path() + "/paired.json",
                                       makePairedDevicesJson({dev}, 1), 0600));
        DAEMON_CHECK(writeFileWithMode(
            td.path() + "/relay.env",
            "GHOSTTY_UNION_RELAY_URL=wss://relay.example.com/v1/relay\n"
            "GHOSTTY_UNION_RELAY_ADMISSION_KEY=" + admit_hex + "\n",
            0600));

        int64_t fake_now = 10000;
        std::vector<std::shared_ptr<MockWsState>> sockets;
        std::vector<std::string> logs;
        DaemonServerOptions opts;
        opts.paths = {td.path() + "/daemon.sock", td.path() + "/paired.json",
                      td.path() + "/relay.env", td.path() + "/host.key"};
        opts.auto_standby_on_start = true;
        opts.pty_factory = []() { return std::make_unique<MockPtyHost>(); };
        opts.ws_factory = [&]() -> std::unique_ptr<IWsConnection> {
            auto st = std::make_shared<MockWsState>();
            sockets.push_back(st);
            return std::make_unique<MockWsConnection>(std::move(st));
        };
        opts.clock_fn = [&]() { return fake_now; };
        opts.log_sink = [&](std::string_view line) { logs.emplace_back(line); };

        DaemonServer srv(std::move(opts));
        DAEMON_CHECK(srv.start().ok());
        const auto host_kp = loadOrCreateHostIdentityKey(td.path() + "/host.key").value();
        DAEMON_CHECK(srv.relayBridge()->isStandby());
        DAEMON_CHECK(!srv.relayBridge()->isHandoffActive());
        DAEMON_CHECK_EQ(srv.relayBridge()->openConnectionCount(), 1u);
        DAEMON_CHECK(srv.sessionStore().spawnPane(proto::LocalSpawnPaneFrame{
            std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());

        // Zero bytes broadcast while in startup standby.
        auto ws0 = sockets.back();
        ws0->outbound.clear();
        srv.relayBridge()->broadcastFrame(proto::WorkspaceStateFrame{});
        DAEMON_CHECK(ws0->outbound.empty());

        // Confirmed Noise_IK + Ping wakes standby and pushes WorkspaceStateFrame.
        proto::NoisePeerSession mob(proto::NoiseRole::Initiator, mob_kp, {host_kp.public_key});
        ws0->injectBinary(mob.startIK(host_kp.public_key).value());
        srv.runOnce(0);
        DAEMON_CHECK(srv.relayBridge()->isStandby());
        DAEMON_CHECK(!ws0->outbound.empty());
        auto m2 = mob.handleOuterMessage(ws0->outbound.front());
        ws0->outbound.pop_front();
        DAEMON_CHECK(m2.ok() && m2.value().handshake_completed);
        ws0->injectBinary(mob.encryptTransport(proto::encodeFrame(proto::PingFrame{7}).value()).value());
        srv.runOnce(0);
        DAEMON_CHECK(srv.relayBridge()->isHandoffActive());
        DAEMON_CHECK(!srv.relayBridge()->isStandby());
        bool saw_ws_state = false;
        while (!ws0->outbound.empty()) {
            auto dec = mob.handleOuterMessage(ws0->outbound.front());
            ws0->outbound.pop_front();
            if (dec.ok() && dec.value().inner_frame_bytes.has_value()) {
                auto pf = proto::decodeFrame(*dec.value().inner_frame_bytes);
                if (pf.ok() && std::holds_alternative<proto::WorkspaceStateFrame>(pf.value())) {
                    saw_ws_state = true;
                }
            }
        }
        DAEMON_CHECK(saw_ws_state);

#ifndef _WIN32
        // Explicit StopHandoff from client A disconnects and keeps same-client config reload idle.
        LocalIpcTestClient cli_a;
        DAEMON_CHECK(cli_a.connectTo(srv.socketPath()));
        DAEMON_CHECK(cli_a.sendFrame(proto::LocalPairControlFrame{
            proto::PairControlOp::StopHandoff, "", "", "", "", ""}));
        for (int i = 0; i < 10 && srv.relayBridge()->openConnectionCount() > 0; ++i) srv.runOnce(5);
        DAEMON_CHECK(!srv.relayBridge()->isStandby());
        DAEMON_CHECK(!srv.relayBridge()->isHandoffActive());
        DAEMON_CHECK_EQ(srv.relayBridge()->openConnectionCount(), 0u);

        DAEMON_CHECK(cli_a.sendFrame(proto::LocalConfigUpdateFrame{
            "wss://relay.example.com/v1/relay", 30, true, true, ""}));
        for (int i = 0; i < 5; ++i) srv.runOnce(5);
        DAEMON_CHECK(!srv.relayBridge()->isStandby());
        DAEMON_CHECK_EQ(srv.relayBridge()->openConnectionCount(), 0u);

        // Fresh client B sending LocalConfigUpdate(daemon_enabled=true) restores standby.
        LocalIpcTestClient cli_b;
        DAEMON_CHECK(cli_b.connectTo(srv.socketPath()));
        DAEMON_CHECK(cli_b.sendFrame(proto::LocalConfigUpdateFrame{
            "wss://relay.example.com/v1/relay", 30, true, true, ""}));
        for (int i = 0; i < 10 && !srv.relayBridge()->isStandby(); ++i) srv.runOnce(5);
        DAEMON_CHECK(srv.relayBridge()->isStandby());
        DAEMON_CHECK(!srv.relayBridge()->isHandoffActive());
        DAEMON_CHECK_EQ(srv.relayBridge()->openConnectionCount(), 1u);
#endif
        srv.stop();
    }

    // 3. RelayBridge WS Ping/Pong keepalive: 30s interval, Pong resets deadline, 15s timeout closes
    // and reconnects cleanly in standby without downgrading state.
    {
        std::vector<std::string> logs;
        DaemonLogger rec_logger([&](std::string_view line) { logs.emplace_back(line); });
        RelayBridgeConfig cfg;
        cfg.host_keypair = proto::generateX25519Keypair().value();
        cfg.admission_key = proto::SecureBytes(32);
        randombytes_buf(cfg.admission_key.data(), cfg.admission_key.size());
        cfg.idle_timeout_minutes = 30;
        int64_t fake_now = 20000;
        std::vector<std::shared_ptr<MockWsState>> sockets;

        RelayBridge bridge(
            std::move(cfg), &rec_logger,
            [&]() -> std::unique_ptr<IWsConnection> {
                auto st = std::make_shared<MockWsState>();
                sockets.push_back(st);
                return std::make_unique<MockWsConnection>(std::move(st));
            },
            [&]() { return fake_now; });

        PairedDevicesSnapshot snap;
        PairedDeviceRecord dev;
        dev.device_id = "dev-ka";
        dev.device_name = "KA Phone";
        dev.static_pubkey = proto::generateX25519Keypair().value().public_key;
        randombytes_buf(dev.room_derivation_secret.data(), dev.room_derivation_secret.size());
        dev.relay_url = "wss://relay.example.com/v1/relay";
        snap.devices.push_back(dev);
        bridge.reloadPairedDevices(std::move(snap));
        DAEMON_CHECK(bridge.startStandby().ok());
        DAEMON_CHECK(bridge.isStandby());
        DAEMON_CHECK_EQ(sockets.size(), 1u);

        auto ws1 = sockets.back();
        bridge.tick(); // drain Opened
        fake_now += kWsKeepaliveIntervalSeconds - 1;
        bridge.tick();
        DAEMON_CHECK_EQ(ws1->ping_count, 0u);

        // At +30s ping fires; auto_pong keeps socket healthy across next interval.
        fake_now += 1;
        bridge.tick();
        DAEMON_CHECK_EQ(ws1->ping_count, 1u);
        bridge.tick(); // drain auto Pong
        DAEMON_CHECK_EQ(bridge.openConnectionCount(), 1u);
        fake_now += kWsKeepaliveIntervalSeconds;
        bridge.tick();
        DAEMON_CHECK_EQ(ws1->ping_count, 2u);
        bridge.tick(); // drain auto Pong

        // Silence Pong -> ping at +30s stays open at +14s, times out and closes at +15s.
        ws1->auto_pong = false;
        fake_now += kWsKeepaliveIntervalSeconds;
        bridge.tick();
        DAEMON_CHECK_EQ(ws1->ping_count, 3u);
        fake_now += kWsKeepaliveTimeoutSeconds - 1;
        bridge.tick();
        DAEMON_CHECK_EQ(bridge.openConnectionCount(), 1u);
        DAEMON_CHECK(!ws1->closed_by_local);

        fake_now += 1;
        bridge.tick();
        DAEMON_CHECK(ws1->closed_by_local);
        DAEMON_CHECK_EQ(ws1->local_close_code, kWsCloseGoingAway);
        DAEMON_CHECK_EQ(bridge.openConnectionCount(), 0u);
        bool saw_timeout_log = false;
        for (const auto &l : logs) {
            if (l.find("relay.ws_keepalive_timeout") != std::string::npos) saw_timeout_log = true;
        }
        DAEMON_CHECK(saw_timeout_log);

        // Backoff reconnect restores standby socket after 1s.
        fake_now += 1;
        bridge.tick();
        DAEMON_CHECK(bridge.isStandby());
        DAEMON_CHECK_EQ(bridge.openConnectionCount(), 1u);
        DAEMON_CHECK_EQ(sockets.size(), 2u);
        bridge.stopHandoff();
    }
}

} // namespace

int main() {
    if (sodium_init() < 0) return 2;
    testDetachDeltaReplayOverflowSnapshotAndFormatterFallback();
    testLeaseDedupMidStreamKillAndRevocation();
    testRelayBridgeOnDemandRolloverNoiseSecurityAndRevocation();
    testAutoStandbyAndWsKeepaliveTimeoutReconnect();
    testLoopbackRelayAndLiveCloudRun();
    if (g_failures > 0) {
        std::cerr << "daemon_chaos_test: " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "daemon_chaos_test: PASS\n";
    return 0;
}
