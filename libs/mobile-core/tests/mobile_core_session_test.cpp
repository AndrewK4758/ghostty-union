#include "ghostty_union_mobile_core/MobileSessionCore.h"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <span>
#include <string>
#include <vector>

#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/NoiseSession.h"
#include "ghostty_union_proto/SnapshotCodec.h"
#include "ghostty_union_proto/WireFrames.h"
#include "ghostty_union_proto/ZlibCodec.h"

namespace {

namespace mc = ghostty_union::mobile_core;
namespace proto = ghostty_union::proto;

int g_failures = 0;

void check(bool cond, const char *expr, int line) {
    if (!cond) {
        std::cerr << "FAIL line " << line << ": " << expr << '\n';
        ++g_failures;
    }
}

#define SESS_CHECK(x) check((x), #x, __LINE__)

uint16_t readU16Le(const std::vector<uint8_t> &b, size_t off) {
    return static_cast<uint16_t>(b[off]) | (static_cast<uint16_t>(b[off + 1]) << 8);
}

uint32_t readU32Le(const std::vector<uint8_t> &b, size_t off) {
    return static_cast<uint32_t>(b[off]) |
           (static_cast<uint32_t>(b[off + 1]) << 8) |
           (static_cast<uint32_t>(b[off + 2]) << 16) |
           (static_cast<uint32_t>(b[off + 3]) << 24);
}

std::string extractRenderedText(const std::vector<uint8_t> &packed) {
    if (packed.size() < 28) return {};
    const uint32_t count = readU32Le(packed, 24);
    size_t pos = 28;
    std::string out;
    for (uint32_t i = 0; i < count && pos + 16 <= packed.size(); ++i) {
        const uint16_t ulen = readU16Le(packed, pos + 14);
        pos += 16;
        if (pos + ulen > packed.size()) break;
        out.append(reinterpret_cast<const char *>(packed.data() + pos), ulen);
        pos += ulen;
    }
    return out;
}

std::vector<uint8_t> serverEncrypt(proto::NoisePeerSession &srv,
                                   const proto::FrameVariant &frame) {
    auto encoded = proto::encodeFrame(frame).value();
    return srv.encryptTransport(encoded).value();
}

void sendChunkedSnapshot(mc::MobileSessionCore &cli,
                         proto::NoisePeerSession &srv,
                         const std::string &pane_id,
                         uint64_t seq,
                         proto::SnapshotFormat format,
                         const std::vector<uint8_t> &raw,
                         mc::MobileSessionEvent::Kind expected_event) {
    proto::StreamingSnapshotDeflater def;
    SESS_CHECK(def.begin(proto::CompressionCodec::Zlib).ok());
    const size_t split = raw.size() / 2;
    auto c0 = def.update(std::span<const uint8_t>(raw.data(), split)).value();
    auto c1 = def.update(std::span<const uint8_t>(raw.data() + split, raw.size() - split)).value();
    proto::Sha256Digest sha{};
    uint64_t total = 0;
    auto tail = def.finish(sha, total).value();
    c1.insert(c1.end(), tail.begin(), tail.end());

    auto b = cli.handleOuterMessage(serverEncrypt(
        srv, proto::PaneSnapshotBeginFrame{pane_id, seq, format, proto::CompressionCodec::Zlib, "1.1.0"}));
    SESS_CHECK(b.ok() && b.value().events.empty());

    auto k0 = cli.handleOuterMessage(serverEncrypt(
        srv, proto::PaneSnapshotChunkFrame{pane_id, seq, 0, c0}));
    SESS_CHECK(k0.ok() && k0.value().events.empty());

    auto k1 = cli.handleOuterMessage(serverEncrypt(
        srv, proto::PaneSnapshotChunkFrame{pane_id, seq, 1, c1}));
    SESS_CHECK(k1.ok() && k1.value().events.empty());

    auto fin = cli.handleOuterMessage(serverEncrypt(
        srv, proto::PaneSnapshotEndFrame{pane_id, seq, sha, total}));
    SESS_CHECK(fin.ok() && fin.value().events.size() == 1 &&
               fin.value().events[0].kind == expected_event);
}

void testMobileSessionCoreEndToEnd() {
    SESS_CHECK(proto::ensureCryptoInit().ok());
    const std::string pane_id = "11111111-2222-4333-8444-555555555555";
    const std::string cli_inst = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";

    auto cli_kp = mc::generateClientKeypairBridge().value();
    auto host_kp = proto::generateX25519Keypair().value();
    auto host_pub_b64 = proto::base64UrlEncodeNoPad(host_kp.public_key).value();

    // 1. Noise_XX pairing handshake
    {
        auto cli = mc::MobileSessionCore::create(
            cli_kp.private_key_b64url, host_pub_b64, cli_inst, 80, 24).value();
        proto::NoisePeerSession srv(proto::NoiseRole::Responder, host_kp);
        srv.setAllowPairingXX(true);

        SESS_CHECK(!cli->sendPing(1).ok());
        auto m1 = cli->startXX().value();
        auto s1 = srv.handleOuterMessage(m1).value();
        auto c2 = cli->handleOuterMessage(*s1.outbound_outer_frame).value();
        SESS_CHECK(c2.handshake_completed && c2.outbound_outer_frames.size() == 1);
        auto s2 = srv.handleOuterMessage(c2.outbound_outer_frames[0]).value();
        SESS_CHECK(s2.handshake_completed && cli->hasActiveTransport());
    }

    // 2. Noise_IK reconnect + full frame dispatch + snapshot fallback + local frame block
    auto cli_pub = proto::base64UrlDecodeNoPad(cli_kp.public_key_b64url, proto::kDhKeyBytes).value();
    proto::Key32 cli_pub32{};
    std::copy_n(cli_pub.data(), 32, cli_pub32.data());

    auto cli = mc::MobileSessionCore::create(
        cli_kp.private_key_b64url, host_pub_b64, cli_inst, 80, 24).value();
    proto::NoisePeerSession srv(proto::NoiseRole::Responder, host_kp, {cli_pub32});

    auto m1 = cli->startIK().value();
    auto s1 = srv.handleOuterMessage(m1).value();
    auto c2 = cli->handleOuterMessage(*s1.outbound_outer_frame).value();
    SESS_CHECK(c2.handshake_completed && cli->hasActiveTransport());

    // Outbound builders
    auto attach_outer = cli->attachPane(pane_id, 0, false, 0).value();
    auto srv_att = srv.handleOuterMessage(attach_outer).value();
    SESS_CHECK(srv_att.promoted_pending_transport && srv_att.inner_frame_bytes.has_value());
    SESS_CHECK(std::holds_alternative<proto::PaneAttachFrame>(
        proto::decodeFrame(*srv_att.inner_frame_bytes).value()));

    uint64_t inp_seq = 0;
    const uint8_t hi[] = {'l', 's', '\r'};
    auto inp_outer = cli->sendPaneInput(pane_id, hi, &inp_seq).value();
    SESS_CHECK(inp_seq == 1 && cli->nextInputSeq() == 2);
    auto srv_inp = srv.handleOuterMessage(inp_outer).value();
    SESS_CHECK(std::holds_alternative<proto::PaneInputFrame>(
        proto::decodeFrame(*srv_inp.inner_frame_bytes).value()));

    auto acq = srv.handleOuterMessage(cli->acquireLease(pane_id, 1, 70, 22, true).value()).value();
    SESS_CHECK(std::holds_alternative<proto::LeaseAcquireFrame>(
        proto::decodeFrame(*acq.inner_frame_bytes).value()));
    auto rel = srv.handleOuterMessage(cli->releaseLease(pane_id, 1).value()).value();
    SESS_CHECK(std::holds_alternative<proto::LeaseReleaseFrame>(
        proto::decodeFrame(*rel.inner_frame_bytes).value()));
    auto pm = srv.handleOuterMessage(
        cli->managePane(proto::PaneManageOp::CreateTab, "", 80, 24, false).value()).value();
    SESS_CHECK(std::holds_alternative<proto::PaneManageFrame>(
        proto::decodeFrame(*pm.inner_frame_bytes).value()));

    // Inbound WorkspaceState
    proto::WorkspaceStateFrame ws;
    proto::PaneSummary ps;
    ps.pane_id = pane_id;
    ps.title = "shell";
    ps.cwd = "/tmp";
    ws.panes.push_back(ps);
    auto ws_step = cli->handleOuterMessage(serverEncrypt(srv, ws)).value();
    SESS_CHECK(ws_step.events.size() == 1 &&
               ws_step.events[0].kind == mc::MobileSessionEvent::Kind::WorkspaceState &&
               ws_step.events[0].workspace_panes.size() == 1);

    // Inbound Ping auto-emits encrypted Pong
    auto ping_step = cli->handleOuterMessage(serverEncrypt(srv, proto::PingFrame{555})).value();
    SESS_CHECK(ping_step.events.size() == 1 &&
               ping_step.events[0].kind == mc::MobileSessionEvent::Kind::PingReceived &&
               ping_step.outbound_outer_frames.size() == 1);
    auto srv_pong = srv.handleOuterMessage(ping_step.outbound_outer_frames[0]).value();
    auto dec_pong = proto::decodeFrame(*srv_pong.inner_frame_bytes).value();
    SESS_CHECK(std::holds_alternative<proto::PongFrame>(dec_pong) &&
               std::get<proto::PongFrame>(dec_pong).nonce == 555);

    // Inbound Pong
    auto pong_step = cli->handleOuterMessage(serverEncrypt(srv, proto::PongFrame{666})).value();
    SESS_CHECK(pong_step.events.size() == 1 &&
               pong_step.events[0].kind == mc::MobileSessionEvent::Kind::PongReceived &&
               pong_step.events[0].ping_pong_nonce == 666);

    // Inbound zlib PaneDelta updates terminal and lastSeenSeq
    const std::string delta_txt = "SESSION_CORE_DELTA_OK\r\n";
    auto delta_comp = proto::compressBytes(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(delta_txt.data()), delta_txt.size()),
        proto::CompressionCodec::Zlib).value();
    auto d_step = cli->handleOuterMessage(serverEncrypt(
        srv, proto::PaneDeltaFrame{pane_id, 4, proto::CompressionCodec::Zlib, delta_comp})).value();
    SESS_CHECK(d_step.events.size() == 1 &&
               d_step.events[0].kind == mc::MobileSessionEvent::Kind::RenderFrameReady &&
               cli->lastSeenSeq() == 4);
    SESS_CHECK(extractRenderedText(cli->packRenderFrame().value()).find("SESSION_CORE_DELTA_OK") !=
               std::string::npos);

