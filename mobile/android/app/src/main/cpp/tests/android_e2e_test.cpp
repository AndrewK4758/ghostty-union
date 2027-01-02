#include "E2eTestHarness.h"
#include "ghostty_union_mobile_core/ProtoBridge.h"
#include "ghostty_union_mobile_core/TerminalBridge.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <sodium.h>

#include "ghostty_union_daemon/DaemonServer.h"
#include "ghostty_union_daemon/PairedDevicesStore.h"
#include "ghostty_union_daemon/WsClient.h"
#include "ghostty_union_proto/PairingUri.h"
#include "ghostty_union_proto/WireFrames.h"
#include "relay_server.h"

using namespace ghostty_union;
using namespace ghostty_union::mobile_core;
using namespace ghostty_union::android_e2e_test;
using namespace ghostty_union::daemon;

namespace {

int g_failures = 0;

#define E2E_CHECK(expr)                                                       \
    do {                                                                      \
        if (!(expr)) {                                                        \
            std::cerr << "E2E FAIL " << __FILE__ << ":" << __LINE__ << " ("   \
                      << #expr << ")\n";                                      \
            ++g_failures;                                                     \
            return;                                                           \
        }                                                                     \
    } while (0)

void runThreeTierLoopbackE2E() {
    E2E_CHECK(proto::ensureCryptoInit().ok());
    TempDir td;
    E2E_CHECK(!td.dir.empty());

    // Ephemeral test admission key (never touches ~/.config/ghostty-union/relay.env).
    proto::SecureBytes admit_key(32);
    randombytes_buf(admit_key.data(), admit_key.size());
    const std::string admit_hex = proto::admitKeyToBearerHex(admit_key.span()).value();

    // 1. Live loopback ghostty-union-relay on 127.0.0.1:0.
    relay::RelayConfig rcfg;
    rcfg.bind_host = "127.0.0.1";
    rcfg.port = 0;
    rcfg.admission_key = admit_hex;
    relay::RelayServer relay_srv(rcfg, nullptr, [](std::string_view) {});
    E2E_CHECK(relay_srv.start());
    const std::string relay_url = "ws://127.0.0.1:" + std::to_string(relay_srv.boundPort());

    std::thread relay_thread([&]() { relay_srv.run(); });
    struct RelayStopper {
        std::thread &th;
        relay::RelayServer &srv;
        ~RelayStopper() {
            srv.requestStop();
            if (th.joinable()) th.join();
            srv.stop();
        }
    } relay_guard{relay_thread, relay_srv};

    // 2. Live ghostty-uniond with controllable UTC clock & isolated temp paths.
    const std::string pd_path = td.dir + "/paired.json";
    const std::string env_path = td.dir + "/relay.env";
    const std::string key_path = td.dir + "/host.key";
    E2E_CHECK(writePrivateFile(pd_path, "{\"version\":1,\"revision\":0,\"devices\":[]}"));
    E2E_CHECK(writePrivateFile(
        env_path, "GHOSTTY_UNION_RELAY_URL=" + relay_url + "\n"
                  "GHOSTTY_UNION_RELAY_ADMISSION_KEY=" + admit_hex + "\n"));

    const uint64_t start_epoch = 500000;
    std::atomic<int64_t> fake_utc{
        static_cast<int64_t>((start_epoch + 1) * proto::kRoomEpochSeconds - 100)};
    EchoMockPty *raw_pty = nullptr;

    DaemonServerOptions dopts;
    dopts.paths.socket_path = td.dir + "/daemon.sock";
    dopts.paths.paired_devices_path = pd_path;
    dopts.paths.relay_env_path = env_path;
    dopts.paths.host_key_path = key_path;
    dopts.allow_loopback_ws = true;
    dopts.clock_fn = [&]() { return fake_utc.load(); };
    dopts.pty_factory = [&]() -> std::unique_ptr<IPtyHost> {
        auto m = std::make_unique<EchoMockPty>();
        raw_pty = m.get();
        return m;
    };
    dopts.log_sink = [](std::string_view) {};

    DaemonServer daemon_srv(std::move(dopts));
    E2E_CHECK(daemon_srv.start().ok());

    const std::string pane_id = "11111111-2222-4333-8444-555555555555";
    const std::string client_inst = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";
    E2E_CHECK(daemon_srv.sessionStore().spawnPane(proto::LocalSpawnPaneFrame{
        pane_id, "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    (void)daemon_srv.sessionStore().applyLocalWorkspaceLayout(proto::LocalWorkspaceLayoutFrame{
        {proto::TabLayoutEntry{"tab-dev", "Backend", 1u, {pane_id}}}
    });
    (void)daemon_srv.sessionStore().pollAllPtys();

    // 3. Stage 1: QR Pairing (pinned Noise_XX).
    proto::LocalPairControlFrame start_req;
    start_req.op = proto::PairControlOp::StartPair;
    start_req.device_id = "android-phone-1";
    start_req.device_name = "Pixel Test";
    auto start_reply = daemon_srv.relayBridge()->startPairing(start_req);
    E2E_CHECK(start_reply.ok());

    proto::PairingUriPayload uri_payload;
    uri_payload.relay_url = start_reply.value().relay_url;
    uri_payload.admit_key.assign(admit_key.span());
    auto host_pub_raw = proto::base64UrlDecodeNoPad(start_reply.value().static_pubkey_b64url, 32).value();
    std::memcpy(uri_payload.host_static_pubkey.data(), host_pub_raw.data(), 32);
    uri_payload.room_derivation_secret =
        proto::base64UrlDecodeNoPad(start_reply.value().room_secret_b64url, 32).value();
    uri_payload.host_name = "dev-box";
    const std::string qr_uri = proto::serializePairingUri(uri_payload, {true}).value();

    auto parsed_uri = parsePairingUriBridge(qr_uri, true);
    E2E_CHECK(parsed_uri.ok());
    auto mob_kp = generateClientKeypairBridge().value();
    auto pair_noise = MobileNoiseSession::create(
        mob_kp.private_key_b64url, parsed_uri.value().host_pub_b64url).value();

    auto pair_room = deriveRoomBridge(parsed_uri.value().room_secret_b64url, start_epoch).value();
    auto pair_ws = createOpenSslWsConnection();
    E2E_CHECK(pair_ws->connect({parsed_uri.value().relay_url, pair_room.room_id,
                                pair_room.room_token, parsed_uri.value().admit_hex64,
                                "client", true}).ok());

    bool sent_xx = false, paired_done = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline && !paired_done) {
        daemon_srv.runOnce(10);
        pair_ws->step();
        if (pair_ws->state() == WsConnState::Open && !sent_xx &&
            daemon_srv.relayBridge()->readyConnectionCount() > 0) {
            E2E_CHECK(pair_ws->sendBinary(pair_noise->startXX().value()));
            sent_xx = true;
        }
        for (const auto &ev : pair_ws->drainEvents()) {
            E2E_CHECK(ev.kind != WsEvent::Kind::Closed);
            if (ev.kind == WsEvent::Kind::BinaryMessage) {
                auto st = pair_noise->handleOuterMessage(ev.payload).value();
                if (st.outbound_outer) E2E_CHECK(pair_ws->sendBinary(*st.outbound_outer));
                if (st.handshake_completed) paired_done = true;
            }
        }
    }
    E2E_CHECK(paired_done);
    for (int i = 0; i < 15; ++i) daemon_srv.runOnce(10);
    pair_ws->close();

    E2E_CHECK(writePrivateFile(
        pd_path, makePairedJson("android-phone-1", "Pixel Test",
                                mob_kp.public_key_b64url,
                                parsed_uri.value().room_secret_b64url, relay_url)));
    daemon_srv.relayBridge()->reloadPairedDevices(loadPairedDevicesReadOnly(pd_path, true).value());

    // 4. Stage 2: Noise_IK -> NOISE_TRANSPORT PING/PONG -> ATTACH -> LEASE -> INPUT -> DELTA.
    auto ik_noise = MobileNoiseSession::create(
        mob_kp.private_key_b64url, parsed_uri.value().host_pub_b64url).value();
    auto ik_ws = createOpenSslWsConnection();
    E2E_CHECK(ik_ws->connect({relay_url, pair_room.room_id, pair_room.room_token,
                              parsed_uri.value().admit_hex64, "client", true}).ok());

    TerminalBridge terminal;
    E2E_CHECK(terminal.initialize(80, 24).ok());
    MobileSnapshotAssembler snap_asm;

    bool sent_ik = false, got_pong = false, got_workspace_state = false, sent_attach = false;
    bool got_lease = false, sent_input = false, got_input_ack = false, got_e2e_output = false;
    proto::RotatePrepareFrame received_rotate{};
    bool got_rotate = false;

    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (std::chrono::steady_clock::now() < deadline && !got_rotate) {
        daemon_srv.runOnce(10);
        ik_ws->step();
        if (ik_ws->state() == WsConnState::Open && !sent_ik) {
            E2E_CHECK(ik_ws->sendBinary(ik_noise->startIK().value()));
            sent_ik = true;
        }
        for (const auto &ev : ik_ws->drainEvents()) {
            E2E_CHECK(ev.kind != WsEvent::Kind::Closed);
            if (ev.kind != WsEvent::Kind::BinaryMessage) continue;
            auto st = ik_noise->handleOuterMessage(ev.payload).value();
            if (st.handshake_completed && !got_pong) {
                auto ping = encodePingBridge(777).value();
                E2E_CHECK(ik_ws->sendBinary(ik_noise->encryptInnerFrame(ping).value()));
            }
            if (!st.inner_frame) continue;
            auto f = decodeRemoteFrameBridge(*st.inner_frame).value();
            if (const auto *ws = std::get_if<proto::WorkspaceStateFrame>(&f)) {
                if (!ws->panes.empty() && ws->panes[0].pane_id == pane_id &&
                    ws->panes[0].tab_id == "tab-dev" &&
                    ws->panes[0].tab_title == "Backend" &&
                    ws->panes[0].tab_index == 1u &&
                    ws->panes[0].foreground_process == "agy") {
                    got_workspace_state = true;
                }
            } else if (const auto *pong = std::get_if<proto::PongFrame>(&f)) {
                if (pong->nonce == 777 && !sent_attach) {
                    got_pong = true;
                    sent_attach = true;
                    auto att = encodePaneAttachBridge(pane_id, 0, client_inst, false).value();
                    E2E_CHECK(ik_ws->sendBinary(ik_noise->encryptInnerFrame(att).value()));
                    auto lease = encodeLeaseAcquireBridge(pane_id, 1, 52, 28, true).value();
                    E2E_CHECK(ik_ws->sendBinary(ik_noise->encryptInnerFrame(lease).value()));
                }
            } else if (const auto *ls = std::get_if<proto::LeaseStateFrame>(&f)) {
                if (ls->holder == proto::LeaseHolder::Mobile && !sent_input) {
                    got_lease = true;
                    sent_input = true;
                    const std::string cmd = "ANDROID_E2E_OK\r\n";
                    auto inp = encodePaneInputBridge(
                        pane_id, client_inst, 1,
                        {reinterpret_cast<const uint8_t *>(cmd.data()), cmd.size()}).value();
                    E2E_CHECK(ik_ws->sendBinary(ik_noise->encryptInnerFrame(inp).value()));
                }
            } else if (const auto *ack = std::get_if<proto::InputAckFrame>(&f)) {
                if (ack->last_applied_input_seq == 1) got_input_ack = true;
            } else if (const auto *d = std::get_if<proto::PaneDeltaFrame>(&f)) {
                auto plain = decompressDeltaBridge(d->data, static_cast<uint8_t>(d->codec)).value();
                E2E_CHECK(terminal.feedVtBytes(plain).ok());
                if (extractText(terminal.packRenderFrame().value()).find("ANDROID_E2E_OK") !=
                    std::string::npos) {
                    got_e2e_output = true;
                    fake_utc.store(static_cast<int64_t>((start_epoch + 1) * proto::kRoomEpochSeconds - 30));
                }
            } else if (const auto *sb = std::get_if<proto::PaneSnapshotBeginFrame>(&f)) {
                E2E_CHECK(snap_asm.begin(*sb).ok());
            } else if (const auto *sc = std::get_if<proto::PaneSnapshotChunkFrame>(&f)) {
                E2E_CHECK(snap_asm.feedChunk(*sc).ok());
            } else if (const auto *se = std::get_if<proto::PaneSnapshotEndFrame>(&f)) {
                auto done = snap_asm.finish(*se).value();
                if (done.format == proto::SnapshotFormat::GhosttySnapshot) {
                    E2E_CHECK(terminal.applyBinarySnapshot(done.payload).ok());
                } else {
                    E2E_CHECK(terminal.applyFormatterSnapshot(done.payload, 80, 24).ok());
                }
            } else if (const auto *rot = std::get_if<proto::RotatePrepareFrame>(&f)) {
                received_rotate = *rot;
                got_rotate = true;
            }
        }
    }
    E2E_CHECK(got_pong && got_workspace_state && got_lease && got_input_ack && got_e2e_output && got_rotate);
    E2E_CHECK(verifyRotatePrepareBridge(parsed_uri.value().room_secret_b64url, start_epoch,
                                        received_rotate.next_epoch, received_rotate.next_room_id,
                                        received_rotate.next_room_token).ok());

    // 5. Stage 3: ROTATE_PREPARE overlap -> Noise_IK -> PING/PONG gate -> close old primary.
    auto ov_noise = MobileNoiseSession::create(
        mob_kp.private_key_b64url, parsed_uri.value().host_pub_b64url).value();
    auto ov_ws = createOpenSslWsConnection();
    E2E_CHECK(ov_ws->connect({relay_url, received_rotate.next_room_id,
                              received_rotate.next_room_token, parsed_uri.value().admit_hex64,
                              "client", true}).ok());

    bool sent_ov_ik = false, got_ov_pong = false, got_post_rotate_ack = false;
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline && !got_post_rotate_ack) {
        daemon_srv.runOnce(10);
        if (ik_ws) ik_ws->step();
        ov_ws->step();
        if (ov_ws->state() == WsConnState::Open && !sent_ov_ik) {
            E2E_CHECK(ov_ws->sendBinary(ov_noise->startIK().value()));
            sent_ov_ik = true;
        }
        for (const auto &ev : ov_ws->drainEvents()) {
            E2E_CHECK(ev.kind != WsEvent::Kind::Closed);
            if (ev.kind != WsEvent::Kind::BinaryMessage) continue;
            auto st = ov_noise->handleOuterMessage(ev.payload).value();
            if (st.handshake_completed) {
                auto ping = encodePingBridge(888).value();
                E2E_CHECK(ov_ws->sendBinary(ov_noise->encryptInnerFrame(ping).value()));
            }
            if (!st.inner_frame) continue;
            auto f = decodeRemoteFrameBridge(*st.inner_frame).value();
            if (const auto *pong = std::get_if<proto::PongFrame>(&f)) {
                if (pong->nonce == 888 && !got_ov_pong) {
                    got_ov_pong = true;
                    ik_ws->close();
                    ik_ws.reset();
                    const std::string cmd2 = "POST_ROTATE_OK\r\n";
                    auto inp2 = encodePaneInputBridge(
                        pane_id, client_inst, 2,
                        {reinterpret_cast<const uint8_t *>(cmd2.data()), cmd2.size()}).value();
                    E2E_CHECK(ov_ws->sendBinary(ov_noise->encryptInnerFrame(inp2).value()));
                }
            } else if (const auto *ack = std::get_if<proto::InputAckFrame>(&f)) {
                if (ack->last_applied_input_seq == 2) got_post_rotate_ack = true;
            }
        }
    }
    E2E_CHECK(got_ov_pong && got_post_rotate_ack);
    E2E_CHECK(raw_pty != nullptr && raw_pty->cols_ == 52 && raw_pty->rows_ == 28);
    ov_ws->close();
}

