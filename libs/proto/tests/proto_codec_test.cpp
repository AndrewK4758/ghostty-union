#include "ProtoLayoutTests.h"
#include "TestUtil.h"

#include <cstdint>
#include <string>
#include <vector>

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/PairingUri.h"
#include "ghostty_union_proto/WireFrames.h"
#include "ghostty_union_proto/ZlibCodec.h"

using namespace ghostty_union::proto;
using namespace ghostty_union::proto::test;

namespace {

constexpr const char *kUuidA = "123e4567-e89b-12d3-a456-426614174000";
constexpr const char *kUuidB = "abcdef01-2345-6789-abcd-ef0123456789";

void testAllWireAndLocalFramesRoundTrip() {
    const Sha256Digest digest = arrayFromHex<32>(
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");

    const std::vector<FrameVariant> frames = {
        WorkspaceStateFrame{{
            PaneSummary{kUuidA, "zsh", "/tmp", 120, 40,
                        PromptState::WaitingForInput, LeaseHolder::Desktop, 7, true},
            PaneSummary{kUuidB, "vim", "/home/user", 52, 30,
                        PromptState::Running, LeaseHolder::Mobile, 9, true},
        }},
        PaneAttachFrame{kUuidA, 42, "1.1.0", kCodecBitRaw | kCodecBitZlib,
                        kUuidB, false, 12},
        PaneDeltaFrame{kUuidA, 43, CompressionCodec::Zlib, {1, 2, 3, 4}},
        PaneSnapshotBeginFrame{kUuidA, 44, SnapshotFormat::GhosttySnapshot,
                               CompressionCodec::Zlib, "1.1.0"},
        PaneSnapshotChunkFrame{kUuidA, 44, 0, {0x78, 0x9c, 0x03, 0x00}},
        PaneSnapshotEndFrame{kUuidA, 44, digest, 4096},
        PaneInputFrame{kUuidA, kUuidB, 13, {'e', 'c', 'h', 'o', '\n'}},
        InputAckFrame{kUuidA, kUuidB, 13},
        LeaseAcquireFrame{kUuidA, 9, 52, 30, true},
        LeaseStateFrame{kUuidA, 10, LeaseHolder::Mobile, "pixel-9", 52, 30},
        LeaseReleaseFrame{kUuidA, 10},
        PingFrame{0xDEADBEEFCAFEBABEull},
        PongFrame{0xDEADBEEFCAFEBABEull},
        ErrorFrame{ErrorCode::UnsupportedCodec, "codec 2 not supported"},
        RotatePrepareFrame{
            12345,
            "0123456789abcdef0123456789abcdef",
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
        },
        LocalSpawnPaneFrame{kUuidA, "/bin/zsh", {"-l"},
                            {{"TERM", "xterm-256color"}}, "/home/user",
                            "/tmp/p.history", 100, 30},
        LocalPaneMetaFrame{kUuidA, "/var/tmp", false, PromptState::Running, 0, false},
        LocalConfigUpdateFrame{"wss://relay.example.com/v1/relay", 45, true, true, ""},
        LocalPairControlFrame{PairControlOp::CommitPairedDevice, "dev-1",
                              "Pixel", "wss://relay.example.com/v1/relay",
                              "pub_b64", "sec_b64"},
        LocalPairControlFrame{PairControlOp::StartHandoff, "dev-1", "", "", "", ""},
        LocalPairControlFrame{PairControlOp::StopHandoff, "", "", "", "", ""},
        LocalDetachPaneFrame{kUuidA},
        LocalTerminatePaneFrame{kUuidA, 9},
        LocalWorkspaceLayoutFrame{{
            TabLayoutEntry{"tab-1", "Main", 0, {kUuidA, kUuidB}},
        }},
    };

    for (const auto &f : frames) {
        auto enc = encodeFrame(f);
        PROTO_CHECK(enc.ok());
        auto dec = decodeFrame(enc.value());
        PROTO_CHECK(dec.ok());
        PROTO_CHECK_EQ(dec.value().index(), f.index());
        auto re_enc = encodeFrame(dec.value());
        PROTO_CHECK(re_enc.ok());
        PROTO_CHECK(re_enc.value() == enc.value());
    }
}

void testMalformedFramesAndControlSanitization() {
    // Empty, truncated, trailing byte, unknown type.
    PROTO_CHECK_EQ(decodeFrame({}).code(), ErrorCode::MalformedFrame);
    const std::vector<uint8_t> trunc = {0x0C, 0x00, 0x00, 0x00, 0x08, 0x01};
    PROTO_CHECK_EQ(decodeFrame(trunc).code(), ErrorCode::MalformedFrame);

    auto valid_ping = encodeFrame(PingFrame{7});
    PROTO_CHECK(valid_ping.ok());
    auto trailing = valid_ping.value();
    trailing.push_back(0x00);
    PROTO_CHECK_EQ(decodeFrame(trailing).code(), ErrorCode::MalformedFrame);

    const std::vector<uint8_t> unknown = {0x7F, 0x00, 0x00, 0x00, 0x00};
    PROTO_CHECK_EQ(decodeFrame(unknown).code(), ErrorCode::UnknownFrameType);

    // Oversized inner length (> 1 MiB).
    ByteWriter over;
    over.writeU8(static_cast<uint8_t>(FrameType::Ping));
    over.writeU32BE(static_cast<uint32_t>(kMaxInnerPayloadBytes + 1));
    PROTO_CHECK_EQ(decodeRawInnerFrame(over.data()).code(),
                   ErrorCode::FrameTooLarge);

    // Invalid UUID rejected on encode and decode.
    PROTO_CHECK_EQ(encodeFrame(LocalDetachPaneFrame{"NOT-A-UUID"}).code(),
                   ErrorCode::InvalidArgument);
    PROTO_CHECK_EQ(
        encodeFrame(LocalDetachPaneFrame{"123E4567-e89b-12d3-a456-426614174000"}).code(),
        ErrorCode::InvalidArgument);

    // ERROR reason strips ASCII control chars and invalid UTF-8 on encode; decode rejects raw invalid UTF-8.
    auto err_enc = encodeFrame(ErrorFrame{ErrorCode::MalformedFrame,
                                          "bad\r\n\x1b[31mframe\x7f\xFF\xFE"});
    PROTO_CHECK(err_enc.ok());
    auto err_dec = decodeFrame(err_enc.value());
    PROTO_CHECK(err_dec.ok());
    PROTO_CHECK_EQ(std::get<ErrorFrame>(err_dec.value()).reason, "bad[31mframe");

    ByteWriter bad_err;
    bad_err.writeU16BE(static_cast<uint16_t>(ErrorCode::MalformedFrame));
    PROTO_CHECK(bad_err.writeString16("\xFF\xFE\x80").ok());
    auto bad_err_raw = encodeRawInnerFrame(FrameType::Error, bad_err.data()).value();
    PROTO_CHECK_EQ(decodeFrame(bad_err_raw).code(), ErrorCode::MalformedFrame);

    // Encode/decode field ceiling symmetry: encode never emits undecodable oversized strings.
    PROTO_CHECK_EQ(encodeFrame(WorkspaceStateFrame{{
        PaneSummary{kUuidA, std::string(kMaxTitleBytes + 1, 'T'), "/tmp", 80, 24,
                    PromptState::Unknown, LeaseHolder::None, 0, true}}}).code(),
        ErrorCode::FrameTooLarge);
    PROTO_CHECK_EQ(encodeFrame(PaneAttachFrame{
        kUuidA, 0, std::string(kMaxVtVersionBytes + 1, '1'), kCodecBitRaw,
        kUuidB, false, 0}).code(), ErrorCode::FrameTooLarge);
    PROTO_CHECK_EQ(encodeFrame(LeaseStateFrame{
        kUuidA, 1, LeaseHolder::Mobile, std::string(kMaxDeviceIdBytes + 1, 'd'),
        80, 24}).code(), ErrorCode::FrameTooLarge);
    PROTO_CHECK_EQ(encodeFrame(LocalSpawnPaneFrame{
        kUuidA, std::string(kMaxPathBytes + 1, 'p'), {}, {}, "/", "", 80, 24}).code(),
        ErrorCode::FrameTooLarge);
}

void testZlibCodecAndZipBombDefense() {
    // Delta raw (codec=0) & zlib (codec=1) round-trip.
    std::vector<uint8_t> sample(8192);
    for (size_t i = 0; i < sample.size(); ++i) {
        sample[i] = static_cast<uint8_t>('A' + (i % 26));
    }
    auto raw_out = compressBytes(sample, CompressionCodec::Raw);
    PROTO_CHECK(raw_out.ok() && raw_out.value() == sample);
    auto raw_dec = decompressSingleFrame(raw_out.value(), 0);
    PROTO_CHECK(raw_dec.ok() && raw_dec.value() == sample);

    auto z_out = compressBytes(sample, CompressionCodec::Zlib);
    PROTO_CHECK(z_out.ok() && z_out.value().size() < sample.size());
    auto z_dec = decompressSingleFrame(z_out.value(), 1);
    PROTO_CHECK(z_dec.ok() && z_dec.value() == sample);

    // Reserved codec=2 (zstd) and codec=99 fail closed.
    std::vector<ProtocolEvent> events;
    auto cb = [&](const ProtocolEvent &ev) { events.push_back(ev); };
    PROTO_CHECK_EQ(decompressSingleFrame(z_out.value(), 2, kMaxDeltaInflatedBytes, cb).code(),
                   ErrorCode::UnsupportedCodec);
    PROTO_CHECK_EQ(decompressSingleFrame(z_out.value(), 99, kMaxDeltaInflatedBytes, cb).code(),
                   ErrorCode::UnsupportedCodec);
    PROTO_CHECK(!events.empty() &&
                events.back().category == EventCategory::CodecLimitExceeded);

    // Trailing non-stream byte rejected.
    auto z_trailing = z_out.value();
    z_trailing.push_back(0x00);
    PROTO_CHECK_EQ(decompressSingleFrame(z_trailing, 1).code(),
                   ErrorCode::MalformedFrame);

    // Truncated stream rejected.
    auto z_trunc = z_out.value();
    z_trunc.pop_back();
    PROTO_CHECK_EQ(decompressSingleFrame(z_trunc, 1).code(),
                   ErrorCode::MalformedFrame);

    // Exact 1 MiB delta succeeds; 1 MiB + 1 fails; empty zlib fails.
    PROTO_CHECK_EQ(decompressSingleFrame({}, 1).code(), ErrorCode::MalformedFrame);
    std::vector<uint8_t> delta_exact(kMaxDeltaInflatedBytes, 0x22);
    auto z_exact = compressBytes(delta_exact, CompressionCodec::Zlib, 9);
    PROTO_CHECK(z_exact.ok());
    auto d_exact = decompressSingleFrame(z_exact.value(), 1);
    PROTO_CHECK(d_exact.ok() && d_exact.value().size() == kMaxDeltaInflatedBytes);

    std::vector<uint8_t> delta_over(kMaxDeltaInflatedBytes + 1, 0x00);
    auto z_delta_over = compressBytes(delta_over, CompressionCodec::Zlib, 9);
    PROTO_CHECK(z_delta_over.ok());
    PROTO_CHECK_EQ(decompressSingleFrame(z_delta_over.value(), 1).code(),
                   ErrorCode::DecompressionLimitExceeded);

    // Multi-chunk snapshot continuous RFC 1950 stream + SHA-256 verification.
    StreamingSnapshotDeflater deflater;
    PROTO_CHECK(deflater.begin(CompressionCodec::Zlib).ok());
    std::vector<uint8_t> compressed_stream;
    for (int i = 0; i < 4; ++i) {
        auto c = deflater.update(sample);
        PROTO_CHECK(c.ok());
        compressed_stream.insert(compressed_stream.end(), c.value().begin(), c.value().end());
    }
    Sha256Digest expected_sha{};
    uint64_t expected_sz = 0;
    auto fin = deflater.finish(expected_sha, expected_sz);
    PROTO_CHECK(fin.ok());
    compressed_stream.insert(compressed_stream.end(), fin.value().begin(), fin.value().end());
    PROTO_CHECK_EQ(expected_sz, sample.size() * 4);

    StreamingSnapshotInflater inflater;
    PROTO_CHECK(inflater.begin(1, kMaxSnapshotInflatedBytes).ok());
    for (size_t off = 0; off < compressed_stream.size(); off += 17) {
        const size_t len = std::min<size_t>(17, compressed_stream.size() - off);
        PROTO_CHECK(inflater.feedChunk(
            std::span<const uint8_t>(compressed_stream).subspan(off, len)).ok());
    }
    auto inflated = inflater.finish(expected_sha, expected_sz);
    PROTO_CHECK(inflated.ok() && inflated.value().size() == expected_sz);

    // SHA-256 mismatch rejected.
    StreamingSnapshotInflater bad_sha_inf;
    PROTO_CHECK(bad_sha_inf.begin(1).ok());
    PROTO_CHECK(bad_sha_inf.feedChunk(compressed_stream).ok());
    auto wrong_sha = expected_sha;
    wrong_sha[0] ^= 0xFF;
    PROTO_CHECK_EQ(bad_sha_inf.finish(wrong_sha, expected_sz).code(),
                   ErrorCode::ChecksumMismatch);

    // 65 MiB zip-bomb compressed from < 100 KiB aborts at 64 MiB ceiling.
    StreamingSnapshotDeflater bomb_def;
    PROTO_CHECK(bomb_def.begin(CompressionCodec::Zlib, 9).ok());
    std::vector<uint8_t> zeros_1m(1024 * 1024, 0x00);
    std::vector<uint8_t> bomb_z;
    for (int i = 0; i < 65; ++i) {
        auto c = bomb_def.update(zeros_1m);
        PROTO_CHECK(c.ok());
        bomb_z.insert(bomb_z.end(), c.value().begin(), c.value().end());
    }
    Sha256Digest bomb_sha{};
    uint64_t bomb_sz = 0;
    auto bomb_fin = bomb_def.finish(bomb_sha, bomb_sz);
    PROTO_CHECK(bomb_fin.ok());
    bomb_z.insert(bomb_z.end(), bomb_fin.value().begin(), bomb_fin.value().end());
    PROTO_CHECK(bomb_z.size() < 128 * 1024);

    StreamingSnapshotInflater bomb_inf;
    PROTO_CHECK(bomb_inf.begin(1, kMaxSnapshotInflatedBytes, cb).ok());
    auto bomb_res = bomb_inf.feedChunk(bomb_z);
    PROTO_CHECK_EQ(bomb_res.code(), ErrorCode::DecompressionLimitExceeded);
    PROTO_CHECK(bomb_inf.isPoisoned());
    PROTO_CHECK(bomb_inf.totalInflatedBytes() <= kMaxSnapshotInflatedBytes);
}

void testPairingUriAdmitBridgeAndRoomRollover() {
    PairingUriPayload p;
    p.relay_url = "wss://relay.example.com/v1/relay";
    p.admit_key.assign(arrayFromHex<32>(
        "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"));
    p.host_static_pubkey = arrayFromHex<32>(
        "31e0303fd6418d2f8c0e78b91f22e8caed0fbe48656dcf4767e4834f701b8f62");
    p.room_derivation_secret.assign(arrayFromHex<32>(
        "ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100"));
    p.host_name = "workstation-01";

    auto uri = serializePairingUri(p);
    PROTO_CHECK(uri.ok());
    auto parsed = parsePairingUri(uri.value());
    PROTO_CHECK(parsed.ok());
    PROTO_CHECK_EQ(parsed.value().relay_url, p.relay_url);
    PROTO_CHECK_EQ(parsed.value().host_name, p.host_name);
    PROTO_CHECK(constantTimeEqual(parsed.value().admit_key.span(), p.admit_key.span()));
    PROTO_CHECK(parsed.value().host_static_pubkey == p.host_static_pubkey);
    PROTO_CHECK(constantTimeEqual(parsed.value().room_derivation_secret.span(),
                                  p.room_derivation_secret.span()));

    // Canonical 32B <-> lowercase hex64 admission key bridge.
    auto hex64 = admitKeyToBearerHex(parsed.value().admit_key.span());
    PROTO_CHECK(hex64.ok());
    PROTO_CHECK_EQ(hex64.value(),
                   "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff");
    auto back = admitKeyFromHex(hex64.value());
    PROTO_CHECK(back.ok());
    PROTO_CHECK(constantTimeEqual(back.value().span(), p.admit_key.span()));
    PROTO_CHECK(!admitKeyFromHex("0011").ok());
    PROTO_CHECK(!admitKeyFromHex(
        "0x112233445566778899aabbccddeeff00112233445566778899aabbccddeeff").ok());

    // TTL helper (5m = 300s).
    PROTO_CHECK(!isPairingUriExpired(1000, 1299));
    PROTO_CHECK(isPairingUriExpired(1000, 1300));
    PROTO_CHECK(isPairingUriExpired(1000, 999));

    // Malformed URIs rejected fail-closed.
    auto bad_ws = p;
    bad_ws.relay_url = "ws://relay.example.com/v1/relay";
    PROTO_CHECK(!serializePairingUri(bad_ws).ok());

    auto loop_ws = p;
    loop_ws.relay_url = "ws://127.0.0.1:8080/v1/relay";
    PROTO_CHECK(!serializePairingUri(loop_ws).ok());
    PROTO_CHECK(serializePairingUri(loop_ws, {true}).ok());
    loop_ws.relay_url = "ws://[::1]:8080/v1/relay";
    PROTO_CHECK(serializePairingUri(loop_ws, {true}).ok());
    PROTO_CHECK(!validateRelayUrl("wss://[]/v1/relay").ok());
    PROTO_CHECK(!validateRelayUrl("wss://relay.example.com:0/v1/relay").ok());
    PROTO_CHECK(!parsePairingUri(uri.value() + "%00").ok());

    auto spoof_ws = p;
    spoof_ws.relay_url = "ws://127.0.0.1.evil.com/v1/relay";
    PROTO_CHECK(!serializePairingUri(spoof_ws, {true}).ok());

    auto userinfo = p;
    userinfo.relay_url = "wss://user@relay.example.com/v1/relay";
    PROTO_CHECK(!serializePairingUri(userinfo).ok());

    auto long_name = p;
    long_name.host_name = std::string(65, 'x');
    PROTO_CHECK(!serializePairingUri(long_name).ok());

    // Strict RFC 3629 UTF-8 validation on PairingUri host_name (valid & invalid).
    auto utf8_ok = p;
    utf8_ok.host_name = "dev-caf\xC3\xA9-\xE2\x82\xAC";
    auto utf8_uri = serializePairingUri(utf8_ok);
    PROTO_CHECK(utf8_uri.ok() &&
                parsePairingUri(utf8_uri.value()).value().host_name == utf8_ok.host_name);
    for (const std::string bad_utf8 : {"\xFF\xFE\x80", "\xED\xA0\x80",
                                       "\xC0\xAF", "\xF4\x90\x80\x80"}) {
        auto bad_name = p;
        bad_name.host_name = bad_utf8;
        PROTO_CHECK(!serializePairingUri(bad_name).ok());
    }
    const auto bad_uri_pos = uri.value().find("&name=");
    PROTO_CHECK(!parsePairingUri(uri.value().substr(0, bad_uri_pos) +
                                 "&name=%FF%FE%80").ok());

    PROTO_CHECK(!parsePairingUri(uri.value() + "&name=dup").ok());
    PROTO_CHECK(!parsePairingUri(uri.value() + "&extra=1").ok());

    // Drift-free 3300s epoch derivation, +-1 skew, and 20 consecutive rollovers.
    Key32 secret_a{};
    for (size_t i = 0; i < 32; ++i) secret_a[i] = p.room_derivation_secret.data()[i];
    Key32 secret_b = secret_a;
    secret_b[0] ^= 0x01;

    const auto skew0 = roomSkewEpochs(0);
    PROTO_CHECK_EQ(skew0.size(), 2u);
    PROTO_CHECK_EQ(skew0[0], 0u);
    PROTO_CHECK_EQ(skew0[1], 1u);

    const uint64_t start_utc = 1700000000ull;
    const uint64_t start_epoch = roomEpochForUtc(start_utc);
    const auto skew_mid = roomSkewEpochs(start_epoch);
    PROTO_CHECK_EQ(skew_mid.size(), 3u);
    PROTO_CHECK_EQ(skew_mid[0], start_epoch - 1);
    PROTO_CHECK_EQ(skew_mid[1], start_epoch);
    PROTO_CHECK_EQ(skew_mid[2], start_epoch + 1);

    auto room_a = deriveRoom(secret_a, start_epoch);
    auto room_b = deriveRoom(secret_b, start_epoch);
    PROTO_CHECK(room_a.ok() && room_b.ok());
    PROTO_CHECK(isLowerHex(room_a.value().room_id, 32));
    PROTO_CHECK(isLowerHex(room_a.value().room_token, 64));
    PROTO_CHECK(room_a.value().room_id != room_b.value().room_id);

    for (uint64_t step = 0; step < 20; ++step) {
        const uint64_t e = start_epoch + step;
        const uint64_t boundary = (e + 1) * kRoomEpochSeconds;
        PROTO_CHECK(!shouldRotatePrepare(boundary - 61, e));
        PROTO_CHECK(shouldRotatePrepare(boundary - 60, e));
        auto rot = buildRotatePrepare(secret_a, e);
        PROTO_CHECK(rot.ok());
        PROTO_CHECK_EQ(rot.value().next_epoch, e + 1);
        PROTO_CHECK(verifyRotatePrepare(secret_a, e, rot.value()).ok());
        PROTO_CHECK(!verifyRotatePrepare(secret_b, e, rot.value()).ok());

        auto wrong_epoch = rot.value();
        wrong_epoch.next_epoch = e + 2;
        PROTO_CHECK(!verifyRotatePrepare(secret_a, e, wrong_epoch).ok());
    }

    // Optional &direct= endpoint round-trip & strict validation.
    auto with_direct = p;
    with_direct.direct_endpoint = "192.168.50.10:39471";
    auto uri_direct = serializePairingUri(with_direct);
    PROTO_CHECK(uri_direct.ok());
    auto parsed_direct = parsePairingUri(uri_direct.value());
    PROTO_CHECK(parsed_direct.ok() && parsed_direct.value().direct_endpoint == "192.168.50.10:39471");

    auto with_v6 = p;
    with_v6.direct_endpoint = "[fd00::1]:39471";
    auto uri_v6 = serializePairingUri(with_v6);
    PROTO_CHECK(uri_v6.ok());
    auto parsed_v6 = parsePairingUri(uri_v6.value());
    PROTO_CHECK(parsed_v6.ok() && parsed_v6.value().direct_endpoint == "[fd00::1]:39471");

    // 5-param URI without &direct= stays byte-compatible with empty direct_endpoint.
    PROTO_CHECK(uri.value().find("&direct=") == std::string::npos);
    PROTO_CHECK(parsePairingUri(uri.value()).value().direct_endpoint.empty());

    for (const std::string bad_ep : {
             "http://192.168.1.1:8080", "192.168.1.1:0", "192.168.1.1:70000",
             "192.168.1.1:80/path", "192.168.1.1 80", "user@192.168.1.1:80",
             ":8080", "[fd00::1]"}) {
        PROTO_CHECK(!validateDirectEndpoint(bad_ep).ok());
        auto bad_p = p;
        bad_p.direct_endpoint = bad_ep;
        PROTO_CHECK(!serializePairingUri(bad_p).ok());
    }
    PROTO_CHECK(!parsePairingUri(uri.value() + "&direct=bad:0").ok());
    PROTO_CHECK(!parsePairingUri(uri_direct.value() + "&direct=10.0.0.1:1234").ok());
}

void testPaneManageAndLocalConfigCompat() {
    const std::string uuid = "123e4567-e89b-12d3-a456-426614174000";
    PROTO_CHECK(isRemoteWireFrameType(static_cast<uint8_t>(FrameType::PaneManage)));
    PROTO_CHECK(isMutatingFrameType(FrameType::PaneManage));
    for (uint8_t t = 0x80; t <= 0x86; ++t) {
        PROTO_CHECK(!isRemoteWireFrameType(t));
    }

    for (const auto &pm : {
             PaneManageFrame{PaneManageOp::CreateTab, "", 100, 32, false},
             PaneManageFrame{PaneManageOp::SplitPane, uuid, 80, 24, true},
             PaneManageFrame{PaneManageOp::CloseExitedPane, uuid, 80, 24, false}}) {
        auto enc = encodeFrame(pm);
        PROTO_CHECK(enc.ok());
        auto dec = decodeFrame(enc.value());
        PROTO_CHECK(dec.ok() && std::holds_alternative<PaneManageFrame>(dec.value()));
        const auto &out = std::get<PaneManageFrame>(dec.value());
        PROTO_CHECK_EQ(static_cast<uint8_t>(out.op), static_cast<uint8_t>(pm.op));
        PROTO_CHECK_EQ(out.target_pane_id, pm.target_pane_id);
        PROTO_CHECK_EQ(out.cols, pm.cols);
        PROTO_CHECK_EQ(out.rows, pm.rows);
        PROTO_CHECK_EQ(out.split_vertical, pm.split_vertical);
    }

    PROTO_CHECK(!encodeFrame(PaneManageFrame{PaneManageOp::CreateTab, uuid, 80, 24, false}).ok());
    PROTO_CHECK(!encodeFrame(PaneManageFrame{PaneManageOp::SplitPane, "", 80, 24, false}).ok());
    PROTO_CHECK(!encodeFrame(PaneManageFrame{PaneManageOp::CloseExitedPane, "bad", 80, 24, false}).ok());
    PROTO_CHECK(!encodeFrame(PaneManageFrame{static_cast<PaneManageOp>(9), uuid, 80, 24, false}).ok());

    // LocalConfigUpdateFrame round-trip (5 fields) and legacy 3-field decode fallback.
    LocalConfigUpdateFrame cfg{"wss://relay.example.com", 45, true, false, "192.168.50.10:39471"};
    auto cfg_enc = encodeFrame(cfg);
    PROTO_CHECK(cfg_enc.ok());
    auto cfg_dec = decodeFrame(cfg_enc.value());
    PROTO_CHECK(cfg_dec.ok() && std::holds_alternative<LocalConfigUpdateFrame>(cfg_dec.value()));
    const auto &c_out = std::get<LocalConfigUpdateFrame>(cfg_dec.value());
    PROTO_CHECK_EQ(c_out.relay_url, cfg.relay_url);
    PROTO_CHECK_EQ(c_out.idle_timeout_minutes, 45u);
    PROTO_CHECK_EQ(c_out.daemon_enabled, true);
    PROTO_CHECK_EQ(c_out.allow_remote_pane_manage, false);
    PROTO_CHECK_EQ(c_out.direct_listen, "192.168.50.10:39471");

    ByteWriter legacy;
    PROTO_CHECK(legacy.writeString16("wss://old.example.com").ok());
    legacy.writeU32BE(20);
    legacy.writeU8(1);
    auto legacy_raw = encodeRawInnerFrame(FrameType::LocalConfigUpdate, legacy.data());
    PROTO_CHECK(legacy_raw.ok());
    auto legacy_dec = decodeFrame(legacy_raw.value());
    PROTO_CHECK(legacy_dec.ok() && std::holds_alternative<LocalConfigUpdateFrame>(legacy_dec.value()));
    const auto &l_out = std::get<LocalConfigUpdateFrame>(legacy_dec.value());
    PROTO_CHECK_EQ(l_out.relay_url, "wss://old.example.com");
    PROTO_CHECK_EQ(l_out.idle_timeout_minutes, 20u);
    PROTO_CHECK_EQ(l_out.daemon_enabled, true);
    PROTO_CHECK_EQ(l_out.allow_remote_pane_manage, true);
    PROTO_CHECK(l_out.direct_listen.empty());
}

void testPaneNotificationFrame() {
    const std::string uuid = "123e4567-e89b-12d3-a456-426614174000";
    PROTO_CHECK(isRemoteWireFrameType(static_cast<uint8_t>(FrameType::PaneNotification)));
    PROTO_CHECK(isRemoteWireFrameType(static_cast<uint8_t>(FrameType::FileOpenRequest)));
    PROTO_CHECK(isRemoteWireFrameType(static_cast<uint8_t>(FrameType::FileAck)));
    PROTO_CHECK(!isRemoteWireFrameType(0x16u));
    PROTO_CHECK(isLocalIpcFrameType(static_cast<uint8_t>(FrameType::LocalSendFile)));
    PROTO_CHECK(!isLocalIpcFrameType(0x88u));
    PROTO_CHECK(!isMutatingFrameType(FrameType::PaneNotification));

    for (const auto &pn : {
             PaneNotificationFrame{uuid, PaneNotificationKind::CommandFinished, true, 0,
                                   "Command finished", "cargo build", 1u},
             PaneNotificationFrame{uuid, PaneNotificationKind::CommandFinished, true, -2,
                                   "Command failed", "make test", 2u},
             PaneNotificationFrame{uuid, PaneNotificationKind::NeedsAttention, false, 0,
                                   "Pane needs attention", "Terminal bell", 3u},
             PaneNotificationFrame{uuid, PaneNotificationKind::TerminalNotification, false, 0,
                                   "Build done", "All green", 42u}}) {
        auto enc = encodeFrame(pn);
        PROTO_CHECK(enc.ok());
        auto dec = decodeFrame(enc.value());
        PROTO_CHECK(dec.ok() && std::holds_alternative<PaneNotificationFrame>(dec.value()));
        const auto &out = std::get<PaneNotificationFrame>(dec.value());
        PROTO_CHECK_EQ(out.pane_id, pn.pane_id);
        PROTO_CHECK_EQ(static_cast<uint8_t>(out.kind), static_cast<uint8_t>(pn.kind));
        PROTO_CHECK_EQ(out.has_exit_code, pn.has_exit_code);
        PROTO_CHECK_EQ(out.exit_code, pn.exit_code);
        PROTO_CHECK_EQ(out.title, pn.title);
        PROTO_CHECK_EQ(out.body, pn.body);
        PROTO_CHECK_EQ(out.event_id, pn.event_id);
    }

    // Reject bad kind, bad UUID, oversized title/body, control chars.
    PROTO_CHECK(!encodeFrame(PaneNotificationFrame{
        uuid, static_cast<PaneNotificationKind>(9), false, 0, "t", "b", 1u}).ok());
    PROTO_CHECK(!encodeFrame(PaneNotificationFrame{
        "bad-uuid", PaneNotificationKind::CommandFinished, false, 0, "t", "b", 1u}).ok());
    PROTO_CHECK(!encodeFrame(PaneNotificationFrame{
        uuid, PaneNotificationKind::NeedsAttention, false, 0,
        std::string(kMaxNotificationTitleBytes + 1, 'a'), "b", 1u}).ok());
    PROTO_CHECK(!encodeFrame(PaneNotificationFrame{
        uuid, PaneNotificationKind::NeedsAttention, false, 0,
        "t", std::string(kMaxNotificationBodyBytes + 1, 'b'), 1u}).ok());
    PROTO_CHECK(!encodeFrame(PaneNotificationFrame{
        uuid, PaneNotificationKind::TerminalNotification, false, 0, "bad\nline", "b", 1u}).ok());
    PROTO_CHECK(!encodeFrame(PaneNotificationFrame{
        uuid, PaneNotificationKind::TerminalNotification, false, 0, "t", "bad\x07", 1u}).ok());
}

void testRemoteFileTransferFrames() {
    const std::string tid = "123e4567-e89b-12d3-a456-426614174000";
    const std::string pid = "abcdef01-2345-6789-abcd-ef0123456789";
    const Sha256Digest sha = arrayFromHex<32>(
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");

    const std::vector<FrameVariant> frames = {
        FileOpenRequestFrame{pid, "./report.html", 7u},
        FileOpenRequestFrame{"", "/tmp/report.html", 8u},
        FileOfferFrame{tid, 7u, "report.html", "text/html", 2048u, CompressionCodec::Zlib, sha},
        FileChunkFrame{tid, 0u, false, {0x78, 0x9c, 0x01, 0x02}},
        FileChunkFrame{tid, 1u, true, {0x03, 0x04}},
        FileAckFrame{tid, FileAckStatus::Accept, 0u, ""},
        FileAckFrame{tid, FileAckStatus::ChunkAck, 1u, ""},
        FileAckFrame{tid, FileAckStatus::Completed, 2u, ""},
        FileAckFrame{tid, FileAckStatus::Rejected, 0u, "checksum_mismatch"},
        LocalSendFileFrame{"/tmp/report.html", "pixel-9"},
        LocalConfigUpdateFrame{"wss://relay.example.com/v1/relay", 30u, true, true, "", true},
    };

    for (const auto &f : frames) {
        auto enc = encodeFrame(f);
        PROTO_CHECK(enc.ok());
        auto dec = decodeFrame(enc.value());
        PROTO_CHECK(dec.ok());
        PROTO_CHECK_EQ(dec.value().index(), f.index());
        auto re_enc = encodeFrame(dec.value());
        PROTO_CHECK(re_enc.ok() && re_enc.value() == enc.value());
    }

    // Legacy LocalConfigUpdate without trailing allow_remote_file_open byte defaults to false.
    {
        LocalConfigUpdateFrame cfg{"wss://relay.example.com/v1/relay", 30u, true, true, "", true};
        auto enc = encodeFrame(cfg).value();
        enc.pop_back();
        const uint32_t new_len = static_cast<uint32_t>(enc.size() - kInnerHeaderBytes);
        enc[1] = static_cast<uint8_t>((new_len >> 24) & 0xFFu);
        enc[2] = static_cast<uint8_t>((new_len >> 16) & 0xFFu);
        enc[3] = static_cast<uint8_t>((new_len >> 8) & 0xFFu);
        enc[4] = static_cast<uint8_t>(new_len & 0xFFu);
        auto dec = decodeFrame(enc);
        PROTO_CHECK(dec.ok() && std::holds_alternative<LocalConfigUpdateFrame>(dec.value()));
        PROTO_CHECK(!std::get<LocalConfigUpdateFrame>(dec.value()).allow_remote_file_open);
    }

    // Reject path traversal filenames, >16 MiB offer, invalid ack status, bad UUID.
    PROTO_CHECK(!encodeFrame(FileOfferFrame{tid, 1u, "../secret", "text/plain", 10u, CompressionCodec::Raw, sha}).ok());
    PROTO_CHECK(!encodeFrame(FileOfferFrame{tid, 1u, "a/b.txt", "text/plain", 10u, CompressionCodec::Raw, sha}).ok());
    PROTO_CHECK(!encodeFrame(FileOfferFrame{tid, 1u, "a\\b.txt", "text/plain", 10u, CompressionCodec::Raw, sha}).ok());
    PROTO_CHECK(!encodeFrame(FileOfferFrame{tid, 1u, ".", "text/plain", 10u, CompressionCodec::Raw, sha}).ok());
    PROTO_CHECK(!encodeFrame(FileOfferFrame{tid, 1u, "..", "text/plain", 10u, CompressionCodec::Raw, sha}).ok());
    PROTO_CHECK(!encodeFrame(FileOfferFrame{tid, 1u, "big.bin", "application/octet-stream",
                                            kMaxRemoteFileBytes + 1u, CompressionCodec::Zlib, sha}).ok());
    PROTO_CHECK(!encodeFrame(FileAckFrame{tid, static_cast<FileAckStatus>(9), 0u, ""}).ok());
    PROTO_CHECK(!encodeFrame(FileOpenRequestFrame{"not-a-uuid", "/tmp/a", 1u}).ok());
    PROTO_CHECK(!encodeFrame(FileOfferFrame{"not-a-uuid", 1u, "a.txt", "text/plain", 1u, CompressionCodec::Raw, sha}).ok());
}

} // namespace

int main() {
    testAllWireAndLocalFramesRoundTrip();
    testMalformedFramesAndControlSanitization();
    testPaneSummaryLayoutAndMetaExtensions();
    testZlibCodecAndZipBombDefense();
    testPairingUriAdmitBridgeAndRoomRollover();
    testPaneManageAndLocalConfigCompat();
    testPaneNotificationFrame();
    testRemoteFileTransferFrames();
    if (g_failures > 0) {
        std::cerr << "proto_codec_test: " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "proto_codec_test: PASS\n";
    return 0;
}