    // Multi-chunk binary snapshot
    auto src = proto::createSnapshotReadyTerminal(60, 18).value();
    const std::string line = "SNAP_BINARY_OK\r\n";
    ghostty_terminal_vt_write(src.get(), reinterpret_cast<const uint8_t *>(line.data()), line.size());
    auto snap_bin = proto::encodeTerminalSnapshot(src.get()).value();
    sendChunkedSnapshot(*cli, srv, pane_id, 10, proto::SnapshotFormat::GhosttySnapshot,
                        snap_bin, mc::MobileSessionEvent::Kind::RenderFrameReady);
    SESS_CHECK(cli->lastSeenSeq() == 10);
    SESS_CHECK(extractRenderedText(cli->packRenderFrame().value()).find("SNAP_BINARY_OK") !=
               std::string::npos);

    // Corrupt binary snapshot emits SnapshotFallbackRequested without failing session
    const std::vector<uint8_t> corrupt = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02};
    sendChunkedSnapshot(*cli, srv, pane_id, 11, proto::SnapshotFormat::GhosttySnapshot,
                        corrupt, mc::MobileSessionEvent::Kind::SnapshotFallbackRequested);

    // Formatter snapshot recovery succeeds
    auto fmt_vt = proto::encodeTerminalFormatterVt(src.get()).value();
    sendChunkedSnapshot(*cli, srv, pane_id, 12, proto::SnapshotFormat::FormatterVt,
                        fmt_vt, mc::MobileSessionEvent::Kind::RenderFrameReady);
    SESS_CHECK(extractRenderedText(cli->packRenderFrame().value()).find("SNAP_BINARY_OK") !=
               std::string::npos);

    // LeaseState, InputAck, RotatePrepare, PaneNotification, Error
    auto ls_step = cli->handleOuterMessage(serverEncrypt(
        srv, proto::LeaseStateFrame{pane_id, 2, proto::LeaseHolder::Mobile, "dev-1", 60, 18})).value();
    SESS_CHECK(ls_step.events.size() == 1 &&
               ls_step.events[0].kind == mc::MobileSessionEvent::Kind::LeaseState);
    auto ack_step = cli->handleOuterMessage(serverEncrypt(
        srv, proto::InputAckFrame{pane_id, cli_inst, 1})).value();
    SESS_CHECK(ack_step.events.size() == 1 &&
               ack_step.events[0].kind == mc::MobileSessionEvent::Kind::InputAck);
    auto rot_step = cli->handleOuterMessage(serverEncrypt(
        srv, proto::RotatePrepareFrame{100, std::string(32, 'a'), std::string(64, 'b')})).value();
    SESS_CHECK(rot_step.events.size() == 1 &&
               rot_step.events[0].kind == mc::MobileSessionEvent::Kind::RotatePrepare);
    auto notif_step = cli->handleOuterMessage(serverEncrypt(
        srv, proto::PaneNotificationFrame{pane_id, proto::PaneNotificationKind::NeedsAttention,
                                          false, 0, "Approval needed", "Confirm command", 77})).value();
    SESS_CHECK(notif_step.events.size() == 1 &&
               notif_step.events[0].kind == mc::MobileSessionEvent::Kind::PaneNotification &&
               notif_step.events[0].pane_notification.event_id == 77);
    auto err_step = cli->handleOuterMessage(serverEncrypt(
        srv, proto::ErrorFrame{proto::ErrorCode::AuthRejected, "slow_down"})).value();
    SESS_CHECK(err_step.events.size() == 1 &&
               err_step.events[0].kind == mc::MobileSessionEvent::Kind::RemoteError);

    // Local IPC frame (0x84) MUST fail closed on both encrypt and decode paths.
    auto local_enc = proto::encodeFrame(proto::LocalDetachPaneFrame{pane_id}).value();
    SESS_CHECK(!srv.encryptTransport(local_enc).ok());
    SESS_CHECK(!mc::decodeRemoteFrameBridge(local_enc).ok());

    // Desktop-to-phone file transfer end-to-end through MobileSessionCore.
    uint64_t file_req_id = 0;
    auto req_outer = cli->requestOpenFile(pane_id, "./summary.html", &file_req_id).value();
    auto srv_req = srv.handleOuterMessage(req_outer).value();
    auto dec_req = proto::decodeFrame(*srv_req.inner_frame_bytes).value();
    SESS_CHECK(std::holds_alternative<proto::FileOpenRequestFrame>(dec_req) &&
               std::get<proto::FileOpenRequestFrame>(dec_req).request_id == file_req_id);

    const std::string html = "<html><body>ok</body></html>";
    const std::vector<uint8_t> raw_html(html.begin(), html.end());
    proto::StreamingSnapshotDeflater def;
    SESS_CHECK(def.begin(proto::CompressionCodec::Zlib).ok());
    auto fc0 = def.update(std::span<const uint8_t>(raw_html.data(), 10)).value();
    auto fc1 = def.update(std::span<const uint8_t>(raw_html.data() + 10, raw_html.size() - 10)).value();
    proto::Sha256Digest fsha{};
    uint64_t fsz = 0;
    auto ftail = def.finish(fsha, fsz).value();
    fc1.insert(fc1.end(), ftail.begin(), ftail.end());

    const std::string tid = "33333333-4444-4555-8666-777777777777";
    auto offer_step = cli->handleOuterMessage(serverEncrypt(
        srv, proto::FileOfferFrame{tid, file_req_id, "summary.html", "text/html", fsz,
                                   proto::CompressionCodec::Zlib, fsha})).value();
    SESS_CHECK(offer_step.events.size() == 1 &&
               offer_step.events[0].kind == mc::MobileSessionEvent::Kind::FileOfferReceived &&
               offer_step.outbound_outer_frames.size() == 1);
    auto srv_a0 = srv.handleOuterMessage(offer_step.outbound_outer_frames[0]).value();
    SESS_CHECK(std::get<proto::FileAckFrame>(proto::decodeFrame(*srv_a0.inner_frame_bytes).value()).status ==
               proto::FileAckStatus::Accept);

    auto c0_step = cli->handleOuterMessage(serverEncrypt(
        srv, proto::FileChunkFrame{tid, 0, false, fc0})).value();
    SESS_CHECK(c0_step.events.size() == 1 &&
               c0_step.events[0].kind == mc::MobileSessionEvent::Kind::FileTransferProgress &&
               c0_step.outbound_outer_frames.size() == 1);
    auto srv_a1 = srv.handleOuterMessage(c0_step.outbound_outer_frames[0]).value();
    SESS_CHECK(std::get<proto::FileAckFrame>(proto::decodeFrame(*srv_a1.inner_frame_bytes).value()).next_chunk_index == 1u);

    auto c1_step = cli->handleOuterMessage(serverEncrypt(
        srv, proto::FileChunkFrame{tid, 1, true, fc1})).value();
    SESS_CHECK(c1_step.events.size() == 1 &&
               c1_step.events[0].kind == mc::MobileSessionEvent::Kind::FileReceived &&
               c1_step.events[0].completed_file.filename == "summary.html" &&
               c1_step.events[0].completed_file.bytes == raw_html);
    auto srv_a2 = srv.handleOuterMessage(c1_step.outbound_outer_frames[0]).value();
    SESS_CHECK(std::get<proto::FileAckFrame>(proto::decodeFrame(*srv_a2.inner_frame_bytes).value()).status ==
               proto::FileAckStatus::Completed);
}

} // namespace

int main() {
    if (!proto::ensureCryptoInit().ok()) return 2;
    testMobileSessionCoreEndToEnd();
    if (g_failures > 0) {
        std::cerr << "mobile_core_session_test: " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "mobile_core_session_test: PASS\n";
    return 0;
}
