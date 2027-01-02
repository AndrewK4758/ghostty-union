#pragma once

#include "DaemonTestUtil.h"
#include "../src/WsClientCodec.h"

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "ghostty_union_daemon/DaemonServer.h"
#include "ghostty_union_daemon/RelayBridge.h"
#include "ghostty_union_proto/NoiseSession.h"
#include "ghostty_union_proto/WireFrames.h"

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace ghostty_union::daemon::test {

inline std::vector<uint8_t> makeServerWsFrame(uint8_t opcode,
                                              std::span<const uint8_t> payload) {
    std::vector<uint8_t> out;
    out.push_back(static_cast<uint8_t>(0x80u | (opcode & 0x0Fu)));
    if (payload.size() <= 125) {
        out.push_back(static_cast<uint8_t>(payload.size()));
    } else if (payload.size() <= 65535) {
        out.push_back(126u);
        out.push_back(static_cast<uint8_t>((payload.size() >> 8) & 0xFFu));
        out.push_back(static_cast<uint8_t>(payload.size() & 0xFFu));
    } else {
        out.push_back(127u);
        const uint64_t n = static_cast<uint64_t>(payload.size());
        for (int s = 56; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>((n >> s) & 0xFFu));
    }
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

inline void testWsDecoderAndLocalIpcPipelinedBuffers() {
    using Dec = ws_detail::WsClientFrameDecoder;
    Dec dec;
    std::vector<uint8_t> body(1024, 0x5Au);
    const auto frame = makeServerWsFrame(0x2, body);
    const uint8_t lead = frame[0];
    const std::span<const uint8_t> tail(frame.data() + 1, frame.size() - 1);

    // 4,000 pipelined 1 KiB frames always leaving 1 trailing byte unread.
    dec.append(std::span<const uint8_t>(&lead, 1));
    for (int i = 0; i < 4000; ++i) {
        dec.append(tail);
        dec.append(std::span<const uint8_t>(&lead, 1));
        auto d = dec.drainNext();
        DAEMON_CHECK(d.kind == Dec::StepKind::BinaryMessage && d.payload.size() == 1024u);
    }
    DAEMON_CHECK(dec.bufferedCapacityForTest() <= 262144u);

    // Invalid server WS Close code (1005) -> ProtocolError (1002); valid 4001 -> Close(4001).
    Dec dec_close;
    const uint8_t bad_code[2]{0x03, 0xED};
    dec_close.append(makeServerWsFrame(0x8, bad_code));
    auto dc1 = dec_close.drainNext();
    DAEMON_CHECK(dc1.kind == Dec::StepKind::ProtocolError && dc1.close_code == kWsCloseProtocolError);

    Dec dec_4001;
    const uint8_t ok_code[2]{0x0F, 0xA1};
    dec_4001.append(makeServerWsFrame(0x8, ok_code));
    auto dc2 = dec_4001.drainNext();
    DAEMON_CHECK(dc2.kind == Dec::StepKind::Close && dc2.close_code == kWsCloseRoleReplaced);

    // Unread RX overflow cap -> MessageTooBig (1009).
    Dec dec_ovf;
    std::vector<uint8_t> junk(65536, 0x00);
    for (int i = 0; i < 20; ++i) dec_ovf.append(junk);
    auto dovf = dec_ovf.drainNext();
    DAEMON_CHECK(dovf.kind == Dec::StepKind::MessageTooBig && dovf.close_code == kWsCloseMessageTooBig);

    // Non-canonical 16-bit (len=125) and 64-bit (len=65535) extended lengths -> ProtocolError (1002).
    {
        Dec dec_nc16;
        std::vector<uint8_t> raw{0x82u, 126u, 0x00u, 125u};
        raw.resize(4u + 125u, 0x41u);
        dec_nc16.append(raw);
        auto d16 = dec_nc16.drainNext();
        DAEMON_CHECK(d16.kind == Dec::StepKind::ProtocolError && d16.close_code == kWsCloseProtocolError);

        Dec dec_nc64;
        std::vector<uint8_t> raw64{0x82u, 127u, 0, 0, 0, 0, 0, 0, 0xFFu, 0xFFu};
        dec_nc64.append(raw64);
        auto d64 = dec_nc64.drainNext();
        DAEMON_CHECK(d64.kind == Dec::StepKind::ProtocolError && d64.close_code == kWsCloseProtocolError);
    }

    // HTTP 101 missing Upgrade or Connection header rejected.
    const std::string bad_http =
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Sec-WebSocket-Accept: abc\r\n\r\n";
    auto hp = ws_detail::parseHttpUpgradeResponse(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(bad_http.data()), bad_http.size()),
        "abc");
    DAEMON_CHECK(hp.complete && hp.status_code == 101 && !hp.accept_valid);

#ifndef _WIN32
    // Pipelined Local IPC frames over daemon.sock stay bounded and deliver all 500 pongs.
    TempDir td("gu-pipe");
    DaemonServerOptions dopts;
    dopts.paths.socket_path = td.path() + "/daemon.sock";
    dopts.paths.paired_devices_path = td.path() + "/paired.json";
    dopts.paths.relay_env_path = td.path() + "/none.env";
    dopts.paths.host_key_path = td.path() + "/host.key";
    DaemonServer srv(std::move(dopts));
    DAEMON_CHECK(srv.start().ok());

    LocalIpcTestClient cli;
    DAEMON_CHECK(cli.connectTo(td.path() + "/daemon.sock"));
    srv.runOnce(5);
    for (uint64_t i = 1; i <= 500; ++i) {
        DAEMON_CHECK(cli.sendFrame(proto::PingFrame{i}));
        if ((i % 50) == 0) {
            for (int r = 0; r < 4; ++r) srv.runOnce(2);
            for (uint64_t j = i - 49; j <= i; ++j) {
                auto rep = cli.recvFrame(300);
                DAEMON_CHECK(rep.has_value() && std::holds_alternative<proto::PongFrame>(*rep) &&
                             std::get<proto::PongFrame>(*rep).nonce == j);
            }
        }
    }
    srv.stop();

    // WsClient HttpRecv does not spin POLLOUT (wantRead()==true && wantWrite()==false).
    const int lfd = ::socket(AF_INET, SOCK_STREAM, 0);
    DAEMON_CHECK(lfd >= 0);
    sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sin.sin_port = 0;
    DAEMON_CHECK(::bind(lfd, reinterpret_cast<sockaddr *>(&sin), sizeof(sin)) == 0);
    socklen_t slen = sizeof(sin);
    DAEMON_CHECK(::getsockname(lfd, reinterpret_cast<sockaddr *>(&sin), &slen) == 0);
    DAEMON_CHECK(::listen(lfd, 4) == 0);
    const uint16_t port = ntohs(sin.sin_port);

    auto ws = createOpenSslWsConnection();
    WsConnectParams wp;
    wp.relay_url = "ws://127.0.0.1:" + std::to_string(port) + "/v1/relay";
    wp.room_id = std::string(32, 'a');
    wp.room_token = std::string(64, 'b');
    wp.bearer_hex = std::string(64, 'c');
    wp.allow_loopback_ws = true;
    DAEMON_CHECK(ws->connect(wp).ok());
    const int afd = ::accept(lfd, nullptr, nullptr);
    DAEMON_CHECK(afd >= 0);
    for (int i = 0; i < 10; ++i) {
        ws->step();
        if (!ws->wantWrite()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    DAEMON_CHECK(ws->state() == WsConnState::Connecting);
    DAEMON_CHECK(ws->wantRead() && !ws->wantWrite());
    ws->close();
    ::close(afd);
    ::close(lfd);
#endif
}

inline void testNoiseIkMsg1ReplayDoesNotDispatch() {
    auto host_kp = proto::generateX25519Keypair().value();
    auto mob_kp = proto::generateX25519Keypair().value();
    proto::Key32 room_sec{};
    randombytes_buf(room_sec.data(), room_sec.size());

    std::vector<std::shared_ptr<MockWsState>> sockets;
    RelayBridgeConfig cfg;
    cfg.host_keypair = host_kp;
    cfg.admission_key = proto::SecureBytes(proto::kAdmitKeyBytes);
    randombytes_buf(cfg.admission_key.data(), cfg.admission_key.size());
    cfg.default_relay_url = "wss://relay.example.com/v1/relay";

    int64_t clock_s = 1000;
    RelayBridge bridge(std::move(cfg), nullptr,
                       [&]() {
                           auto st = std::make_shared<MockWsState>();
                           sockets.push_back(st);
                           return std::make_unique<MockWsConnection>(st);
                       },
                       [&]() { return clock_s; });
    size_t dispatch_count = 0;
    bridge.setRemoteFrameCallback([&](const std::string &, const proto::FrameVariant &) {
        ++dispatch_count;
    });

    PairedDevicesSnapshot snap;
    PairedDeviceRecord dev;
    dev.device_id = "dev-ik";
    dev.device_name = "Phone";
    dev.static_pubkey = mob_kp.public_key;
    dev.room_derivation_secret = room_sec;
    dev.relay_url = "wss://relay.example.com/v1/relay";
    snap.devices.push_back(std::move(dev));
    bridge.reloadPairedDevices(std::move(snap));
    DAEMON_CHECK(bridge.startHandoff().ok());
    DAEMON_CHECK_EQ(sockets.size(), 1u);
    auto ws = sockets[0];

    proto::NoisePeerSession mob(proto::NoiseRole::Initiator, mob_kp, {host_kp.public_key});
    proto::PaneAttachFrame att;
    att.pane_id = std::string(kTestPaneUuid1);
    att.last_seen_seq = 0;
    att.ghostty_vt_version = GHOSTTY_VT_VERSION;
    att.supported_codecs = proto::kCodecBitRaw;
    att.client_instance_id = std::string(kTestClientInst1);
    const auto attach_inner = proto::encodeFrame(att).value();
    const auto msg1 = mob.startIK(host_kp.public_key, attach_inner).value();

    // Replaying unconfirmed Noise_IK Msg 1 5 times must NEVER dispatch PANE_ATTACH.
    for (int i = 0; i < 5; ++i) {
        ws->injectBinary(msg1);
        bridge.tick();
    }
    DAEMON_CHECK_EQ(dispatch_count, 0u);
    DAEMON_CHECK_EQ(ws->outbound.size(), 5u);

    // Complete Msg 2 and send confirmed NOISE_TRANSPORT -> dispatches exactly once.
    auto msg2 = ws->outbound.back();
    ws->outbound.clear();
    DAEMON_CHECK(mob.handleOuterMessage(msg2).ok());
    ws->injectBinary(mob.encryptTransport(attach_inner).value());
    bridge.tick();
    DAEMON_CHECK_EQ(dispatch_count, 1u);
}

} // namespace ghostty_union::daemon::test
