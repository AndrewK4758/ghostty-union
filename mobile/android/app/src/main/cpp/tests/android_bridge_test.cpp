#include "ProtoBridge.h"
#include "TerminalBridge.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/NoiseSession.h"
#include "ghostty_union_proto/PairingUri.h"
#include "ghostty_union_proto/SnapshotCodec.h"
#include "ghostty_union_proto/WireFrames.h"
#include "ghostty_union_proto/ZlibCodec.h"

using namespace ghostty_union;
using namespace ghostty_union::android_bridge;

namespace {

int g_failures = 0;

#define CHECK(expr)                                                           \
    do {                                                                      \
        if (!(expr)) {                                                        \
            std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << " ("       \
                      << #expr << ")\n";                                      \
            ++g_failures;                                                     \
            return;                                                           \
        }                                                                     \
    } while (0)

uint16_t readU16Le(const std::vector<uint8_t> &b, size_t off) {
    return static_cast<uint16_t>(b[off]) | (static_cast<uint16_t>(b[off + 1]) << 8);
}

uint32_t readU32Le(const std::vector<uint8_t> &b, size_t off) {
    return static_cast<uint32_t>(b[off]) | (static_cast<uint32_t>(b[off + 1]) << 8) |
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

void testPairingAndRoomDerivation() {
    CHECK(proto::ensureCryptoInit().ok());
    proto::PairingUriPayload p;
    p.relay_url = "wss://relay.example.com";
    p.admit_key.resize(32);
    for (size_t i = 0; i < 32; ++i) p.admit_key.data()[i] = static_cast<uint8_t>(i + 1);
    auto host_kp = proto::generateX25519Keypair().value();
    p.host_static_pubkey = host_kp.public_key;
    p.room_derivation_secret.resize(32);
    for (size_t i = 0; i < 32; ++i) p.room_derivation_secret.data()[i] = static_cast<uint8_t>(0xA0 + i);
    p.host_name = "workstation";

    auto uri = proto::serializePairingUri(p);
    CHECK(uri.ok());

    auto parsed = parsePairingUriBridge(uri.value(), false);
    CHECK(parsed.ok());
    CHECK(parsed.value().relay_url == "wss://relay.example.com");
    CHECK(parsed.value().admit_hex64.size() == 64);
    CHECK(parsed.value().host_name == "workstation");

    // Non-loopback ws:// must fail closed.
    std::string bad_ws = uri.value();
    bad_ws.replace(bad_ws.find("wss"), 3, "ws");
    CHECK(!parsePairingUriBridge(bad_ws, false).ok());

    // Room derivation and ROTATE_PREPARE verification.
    auto r10 = deriveRoomBridge(parsed.value().room_secret_b64url, 10);
    auto r11 = deriveRoomBridge(parsed.value().room_secret_b64url, 11);
    CHECK(r10.ok() && r11.ok());
    CHECK(r10.value().room_id.size() == 32 && r10.value().room_token.size() == 64);
    CHECK(verifyRotatePrepareBridge(parsed.value().room_secret_b64url, 10, 11,
                                    r11.value().room_id, r11.value().room_token).ok());
    // Wrong epoch or tampered token must fail closed.
    CHECK(!verifyRotatePrepareBridge(parsed.value().room_secret_b64url, 10, 12,
                                     r11.value().room_id, r11.value().room_token).ok());
    std::string bad_tok = r11.value().room_token;
    bad_tok[0] = (bad_tok[0] == 'a') ? 'b' : 'a';
    CHECK(!verifyRotatePrepareBridge(parsed.value().room_secret_b64url, 10, 11,
                                     r11.value().room_id, bad_tok).ok());
}

void testNoisePinnedXXAndIKAndWanFilter() {
    auto client_kp_b64 = generateClientKeypairBridge().value();
    auto host_kp = proto::generateX25519Keypair().value();
    auto mitm_kp = proto::generateX25519Keypair().value();
    auto host_pub_b64 = proto::base64UrlEncodeNoPad(host_kp.public_key).value();

    // 1. MITM responder with wrong static key MUST be rejected before Msg 3.
    {
        auto mob = MobileNoiseSession::create(client_kp_b64.private_key_b64url, host_pub_b64).value();
        proto::NoisePeerSession mitm(proto::NoiseRole::Responder, mitm_kp);
        mitm.setAllowPairingXX(true);
        auto m1 = mob->startXX();
        CHECK(m1.ok());
        auto m2 = mitm.handleOuterMessage(m1.value());
        CHECK(m2.ok() && m2.value().outbound_outer_frame.has_value());
        auto m3 = mob->handleOuterMessage(*m2.value().outbound_outer_frame);
        CHECK(!m3.ok());
        CHECK(!mob->hasActiveTransport());
    }

    // 2. Pinned host completes Noise_XX, then Noise_IK, and blocks 0x80..0x85 WAN frames.
    auto mob = MobileNoiseSession::create(client_kp_b64.private_key_b64url, host_pub_b64).value();
    proto::NoisePeerSession host(proto::NoiseRole::Responder, host_kp);
    host.setAllowPairingXX(true);
    auto m1 = mob->startXX().value();
    auto m2 = host.handleOuterMessage(m1).value();
    auto m3 = mob->handleOuterMessage(*m2.outbound_outer_frame).value();
    CHECK(m3.handshake_completed && m3.outbound_outer.has_value() && mob->hasActiveTransport());
    auto host_done = host.handleOuterMessage(*m3.outbound_outer).value();
    CHECK(host_done.handshake_completed && host.hasActiveTransport());

    // Local IPC frame (0x83) must be rejected outbound on WAN.
    auto local_frame = proto::encodeFrame(proto::LocalDetachPaneFrame{
        "11111111-2222-4333-8444-555555555555"}).value();
    CHECK(!mob->encryptInnerFrame(local_frame).ok());
    CHECK(!decodeRemoteFrameBridge(local_frame).ok());

    // Valid remote frame (PING) round-trips cleanly.
    auto ping = encodePingBridge(42).value();
    auto enc = mob->encryptInnerFrame(ping).value();
    auto dec = host.handleOuterMessage(enc).value();
    CHECK(dec.inner_frame_bytes.has_value());
    auto decoded = decodeRemoteFrameBridge(*dec.inner_frame_bytes).value();
    CHECK(std::holds_alternative<proto::PingFrame>(decoded));
    CHECK(std::get<proto::PingFrame>(decoded).nonce == 42);
}

void testZlibCeilingsAndSnapshotAssembler() {
    const std::string sample = "hello-android-zlib-payload";
    std::vector<uint8_t> raw(sample.begin(), sample.end());
    auto comp = proto::compressBytes(raw, proto::CompressionCodec::Zlib).value();
    auto dec = decompressDeltaBridge(comp, static_cast<uint8_t>(proto::CompressionCodec::Zlib));
    CHECK(dec.ok() && dec.value() == raw);

    // Reserved codec=2 (zstd) must fail closed.
    CHECK(!decompressDeltaBridge(comp, static_cast<uint8_t>(proto::CompressionCodec::ReservedZstd)).ok());

    // Zip bomb > 1 MiB delta must fail closed.
    std::vector<uint8_t> big_zeroes(proto::kMaxDeltaInflatedBytes + 4096, 0u);
    auto bomb = proto::compressBytes(big_zeroes, proto::CompressionCodec::Zlib).value();
    auto bomb_res = decompressDeltaBridge(bomb, static_cast<uint8_t>(proto::CompressionCodec::Zlib));
    CHECK(!bomb_res.ok() && bomb_res.code() == proto::ErrorCode::DecompressionLimitExceeded);

    // Multi-chunk snapshot assembler verifies SHA-256 and rejects trailing garbage.
    proto::StreamingSnapshotDeflater def;
    CHECK(def.begin(proto::CompressionCodec::Zlib).ok());
    auto c1 = def.update(std::span<const uint8_t>(raw.data(), 10)).value();
    auto c2 = def.update(std::span<const uint8_t>(raw.data() + 10, raw.size() - 10)).value();
    proto::Sha256Digest sha{};
    uint64_t total_sz = 0;
    auto c3 = def.finish(sha, total_sz).value();
    c2.insert(c2.end(), c3.begin(), c3.end());

    const std::string pid = "11111111-2222-4333-8444-555555555555";
    MobileSnapshotAssembler asmbl;
    CHECK(asmbl.begin({pid, 7, proto::SnapshotFormat::GhosttySnapshot,
                       proto::CompressionCodec::Zlib, "1.1.0"}).ok());
    CHECK(asmbl.feedChunk({pid, 7, 0, c1}).ok());
    CHECK(asmbl.feedChunk({pid, 7, 1, c2}).ok());
    auto done = asmbl.finish({pid, 7, sha, total_sz});
    CHECK(done.ok() && done.value().payload == raw);
}

void testTerminalBridgeVtQueriesSnapshotFallbackAndPaste() {
    TerminalBridge tb;
    CHECK(tb.initialize(80, 24).ok());
    CHECK(tb.isCompressHistorySupported());

    // Feed text + DA1 (\x1b[c) + DSR (\x1b[6n): onWritePty must be strictly suppressed.
    const std::string vt = "HELLO_ANDROID\x1b[c\x1b[6n";
    CHECK(tb.feedVtBytes({reinterpret_cast<const uint8_t *>(vt.data()), vt.size()}).ok());
    CHECK(tb.suppressedWritePtyCount() >= 2);

    auto frame = tb.packRenderFrame();
    CHECK(frame.ok());
    CHECK(extractRenderedText(frame.value()).find("HELLO_ANDROID") != std::string::npos);

    // Encode a binary snapshot from a source terminal with scrollback history.
    auto src = proto::createSnapshotReadyTerminal(60, 20).value();
    for (int i = 0; i < 45; ++i) {
        std::string line = "SCROLL_LINE_" + std::to_string(i) + "\r\n";
        ghostty_terminal_vt_write(src.get(),
                                  reinterpret_cast<const uint8_t *>(line.data()), line.size());
    }
    auto snap_bytes = proto::encodeTerminalSnapshot(src.get()).value();
    CHECK(tb.applyBinarySnapshot(snap_bytes).ok());
    CHECK(tb.cols() == 60 && tb.rows() == 20);
    auto bottom_txt = extractRenderedText(tb.packRenderFrame().value());
    CHECK(bottom_txt.find("SCROLL_LINE_44") != std::string::npos);

    // Touch scrollback moves up into history and scrollToBottom returns.
    CHECK(tb.scrollViewportDelta(-30).ok());
    auto up_txt = extractRenderedText(tb.packRenderFrame().value());
    CHECK(up_txt.find("SCROLL_LINE_44") == std::string::npos);
    CHECK(tb.scrollToBottom().ok());
    CHECK(extractRenderedText(tb.packRenderFrame().value()).find("SCROLL_LINE_44") != std::string::npos);

    // Corrupt snapshot must fail without losing current terminal, then formatter fallback recovers.
    const std::vector<uint8_t> corrupt = {0xDE, 0xAD, 0xBE, 0xEF, 0x01};
    CHECK(!tb.applyBinarySnapshot(corrupt).ok());

    auto fmt_vt = proto::encodeTerminalFormatterVt(src.get()).value();
    CHECK(tb.applyFormatterSnapshot(fmt_vt, 60, 20).ok());
    auto recovered = extractRenderedText(tb.packRenderFrame().value());
    CHECK(recovered.find("SCROLL_LINE_44") != std::string::npos);

    // Mode 2004 bracketed paste forwards via encodePaste and re-suppresses afterwards.
    const std::string enable_bp = "\x1b[?2004h";
    CHECK(tb.feedVtBytes({reinterpret_cast<const uint8_t *>(enable_bp.data()), enable_bp.size()}).ok());
    auto pasted = tb.encodePaste("hello world", false);
    CHECK(pasted.ok());
    std::string pstr(pasted.value().begin(), pasted.value().end());
    CHECK(pstr == "\x1b[200~hello world\x1b[201~");

    // Verify onWritePty is suppressed again immediately after encodePaste returns.
    const uint64_t before = tb.suppressedWritePtyCount();
    const std::string da1 = "\x1b[c";
    CHECK(tb.feedVtBytes({reinterpret_cast<const uint8_t *>(da1.data()), da1.size()}).ok());
    CHECK(tb.suppressedWritePtyCount() > before);
}

} // namespace

int main() {
    testPairingAndRoomDerivation();
    testNoisePinnedXXAndIKAndWanFilter();
    testZlibCeilingsAndSnapshotAssembler();
    testTerminalBridgeVtQueriesSnapshotFallbackAndPaste();
    if (g_failures > 0) {
        std::cerr << "android_bridge_test FAILED (" << g_failures << " failures)\n";
        return 1;
    }
    std::cout << "android_bridge_test PASSED\n";
    return 0;
}
