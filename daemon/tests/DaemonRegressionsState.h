#pragma once

#include "DaemonTestUtil.h"

#include <memory>
#include <string>
#include <vector>

#include "ghostty_union_daemon/DaemonServer.h"
#include "ghostty_union_daemon/DaemonSessionStore.h"
#include "ghostty_union_daemon/PairedDevicesStore.h"
#include "ghostty_union_daemon/RelayBridge.h"
#include "ghostty_union_proto/NoiseSession.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::daemon::test {

inline void testOverlapRolloverAndHandoffLeaseLifecycle() {
    TempDir td("gu-ovl");
    auto mob_kp = proto::generateX25519Keypair().value();
    proto::Key32 room_sec{};
    randombytes_buf(room_sec.data(), room_sec.size());

    const std::string hex64(64, 'c');
    DAEMON_CHECK(writeFileWithMode(
        td.path() + "/relay.env",
        "GHOSTTY_UNION_RELAY_URL=wss://relay.example.com/v1/relay\n"
        "GHOSTTY_UNION_RELAY_ADMISSION_KEY=" + hex64 + "\n",
        0600));
    PairedDeviceRecord dev;
    dev.device_id = "dev-ov";
    dev.device_name = "Phone";
    dev.static_pubkey = mob_kp.public_key;
    dev.room_derivation_secret = room_sec;
    dev.relay_url = "wss://relay.example.com/v1/relay";
    DAEMON_CHECK(writeFileWithMode(td.path() + "/paired.json", makePairedDevicesJson({dev}, 1), 0600));

    MockPtyHost *raw_pty = nullptr;
    std::vector<std::shared_ptr<MockWsState>> sockets;
    int64_t clock_s = 3200;

    DaemonServerOptions opts;
    opts.paths.socket_path = td.path() + "/daemon.sock";
    opts.paths.paired_devices_path = td.path() + "/paired.json";
    opts.paths.relay_env_path = td.path() + "/relay.env";
    opts.paths.host_key_path = td.path() + "/host.key";
    opts.pty_factory = [&]() {
        auto m = std::make_unique<MockPtyHost>();
        raw_pty = m.get();
        return m;
    };
    opts.ws_factory = [&]() {
        auto st = std::make_shared<MockWsState>();
        sockets.push_back(st);
        return std::make_unique<MockWsConnection>(st);
    };
    opts.clock_fn = [&]() { return clock_s; };

    DaemonServer server(std::move(opts));
    DAEMON_CHECK(server.start().ok());
    const auto host_kp = loadOrCreateHostIdentityKey(td.path() + "/host.key").value();

    DAEMON_CHECK(server.sessionStore().spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    DAEMON_CHECK(raw_pty != nullptr);

    auto do_ik = [&](std::shared_ptr<MockWsState> &ws, proto::NoisePeerSession &mob,
                     const proto::FrameVariant &first_frame) {
        ws->injectBinary(mob.startIK(host_kp.public_key).value());
        server.runOnce(0);
        DAEMON_CHECK(!ws->outbound.empty());
        auto m2 = ws->outbound.front();
        ws->outbound.pop_front();
        DAEMON_CHECK(mob.handleOuterMessage(m2).ok());
        ws->injectBinary(mob.encryptTransport(proto::encodeFrame(first_frame).value()).value());
        server.runOnce(0);
    };

    // Start handoff on epoch 0 and establish transport.
    DAEMON_CHECK(server.relayBridge()->startHandoff().ok());
    DAEMON_CHECK_EQ(sockets.size(), 1u);
    auto ws0 = sockets[0];
    proto::NoisePeerSession mob0(proto::NoiseRole::Initiator, mob_kp, {host_kp.public_key});
    do_ik(ws0, mob0, proto::PingFrame{77});
    DAEMON_CHECK(!ws0->outbound.empty());
    ws0->outbound.clear();

    // Enter <= 60s rollover window -> overlap ws1 opens and ROTATE_PREPARE sent on ws0.
    clock_s = 3250;
    server.runOnce(0);
    DAEMON_CHECK_EQ(sockets.size(), 2u);
    auto ws1 = sockets[1];
    ws0->outbound.clear();

    // Mobile connects on ws1 and sends FIRST confirmed message = PANE_ATTACH.
    // Promotion must happen BEFORE dispatch so replies go out over ws1 (not closed ws0!).
    proto::NoisePeerSession mob1(proto::NoiseRole::Initiator, mob_kp, {host_kp.public_key});
    proto::PaneAttachFrame att;
    att.pane_id = std::string(kTestPaneUuid1);
    att.last_seen_seq = 0;
    att.ghostty_vt_version = GHOSTTY_VT_VERSION;
    att.supported_codecs = proto::kCodecBitRaw;
    att.client_instance_id = std::string(kTestClientInst1);
    do_ik(ws1, mob1, att);
    DAEMON_CHECK(ws0->closed_by_local);
    DAEMON_CHECK_EQ(server.relayBridge()->currentEpochForDevice("dev-ov"), 1u);
    bool saw_lease_on_ws1 = false, saw_ack_on_ws1 = false;
    while (!ws1->outbound.empty()) {
        auto hr = mob1.handleOuterMessage(ws1->outbound.front());
        ws1->outbound.pop_front();
        if (hr && hr.value().inner_frame_bytes) {
            auto f = proto::decodeFrame(*hr.value().inner_frame_bytes);
            if (f && std::holds_alternative<proto::LeaseStateFrame>(f.value())) saw_lease_on_ws1 = true;
            if (f && std::holds_alternative<proto::InputAckFrame>(f.value())) saw_ack_on_ws1 = true;
        }
    }
    DAEMON_CHECK(saw_lease_on_ws1 && saw_ack_on_ws1);

    // Mobile acquires lease and sends input seq=1 ("abc").
    ws1->injectBinary(mob1.encryptTransport(proto::encodeFrame(
        proto::LeaseAcquireFrame{std::string(kTestPaneUuid1), 1, 100, 30, true}).value()).value());
    ws1->injectBinary(mob1.encryptTransport(proto::encodeFrame(
        proto::PaneInputFrame{std::string(kTestPaneUuid1), std::string(kTestClientInst1),
                              1, {'a', 'b', 'c'}}).value()).value());
    server.runOnce(0);
    DAEMON_CHECK(server.sessionStore().findPane(kTestPaneUuid1)->leaseHolder() == proto::LeaseHolder::Mobile);
    DAEMON_CHECK_EQ(raw_pty->written_bytes.size(), 3u);

    // StopHandoff("") releases Mobile lease AND preserves InputDedupLedger.
    server.relayBridge()->stopHandoff();
    DAEMON_CHECK(server.sessionStore().findPane(kTestPaneUuid1)->leaseHolder() == proto::LeaseHolder::None);

    // Re-start handoff, re-acquire lease, replay seq=1 -> 0 duplicate bytes written!
    DAEMON_CHECK(server.relayBridge()->startHandoff("dev-ov").ok());
    auto ws2 = sockets.back();
    proto::NoisePeerSession mob2(proto::NoiseRole::Initiator, mob_kp, {host_kp.public_key});
    do_ik(ws2, mob2, proto::LeaseAcquireFrame{std::string(kTestPaneUuid1), 3, 100, 30, true});
    DAEMON_CHECK(server.sessionStore().findPane(kTestPaneUuid1)->leaseHolder() == proto::LeaseHolder::Mobile);
    ws2->injectBinary(mob2.encryptTransport(proto::encodeFrame(
        proto::PaneInputFrame{std::string(kTestPaneUuid1), std::string(kTestClientInst1),
                              1, {'a', 'b', 'c'}}).value()).value());
    server.runOnce(0);
    DAEMON_CHECK_EQ(raw_pty->written_bytes.size(), 3u);

    // 30m idle cutoff automatically releases Mobile lease too!
    clock_s += 31 * 60;
    server.runOnce(0);
    DAEMON_CHECK(!server.relayBridge()->isHandoffActive());
    DAEMON_CHECK(server.sessionStore().findPane(kTestPaneUuid1)->leaseHolder() == proto::LeaseHolder::None);
    server.stop();
}

inline void testPtyFailureDedupRelayEnvAuditAndJsonUnicode() {
    // 1. Failed / partial PTY write must NOT burn client_input_seq.
    MockPtyHost *raw_pty = nullptr;
    DaemonSessionStore store(nullptr, [&]() {
        auto m = std::make_unique<MockPtyHost>();
        raw_pty = m.get();
        return m;
    });
    DAEMON_CHECK(store.spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    proto::PaneInputFrame in{std::string(kTestPaneUuid1), std::string(kTestClientInst1),
                             1, {'t', 'e', 's', 't'}};
    raw_pty->partial_write_override = 1;
    auto r1 = store.handlePaneInput(in, proto::LeaseHolder::Desktop, kReservedDesktopDeviceId);
    DAEMON_CHECK(r1.direct_replies.size() == 1 &&
                 std::holds_alternative<proto::ErrorFrame>(r1.direct_replies[0]));
    raw_pty->partial_write_override.reset();
    raw_pty->fail_writes = true;
    auto r2 = store.handlePaneInput(in, proto::LeaseHolder::Desktop, kReservedDesktopDeviceId);
    DAEMON_CHECK(r2.direct_replies.size() == 1 &&
                 std::holds_alternative<proto::ErrorFrame>(r2.direct_replies[0]));
    raw_pty->fail_writes = false;
    auto r3 = store.handlePaneInput(in, proto::LeaseHolder::Desktop, kReservedDesktopDeviceId);
    DAEMON_CHECK(r3.direct_replies.size() == 1 &&
                 std::holds_alternative<proto::InputAckFrame>(r3.direct_replies[0]) &&
                 std::get<proto::InputAckFrame>(r3.direct_replies[0]).last_applied_input_seq == 1u);
    DAEMON_CHECK_EQ(raw_pty->written_bytes.size(), 4u);

    // 2. 0644 relay.env emits DELTA_AUDIT_GAP handoff.store.commit_failed; absent ENOENT emits 0.
    TempDir td("gu-env");
    const std::string hex64(64, 'b');
    DAEMON_CHECK(writeFileWithMode(
        td.path() + "/bad.env",
        "RELAY_URL=wss://relay.example.com/v1/relay\nRELAY_ADMISSION_KEY=" + hex64 + "\n", 0644));
    std::vector<std::string> bad_logs, ok_logs;
    {
        DaemonServerOptions o;
        o.paths.socket_path = td.path() + "/s1.sock";
        o.paths.paired_devices_path = td.path() + "/p1.json";
        o.paths.relay_env_path = td.path() + "/bad.env";
        o.paths.host_key_path = td.path() + "/k1.key";
        o.log_sink = [&](std::string_view l) { bad_logs.emplace_back(l); };
        DaemonServer s(std::move(o));
        DAEMON_CHECK(s.start().ok());
        s.stop();
    }
    bool saw_env_err = false;
    for (const auto &l : bad_logs) {
        if (l.find("handoff.store.commit_failed") != std::string::npos &&
            l.find("relay_env_reload_rejected") != std::string::npos) saw_env_err = true;
    }
    DAEMON_CHECK(saw_env_err);
    {
        DaemonServerOptions o;
        o.paths.socket_path = td.path() + "/s2.sock";
        o.paths.paired_devices_path = td.path() + "/p2.json";
        o.paths.relay_env_path = td.path() + "/absent.env";
        o.paths.host_key_path = td.path() + "/k2.key";
        o.log_sink = [&](std::string_view l) { ok_logs.emplace_back(l); };
        DaemonServer s(std::move(o));
        DAEMON_CHECK(s.start().ok());
        s.stop();
    }
    for (const auto &l : ok_logs) DAEMON_CHECK(l.find("handoff.store.commit_failed") == std::string::npos);

    // 3. JSON \uXXXX + UTF-16 surrogate pair decoding (and lone surrogate rejection).
    const auto kp = proto::generateX25519Keypair().value();
    const auto pub = proto::base64UrlEncodeNoPad(kp.public_key).value();
    const std::string uni_json =
        "{\"version\":1,\"revision\":1,\"devices\":[{\"device_id\":\"u1\","
        "\"device_name\":\"Pixel\\u0020\\u0039 \\uD83D\\uDCF1\","
        "\"static_pubkey_b64url\":\"" + pub + "\",\"room_derivation_secret_b64url\":\"" + pub +
        "\",\"relay_url\":\"wss://relay.example.com/v1/relay\"}]}";
    DAEMON_CHECK(writeFileWithMode(td.path() + "/uni.json", uni_json, 0600));
    auto ures = loadPairedDevicesReadOnly(td.path() + "/uni.json");
    DAEMON_CHECK(ures.ok() && ures.value().devices.size() == 1 &&
                 ures.value().devices[0].device_name == "Pixel 9 \xF0\x9F\x93\xB1");
    const std::string lone_json =
        "{\"version\":1,\"revision\":1,\"devices\":[{\"device_id\":\"u2\","
        "\"device_name\":\"Bad\\uD83D\","
        "\"static_pubkey_b64url\":\"" + pub + "\",\"room_derivation_secret_b64url\":\"" + pub +
        "\",\"relay_url\":\"wss://relay.example.com/v1/relay\"}]}";
    DAEMON_CHECK(writeFileWithMode(td.path() + "/lone.json", lone_json, 0600));
    DAEMON_CHECK(!loadPairedDevicesReadOnly(td.path() + "/lone.json").ok());

    // 4. StartHandoff clears retry_blocked after HTTP 401; reloadPairedDevices preserves it;
    //    LOCAL_CONFIG_UPDATE relay URL survives subsequent setRelayEnv() reloads.
    std::vector<std::shared_ptr<MockWsState>> sockets;
    RelayBridgeConfig cfg;
    cfg.host_keypair = kp;
    cfg.admission_key = proto::SecureBytes(proto::kAdmitKeyBytes);
    randombytes_buf(cfg.admission_key.data(), cfg.admission_key.size());
    RelayBridge rb(
        std::move(cfg), nullptr,
        [&]() {
            auto st = std::make_shared<MockWsState>();
            sockets.push_back(st);
            return std::make_unique<MockWsConnection>(st);
        },
        []() -> int64_t { return 1000; });
    DAEMON_CHECK(rb.updateConfig("wss://config.example.com/v1/relay", 30).ok());
    RelayEnvConfig env_override{"wss://envfile.example.com/v1/relay",
                                proto::SecureBytes(proto::kAdmitKeyBytes)};
    randombytes_buf(env_override.admission_key.data(), env_override.admission_key.size());
    rb.setRelayEnv(std::move(env_override));
    auto pstart = rb.startPairing(proto::LocalPairControlFrame{proto::PairControlOp::StartPair, "p1", "P1", {}, {}, {}});
    DAEMON_CHECK(pstart.ok() && pstart.value().relay_url == "wss://config.example.com/v1/relay");
    rb.cancelPairing();

    PairedDevicesSnapshot ps;
    PairedDeviceRecord d401;
    d401.device_id = "dev-401";
    d401.device_name = "P";
    d401.static_pubkey = kp.public_key;
    d401.room_derivation_secret = kp.public_key;
    d401.relay_url = "wss://relay.example.com/v1/relay";
    ps.devices.push_back(std::move(d401));
    rb.reloadPairedDevices(ps);
    DAEMON_CHECK(rb.startHandoff().ok());
    sockets.back()->injectClosed(0, 401);
    rb.tick();
    DAEMON_CHECK(rb.isRetryBlockedForDevice("dev-401"));
    rb.reloadPairedDevices(ps);
    DAEMON_CHECK(rb.isRetryBlockedForDevice("dev-401"));
    DAEMON_CHECK(rb.startHandoff("dev-401").ok());
    DAEMON_CHECK(!rb.isRetryBlockedForDevice("dev-401"));
}

} // namespace ghostty_union::daemon::test
