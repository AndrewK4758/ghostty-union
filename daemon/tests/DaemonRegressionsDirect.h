#pragma once

#include "DaemonTestUtil.h"

#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <sodium.h>

#include "ghostty_union_daemon/DaemonServer.h"
#include "ghostty_union_daemon/DirectListener.h"
#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/NoiseSession.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::daemon::test {

namespace direct_detail {

#ifdef _WIN32
using TestSock = SOCKET;
inline constexpr TestSock kInvalidTestSock = INVALID_SOCKET;
inline void testCloseSock(TestSock s) { if (s != INVALID_SOCKET) ::closesocket(s); }
inline int testSend(TestSock s, const uint8_t *buf, size_t len) {
    return ::send(s, reinterpret_cast<const char *>(buf), static_cast<int>(len), 0);
}
inline int testRecv(TestSock s, uint8_t *buf, size_t len) {
    return ::recv(s, reinterpret_cast<char *>(buf), static_cast<int>(len), 0);
}
#else
using TestSock = int;
inline constexpr TestSock kInvalidTestSock = -1;
inline void testCloseSock(TestSock s) { if (s >= 0) ::close(s); }
inline ssize_t testSend(TestSock s, const uint8_t *buf, size_t len) {
    return ::send(s, buf, len, 0);
}
inline ssize_t testRecv(TestSock s, uint8_t *buf, size_t len) {
    return ::recv(s, buf, len, 0);
}
#endif

inline TestSock connectLoopback(uint16_t port) {
#ifdef _WIN32
    WSADATA wsa{};
    (void)::WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    TestSock s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (s == kInvalidTestSock) return kInvalidTestSock;
    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(s, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) != 0) {
        testCloseSock(s);
        return kInvalidTestSock;
    }
#ifdef _WIN32
    DWORD rcv_ms = 20;
    (void)::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&rcv_ms), sizeof(rcv_ms));
#else
    struct timeval tv { 0, 20000 };
    (void)::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
    return s;
}

inline bool sendAll(TestSock s, const uint8_t *data, size_t len) {
    size_t off = 0;
    while (off < len) {
        const auto n = testSend(s, data + off, len - off);
        if (n <= 0) return false;
        off += static_cast<size_t>(n);
    }
    return true;
}

inline bool sendFramed(TestSock s, const std::vector<uint8_t> &outer) {
    uint8_t hdr[4]{
        static_cast<uint8_t>((outer.size() >> 24) & 0xFFu),
        static_cast<uint8_t>((outer.size() >> 16) & 0xFFu),
        static_cast<uint8_t>((outer.size() >> 8) & 0xFFu),
        static_cast<uint8_t>(outer.size() & 0xFFu),
    };
    return sendAll(s, hdr, 4) && sendAll(s, outer.data(), outer.size());
}

