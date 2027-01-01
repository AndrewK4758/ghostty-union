#include "GhosttyUnionIOSBridge.h"

#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include <sodium.h>

#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/NoiseSession.h"
#include "ghostty_union_proto/PairingUri.h"
#include "ghostty_union_proto/WireFrames.h"

namespace {

namespace proto = ghostty_union::proto;

int g_failures = 0;

void check(bool cond, const char *expr, int line) {
    if (!cond) {
        std::cerr << "FAIL line " << line << ": " << expr << '\n';
        ++g_failures;
    }
}

#define IOS_CHECK(x) check((x), #x, __LINE__)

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
    randombytes_buf(admit.data(), admit.size());
    randombytes_buf(room_sec.data(), room_sec.size());

    proto::PairingUriPayload payload;
    payload.relay_url = "wss://relay.example.com/v1/relay";
    payload.admit_key = admit;
    payload.host_static_pubkey = host_kp.public_key;
    payload.room_derivation_secret = room_sec;
    payload.host_name = "MacBook Pro";
    payload.direct_endpoint = "192.168.50.10:39471";

    auto uri = proto::serializePairingUri(payload);
    IOS_CHECK(uri.ok());

    GuIosPairingInfo info{};
    GuIosString err{};
    IOS_CHECK(gu_ios_parse_pairing_uri(uri.value().c_str(), false, &info, &err));
    IOS_CHECK(info.relay_url && std::string(info.relay_url) == "wss://relay.example.com/v1/relay");
    IOS_CHECK(info.host_name && std::string(info.host_name) == "MacBook Pro");
    IOS_CHECK(info.direct_endpoint && std::string(info.direct_endpoint) == "192.168.50.10:39471");

    IOS_CHECK(gu_ios_validate_direct_endpoint("10.0.0.5:44443"));
    IOS_CHECK(!gu_ios_validate_direct_endpoint("bad-endpoint"));

    GuIosDerivedRoom room{};
    IOS_CHECK(gu_ios_derive_room(info.room_secret_b64url, 42, &room, &err));
    IOS_CHECK(room.epoch == 42);
    IOS_CHECK(room.room_id && std::strlen(room.room_id) == 32);
    IOS_CHECK(room.room_token && std::strlen(room.room_token) == 64);

    proto::Key32 sec32{};
    std::memcpy(sec32.data(), room_sec.data(), sec32.size());
    auto rot = proto::buildRotatePrepare(sec32, 42).value();
    IOS_CHECK(gu_ios_verify_rotate_prepare(info.room_secret_b64url, 42,
                                           rot.next_epoch,
                                           rot.next_room_id.c_str(),
                                           rot.next_room_token.c_str(),
                                           &err));
    IOS_CHECK(!gu_ios_verify_rotate_prepare(info.room_secret_b64url, 42,
                                            rot.next_epoch,
                                            std::string(32, '0').c_str(),
                                            rot.next_room_token.c_str(),
                                            &err));
    gu_ios_free_string(&err);
    gu_ios_free_derived_room(&room);
    gu_ios_free_pairing_info(&info);
}

