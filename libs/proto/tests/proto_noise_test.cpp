#include "NoiseKatVectors.h"
#include "TestUtil.h"

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <sodium/crypto_generichash_blake2b.h>

#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/NoiseSession.h"
#include "ghostty_union_proto/WireFrames.h"

using namespace ghostty_union::proto;
using namespace ghostty_union::proto::test;

namespace {

void testHmacBlake2bRfc2104Distinction() {
    const std::vector<uint8_t> key(32, 0x42);
    const std::vector<uint8_t> data = {'n', 'o', 'i', 's', 'e'};
    auto hmac_res = hmacBlake2b512(key, data);
    PROTO_CHECK(hmac_res.ok());

    Hash64 keyed_blake{};
    PROTO_CHECK_EQ(
        crypto_generichash_blake2b(keyed_blake.data(), keyed_blake.size(),
                                   data.data(), data.size(),
                                   key.data(), key.size()),
        0);
    PROTO_CHECK(hmac_res.value() != keyed_blake);

    const std::vector<uint8_t> long_key(200, 0xA5);
    auto long_hmac = hmacBlake2b512(long_key, data);
    auto hashed_key = blake2b512(long_key);
    PROTO_CHECK(long_hmac.ok() && hashed_key.ok());
    auto equiv_hmac = hmacBlake2b512(hashed_key.value(), data);
    PROTO_CHECK(equiv_hmac.ok() && long_hmac.value() == equiv_hmac.value());
}

void runNoiseKat(NoisePattern pattern,
                 size_t hs_msgs,
                 const char *expected_hh_hex,
                 const std::array<const char *, 6> &expected_cts) {
    const auto prologue = fromHex(kKatPrologue);
    auto init_kp = x25519KeypairFromPrivate(arrayFromHex<32>(kKatInitStatic));
    auto resp_kp = x25519KeypairFromPrivate(arrayFromHex<32>(kKatRespStatic));
    PROTO_CHECK(init_kp.ok() && resp_kp.ok());

    std::optional<Key32> init_rs;
    if (pattern == NoisePattern::IK) {
        init_rs = arrayFromHex<32>(kKatInitRemoteStatic);
        PROTO_CHECK(resp_kp.value().public_key == *init_rs);
    }

    NoiseHandshake init_hs(pattern, NoiseRole::Initiator);
    NoiseHandshake resp_hs(pattern, NoiseRole::Responder);
    PROTO_CHECK(init_hs.initialize(init_kp.value(), init_rs, prologue).ok());
    PROTO_CHECK(resp_hs.initialize(resp_kp.value(), std::nullopt, prologue).ok());
    PROTO_CHECK(init_hs.setFixedEphemeralForTest(arrayFromHex<32>(kKatInitEphemeral)).ok());
    PROTO_CHECK(resp_hs.setFixedEphemeralForTest(arrayFromHex<32>(kKatRespEphemeral)).ok());

    for (size_t i = 0; i < hs_msgs; ++i) {
        const auto p = fromHex(kKatPayloads[i]);
        auto &writer = (i % 2 == 0) ? init_hs : resp_hs;
        auto &reader = (i % 2 == 0) ? resp_hs : init_hs;
        auto ct = writer.writeMessage(p);
        PROTO_CHECK(ct.ok());
        PROTO_CHECK_EQ(toHex(ct.value()), std::string(expected_cts[i]));
        auto dec = reader.readMessage(ct.value());
        PROTO_CHECK(dec.ok() && dec.value() == p);
    }

    auto init_t = init_hs.split();
    auto resp_t = resp_hs.split();
    PROTO_CHECK(init_t.ok() && resp_t.ok());
    const auto expected_hh = arrayFromHex<64>(expected_hh_hex);
    PROTO_CHECK(init_t.value().handshake_hash == expected_hh);
    PROTO_CHECK(resp_t.value().handshake_hash == expected_hh);

    for (size_t i = hs_msgs; i < 6; ++i) {
        const auto p = fromHex(kKatPayloads[i]);
        const bool from_init = (i % 2 == 0);
        auto &sender = from_init ? init_t.value().send : resp_t.value().send;
        auto &receiver = from_init ? resp_t.value().recv : init_t.value().recv;
        auto ct = sender.encryptWithAd({}, p);
        PROTO_CHECK(ct.ok());
        PROTO_CHECK_EQ(toHex(ct.value()), std::string(expected_cts[i]));
        auto dec = receiver.decryptWithAd({}, ct.value());
        PROTO_CHECK(dec.ok() && dec.value() == p);
    }
}

void testNonceExhaustionReplayAndLowOrderDh() {
    auto kp = generateX25519Keypair();
    PROTO_CHECK(kp.ok());
    const Key32 zeros{};
    PROTO_CHECK(!x25519Dh(kp.value().private_key, zeros).ok());

    CipherState send_c, recv_c;
    Key32 k{};
    k.fill(0x33);
    send_c.initializeKey(k);
    recv_c.initializeKey(k);

    const std::vector<uint8_t> msg = {'h', 'i'};
    auto ct0 = send_c.encryptWithAd({}, msg);
    PROTO_CHECK(ct0.ok());
    auto pt0 = recv_c.decryptWithAd({}, ct0.value());
    PROTO_CHECK(pt0.ok() && pt0.value() == msg);
    PROTO_CHECK_EQ(recv_c.decryptWithAd({}, ct0.value()).code(),
                   ErrorCode::CryptoFailure);

    auto ct1 = send_c.encryptWithAd({}, msg);
    PROTO_CHECK(ct1.ok());
    auto tampered = ct1.value();
    tampered[0] ^= 0x01;
    PROTO_CHECK_EQ(recv_c.decryptWithAd({}, tampered).code(),
                   ErrorCode::CryptoFailure);
    auto pt1 = recv_c.decryptWithAd({}, ct1.value());
    PROTO_CHECK(pt1.ok() && pt1.value() == msg);

    send_c.setNonceForTest(std::numeric_limits<uint64_t>::max());
    recv_c.setNonceForTest(std::numeric_limits<uint64_t>::max());
    PROTO_CHECK_EQ(send_c.encryptWithAd({}, msg).code(), ErrorCode::NonceExhausted);
    PROTO_CHECK_EQ(recv_c.decryptWithAd({}, ct1.value()).code(),
                   ErrorCode::NonceExhausted);
}

void testPreSplitMutatingAndLocalIpcRejection() {
    auto host_kp = generateX25519Keypair();
    auto dev_kp = generateX25519Keypair();
    PROTO_CHECK(host_kp.ok() && dev_kp.ok());

    const std::string uuid = "123e4567-e89b-12d3-a456-426614174000";
    const std::vector<std::pair<FrameVariant, ErrorCode>> blocked_frames = {
        {PaneInputFrame{uuid, uuid, 1, {'l', 's', '\n'}}, ErrorCode::HandshakeRequired},
        {LeaseAcquireFrame{uuid, 0, 80, 24, false}, ErrorCode::HandshakeRequired},
        {LeaseReleaseFrame{uuid, 1}, ErrorCode::HandshakeRequired},
        {LocalSpawnPaneFrame{uuid, "/bin/sh", {}, {}, "/", "", 80, 24},
         ErrorCode::AuthRejected},
        {LocalPairControlFrame{PairControlOp::ReloadDevices, "", "", "", "", ""},
         ErrorCode::AuthRejected},
        {LocalWorkspaceLayoutFrame{{TabLayoutEntry{"tab-0", "Main", 0, {uuid}}}},
         ErrorCode::AuthRejected},
    };

    for (const auto &[frame, expected_err] : blocked_frames) {
        std::vector<ProtocolEvent> events;
        NoisePeerSession host(NoiseRole::Responder, host_kp.value(),
                              {dev_kp.value().public_key},
                              [&](const ProtocolEvent &ev) { events.push_back(ev); });
        host.setAllowPairingXX(true);
        auto inner = encodeFrame(frame);
        PROTO_CHECK(inner.ok());

        NoiseHandshake raw_client(NoisePattern::IK, NoiseRole::Initiator);
        PROTO_CHECK(raw_client.initialize(dev_kp.value(),
                                          host_kp.value().public_key).ok());
        auto msg1 = encodeOuterEnvelope(OuterMessageType::NoiseIK,
                                        raw_client.writeMessage(inner.value()).value());
        PROTO_CHECK(msg1.ok());

        auto resp = host.handleOuterMessage(msg1.value());
        PROTO_CHECK(resp.ok() && !host.hasActiveTransport() &&
                    !host.hasPendingTransport() &&
                    resp.value().outbound_outer_frame.has_value());
        PROTO_CHECK(!events.empty() &&
                    events.back().category == EventCategory::AuthRejected);

        auto parsed_outer = parseOuterEnvelope(*resp.value().outbound_outer_frame);
        PROTO_CHECK(parsed_outer.ok() &&
                    parsed_outer.value().type == OuterMessageType::NoiseIK);
        auto dec_err = decodeFrame(raw_client.readMessage(parsed_outer.value().body).value());
        PROTO_CHECK(dec_err.ok() &&
                    std::holds_alternative<ErrorFrame>(dec_err.value()) &&
                    std::get<ErrorFrame>(dec_err.value()).code == expected_err);

        NoiseHandshake raw_xx(NoisePattern::XX, NoiseRole::Initiator);
        PROTO_CHECK(raw_xx.initialize(dev_kp.value()).ok());
        auto xx1 = encodeOuterEnvelope(OuterMessageType::NoiseXX,
                                       raw_xx.writeMessage(inner.value()).value());
        PROTO_CHECK(xx1.ok());
        PROTO_CHECK_EQ(host.handleOuterMessage(xx1.value()).code(), expected_err);
        PROTO_CHECK(!host.hasActiveTransport());
    }
}

void testPairingPinDefaultDenyAndRemoteIpcRejection() {
    auto host_kp = generateX25519Keypair();
    auto dev_a = generateX25519Keypair();
    auto mitm_kp = generateX25519Keypair();
    PROTO_CHECK(host_kp.ok() && dev_a.ok() && mitm_kp.ok());

    // Default-deny: allow_xx_pairing_ starts false, rejecting Noise_XX Msg 1.
    NoisePeerSession closed_host(NoiseRole::Responder, host_kp.value(),
                                 {dev_a.value().public_key});
    NoisePeerSession client_a(NoiseRole::Initiator, dev_a.value());
    auto xx1 = client_a.startXX(host_kp.value().public_key);
    PROTO_CHECK(xx1.ok());
    PROTO_CHECK_EQ(closed_host.handleOuterMessage(xx1.value()).code(),
                   ErrorCode::AuthRejected);

    // MITM responder with rogue static key fails Initiator pin check before Msg 3.
    std::vector<ProtocolEvent> client_events;
    NoisePeerSession pinned_client(NoiseRole::Initiator, dev_a.value(), {},
                                   [&](const ProtocolEvent &ev) {
                                       client_events.push_back(ev);
                                   });
    NoisePeerSession rogue_host(NoiseRole::Responder, mitm_kp.value());
    rogue_host.setAllowPairingXX(true);
    auto m1 = pinned_client.startXX(host_kp.value().public_key);
    auto m2 = rogue_host.handleOuterMessage(m1.value());
    PROTO_CHECK(m2.ok() && m2.value().outbound_outer_frame.has_value());
    PROTO_CHECK_EQ(pinned_client.handleOuterMessage(*m2.value().outbound_outer_frame).code(),
                   ErrorCode::AuthRejected);
    PROTO_CHECK(!pinned_client.hasActiveTransport());
    PROTO_CHECK(!client_events.empty() &&
                client_events.back().category == EventCategory::AuthRejected);

    // Legitimate single-use Noise_XX auto-disarms after Msg 3; second XX rejected.
    NoisePeerSession host(NoiseRole::Responder, host_kp.value(),
                          {dev_a.value().public_key});
    host.setAllowPairingXX(true);
    auto h1 = host.handleOuterMessage(xx1.value());
    auto c2 = client_a.handleOuterMessage(*h1.value().outbound_outer_frame);
    auto h3 = host.handleOuterMessage(*c2.value().outbound_outer_frame);
    PROTO_CHECK(h3.ok() && host.hasActiveTransport());

    NoisePeerSession attacker(NoiseRole::Initiator, mitm_kp.value());
    auto second_xx = attacker.startXX(host_kp.value().public_key);
    PROTO_CHECK(second_xx.ok());
    PROTO_CHECK_EQ(host.handleOuterMessage(second_xx.value()).code(),
                   ErrorCode::AuthRejected);
    PROTO_CHECK(host.hasActiveTransport());

    // All Local IPC frames (0x80..0x86, incl. LocalWorkspaceLayout 0x86) are rejected on WAN.
    for (uint8_t t = 0x80; t <= 0x86; ++t) {
        PROTO_CHECK(!isRemoteWireFrameType(t));
        PROTO_CHECK(isLocalIpcFrameType(t));
        PROTO_CHECK(isKnownFrameType(t));
    }
    const std::string uuid = "123e4567-e89b-12d3-a456-426614174000";
    auto local_spawn = encodeFrame(LocalSpawnPaneFrame{
        uuid, "/bin/sh", {}, {}, "/", "", 80, 24});
    auto local_layout = encodeFrame(LocalWorkspaceLayoutFrame{{
        TabLayoutEntry{"tab-0", "Main", 0, {uuid}}}});
    PROTO_CHECK(local_spawn.ok() && local_layout.ok());
    PROTO_CHECK_EQ(client_a.encryptTransport(local_spawn.value()).code(),
                   ErrorCode::AuthRejected);
    PROTO_CHECK_EQ(client_a.encryptTransport(local_layout.value()).code(),
                   ErrorCode::AuthRejected);

    // Simulate hostile peer encrypting 0x80 and 0x86 directly with raw TransportPair keys.
    for (const auto &blocked_inner : {local_spawn.value(), local_layout.value()}) {
        NoiseHandshake i_hs(NoisePattern::IK, NoiseRole::Initiator);
        NoisePeerSession r_sess(NoiseRole::Responder, host_kp.value(),
                                {dev_a.value().public_key});
        PROTO_CHECK(i_hs.initialize(dev_a.value(), host_kp.value().public_key).ok());
        auto ik1 = encodeOuterEnvelope(OuterMessageType::NoiseIK,
                                       i_hs.writeMessage({}).value());
        auto r_ik2 = r_sess.handleOuterMessage(ik1.value());
        PROTO_CHECK(r_ik2.ok() && r_ik2.value().outbound_outer_frame.has_value());
        auto p2 = parseOuterEnvelope(*r_ik2.value().outbound_outer_frame);
        PROTO_CHECK(i_hs.readMessage(p2.value().body).ok());
        auto raw_pair = i_hs.split();
        PROTO_CHECK(raw_pair.ok());
        auto bad_ct = encodeOuterEnvelope(
            OuterMessageType::NoiseTransport,
            raw_pair.value().send.encryptWithAd({}, blocked_inner).value());
        PROTO_CHECK_EQ(r_sess.handleOuterMessage(bad_ct.value()).code(),
                       ErrorCode::AuthRejected);
        PROTO_CHECK(!r_sess.hasActiveTransport());
    }
}

void testPendingTransportReplayAndCeilingBounds() {
    auto host_kp = generateX25519Keypair();
    auto dev_a = generateX25519Keypair();
    auto dev_evil = generateX25519Keypair();
    PROTO_CHECK(host_kp.ok() && dev_a.ok() && dev_evil.ok());

    std::vector<ProtocolEvent> events;
    NoisePeerSession host(NoiseRole::Responder, host_kp.value(),
                          {dev_a.value().public_key},
                          [&](const ProtocolEvent &ev) { events.push_back(ev); });
    host.setAllowPairingXX(true);
    NoisePeerSession client_a(NoiseRole::Initiator, dev_a.value());

    auto xx1 = client_a.startXX(host_kp.value().public_key);
    auto h1 = host.handleOuterMessage(xx1.value());
    auto c2 = client_a.handleOuterMessage(*h1.value().outbound_outer_frame);
    auto h3 = host.handleOuterMessage(*c2.value().outbound_outer_frame);
    PROTO_CHECK(h3.ok() && host.hasActiveTransport());

    NoisePeerSession evil(NoiseRole::Initiator, dev_evil.value());
    PROTO_CHECK_EQ(host.handleOuterMessage(
        evil.startIK(host_kp.value().public_key).value()).code(),
        ErrorCode::AuthRejected);

    // Replayed valid Noise_IK Msg 1 stores keys only in pending_transport; active stays live.
    NoisePeerSession client_roam(NoiseRole::Initiator, dev_a.value());
    auto valid_ik1 = client_roam.startIK(host_kp.value().public_key);
    auto h_replay = host.handleOuterMessage(valid_ik1.value());
    PROTO_CHECK(h_replay.ok() && host.hasActiveTransport() && host.hasPendingTransport());

    auto ping1 = encodeFrame(PingFrame{42}).value();
    auto h_old = host.handleOuterMessage(client_a.encryptTransport(ping1).value());
    PROTO_CHECK(h_old.ok() && !h_old.value().promoted_pending_transport);

    // Genuine role-replace promotes pending_transport on first valid NOISE_TRANSPORT.
    PROTO_CHECK(client_roam.handleOuterMessage(*h_replay.value().outbound_outer_frame).ok());
    auto ping2 = encodeFrame(PingFrame{99}).value();
    auto h_new = host.handleOuterMessage(client_roam.encryptTransport(ping2).value());
    PROTO_CHECK(h_new.ok() && h_new.value().promoted_pending_transport &&
                !host.hasPendingTransport());
    PROTO_CHECK_EQ(host.handleOuterMessage(client_a.encryptTransport(ping1).value()).code(),
                   ErrorCode::CryptoFailure);

    // 1,048,598 B valid transport ceiling vs 1,048,599..1,048,641 B FrameTooLarge.
    std::vector<uint8_t> max_payload(kMaxInnerPayloadBytes, 0x5A);
    auto max_inner = encodeRawInnerFrame(FrameType::PaneDelta, max_payload).value();
    auto max_outer = client_roam.encryptTransport(max_inner).value();
    PROTO_CHECK_EQ(max_outer.size(), kMaxValidTransportOuterBytes);
    PROTO_CHECK(host.handleOuterMessage(max_outer).ok());

    for (const size_t bad_sz : {kMaxValidTransportOuterBytes + 1,
                                kRelayMaxOuterWsBytes,
                                kRelayMaxOuterWsBytes + 1}) {
        std::vector<uint8_t> oversized(bad_sz, 0x00);
        oversized[0] = static_cast<uint8_t>(OuterMessageType::NoiseTransport);
        PROTO_CHECK_EQ(host.handleOuterMessage(oversized).code(),
                       ErrorCode::FrameTooLarge);
    }
    PROTO_CHECK(!events.empty() &&
                events.back().category == EventCategory::CodecLimitExceeded);
}

} // namespace

int main() {
    testHmacBlake2bRfc2104Distinction();
    runNoiseKat(NoisePattern::XX, 3, kKatXXHandshakeHash, kKatXXCiphertexts);
    runNoiseKat(NoisePattern::IK, 2, kKatIKHandshakeHash, kKatIKCiphertexts);
    testNonceExhaustionReplayAndLowOrderDh();
    testPreSplitMutatingAndLocalIpcRejection();
    testPairingPinDefaultDenyAndRemoteIpcRejection();
    testPendingTransportReplayAndCeilingBounds();
    if (g_failures > 0) {
        std::cerr << "proto_noise_test: " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "proto_noise_test: PASS\n";
    return 0;
}
