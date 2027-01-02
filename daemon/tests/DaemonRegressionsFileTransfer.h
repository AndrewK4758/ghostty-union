#pragma once

#include "DaemonRegressionsDirect.h"
#include "DaemonTestUtil.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "ghostty_union_daemon/DaemonServer.h"
#include "ghostty_union_daemon/RemoteFileTransfer.h"
#include "ghostty_union_proto/ZlibCodec.h"

namespace ghostty_union::daemon::test {

inline void testRemoteFileTransferPolicyAndManager() {
    TempDir td("gu-rft");
    const std::string home = "/home/tester";

    // Secret deny-list checks across POSIX and Windows path formats.
    DAEMON_CHECK(isDeniedRemoteFilePath("/home/tester/.ssh/id_rsa", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/home/tester/.gnupg/secring.gpg", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/home/tester/.aws/credentials", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/home/tester/.config/ghostty-union/relay.env", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/home/tester/.config/ghostty-union/daemon-identity.key", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/home/tester/.config/ghostty-union/paired-devices.json", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/srv/app/.env", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/srv/app/.env.production", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/srv/app/.secrets.env", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/srv/app/server.pem", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/etc/shadow", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("C:\\Users\\tester\\.ssh\\id_ed25519", "C:\\Users\\tester"));
    DAEMON_CHECK(!isDeniedRemoteFilePath("/home/tester/Desktop/report.html", home));
    DAEMON_CHECK(!isDeniedRemoteFilePath("/home/tester/docs/notes.md", home));

    // Safe regular file + relative path + :line:col suffix + MIME inference.
    const std::string html_body = "<html><body><h1>Report</h1><p>" + std::string(400, 'x') + "</p></body></html>";
    const std::string html_path = td.path() + "/report.html";
    DAEMON_CHECK(writeFileWithMode(html_path, html_body, 0644));

    auto r_rel = resolveAndReadRemoteFile("./report.html:12:3", td.path());
    DAEMON_CHECK(r_rel.ok());
    if (r_rel.ok()) {
        DAEMON_CHECK_EQ(r_rel.value().filename, "report.html");
        DAEMON_CHECK_EQ(r_rel.value().mime_type, "text/html");
        DAEMON_CHECK_EQ(r_rel.value().bytes.size(), html_body.size());
    }

#ifndef _WIN32
    // Symlink pointing to denied basename (relay.env) MUST fail closed.
    const std::string secret_path = td.path() + "/relay.env";
    DAEMON_CHECK(writeFileWithMode(secret_path, "KEY=123\n", 0600));
    const std::string sym_to_secret = td.path() + "/innocent.html";
    DAEMON_CHECK(::symlink(secret_path.c_str(), sym_to_secret.c_str()) == 0);
    auto r_sym = resolveAndReadRemoteFile(sym_to_secret, td.path());
    DAEMON_CHECK(!r_sym.ok() && r_sym.code() == proto::ErrorCode::AuthRejected);

    // Directory and FIFO MUST fail closed.
    DAEMON_CHECK(!resolveAndReadRemoteFile(td.path(), td.path()).ok());
    const std::string fifo_path = td.path() + "/pipe.txt";
    DAEMON_CHECK(::mkfifo(fifo_path.c_str(), 0600) == 0);
    DAEMON_CHECK(!resolveAndReadRemoteFile(fifo_path, td.path()).ok());
#else
    DAEMON_CHECK(!resolveAndReadRemoteFile(td.path(), td.path()).ok());
#endif

    // Oversized > 16 MiB file MUST fail closed.
    const std::string big_path = td.path() + "/huge.bin";
    {
        std::ofstream ofs(big_path, std::ios::binary | std::ios::trunc);
        ofs.seekp(static_cast<std::streamoff>(proto::kMaxRemoteFileBytes));
        ofs.put('\0');
    }
    auto r_big = resolveAndReadRemoteFile(big_path, td.path());
    DAEMON_CHECK(!r_big.ok() && r_big.code() == proto::ErrorCode::FrameTooLarge);

    // Ack-paced manager round-trip + owner mismatch check.
    RemoteFileTransferManager mgr;
    auto offer = mgr.startTransfer("dev-a", 99, html_path, "", 1000);
    DAEMON_CHECK(offer.ok());
    if (offer.ok()) {
        DAEMON_CHECK_EQ(offer.value().filename, "report.html");
        DAEMON_CHECK(offer.value().codec == proto::CompressionCodec::Zlib);
        // Wrong device rejected.
        auto bad = mgr.handleAck("dev-b",
                                 proto::FileAckFrame{offer.value().transfer_id,
                                                     proto::FileAckStatus::Accept, 0, ""},
                                 1001);
        DAEMON_CHECK(bad.has_value() && std::holds_alternative<proto::ErrorFrame>(*bad));

        // Owning device receives chunk and completes.
        auto chunk_var = mgr.handleAck("dev-a",
                                       proto::FileAckFrame{offer.value().transfer_id,
                                                           proto::FileAckStatus::Accept, 0, ""},
                                       1002);
        DAEMON_CHECK(chunk_var.has_value() && std::holds_alternative<proto::FileChunkFrame>(*chunk_var));
        const auto &chunk = std::get<proto::FileChunkFrame>(*chunk_var);
        DAEMON_CHECK(chunk.is_last);
        auto done = mgr.handleAck("dev-a",
                                  proto::FileAckFrame{offer.value().transfer_id,
                                                      proto::FileAckStatus::Completed, 1, ""},
                                  1003);
        DAEMON_CHECK(!done.has_value());
        DAEMON_CHECK_EQ(mgr.activeTransferCount(), 0u);
    }

    // Opt-in gate on DaemonServer: allow_remote_file_open defaults to false.
    const std::string sock = td.path() + "/rt/daemon.sock";
    DaemonServerOptions dopts;
    dopts.paths.socket_path = sock;
    dopts.paths.paired_devices_path = td.path() + "/paired.json";
    dopts.paths.relay_env_path = td.path() + "/no-relay.env";
    dopts.paths.host_key_path = td.path() + "/host.key";
    DaemonServer server(std::move(dopts));
    DAEMON_CHECK(server.start().ok());
    LocalIpcTestClient cli;
    DAEMON_CHECK(cli.connectTo(sock));
    server.runOnce(10);
    // Sending LocalSendFile when no phone is connected returns clean InvalidState ErrorFrame.
    DAEMON_CHECK(cli.sendFrame(proto::LocalSendFileFrame{html_path, ""}));
    for (int i = 0; i < 5; ++i) server.runOnce(10);
    const auto reply = cli.recvFrame(300);
    DAEMON_CHECK(reply.has_value() && std::holds_alternative<proto::ErrorFrame>(*reply) &&
                 std::get<proto::ErrorFrame>(*reply).code == proto::ErrorCode::InvalidState);
    server.stop();
}

inline void testRemoteFileTransferEncryptedDirectAndRelay() {
    using namespace direct_detail;
    TempDir td("gu-rft-e2e");
    const std::string html_body = "<html><body><h1>E2E</h1>" + std::string(300, 'a') + "</body></html>";
    const std::string html_path = td.path() + "/e2e.html";
    DAEMON_CHECK(writeFileWithMode(html_path, html_body, 0644));

    // 1. DirectListener encrypted Noise_IK end-to-end test.
    {
        const std::string sock = td.path() + "/d.sock";
        const std::string pd = td.path() + "/d-paired.json";
        const std::string env = td.path() + "/d-relay.env";
        const std::string hk = td.path() + "/d-host.key";
        const auto phone_kp = proto::generateX25519Keypair().value();
        proto::Key32 secret{};
        randombytes_buf(secret.data(), secret.size());
        writePairedDevicesJson(pd, "dev-ft-direct", phone_kp.public_key, secret);

        DaemonServerOptions dopts;
        dopts.paths = {sock, pd, env, hk};
        dopts.direct_listen = "127.0.0.1:0";
        dopts.allow_remote_file_open = false;
        DaemonServer server(std::move(dopts));
        DAEMON_CHECK(server.start().ok());
        const uint16_t port = server.directListener()->boundPort();
        const proto::Key32 host_pub = loadPubkeyFromServer(hk);

        TestSock s = connectLoopback(port);
        DAEMON_CHECK(s != kInvalidTestSock);
        proto::NoisePeerSession mob(proto::NoiseRole::Initiator, phone_kp, {host_pub});
        DAEMON_CHECK(sendFramed(s, mob.startIK(host_pub).value()));
        std::vector<uint8_t> m2;
        DAEMON_CHECK(recvFramed(s, m2, &server));
        DAEMON_CHECK(mob.handleOuterMessage(m2).ok());
        // Send confirming Ping so responder promotes pending_transport_ -> active_transport_.
        DAEMON_CHECK(sendFramed(
            s, mob.encryptTransport(proto::encodeFrame(proto::PingFrame{77}).value()).value()));
        DAEMON_CHECK(pumpUntil(server, [&]() {
            return server.directListener()->hasConnectedDevice("dev-ft-direct");
        }));

        auto recvNextNonWs = [&](proto::NoisePeerSession &sess, TestSock sock_fd) -> std::optional<proto::FrameVariant> {
            for (int tries = 0; tries < 20; ++tries) {
                std::vector<uint8_t> outer;
                if (!recvFramed(sock_fd, outer, &server)) return std::nullopt;
                auto dec_out = sess.handleOuterMessage(outer);
                if (!dec_out || !dec_out.value().inner_frame_bytes) continue;
                auto dec_in = proto::decodeFrame(*dec_out.value().inner_frame_bytes);
                if (!dec_in) return std::nullopt;
                if (std::holds_alternative<proto::WorkspaceStateFrame>(dec_in.value()) ||
                    std::holds_alternative<proto::PongFrame>(dec_in.value())) {
                    continue;
                }
                return std::move(dec_in.value());
            }
            return std::nullopt;
        };

        // Opt-in default false: FileOpenRequest (0x12) reaches DaemonServer and returns disabled error.
        const proto::FileOpenRequestFrame req{"", html_path, 7};
        DAEMON_CHECK(sendFramed(s, mob.encryptTransport(proto::encodeFrame(req).value()).value()));
        auto err_resp = recvNextNonWs(mob, s);
        DAEMON_CHECK(err_resp.has_value() && std::holds_alternative<proto::ErrorFrame>(*err_resp) &&
                     std::get<proto::ErrorFrame>(*err_resp).reason == "remote_file_open_disabled");

        // Enable allow_remote_file_open via LocalConfigUpdateFrame and pull file end-to-end.
        LocalIpcTestClient cli;
        DAEMON_CHECK(cli.connectTo(sock));
        server.runOnce(10);
        proto::LocalConfigUpdateFrame cfg;
        cfg.direct_listen = "127.0.0.1:0";
        cfg.allow_remote_file_open = true;
        DAEMON_CHECK(cli.sendFrame(cfg));
        for (int i = 0; i < 5; ++i) server.runOnce(5);

        DAEMON_CHECK(sendFramed(s, mob.encryptTransport(proto::encodeFrame(req).value()).value()));
        auto offer_var = recvNextNonWs(mob, s);
        DAEMON_CHECK(offer_var.has_value() && std::holds_alternative<proto::FileOfferFrame>(*offer_var));
        if (offer_var && std::holds_alternative<proto::FileOfferFrame>(*offer_var)) {
            const auto &offer = std::get<proto::FileOfferFrame>(*offer_var);
            DAEMON_CHECK_EQ(offer.filename, "e2e.html");
            DAEMON_CHECK_EQ(offer.request_id, 7u);
            const proto::FileAckFrame accept{offer.transfer_id, proto::FileAckStatus::Accept, 0, ""};
            DAEMON_CHECK(sendFramed(s, mob.encryptTransport(proto::encodeFrame(accept).value()).value()));
            auto chunk_var = recvNextNonWs(mob, s);
            DAEMON_CHECK(chunk_var.has_value() && std::holds_alternative<proto::FileChunkFrame>(*chunk_var));
            if (chunk_var && std::holds_alternative<proto::FileChunkFrame>(*chunk_var)) {
                const auto &chunk = std::get<proto::FileChunkFrame>(*chunk_var);
                DAEMON_CHECK(chunk.is_last);
                const proto::FileAckFrame done{offer.transfer_id, proto::FileAckStatus::Completed, 1, ""};
                DAEMON_CHECK(sendFramed(s, mob.encryptTransport(proto::encodeFrame(done).value()).value()));
                for (int i = 0; i < 10; ++i) server.runOnce(5);
            }
        }
        testCloseSock(s);
        server.stop();
    }

    // 2. RelayBridge encrypted Noise_IK LocalSendFile (0x87) push while allow_remote_file_open=false.
    {
        const std::string sock = td.path() + "/r.sock";
        const std::string pd = td.path() + "/r-paired.json";
        const std::string env = td.path() + "/r-relay.env";
        const std::string hk = td.path() + "/r-host.key";
        const std::string hex64(64, 'e');
        DAEMON_CHECK(writeFileWithMode(
            env,
            "GHOSTTY_UNION_RELAY_URL=wss://relay.example.com/v1/relay\n"
            "GHOSTTY_UNION_RELAY_ADMISSION_KEY=" + hex64 + "\n",
            0600));

        const auto phone_kp = proto::generateX25519Keypair().value();
        proto::Key32 secret{};
        randombytes_buf(secret.data(), secret.size());
        writePairedDevicesJson(pd, "dev-ft-relay", phone_kp.public_key, secret);

        std::shared_ptr<MockWsState> ws_state;
        int64_t now_s = 1000;
        DaemonServerOptions dopts;
        dopts.paths = {sock, pd, env, hk};
        dopts.auto_standby_on_start = true;
        dopts.allow_remote_file_open = false;
        dopts.clock_fn = [&]() { return now_s; };
        dopts.steady_clock_fn = [&]() { return now_s; };
        dopts.ws_factory = [&]() {
            ws_state = std::make_shared<MockWsState>();
            return std::make_unique<MockWsConnection>(ws_state);
        };
        DaemonServer server(std::move(dopts));
        DAEMON_CHECK(server.start().ok());
        DAEMON_CHECK(ws_state != nullptr);
        const proto::Key32 host_pub = loadPubkeyFromServer(hk);

        auto drainNextNonWs = [&](proto::NoisePeerSession &sess) -> std::optional<proto::FrameVariant> {
            while (!ws_state->outbound.empty()) {
                auto outer = std::move(ws_state->outbound.front());
                ws_state->outbound.pop_front();
                auto dec_out = sess.handleOuterMessage(outer);
                if (!dec_out || !dec_out.value().inner_frame_bytes) return std::nullopt;
                auto dec_in = proto::decodeFrame(*dec_out.value().inner_frame_bytes);
                if (!dec_in) return std::nullopt;
                if (std::holds_alternative<proto::WorkspaceStateFrame>(dec_in.value()) ||
                    std::holds_alternative<proto::PongFrame>(dec_in.value())) {
                    continue;
                }
                return std::move(dec_in.value());
            }
            return std::nullopt;
        };

        // Complete Noise_IK handshake over mock WebSocket (preserving transport nonce order).
        proto::NoisePeerSession mob(proto::NoiseRole::Initiator, phone_kp, {host_pub});
        ws_state->injectBinary(mob.startIK(host_pub).value());
        server.runOnce(0);
        DAEMON_CHECK(!ws_state->outbound.empty());
        const auto m2 = ws_state->outbound.front();
        ws_state->outbound.pop_front();
        DAEMON_CHECK(mob.handleOuterMessage(m2).ok());
        // Send confirming Ping so responder promotes pending_transport_ -> active_transport_.
        ws_state->injectBinary(
            mob.encryptTransport(proto::encodeFrame(proto::PingFrame{88}).value()).value());
        server.runOnce(5);
        // Decrypt and discard initial WorkspaceState / Pong while advancing rx nonce.
        DAEMON_CHECK(!drainNextNonWs(mob).has_value());

        // Push file via LocalSendFile (0x87) even with allow_remote_file_open == false.
        LocalIpcTestClient cli;
        DAEMON_CHECK(cli.connectTo(sock));
        server.runOnce(10);
        DAEMON_CHECK(cli.sendFrame(proto::LocalSendFileFrame{html_path, "dev-ft-relay"}));
        for (int i = 0; i < 8; ++i) server.runOnce(5);

        const auto local_ack = cli.recvFrame(300);
        DAEMON_CHECK(local_ack.has_value() && std::holds_alternative<proto::LocalSendFileFrame>(*local_ack));

        auto offer_dec = drainNextNonWs(mob);
        DAEMON_CHECK(offer_dec.has_value() && std::holds_alternative<proto::FileOfferFrame>(*offer_dec));
        if (offer_dec && std::holds_alternative<proto::FileOfferFrame>(*offer_dec)) {
            const auto &offer = std::get<proto::FileOfferFrame>(*offer_dec);
            DAEMON_CHECK_EQ(offer.filename, "e2e.html");

            const proto::FileAckFrame accept{offer.transfer_id, proto::FileAckStatus::Accept, 0, ""};
            ws_state->injectBinary(mob.encryptTransport(proto::encodeFrame(accept).value()).value());
            server.runOnce(5);
            auto chunk_dec = drainNextNonWs(mob);
            DAEMON_CHECK(chunk_dec.has_value() && std::holds_alternative<proto::FileChunkFrame>(*chunk_dec));
            if (chunk_dec && std::holds_alternative<proto::FileChunkFrame>(*chunk_dec)) {
                DAEMON_CHECK(std::get<proto::FileChunkFrame>(*chunk_dec).is_last);
            }

            const proto::FileAckFrame done{offer.transfer_id, proto::FileAckStatus::Completed, 1, ""};
            ws_state->injectBinary(mob.encryptTransport(proto::encodeFrame(done).value()).value());
            server.runOnce(5);
        }
        server.stop();
    }
}

} // namespace ghostty_union::daemon::test