void testNoiseXXIKAndWireEncoders() {
    auto host_kp = proto::generateX25519Keypair().value();
    auto host_pub_b64 = proto::base64UrlEncodeNoPad(host_kp.public_key).value();

    GuIosKeypair cli_kp{};
    GuIosString err{};
    IOS_CHECK(gu_ios_generate_keypair(&cli_kp, &err));

    // Noise_XX pairing handshake
    {
        GuIosNoiseSession *cli = gu_ios_noise_create(
            cli_kp.private_key_b64url, host_pub_b64.c_str(), &err);
        IOS_CHECK(cli != nullptr);
        proto::NoisePeerSession srv(proto::NoiseRole::Responder, host_kp, {});
        srv.setAllowPairingXX(true);

        GuIosBytes m1{};
        IOS_CHECK(gu_ios_noise_start_xx(cli, &m1, &err));
        auto s1 = srv.handleOuterMessage(std::span<const uint8_t>(m1.data, m1.len));
        IOS_CHECK(s1.ok() && s1.value().outbound_outer_frame.has_value());

        GuIosHandshakeStep c2{};
        IOS_CHECK(gu_ios_noise_handle_outer(
            cli, s1.value().outbound_outer_frame->data(),
            s1.value().outbound_outer_frame->size(), &c2, &err));
        IOS_CHECK(c2.outbound_outer.data != nullptr && c2.handshake_completed);

        auto s2 = srv.handleOuterMessage(
            std::span<const uint8_t>(c2.outbound_outer.data, c2.outbound_outer.len));
        IOS_CHECK(s2.ok() && s2.value().handshake_completed);
        IOS_CHECK(gu_ios_noise_has_transport(cli));

        gu_ios_free_handshake_step(&c2);
        gu_ios_free_bytes(&m1);
        gu_ios_noise_destroy(cli);
    }

    // Noise_IK reconnect + encrypted Ping + PaneManage encoding
    {
        auto cli_pub = proto::base64UrlDecodeNoPad(cli_kp.public_key_b64url, proto::kDhKeyBytes).value();
        proto::Key32 cli_pub32{};
        std::memcpy(cli_pub32.data(), cli_pub.data(), cli_pub32.size());

        GuIosNoiseSession *cli = gu_ios_noise_create(
            cli_kp.private_key_b64url, host_pub_b64.c_str(), &err);
        IOS_CHECK(cli != nullptr);
        proto::NoisePeerSession srv(proto::NoiseRole::Responder, host_kp, {cli_pub32});

        GuIosBytes m1{};
        IOS_CHECK(gu_ios_noise_start_ik(cli, &m1, &err));
        auto s1 = srv.handleOuterMessage(std::span<const uint8_t>(m1.data, m1.len));
        IOS_CHECK(s1.ok() && s1.value().outbound_outer_frame.has_value());

        GuIosHandshakeStep c2{};
        IOS_CHECK(gu_ios_noise_handle_outer(
            cli, s1.value().outbound_outer_frame->data(),
            s1.value().outbound_outer_frame->size(), &c2, &err));
        IOS_CHECK(c2.handshake_completed && gu_ios_noise_has_transport(cli));

        GuIosBytes ping{};
        IOS_CHECK(gu_ios_encode_ping(999, &ping, &err));
        GuIosBytes outer{};
        IOS_CHECK(gu_ios_noise_encrypt_inner(cli, ping.data, ping.len, &outer, &err));
        auto dec = srv.handleOuterMessage(std::span<const uint8_t>(outer.data, outer.len));
        IOS_CHECK(dec.ok() && dec.value().promoted_pending_transport &&
                  dec.value().inner_frame_bytes.has_value());
        auto frame = proto::decodeFrame(*dec.value().inner_frame_bytes);
        IOS_CHECK(frame.ok() && std::holds_alternative<proto::PingFrame>(frame.value()) &&
                  std::get<proto::PingFrame>(frame.value()).nonce == 999);

        const char *uuid = "11111111-2222-4333-8444-555555555555";
        GuIosBytes f_att{}, f_in{}, f_acq{}, f_rel{}, f_pm{}, f_pong{};
        const uint8_t hi[] = {'h', 'i'};
        IOS_CHECK(gu_ios_encode_pane_attach(uuid, 0, uuid, false, &f_att, &err));
        IOS_CHECK(gu_ios_encode_pane_input(uuid, uuid, 1, hi, sizeof(hi), &f_in, &err));
        IOS_CHECK(gu_ios_encode_lease_acquire(uuid, 1, 80, 24, true, &f_acq, &err));
        IOS_CHECK(gu_ios_encode_lease_release(uuid, 1, &f_rel, &err));
        IOS_CHECK(gu_ios_encode_pane_manage(
            static_cast<uint8_t>(proto::PaneManageOp::CreateTab), "", 80, 24, false, &f_pm, &err));
        IOS_CHECK(gu_ios_encode_pong(999, &f_pong, &err));

        auto d_pm = proto::decodeFrame(std::span<const uint8_t>(f_pm.data, f_pm.len));
        IOS_CHECK(d_pm.ok() && std::holds_alternative<proto::PaneManageFrame>(d_pm.value()));

        gu_ios_free_bytes(&f_pong);
        gu_ios_free_bytes(&f_pm);
        gu_ios_free_bytes(&f_rel);
        gu_ios_free_bytes(&f_acq);
        gu_ios_free_bytes(&f_in);
        gu_ios_free_bytes(&f_att);
        gu_ios_free_bytes(&outer);
        gu_ios_free_bytes(&ping);
        gu_ios_free_handshake_step(&c2);
        gu_ios_free_bytes(&m1);
        gu_ios_noise_destroy(cli);
    }
    gu_ios_free_string(&err);
    gu_ios_free_keypair(&cli_kp);
}

void testLibghosttyVtRenderAndPaste() {
    GuIosString err{};
    GuIosTerminal *term = gu_ios_term_create(80, 24, &err);
    IOS_CHECK(term != nullptr);
    const char *sample = "\x1b[32mhello iOS\x1b[0m";
    IOS_CHECK(gu_ios_term_feed(
        term, reinterpret_cast<const uint8_t *>(sample), std::strlen(sample), &err));
    IOS_CHECK(gu_ios_term_resize(term, 90, 30, &err));
    IOS_CHECK(gu_ios_term_scroll_delta(term, -2, &err));
    IOS_CHECK(gu_ios_term_scroll_bottom(term, &err));

    GuIosBytes rf{};
    IOS_CHECK(gu_ios_term_pack_render_frame(term, &rf, &err));
    IOS_CHECK(rf.data != nullptr && rf.len >= 28);
    IOS_CHECK(readU16Le(rf.data) == 90);
    IOS_CHECK(readU16Le(rf.data + 2) == 30);
    IOS_CHECK(readU32Le(rf.data + 24) >= 5);

    // Enable bracketed paste mode 2004 and encode multiline paste.
    const char *enable_bp = "\x1b[?2004h";
    IOS_CHECK(gu_ios_term_feed(
        term, reinterpret_cast<const uint8_t *>(enable_bp), std::strlen(enable_bp), &err));
    GuIosBytes pasted{};
    IOS_CHECK(gu_ios_term_encode_paste(term, "echo 1\necho 2", true, &pasted, &err));
    const std::string pasted_str(reinterpret_cast<const char *>(pasted.data), pasted.len);
    IOS_CHECK(pasted_str.find("\x1b[200~") != std::string::npos);
    IOS_CHECK(pasted_str.find("\x1b[201~") != std::string::npos);

    gu_ios_free_bytes(&pasted);
    gu_ios_free_bytes(&rf);
    gu_ios_free_string(&err);
    gu_ios_term_destroy(term);
}

} // namespace

int main() {
    if (sodium_init() < 0) return 2;
    testPairingCryptoAndDirectEndpoint();
    testNoiseXXIKAndWireEncoders();
    testLibghosttyVtRenderAndPaste();
    if (g_failures > 0) {
        std::cerr << "ios_bridge_test: " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "ios_bridge_test: PASS\n";
    return 0;
}