void runClientBeforeHostNoiseIkRetransmitE2E() {
    E2E_CHECK(proto::ensureCryptoInit().ok());
    TempDir td;
    E2E_CHECK(!td.dir.empty());

    proto::SecureBytes admit_key(32);
    randombytes_buf(admit_key.data(), admit_key.size());
    const std::string admit_hex = proto::admitKeyToBearerHex(admit_key.span()).value();

    relay::RelayConfig rcfg;
    rcfg.bind_host = "127.0.0.1";
    rcfg.port = 0;
    rcfg.admission_key = admit_hex;
    relay::RelayServer relay_srv(rcfg, nullptr, [](std::string_view) {});
    E2E_CHECK(relay_srv.start());
    const std::string relay_url = "ws://127.0.0.1:" + std::to_string(relay_srv.boundPort());

    std::thread relay_thread([&]() { relay_srv.run(); });
    struct RelayStopper {
        std::thread &th;
        relay::RelayServer &srv;
        ~RelayStopper() {
            srv.requestStop();
            if (th.joinable()) th.join();
            srv.stop();
        }
    } relay_guard{relay_thread, relay_srv};

    const std::string pd_path = td.dir + "/paired.json";
    const std::string env_path = td.dir + "/relay.env";
    const std::string key_path = td.dir + "/host.key";
    // Start daemon with NO paired devices so the host has NOT joined the relay room yet.
    E2E_CHECK(writePrivateFile(pd_path, "{\"version\":1,\"revision\":0,\"devices\":[]}"));
    E2E_CHECK(writePrivateFile(
        env_path, "GHOSTTY_UNION_RELAY_URL=" + relay_url + "\n"
                  "GHOSTTY_UNION_RELAY_ADMISSION_KEY=" + admit_hex + "\n"));

    const uint64_t start_epoch = 500001;
    std::atomic<int64_t> fake_utc{
        static_cast<int64_t>(start_epoch * proto::kRoomEpochSeconds + 60)};

    DaemonServerOptions dopts;
    dopts.paths.socket_path = td.dir + "/daemon.sock";
    dopts.paths.paired_devices_path = pd_path;
    dopts.paths.relay_env_path = env_path;
    dopts.paths.host_key_path = key_path;
    dopts.allow_loopback_ws = true;
    dopts.clock_fn = [&]() { return fake_utc.load(); };
    dopts.pty_factory = [&]() -> std::unique_ptr<IPtyHost> {
        return std::make_unique<EchoMockPty>();
    };
    dopts.log_sink = [](std::string_view) {};

    DaemonServer daemon_srv(std::move(dopts));
    E2E_CHECK(daemon_srv.start().ok());

    const std::string pane_id = "99999999-2222-4333-8444-555555555555";
    const std::string client_inst = "bbbbbbbb-cccc-4ddd-8eee-ffffffffffff";
    E2E_CHECK(daemon_srv.sessionStore().spawnPane(proto::LocalSpawnPaneFrame{
        pane_id, "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    (void)daemon_srv.sessionStore().applyLocalWorkspaceLayout(proto::LocalWorkspaceLayoutFrame{
        {proto::TabLayoutEntry{"tab-agy", "Agent", 0u, {pane_id}}}
    });
    (void)daemon_srv.sessionStore().pollAllPtys();

    proto::LocalPairControlFrame pub_req;
    pub_req.op = proto::PairControlOp::StartPair;
    pub_req.device_id = "probe-pub-lookup";
    pub_req.device_name = "Pub Lookup";
    auto pub_reply = daemon_srv.relayBridge()->startPairing(pub_req);
    E2E_CHECK(pub_reply.ok());
    const std::string host_pub_b64 = pub_reply.value().static_pubkey_b64url;
    daemon_srv.relayBridge()->cancelPairing();

    proto::SecureBytes room_secret(32);
    randombytes_buf(room_secret.data(), room_secret.size());
    const std::string room_secret_b64 = proto::base64UrlEncodeNoPad(room_secret.span()).value();
    auto mob_kp = generateClientKeypairBridge().value();
    auto room = deriveRoomBridge(room_secret_b64, start_epoch).value();

    // 1. Client connects to relay room BEFORE host joins.
    auto ik_noise = MobileNoiseSession::create(mob_kp.private_key_b64url, host_pub_b64).value();
    auto ik_ws = createOpenSslWsConnection();
    E2E_CHECK(ik_ws->connect({relay_url, room.room_id, room.room_token, admit_hex, "client", true}).ok());

    auto open_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < open_deadline && ik_ws->state() != WsConnState::Open) {
        daemon_srv.runOnce(10);
        ik_ws->step();
    }
    E2E_CHECK(ik_ws->state() == WsConnState::Open);

    // 2. Send initial Noise_IK Msg 1 while host is absent; stateless relay drops it.
    E2E_CHECK(ik_ws->sendBinary(ik_noise->startIK().value()));
    auto drop_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
    while (std::chrono::steady_clock::now() < drop_deadline) {
        daemon_srv.runOnce(10);
        ik_ws->step();
        for (const auto &ev : ik_ws->drainEvents()) {
            E2E_CHECK(ev.kind != WsEvent::Kind::BinaryMessage);
            E2E_CHECK(ev.kind != WsEvent::Kind::Closed);
        }
    }

    // 3. Second probe tick before host arrives cleanly replaces ik_client_handshake_.
    E2E_CHECK(ik_ws->sendBinary(ik_noise->startIK().value()));

    // 4. Bring host online in the exact same room (reproduces archlaptop joining after phone).
    E2E_CHECK(writePrivateFile(
        pd_path, makePairedJson("android-phone-late", "Pixel Late",
                                mob_kp.public_key_b64url, room_secret_b64, relay_url)));
    daemon_srv.relayBridge()->reloadPairedDevices(loadPairedDevicesReadOnly(pd_path, true).value());
    E2E_CHECK(daemon_srv.relayBridge()->startHandoff().ok());

    auto host_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < host_deadline &&
           daemon_srv.relayBridge()->readyConnectionCount() == 0) {
        daemon_srv.runOnce(10);
        ik_ws->step();
    }
    E2E_CHECK(daemon_srv.relayBridge()->readyConnectionCount() > 0);

    // 5. Retransmit Noise_IK Msg 1 on the SAME open WebSocket -> full session succeeds.
    E2E_CHECK(ik_ws->sendBinary(ik_noise->startIK().value()));

    TerminalBridge terminal;
    E2E_CHECK(terminal.initialize(80, 24).ok());
    MobileSnapshotAssembler snap_asm;
    bool handshake_done = false, got_pong = false, got_ws = false, sent_attach = false;
    bool got_lease = false, sent_input = false, got_ack = false, got_output = false;

    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline &&
           !(handshake_done && got_pong && got_ws && got_lease && got_ack && got_output)) {
        daemon_srv.runOnce(10);
        ik_ws->step();
        for (const auto &ev : ik_ws->drainEvents()) {
            E2E_CHECK(ev.kind != WsEvent::Kind::Closed);
            if (ev.kind != WsEvent::Kind::BinaryMessage) continue;
            auto st = ik_noise->handleOuterMessage(ev.payload).value();
            if (st.handshake_completed && !handshake_done) {
                handshake_done = true;
                auto ping = encodePingBridge(909).value();
                E2E_CHECK(ik_ws->sendBinary(ik_noise->encryptInnerFrame(ping).value()));
            }
            if (!st.inner_frame) continue;
            auto f = decodeRemoteFrameBridge(*st.inner_frame).value();
            if (const auto *ws = std::get_if<proto::WorkspaceStateFrame>(&f)) {
                if (!ws->panes.empty() && ws->panes[0].pane_id == pane_id &&
                    ws->panes[0].foreground_process == "agy") {
                    got_ws = true;
                }
            } else if (const auto *pong = std::get_if<proto::PongFrame>(&f)) {
                if (pong->nonce == 909 && !sent_attach) {
                    got_pong = true;
                    sent_attach = true;
                    auto att = encodePaneAttachBridge(pane_id, 0, client_inst, false).value();
                    E2E_CHECK(ik_ws->sendBinary(ik_noise->encryptInnerFrame(att).value()));
                    auto lease = encodeLeaseAcquireBridge(pane_id, 1, 52, 28, true).value();
                    E2E_CHECK(ik_ws->sendBinary(ik_noise->encryptInnerFrame(lease).value()));
                }
            } else if (const auto *ls = std::get_if<proto::LeaseStateFrame>(&f)) {
                if (ls->holder == proto::LeaseHolder::Mobile && !sent_input) {
                    got_lease = true;
                    sent_input = true;
                    const std::string cmd = "CLIENT_FIRST_OK\r\n";
                    auto inp = encodePaneInputBridge(
                        pane_id, client_inst, 1,
                        {reinterpret_cast<const uint8_t *>(cmd.data()), cmd.size()}).value();
                    E2E_CHECK(ik_ws->sendBinary(ik_noise->encryptInnerFrame(inp).value()));
                }
            } else if (const auto *ack = std::get_if<proto::InputAckFrame>(&f)) {
                if (ack->last_applied_input_seq == 1) got_ack = true;
            } else if (const auto *d = std::get_if<proto::PaneDeltaFrame>(&f)) {
                auto plain = decompressDeltaBridge(d->data, static_cast<uint8_t>(d->codec)).value();
                E2E_CHECK(terminal.feedVtBytes(plain).ok());
                if (extractText(terminal.packRenderFrame().value()).find("CLIENT_FIRST_OK") !=
                    std::string::npos) {
                    got_output = true;
                }
            } else if (const auto *sb = std::get_if<proto::PaneSnapshotBeginFrame>(&f)) {
                E2E_CHECK(snap_asm.begin(*sb).ok());
            } else if (const auto *sc = std::get_if<proto::PaneSnapshotChunkFrame>(&f)) {
                E2E_CHECK(snap_asm.feedChunk(*sc).ok());
            } else if (const auto *se = std::get_if<proto::PaneSnapshotEndFrame>(&f)) {
                auto done = snap_asm.finish(*se).value();
                if (done.format == proto::SnapshotFormat::GhosttySnapshot) {
                    E2E_CHECK(terminal.applyBinarySnapshot(done.payload).ok());
                } else {
                    E2E_CHECK(terminal.applyFormatterSnapshot(done.payload, 80, 24).ok());
                }
            }
        }
    }
    E2E_CHECK(handshake_done && got_pong && got_ws && got_lease && got_ack && got_output);
    ik_ws->close();
    for (int i = 0; i < 10; ++i) daemon_srv.runOnce(10);

    // 6. Stale-Msg-2 RTT-collision recovery: two startIK() calls + bogus Msg 2 failure + third startIK() succeeds.
    auto retry_noise = MobileNoiseSession::create(mob_kp.private_key_b64url, host_pub_b64).value();
    auto retry_ws = createOpenSslWsConnection();
    E2E_CHECK(retry_ws->connect({relay_url, room.room_id, room.room_token, admit_hex, "client", true}).ok());

    auto retry_open = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < retry_open && retry_ws->state() != WsConnState::Open) {
        daemon_srv.runOnce(10);
        retry_ws->step();
    }
    E2E_CHECK(retry_ws->state() == WsConnState::Open);

    E2E_CHECK(retry_noise->startIK().ok());
    E2E_CHECK(retry_noise->startIK().ok());
    std::vector<uint8_t> bogus_msg2(49, 0xAB);
    bogus_msg2[0] = 0x02;
    E2E_CHECK(!retry_noise->handleOuterMessage(bogus_msg2).ok());
    E2E_CHECK(retry_ws->sendBinary(retry_noise->startIK().value()));

    bool recovered_handshake = false;
    auto recover_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < recover_deadline && !recovered_handshake) {
        daemon_srv.runOnce(10);
        retry_ws->step();
        for (const auto &ev : retry_ws->drainEvents()) {
            E2E_CHECK(ev.kind != WsEvent::Kind::Closed);
            if (ev.kind != WsEvent::Kind::BinaryMessage) continue;
            auto st = retry_noise->handleOuterMessage(ev.payload);
            if (st.ok() && st.value().handshake_completed) recovered_handshake = true;
        }
    }
    E2E_CHECK(recovered_handshake);
    retry_ws->close();
}

} // namespace

int main() {
    runThreeTierLoopbackE2E();
    runClientBeforeHostNoiseIkRetransmitE2E();
    if (g_failures > 0) {
        std::cerr << "android_e2e_test FAILED (" << g_failures << " failures)\n";
        return 1;
    }
    std::cout << "android_e2e_test PASSED\n";
    return 0;
}
