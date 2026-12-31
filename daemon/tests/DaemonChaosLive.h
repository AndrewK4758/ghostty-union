#pragma once

#include "DaemonTestUtil.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <vector>

#include "ghostty_union_daemon/DaemonServer.h"
#include "ghostty_union_daemon/PairedDevicesStore.h"
#include "ghostty_union_daemon/WsClient.h"
#include "ghostty_union_proto/NoiseSession.h"
#include "ghostty_union_proto/PairingUri.h"

#ifdef GHOSTTY_UNION_HAS_RELAY_LIB
#include "../../relay/src/relay_server.h"
#endif

namespace ghostty_union::daemon::test {

inline void runRealWsRoundTripAgainstRelay(const std::string &relay_url,
                                           const proto::SecureBytes &admit_key,
                                           bool allow_loopback_ws,
                                           std::string_view label) {
    TempDir td("gu-rt");
    MockPtyHost *raw_pty = nullptr;
    const auto host_kp = loadOrCreateHostIdentityKey(td.path() + "/host.key").value();
    const auto mob_kp = proto::generateX25519Keypair().value();

    PairedDeviceRecord dev;
    dev.device_id = "mobile-e2e";
    dev.device_name = "E2E Phone";
    dev.static_pubkey = mob_kp.public_key;
    randombytes_buf(dev.room_derivation_secret.data(), dev.room_derivation_secret.size());
    dev.relay_url = relay_url;

    const std::string pd_path = td.path() + "/paired.json";
    DAEMON_CHECK(writeFileWithMode(pd_path, makePairedDevicesJson({dev}, 1), 0600));
    const auto admit_hex = proto::admitKeyToBearerHex(admit_key.span()).value();
    const std::string env_path = td.path() + "/relay.env";
    DAEMON_CHECK(writeFileWithMode(
        env_path,
        "GHOSTTY_UNION_RELAY_URL=" + relay_url + "\n"
        "GHOSTTY_UNION_RELAY_ADMISSION_KEY=" + admit_hex + "\n",
        0600));

    DaemonServerOptions opts;
    opts.paths.socket_path = td.path() + "/daemon.sock";
    opts.paths.paired_devices_path = pd_path;
    opts.paths.relay_env_path = env_path;
    opts.paths.host_key_path = td.path() + "/host.key";
    opts.allow_loopback_ws = allow_loopback_ws;
    opts.pty_factory = [&]() -> std::unique_ptr<IPtyHost> {
        auto m = std::make_unique<MockPtyHost>();
        raw_pty = m.get();
        return m;
    };
    opts.log_sink = [](std::string_view) {};

    DaemonServer server(std::move(opts));
    DAEMON_CHECK(server.start().ok());

    auto sp = server.sessionStore().spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24});
    DAEMON_CHECK(sp.ok() && raw_pty != nullptr);
    raw_pty->pushOutput("RELAY_HELLO_WORLD\r\n");
    (void)server.sessionStore().pollAllPtys();

    DAEMON_CHECK(server.relayBridge()->startHandoff("mobile-e2e").ok());

    const uint64_t epoch = server.relayBridge()->currentEpochForDevice("mobile-e2e");
    const auto derived = proto::deriveRoom(dev.room_derivation_secret, epoch).value();

    auto client_ws = createOpenSslWsConnection();
    WsConnectParams cp{relay_url, derived.room_id, derived.room_token,
                       admit_hex, "client", allow_loopback_ws};
    DAEMON_CHECK(client_ws->connect(std::move(cp)).ok());

    proto::NoisePeerSession client_noise(proto::NoiseRole::Initiator, mob_kp, {host_kp.public_key});
    bool sent_ik = false;
    bool sent_attach_lease_input = false;
    bool got_delta = false;
    bool got_input_ack = false;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (std::chrono::steady_clock::now() < deadline && !(got_delta && got_input_ack)) {
        server.runOnce(15);
        client_ws->step();
        if (client_ws->state() == WsConnState::Open && !sent_ik &&
            server.relayBridge()->readyConnectionCount() > 0) {
            auto msg1 = client_noise.startIK(host_kp.public_key);
            DAEMON_CHECK(msg1.ok());
            DAEMON_CHECK(client_ws->sendBinary(msg1.value()));
            sent_ik = true;
        }
        for (const auto &ev : client_ws->drainEvents()) {
            if (ev.kind == WsEvent::Kind::Closed) {
                std::cerr << "daemon_chaos_test (" << label << "): ws closed code="
                          << ev.close_code << " http=" << ev.http_status
                          << " detail=" << ev.detail << "\n";
                break;
            }
            if (ev.kind != WsEvent::Kind::BinaryMessage) continue;
            auto hr = client_noise.handleOuterMessage(ev.payload);
            DAEMON_CHECK(hr.ok());
            if (hr.ok() && hr.value().handshake_completed && !sent_attach_lease_input) {
                auto send_mob = [&](const proto::FrameVariant &f) {
                    auto enc = proto::encodeFrame(f);
                    DAEMON_CHECK(enc.ok());
                    auto out = client_noise.encryptTransport(enc.value());
                    DAEMON_CHECK(out.ok());
                    DAEMON_CHECK(client_ws->sendBinary(out.value()));
                };
                send_mob(proto::PaneAttachFrame{
                    std::string(kTestPaneUuid1), 0, GHOSTTY_VT_VERSION,
                    proto::kCodecBitRaw | proto::kCodecBitZlib,
                    std::string(kTestClientInst1), false, 0});
                send_mob(proto::LeaseAcquireFrame{std::string(kTestPaneUuid1), 1, 60, 20, true});
                send_mob(proto::PaneInputFrame{
                    std::string(kTestPaneUuid1), std::string(kTestClientInst1), 1,
                    {'l', 's', '\n'}});
                sent_attach_lease_input = true;
            }
            if (hr.ok() && hr.value().inner_frame_bytes.has_value()) {
                auto dec = proto::decodeFrame(*hr.value().inner_frame_bytes);
                if (!dec) continue;
                if (std::holds_alternative<proto::PaneDeltaFrame>(dec.value())) {
                    got_delta = true;
                } else if (const auto *ack = std::get_if<proto::InputAckFrame>(&dec.value())) {
                    if (ack->last_applied_input_seq == 1) got_input_ack = true;
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    DAEMON_CHECK(got_delta);
    DAEMON_CHECK(got_input_ack);
    const std::string written(raw_pty->written_bytes.begin(), raw_pty->written_bytes.end());
    DAEMON_CHECK_EQ(written, "ls\n");
    client_ws->close();
    server.stop();
    std::cout << "daemon_chaos_test: " << label << " round-trip verified\n";
}

inline void testLoopbackRelayAndLiveCloudRun() {
#ifdef GHOSTTY_UNION_HAS_RELAY_LIB
    {
        proto::SecureBytes admit(32);
        randombytes_buf(admit.data(), admit.size());
        const auto admit_hex = proto::admitKeyToBearerHex(admit.span()).value();

        relay::RelayConfig rcfg;
        rcfg.bind_host = "127.0.0.1";
        rcfg.port = 0;
        rcfg.admission_key = admit_hex;
        relay::RelayServer relay_srv(rcfg, {}, [](std::string_view) {});
        DAEMON_CHECK(relay_srv.start());
        const uint16_t port = relay_srv.boundPort();
        std::thread relay_thread([&]() { relay_srv.run(); });
        runRealWsRoundTripAgainstRelay(
            "ws://127.0.0.1:" + std::to_string(port) + "/v1/relay",
            admit, true, "loopback-relay");

        // Verify real OpenSSL WebSocket Ping/Pong round-trip against RelayServer (no ws_protocol_error).
        {
            proto::Key32 room_sec{};
            randombytes_buf(room_sec.data(), room_sec.size());
            const auto derived = proto::deriveRoom(room_sec, 1).value();
            auto ws = createOpenSslWsConnection();
            WsConnectParams wp{"ws://127.0.0.1:" + std::to_string(port) + "/v1/relay",
                               derived.room_id, derived.room_token, admit_hex, "host", true};
            DAEMON_CHECK(ws->connect(std::move(wp)).ok());
            const uint8_t ping_payload[8]{0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
            bool sent_ping = false;
            bool got_pong = false;
            bool saw_closed = false;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (std::chrono::steady_clock::now() < deadline && !got_pong && !saw_closed) {
                ws->step();
                if (ws->state() == WsConnState::Open && !sent_ping) {
                    DAEMON_CHECK(ws->sendPing(ping_payload));
                    sent_ping = true;
                }
                for (const auto &ev : ws->drainEvents()) {
                    if (ev.kind == WsEvent::Kind::Pong) {
                        got_pong = (ev.payload.size() == sizeof(ping_payload) &&
                                    std::equal(ev.payload.begin(), ev.payload.end(), ping_payload));
                    } else if (ev.kind == WsEvent::Kind::Closed) {
                        saw_closed = true;
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            DAEMON_CHECK(sent_ping && got_pong && !saw_closed);
            DAEMON_CHECK(ws->state() == WsConnState::Open);
            ws->close();
        }

        relay_srv.requestStop();
        relay_thread.join();
        relay_srv.stop();
    }
#endif

    const char *live_env = std::getenv("GHOSTTY_UNION_LIVE_RELAY_ENV_PATH");
    if (!live_env || live_env[0] == '\0' || !std::filesystem::exists(live_env)) {
        std::cout << "daemon_chaos_test: live Cloud Run check skipped (relay.env absent)\n";
        return;
    }
    auto cfg = loadRelayEnvReadOnly(live_env, false);
    if (!cfg || !cfg.value().has_value()) {
        std::cout << "daemon_chaos_test: live Cloud Run check skipped (relay.env unreadable)\n";
        return;
    }
    runRealWsRoundTripAgainstRelay(cfg.value()->relay_url, cfg.value()->admission_key,
                                   false, "live-cloud-run-wss");
}

} // namespace ghostty_union::daemon::test
