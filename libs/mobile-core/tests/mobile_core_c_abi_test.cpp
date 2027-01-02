#include "ghostty_union_mobile_core/MobileCoreC.h"

#include <cstdint>
#include <cstring>
#include <iostream>
#include <span>
#include <string>
#include <vector>

#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/NoiseSession.h"
#include "ghostty_union_proto/PairingUri.h"
#include "ghostty_union_proto/SnapshotCodec.h"
#include "ghostty_union_proto/WireFrames.h"
#include "ghostty_union_proto/ZlibCodec.h"

namespace {

namespace proto = ghostty_union::proto;

int g_failures = 0;

void check(bool cond, const char *expr, int line) {
    if (!cond) {
        std::cerr << "FAIL line " << line << ": " << expr << '\n';
        ++g_failures;
    }
}

#define MC_CHECK(x) check((x), #x, __LINE__)

uint16_t readU16Le(const uint8_t *p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t readU32Le(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

void testPairingCryptoAndDirectEndpoint() {
    auto host_kp = proto::generateX25519Keypair().value();
    proto::SecureBytes admit(proto::kAdmitKeyBytes);
    proto::SecureBytes room_sec(proto::kRoomSecretBytes);
    for (size_t i = 0; i < admit.size(); ++i) {
        admit.data()[i] = static_cast<uint8_t>(i + 1u);
        room_sec.data()[i] = static_cast<uint8_t>(0x40u + i);
    }

    proto::PairingUriPayload payload;
    payload.relay_url = "wss://relay.example.com/v1/relay";
    payload.admit_key = admit;
    payload.host_static_pubkey = host_kp.public_key;
    payload.room_derivation_secret = room_sec;
    payload.host_name = "MacBook Pro";
    payload.direct_endpoint = "192.168.50.10:39471";

    auto uri = proto::serializePairingUri(payload);
    MC_CHECK(uri.ok());

    GuMobilePairingInfo info{};
    GuMobileString err{};
    MC_CHECK(gu_mobile_parse_pairing_uri(uri.value().c_str(), false, &info, &err));
    MC_CHECK(info.relay_url && std::string(info.relay_url) == "wss://relay.example.com/v1/relay");
    MC_CHECK(info.host_name && std::string(info.host_name) == "MacBook Pro");
    MC_CHECK(info.direct_endpoint && std::string(info.direct_endpoint) == "192.168.50.10:39471");

    MC_CHECK(gu_mobile_validate_direct_endpoint("10.0.0.5:44443"));
    MC_CHECK(!gu_mobile_validate_direct_endpoint("bad-endpoint"));

    GuMobileDerivedRoom room{};
    MC_CHECK(gu_mobile_derive_room(info.room_secret_b64url, 42, &room, &err));
    MC_CHECK(room.epoch == 42);
    MC_CHECK(room.room_id && std::strlen(room.room_id) == 32);
    MC_CHECK(room.room_token && std::strlen(room.room_token) == 64);

    proto::Key32 sec32{};
    std::memcpy(sec32.data(), room_sec.data(), sec32.size());
    auto rot = proto::buildRotatePrepare(sec32, 42).value();
    MC_CHECK(gu_mobile_verify_rotate_prepare(info.room_secret_b64url, 42,
                                             rot.next_epoch,
                                             rot.next_room_id.c_str(),
                                             rot.next_room_token.c_str(),
                                             &err));
    MC_CHECK(!gu_mobile_verify_rotate_prepare(info.room_secret_b64url, 42,
                                              rot.next_epoch,
                                              std::string(32, '0').c_str(),
                                              rot.next_room_token.c_str(),
                                              &err));
    gu_mobile_free_string(&err);
    gu_mobile_free_derived_room(&room);
    gu_mobile_free_pairing_info(&info);
}

void testNoiseXXIKAndWireEncoders() {
    auto host_kp = proto::generateX25519Keypair().value();
    auto host_pub_b64 = proto::base64UrlEncodeNoPad(host_kp.public_key).value();

    GuMobileKeypair cli_kp{};
    GuMobileString err{};
    MC_CHECK(gu_mobile_generate_keypair(&cli_kp, &err));

    // Noise_XX pairing handshake
    {
        GuMobileNoiseSession *cli = gu_mobile_noise_create(
            cli_kp.private_key_b64url, host_pub_b64.c_str(), &err);
        MC_CHECK(cli != nullptr);
        proto::NoisePeerSession srv(proto::NoiseRole::Responder, host_kp, {});
        srv.setAllowPairingXX(true);

        GuMobileBytes m1{};
        MC_CHECK(gu_mobile_noise_start_xx(cli, &m1, &err));
        auto s1 = srv.handleOuterMessage(std::span<const uint8_t>(m1.data, m1.len));
        MC_CHECK(s1.ok() && s1.value().outbound_outer_frame.has_value());

        GuMobileHandshakeStep c2{};
        MC_CHECK(gu_mobile_noise_handle_outer(
            cli, s1.value().outbound_outer_frame->data(),
            s1.value().outbound_outer_frame->size(), &c2, &err));
        MC_CHECK(c2.outbound_outer.data != nullptr && c2.handshake_completed);

        auto s2 = srv.handleOuterMessage(
            std::span<const uint8_t>(c2.outbound_outer.data, c2.outbound_outer.len));
        MC_CHECK(s2.ok() && s2.value().handshake_completed);
        MC_CHECK(gu_mobile_noise_has_transport(cli));

        gu_mobile_free_handshake_step(&c2);
        gu_mobile_free_bytes(&m1);
        gu_mobile_noise_destroy(cli);
    }

    // Noise_IK reconnect + encrypted Ping + PaneManage + PaneNotification encoding
    {
        auto cli_pub = proto::base64UrlDecodeNoPad(cli_kp.public_key_b64url, proto::kDhKeyBytes).value();
        proto::Key32 cli_pub32{};
        std::memcpy(cli_pub32.data(), cli_pub.data(), cli_pub32.size());

        GuMobileNoiseSession *cli = gu_mobile_noise_create(
            cli_kp.private_key_b64url, host_pub_b64.c_str(), &err);
        MC_CHECK(cli != nullptr);
        proto::NoisePeerSession srv(proto::NoiseRole::Responder, host_kp, {cli_pub32});

        GuMobileBytes m1{};
        MC_CHECK(gu_mobile_noise_start_ik(cli, &m1, &err));
        auto s1 = srv.handleOuterMessage(std::span<const uint8_t>(m1.data, m1.len));
        MC_CHECK(s1.ok() && s1.value().outbound_outer_frame.has_value());

        GuMobileHandshakeStep c2{};
        MC_CHECK(gu_mobile_noise_handle_outer(
            cli, s1.value().outbound_outer_frame->data(),
            s1.value().outbound_outer_frame->size(), &c2, &err));
        MC_CHECK(c2.handshake_completed && gu_mobile_noise_has_transport(cli));

        GuMobileBytes ping{};
        MC_CHECK(gu_mobile_encode_ping(999, &ping, &err));
        GuMobileBytes outer{};
        MC_CHECK(gu_mobile_noise_encrypt_inner(cli, ping.data, ping.len, &outer, &err));
        auto dec = srv.handleOuterMessage(std::span<const uint8_t>(outer.data, outer.len));
        MC_CHECK(dec.ok() && dec.value().promoted_pending_transport &&
                 dec.value().inner_frame_bytes.has_value());
        auto frame = proto::decodeFrame(*dec.value().inner_frame_bytes);
        MC_CHECK(frame.ok() && std::holds_alternative<proto::PingFrame>(frame.value()) &&
                 std::get<proto::PingFrame>(frame.value()).nonce == 999);

        const char *uuid = "11111111-2222-4333-8444-555555555555";
        GuMobileBytes f_att{}, f_in{}, f_acq{}, f_rel{}, f_pm{}, f_pn{}, f_pong{};
        const uint8_t hi[] = {'h', 'i'};
        MC_CHECK(gu_mobile_encode_pane_attach(uuid, 0, uuid, false, 7, &f_att, &err));
        MC_CHECK(gu_mobile_encode_pane_input(uuid, uuid, 1, hi, sizeof(hi), &f_in, &err));
        MC_CHECK(gu_mobile_encode_lease_acquire(uuid, 1, 80, 24, true, &f_acq, &err));
        MC_CHECK(gu_mobile_encode_lease_release(uuid, 1, &f_rel, &err));
        MC_CHECK(gu_mobile_encode_pane_manage(
            static_cast<uint8_t>(proto::PaneManageOp::CreateTab), "", 80, 24, false, &f_pm, &err));
        MC_CHECK(gu_mobile_encode_pane_notification(
            uuid,
            static_cast<uint8_t>(proto::PaneNotificationKind::CommandFinished),
            true,
            0,
            "Build finished",
            "ctest passed",
            12345,
            &f_pn,
            &err));
        MC_CHECK(gu_mobile_encode_pong(999, &f_pong, &err));

        auto d_pm = proto::decodeFrame(std::span<const uint8_t>(f_pm.data, f_pm.len));
        MC_CHECK(d_pm.ok() && std::holds_alternative<proto::PaneManageFrame>(d_pm.value()));
        auto d_pn = proto::decodeFrame(std::span<const uint8_t>(f_pn.data, f_pn.len));
        MC_CHECK(d_pn.ok() && std::holds_alternative<proto::PaneNotificationFrame>(d_pn.value()));
        if (d_pn.ok() && std::holds_alternative<proto::PaneNotificationFrame>(d_pn.value())) {
            const auto &pn = std::get<proto::PaneNotificationFrame>(d_pn.value());
            MC_CHECK(pn.pane_id == uuid && pn.has_exit_code && pn.exit_code == 0 &&
                     pn.title == "Build finished" && pn.body == "ctest passed" &&
                     pn.event_id == 12345);
        }
        auto d_att = proto::decodeFrame(std::span<const uint8_t>(f_att.data, f_att.len));
        MC_CHECK(d_att.ok() && std::holds_alternative<proto::PaneAttachFrame>(d_att.value()) &&
                 std::get<proto::PaneAttachFrame>(d_att.value()).last_applied_input_seq == 7);

        gu_mobile_free_bytes(&f_pong);
        gu_mobile_free_bytes(&f_pn);
        gu_mobile_free_bytes(&f_pm);
        gu_mobile_free_bytes(&f_rel);
        gu_mobile_free_bytes(&f_acq);
        gu_mobile_free_bytes(&f_in);
        gu_mobile_free_bytes(&f_att);
        gu_mobile_free_bytes(&outer);
        gu_mobile_free_bytes(&ping);
        gu_mobile_free_handshake_step(&c2);
        gu_mobile_free_bytes(&m1);
        gu_mobile_noise_destroy(cli);
    }

    // Session C ABI smoke check
    {
        GuMobileSession *sess = gu_mobile_session_create(
            cli_kp.private_key_b64url, host_pub_b64.c_str(),
            "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee", 64, 20, &err);
        MC_CHECK(sess != nullptr);
        MC_CHECK(!gu_mobile_session_has_transport(sess));
        GuMobileBytes msg_xx{}, msg_ik{}, rf{};
        MC_CHECK(gu_mobile_session_start_xx(sess, &msg_xx, &err) && msg_xx.len > 0);
        MC_CHECK(gu_mobile_session_start_ik(sess, &msg_ik, &err) && msg_ik.len > 0);
        MC_CHECK(gu_mobile_session_pack_render_frame(sess, &rf, &err) && rf.len >= 28);
        MC_CHECK(readU16Le(rf.data) == 64 && readU16Le(rf.data + 2) == 20);
        gu_mobile_free_bytes(&rf);
        gu_mobile_free_bytes(&msg_ik);
        gu_mobile_free_bytes(&msg_xx);
        gu_mobile_session_destroy(sess);
    }

    gu_mobile_free_string(&err);
    gu_mobile_free_keypair(&cli_kp);
}

void testSnapshotAssemblerCAbi() {
    const std::string raw_text = "snapshot-c-abi-roundtrip-payload";
    const std::vector<uint8_t> raw(raw_text.begin(), raw_text.end());

    proto::StreamingSnapshotDeflater def;
    MC_CHECK(def.begin(proto::CompressionCodec::Zlib).ok());
    auto c1 = def.update(std::span<const uint8_t>(raw.data(), 12)).value();
    auto c2 = def.update(std::span<const uint8_t>(raw.data() + 12, raw.size() - 12)).value();
    proto::Sha256Digest sha{};
    uint64_t total_sz = 0;
    auto c3 = def.finish(sha, total_sz).value();
    c2.insert(c2.end(), c3.begin(), c3.end());

    const char *uuid = "11111111-2222-4333-8444-555555555555";
    GuMobileSnapshotAssembler *asmbl = gu_mobile_snapshot_create();
    MC_CHECK(asmbl != nullptr);
    GuMobileString err{};
    MC_CHECK(gu_mobile_snapshot_begin(
        asmbl, uuid, 9, static_cast<uint8_t>(proto::SnapshotFormat::GhosttySnapshot),
        static_cast<uint8_t>(proto::CompressionCodec::Zlib), "1.1.0", &err));
    MC_CHECK(gu_mobile_snapshot_feed(asmbl, uuid, 9, 0, c1.data(), c1.size(), &err));
    MC_CHECK(gu_mobile_snapshot_feed(asmbl, uuid, 9, 1, c2.data(), c2.size(), &err));

    GuMobileBytes out{};
    // Wrong sha length fails closed.
    MC_CHECK(!gu_mobile_snapshot_finish(asmbl, uuid, 9, sha.data(), 16, total_sz, &out, &err));
    gu_mobile_snapshot_reset(asmbl);

    MC_CHECK(gu_mobile_snapshot_begin(
        asmbl, uuid, 10, static_cast<uint8_t>(proto::SnapshotFormat::GhosttySnapshot),
        static_cast<uint8_t>(proto::CompressionCodec::Zlib), "1.1.0", &err));
    MC_CHECK(gu_mobile_snapshot_feed(asmbl, uuid, 10, 0, c1.data(), c1.size(), &err));
    MC_CHECK(gu_mobile_snapshot_feed(asmbl, uuid, 10, 1, c2.data(), c2.size(), &err));
    MC_CHECK(gu_mobile_snapshot_finish(
        asmbl, uuid, 10, sha.data(), sha.size(), total_sz, &out, &err));
    MC_CHECK(out.data != nullptr && out.len == raw.size() &&
             std::memcmp(out.data, raw.data(), raw.size()) == 0);

    gu_mobile_free_bytes(&out);
    gu_mobile_free_string(&err);
    gu_mobile_snapshot_destroy(asmbl);
}

void testLibghosttyVtRenderPasteAndMouse() {
    GuMobileString err{};
    GuMobileTerminal *term = gu_mobile_term_create(80, 24, &err);
    MC_CHECK(term != nullptr);
    MC_CHECK(gu_mobile_term_compress_supported(term));

    const char *sample = "\x1b[32mhello mobile-core\x1b[0m";
    MC_CHECK(gu_mobile_term_feed(
        term, reinterpret_cast<const uint8_t *>(sample), std::strlen(sample), &err));
    MC_CHECK(gu_mobile_term_resize(term, 90, 30, &err));
    MC_CHECK(gu_mobile_term_scroll_delta(term, -2, &err));
    MC_CHECK(gu_mobile_term_scroll_bottom(term, &err));

    GuMobileBytes rf{};
    MC_CHECK(gu_mobile_term_pack_render_frame(term, &rf, &err));
    MC_CHECK(rf.data != nullptr && rf.len >= 28);
    MC_CHECK(readU16Le(rf.data) == 90);
    MC_CHECK(readU16Le(rf.data + 2) == 30);
    MC_CHECK(readU32Le(rf.data + 24) >= 5);

    // Mouse disabled returns empty buffer cleanly.
    GuMobileBytes mouse{};
    MC_CHECK(gu_mobile_term_encode_mouse_event(term, 0, 0, 9, 4, 0, &mouse, &err));
    MC_CHECK(mouse.len == 0);

    // Enable SGR 1006 mouse tracking + bracketed paste mode 2004.
    const char *modes = "\x1b[?1000h\x1b[?1006h\x1b[?2004h";
    MC_CHECK(gu_mobile_term_feed(
        term, reinterpret_cast<const uint8_t *>(modes), std::strlen(modes), &err));
    MC_CHECK(gu_mobile_term_encode_mouse_event(term, 0, 0, 9, 4, 0, &mouse, &err));
    const std::string mouse_str(reinterpret_cast<const char *>(mouse.data), mouse.len);
    MC_CHECK(mouse_str == "\x1b[<0;10;5M");

    GuMobileBytes pasted{};
    MC_CHECK(gu_mobile_term_encode_paste(term, "echo 1\necho 2", true, &pasted, &err));
    const std::string pasted_str(reinterpret_cast<const char *>(pasted.data), pasted.len);
    MC_CHECK(pasted_str.find("\x1b[200~") != std::string::npos);
    MC_CHECK(pasted_str.find("\x1b[201~") != std::string::npos);

    gu_mobile_free_bytes(&pasted);
    gu_mobile_free_bytes(&mouse);
    gu_mobile_free_bytes(&rf);
    gu_mobile_free_string(&err);
    gu_mobile_term_destroy(term);
}

void testFileReceiverCAbi() {
    const std::string text = "<html><body><h1>Hello Phone</h1></body></html>";
    const std::vector<uint8_t> raw(text.begin(), text.end());
    proto::StreamingSnapshotDeflater def;
    MC_CHECK(def.begin(proto::CompressionCodec::Zlib).ok());
    auto c0 = def.update(std::span<const uint8_t>(raw.data(), 16)).value();
    auto c1 = def.update(std::span<const uint8_t>(raw.data() + 16, raw.size() - 16)).value();
    proto::Sha256Digest sha{};
    uint64_t total_sz = 0;
    auto tail = def.finish(sha, total_sz).value();
    c1.insert(c1.end(), tail.begin(), tail.end());

    const char *tid = "22222222-3333-4444-8555-666666666666";
    GuMobileFileReceiver *rx = gu_mobile_file_receiver_create();
    MC_CHECK(rx != nullptr);
    GuMobileString err{};
    GuMobileBytes ack{};
    MC_CHECK(gu_mobile_file_receiver_on_offer(
        rx, tid, 7, "index.html", "text/html", total_sz,
        static_cast<uint8_t>(proto::CompressionCodec::Zlib),
        sha.data(), sha.size(), &ack, &err));
    auto d0 = proto::decodeFrame(std::span<const uint8_t>(ack.data, ack.len));
    MC_CHECK(d0.ok() && std::holds_alternative<proto::FileAckFrame>(d0.value()) &&
             std::get<proto::FileAckFrame>(d0.value()).status == proto::FileAckStatus::Accept);
    gu_mobile_free_bytes(&ack);

    bool completed = false;
    GuMobileCompletedFile file{};
    MC_CHECK(gu_mobile_file_receiver_on_chunk(
        rx, tid, 0, false, c0.data(), c0.size(), &ack, &completed, &file, &err));
    MC_CHECK(!completed);
    auto d1 = proto::decodeFrame(std::span<const uint8_t>(ack.data, ack.len));
    MC_CHECK(d1.ok() &&
             std::get<proto::FileAckFrame>(d1.value()).status == proto::FileAckStatus::ChunkAck &&
             std::get<proto::FileAckFrame>(d1.value()).next_chunk_index == 1u);
    gu_mobile_free_bytes(&ack);

    MC_CHECK(gu_mobile_file_receiver_on_chunk(
        rx, tid, 1, true, c1.data(), c1.size(), &ack, &completed, &file, &err));
    MC_CHECK(completed);
    MC_CHECK(file.filename && std::string(file.filename) == "index.html");
    MC_CHECK(file.mime_type && std::string(file.mime_type) == "text/html");
    MC_CHECK(file.payload.len == raw.size() &&
             std::memcmp(file.payload.data, raw.data(), raw.size()) == 0);
    gu_mobile_free_completed_file(&file);
    gu_mobile_free_bytes(&ack);

    // Corrupt SHA-256 fails closed with Rejected ack.
    auto bad_sha = sha;
    bad_sha[0] ^= 0xFFu;
    MC_CHECK(gu_mobile_file_receiver_on_offer(
        rx, tid, 8, "bad.html", "text/html", total_sz,
        static_cast<uint8_t>(proto::CompressionCodec::Zlib),
        bad_sha.data(), bad_sha.size(), &ack, &err));
    gu_mobile_free_bytes(&ack);
    MC_CHECK(gu_mobile_file_receiver_on_chunk(
        rx, tid, 0, false, c0.data(), c0.size(), &ack, &completed, &file, &err));
    gu_mobile_free_bytes(&ack);
    MC_CHECK(gu_mobile_file_receiver_on_chunk(
        rx, tid, 1, true, c1.data(), c1.size(), &ack, &completed, &file, &err));
    MC_CHECK(!completed);
    auto df = proto::decodeFrame(std::span<const uint8_t>(ack.data, ack.len));
    MC_CHECK(df.ok() &&
             std::get<proto::FileAckFrame>(df.value()).status == proto::FileAckStatus::Rejected);
    gu_mobile_free_bytes(&ack);
    gu_mobile_free_string(&err);
    gu_mobile_file_receiver_destroy(rx);
}

} // namespace

int main() {
    if (!proto::ensureCryptoInit().ok()) return 2;
    testPairingCryptoAndDirectEndpoint();
    testNoiseXXIKAndWireEncoders();
    testSnapshotAssemblerCAbi();
    testLibghosttyVtRenderPasteAndMouse();
    testFileReceiverCAbi();
    if (g_failures > 0) {
        std::cerr << "mobile_core_c_abi_test: " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "mobile_core_c_abi_test: PASS\n";
    return 0;
}