inline bool recvExact(TestSock s, uint8_t *out, size_t len, DaemonServer *srv = nullptr) {
    size_t off = 0;
    for (int tries = 0; tries < 200 && off < len; ++tries) {
        if (srv) srv->runOnce(5);
        const auto n = testRecv(s, out + off, len - off);
        if (n > 0) {
            off += static_cast<size_t>(n);
        } else if (n == 0) {
            return false;
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
    return off == len;
}

inline bool recvFramed(TestSock s, std::vector<uint8_t> &out, DaemonServer *srv = nullptr) {
    uint8_t hdr[4]{};
    if (!recvExact(s, hdr, 4, srv)) return false;
    const uint32_t len = (static_cast<uint32_t>(hdr[0]) << 24) |
                         (static_cast<uint32_t>(hdr[1]) << 16) |
                         (static_cast<uint32_t>(hdr[2]) << 8) |
                         static_cast<uint32_t>(hdr[3]);
    out.resize(len);
    return recvExact(s, out.data(), len, srv);
}

inline void writePairedDevicesJson(const std::string &path,
                                   const std::string &device_id,
                                   const proto::Key32 &pub_key,
                                   const proto::Key32 &room_secret) {
    auto pub_b64 = proto::base64UrlEncodeNoPad(pub_key).value();
    auto sec_b64 = proto::base64UrlEncodeNoPad(room_secret).value();
    std::string json =
        "{\n  \"version\": 1,\n  \"revision\": 1,\n  \"devices\": [\n    {\n"
        "      \"device_id\": \"" + device_id + "\",\n"
        "      \"device_name\": \"Direct Phone\",\n"
        "      \"static_pubkey_b64url\": \"" + pub_b64 + "\",\n"
        "      \"room_derivation_secret_b64url\": \"" + sec_b64 + "\",\n"
        "      \"relay_url\": \"wss://relay.example.com/v1/relay\",\n"
        "      \"paired_at_utc\": \"2027-01-01T00:00:00Z\"\n    }\n  ]\n}\n";
    DAEMON_CHECK(writeFileWithMode(path, json, 0600));
}

inline proto::Key32 loadPubkeyFromServer(const std::string &host_key_path) {
    return loadOrCreateHostIdentityKey(host_key_path).value().public_key;
}

inline bool pumpUntil(DaemonServer &srv, const std::function<bool()> &cond, int max_iters = 80) {
    for (int i = 0; i < max_iters; ++i) {
        if (cond()) return true;
        srv.runOnce(5);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return cond();
}

} // namespace direct_detail

inline void testDirectListenerSecurityAndRoundTrip() {
    using namespace direct_detail;
    TempDir td("gu-direct-test");
    const std::string sock_path = td.path() + "/daemon.sock";
    const std::string pd_path = td.path() + "/paired-devices.json";
    const std::string env_path = td.path() + "/relay.env";
    const std::string hk_path = td.path() + "/host.key";

    const auto phone_kp = proto::generateX25519Keypair().value();
    const auto rogue_kp = proto::generateX25519Keypair().value();
    proto::Key32 secret{};
    randombytes_buf(secret.data(), secret.size());
    writePairedDevicesJson(pd_path, "dev-direct", phone_kp.public_key, secret);

    int64_t clock_s = 1000;
    DaemonServerOptions opts;
    opts.paths = {sock_path, pd_path, env_path, hk_path};
    opts.allow_loopback_ws = true;
    opts.direct_listen = "127.0.0.1:0";
    opts.clock_fn = [&]() { return clock_s; };
    DaemonServer server(std::move(opts));
    DAEMON_CHECK(server.start().ok());
    const uint16_t port = server.directListener()->boundPort();
    DAEMON_CHECK(port > 0);
    const proto::Key32 host_pub = loadPubkeyFromServer(hk_path);

    // 1. Reject Noise_XX (0x01) immediately on direct TCP listener.
    {
        TestSock s = connectLoopback(port);
        DAEMON_CHECK(s != kInvalidTestSock);
        proto::NoisePeerSession xx_cli(proto::NoiseRole::Initiator, rogue_kp);
        auto msg1 = xx_cli.startXX(host_pub).value();
        DAEMON_CHECK(sendFramed(s, msg1));
        DAEMON_CHECK(pumpUntil(server, [&]() { return server.directListener()->pendingPeerCount() == 0; }));
        DAEMON_CHECK_EQ(server.directListener()->connectedDeviceCount(), 0u);
        testCloseSock(s);
    }

    // 2. Reject unknown static key on Noise_IK.
    {
        TestSock s = connectLoopback(port);
        DAEMON_CHECK(s != kInvalidTestSock);
        proto::NoisePeerSession rogue_cli(proto::NoiseRole::Initiator, rogue_kp, {host_pub});
        DAEMON_CHECK(sendFramed(s, rogue_cli.startIK(host_pub).value()));
        DAEMON_CHECK(pumpUntil(server, [&]() { return server.directListener()->pendingPeerCount() == 0; }));
        DAEMON_CHECK_EQ(server.directListener()->connectedDeviceCount(), 0u);
        testCloseSock(s);
    }

    // 3. Reject oversized length header immediately.
    {
        TestSock s = connectLoopback(port);
        DAEMON_CHECK(s != kInvalidTestSock);
        const uint8_t bad_hdr[4]{0x01, 0x00, 0x00, 0x00}; // 16 MiB
        DAEMON_CHECK(sendAll(s, bad_hdr, 4));
        DAEMON_CHECK(pumpUntil(server, [&]() { return server.directListener()->pendingPeerCount() == 0; }));
        testCloseSock(s);
    }

    // 4. Valid paired Noise_IK handshake -> confirming Ping -> WorkspaceState + Pong -> RevokeDevice drops socket.
    {
        TestSock s = connectLoopback(port);
        DAEMON_CHECK(s != kInvalidTestSock);
        proto::NoisePeerSession cli(proto::NoiseRole::Initiator, phone_kp, {host_pub});
        DAEMON_CHECK(sendFramed(s, cli.startIK(host_pub).value()));

        std::vector<uint8_t> m2;
        DAEMON_CHECK(recvFramed(s, m2, &server));
        DAEMON_CHECK(cli.handleOuterMessage(m2).ok());

        // Send confirming Ping so responder promotes pending_transport_ -> active_transport_.
        auto ping_outer = cli.encryptTransport(proto::encodeFrame(proto::PingFrame{4242}).value()).value();
        DAEMON_CHECK(sendFramed(s, ping_outer));
        DAEMON_CHECK(pumpUntil(server, [&]() { return server.directListener()->hasConnectedDevice("dev-direct"); }));

        // Expect WorkspaceState then Pong (in promotion order).
        std::vector<uint8_t> f0_outer, f1_outer;
        DAEMON_CHECK(recvFramed(s, f0_outer, &server));
        DAEMON_CHECK(recvFramed(s, f1_outer, &server));
        auto f0_hr = cli.handleOuterMessage(f0_outer);
        auto f1_hr = cli.handleOuterMessage(f1_outer);
        DAEMON_CHECK(f0_hr.ok() && f0_hr.value().inner_frame_bytes.has_value());
        DAEMON_CHECK(f1_hr.ok() && f1_hr.value().inner_frame_bytes.has_value());
        auto f0 = proto::decodeFrame(*f0_hr.value().inner_frame_bytes);
        auto f1 = proto::decodeFrame(*f1_hr.value().inner_frame_bytes);
        DAEMON_CHECK(f0.ok() && std::holds_alternative<proto::WorkspaceStateFrame>(f0.value()));
        DAEMON_CHECK(f1.ok() && std::holds_alternative<proto::PongFrame>(f1.value()) &&
                     std::get<proto::PongFrame>(f1.value()).nonce == 4242u);

        // RevokeDevice drops direct socket immediately.
        server.directListener()->revokeDevice("dev-direct");
        DAEMON_CHECK(!server.directListener()->hasConnectedDevice("dev-direct"));
        testCloseSock(s);
    }

    server.stop();
}

inline void testRemotePaneManageGuardsAndHeadlessSpawn() {
    using namespace direct_detail;
    TempDir td("gu-panemanage-test");
    const std::string sock_path = td.path() + "/daemon.sock";
    const std::string pd_path = td.path() + "/paired-devices.json";
    const std::string env_path = td.path() + "/relay.env";
    const std::string hk_path = td.path() + "/host.key";

    const auto phone_kp = proto::generateX25519Keypair().value();
    proto::Key32 secret{};
    randombytes_buf(secret.data(), secret.size());
    writePairedDevicesJson(pd_path, "dev-pm", phone_kp.public_key, secret);

    int64_t clock_s = 1000;
    DaemonServerOptions opts;
    opts.paths = {sock_path, pd_path, env_path, hk_path};
    opts.allow_loopback_ws = true;
    opts.direct_listen = "127.0.0.1:0";
    opts.allow_remote_pane_manage = false;
    opts.clock_fn = [&]() { return clock_s; };
    DaemonServer server(std::move(opts));
    DAEMON_CHECK(server.start().ok());
    const uint16_t port = server.directListener()->boundPort();
    const proto::Key32 host_pub = loadPubkeyFromServer(hk_path);

    // 1. Disabled allow_remote_pane_manage rejects PaneManage with AuthRejected.
    TestSock s = connectLoopback(port);
    DAEMON_CHECK(s != kInvalidTestSock);
    proto::NoisePeerSession cli(proto::NoiseRole::Initiator, phone_kp, {host_pub});
    DAEMON_CHECK(sendFramed(s, cli.startIK(host_pub).value()));
    std::vector<uint8_t> tmp;
    DAEMON_CHECK(recvFramed(s, tmp, &server));
    DAEMON_CHECK(cli.handleOuterMessage(tmp).ok());
    auto ping_outer = cli.encryptTransport(proto::encodeFrame(proto::PingFrame{1}).value()).value();
    DAEMON_CHECK(sendFramed(s, ping_outer));
    DAEMON_CHECK(pumpUntil(server, [&]() { return server.directListener()->hasConnectedDevice("dev-pm"); }));
    DAEMON_CHECK(recvFramed(s, tmp, &server)); // WorkspaceState
    DAEMON_CHECK(cli.handleOuterMessage(tmp).ok());
    DAEMON_CHECK(recvFramed(s, tmp, &server)); // Pong
    DAEMON_CHECK(cli.handleOuterMessage(tmp).ok());

    auto create_tab_enc = proto::encodeFrame(
        proto::PaneManageFrame{proto::PaneManageOp::CreateTab, "", 80, 24, false}).value();
    DAEMON_CHECK(sendFramed(s, cli.encryptTransport(create_tab_enc).value()));
    DAEMON_CHECK(recvFramed(s, tmp, &server));
    auto rej_hr = cli.handleOuterMessage(tmp);
    DAEMON_CHECK(rej_hr.ok() && rej_hr.value().inner_frame_bytes.has_value());
    auto rej_f = proto::decodeFrame(*rej_hr.value().inner_frame_bytes);
    DAEMON_CHECK(rej_f.ok() && std::holds_alternative<proto::ErrorFrame>(rej_f.value()) &&
                 std::get<proto::ErrorFrame>(rej_f.value()).code == proto::ErrorCode::AuthRejected);

    // 1b. Replaying Noise_IK Msg1 with non-mutating inner payload on an already-authenticated direct peer must NOT dispatch.
    {
        proto::NoisePeerSession replay_cli(proto::NoiseRole::Initiator, phone_kp, {host_pub});
        auto smuggled_ping = proto::encodeFrame(proto::PingFrame{99999u}).value();
        auto ik_msg1 = replay_cli.startIK(host_pub, smuggled_ping);
        DAEMON_CHECK(ik_msg1.ok());
        DAEMON_CHECK(sendFramed(s, ik_msg1.value()));
        // Drain Noise_IK Msg2 response (tag 0x02).
        DAEMON_CHECK(recvFramed(s, tmp, &server));
        DAEMON_CHECK(!tmp.empty() && tmp[0] == static_cast<uint8_t>(proto::OuterMessageType::NoiseIK));
        // Send a confirmed NoiseTransport Ping(100000); the very next frame must be Pong(100000), never Pong(99999).
        auto real_ping = cli.encryptTransport(proto::encodeFrame(proto::PingFrame{100000u}).value()).value();
        DAEMON_CHECK(sendFramed(s, real_ping));
        DAEMON_CHECK(recvFramed(s, tmp, &server));
        auto p_hr = cli.handleOuterMessage(tmp);
        DAEMON_CHECK(p_hr.ok() && p_hr.value().inner_frame_bytes.has_value());
        auto p_f = proto::decodeFrame(*p_hr.value().inner_frame_bytes);
        DAEMON_CHECK(p_f.ok() && std::holds_alternative<proto::PongFrame>(p_f.value()) &&
                     std::get<proto::PongFrame>(p_f.value()).nonce == 100000u);
    }

    // 2. Unit test sessionStore headless spawn, alive CloseExitedPane rejection, and cleanup after exit.
    auto created = server.sessionStore().spawnRemoteManagedPane(
        proto::PaneManageFrame{proto::PaneManageOp::CreateTab, "", 80, 24, false});
    DAEMON_CHECK(created.ok());
    DAEMON_CHECK_EQ(server.sessionStore().paneCount(), 1u);
    const std::string created_id = server.sessionStore().buildWorkspaceState().panes[0].pane_id;

    // CloseExitedPane refuses while alive.
    auto alive_close = server.sessionStore().handleRemoteCloseExitedPane(created_id);
    DAEMON_CHECK(!alive_close.direct_replies.empty() &&
                 std::holds_alternative<proto::ErrorFrame>(alive_close.direct_replies[0]) &&
                 std::get<proto::ErrorFrame>(alive_close.direct_replies[0]).code == proto::ErrorCode::InvalidState);

    // SplitPane spawns sibling pane in the same tab.
    auto split_res = server.sessionStore().spawnRemoteManagedPane(
        proto::PaneManageFrame{proto::PaneManageOp::SplitPane, created_id, 80, 24, true});
    DAEMON_CHECK(split_res.ok());
    DAEMON_CHECK_EQ(server.sessionStore().paneCount(), 2u);
    const auto ws = server.sessionStore().buildWorkspaceState();
    DAEMON_CHECK_EQ(ws.panes[0].tab_id, ws.panes[1].tab_id);

    // Terminate the spawned process so it exits, then CloseExitedPane succeeds.
    auto *created_pane = server.sessionStore().findPane(created_id);
    DAEMON_CHECK(created_pane != nullptr);
    if (created_pane) {
        created_pane->terminateProcess(9);
        for (int i = 0; i < 300 && created_pane->isAlive(); ++i) {
            if (i == 50 || i == 150) created_pane->terminateProcess(9);
            (void)created_pane->pollProcessExit();
            if (!created_pane->isAlive()) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        DAEMON_CHECK(!created_pane->isAlive());
    }
    auto exited_close = server.sessionStore().handleRemoteCloseExitedPane(created_id);
    DAEMON_CHECK(exited_close.direct_replies.empty() &&
                 !exited_close.broadcast_frames.empty() &&
                 server.sessionStore().paneCount() == 1u);

    testCloseSock(s);
    server.stop();
}

} // namespace ghostty_union::daemon::test
