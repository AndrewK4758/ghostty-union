#include "ghostty_union_net_ws/WsCrypto.h"
#include "ghostty_union_net_ws/WsFrameCodec.h"
#include "ghostty_union_net_ws/WsHttpUtil.h"
#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/CryptoUtil.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define WS_CHECK(expr)                                                                 \
    do {                                                                               \
        if (!(expr)) {                                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);       \
            std::exit(1);                                                              \
        }                                                                              \
    } while (0)

int main() {
    using namespace ghostty_union;
    using namespace ghostty_union::net_ws;

    // 1. RFC 6455 Sec-WebSocket-Accept canonical test vector.
    static constexpr std::string_view kKey = "dGhlIHNhbXBsZSBub25jZQ==";
    WS_CHECK(isValidWsKeyBase64(kKey));
    WS_CHECK(!isValidWsKeyBase64("dGhlIHNhbXBsZSBub25jZQ="));
    WS_CHECK(!isValidWsKeyBase64("dGhlIHNhbXBsZSBub25jZR==")); // non-zero trailing pad bits

    char accept[29]{};
    WS_CHECK(computeWsAccept(kKey, accept));
    WS_CHECK(std::string_view(accept, 28) == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    char resp[256]{};
    size_t resp_len = 0;
    WS_CHECK(buildWsUpgradeResponse(kKey, resp, resp_len));
    const std::string_view resp_sv(resp, resp_len);
    WS_CHECK(resp_sv.starts_with("HTTP/1.1 101 Switching Protocols\r\n"));
    WS_CHECK(findHttpHeaderEnd(resp_sv) == resp_len);
    WS_CHECK(resp_sv.find("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != std::string_view::npos);

    // 2. HTTP utility helpers.
    WS_CHECK(iequalsAscii("Upgrade", "uPgRaDe"));
    WS_CHECK(trimHttpWs(" \tvalue\t ") == "value");
    WS_CHECK(isValidHttpHeaderName("X-Room-Token"));
    WS_CHECK(!isValidHttpHeaderName("Bad Header"));
    WS_CHECK(hasConnectionUpgradeToken("keep-alive, Upgrade"));
    WS_CHECK(!hasConnectionUpgradeToken("keep-alive"));
    uint16_t port = 0;
    WS_CHECK(parsePortNumber("443", port) && port == 443);
    WS_CHECK(!parsePortNumber("0", port));
    WS_CHECK(!parsePortNumber("65536", port));
    WS_CHECK(!parsePortNumber("44a", port));

    // 3. Close code allowlist & frame encode/decode validation.
    WS_CHECK(isValidWsCloseCode(proto::kWsCloseNormal));
    WS_CHECK(isValidWsCloseCode(proto::kWsCloseRoleReplaced));
    WS_CHECK(!isValidWsCloseCode(1005));
    WS_CHECK(!isValidWsCloseCode(1006));
    WS_CHECK(!isValidWsCloseCode(5000));

    const std::vector<uint8_t> payload(300, 0x42);
    const auto srv_bin = encodeWsFrame(kWsOpBinary, payload, /*masked=*/false);
    auto h1 = parseWsFrameHeader(srv_bin, WsMaskMode::RequireUnmasked, false, 0,
                                 proto::kRelayMaxOuterWsBytes);
    WS_CHECK(h1.status == WsHeaderStatus::Ok && h1.fin && h1.opcode == kWsOpBinary &&
             h1.payload_len == 300u && h1.header_bytes == 4u);

    const auto cli_bin = encodeWsFrame(kWsOpBinary, payload, /*masked=*/true);
    auto h2 = parseWsFrameHeader(cli_bin, WsMaskMode::RequireMasked, false, 0,
                                 proto::kRelayMaxOuterWsBytes);
    WS_CHECK(h2.status == WsHeaderStatus::Ok && h2.fin && h2.opcode == kWsOpBinary &&
             h2.payload_len == 300u && h2.header_bytes == 8u);
    for (size_t i = 0; i < payload.size(); ++i) {
        WS_CHECK(static_cast<uint8_t>(cli_bin[h2.header_bytes + i] ^ h2.mask_key[i & 3u]) ==
                 payload[i]);
    }

    // Wrong mask direction rejected.
    WS_CHECK(parseWsFrameHeader(srv_bin, WsMaskMode::RequireMasked, false, 0,
                                proto::kRelayMaxOuterWsBytes).status == WsHeaderStatus::ProtocolError);
    WS_CHECK(parseWsFrameHeader(cli_bin, WsMaskMode::RequireUnmasked, false, 0,
                                proto::kRelayMaxOuterWsBytes).status == WsHeaderStatus::ProtocolError);

    // Non-canonical 16-bit and 64-bit lengths rejected.
    const uint8_t nc16[4]{0x82, 126, 0x00, 125};
    WS_CHECK(parseWsFrameHeader(nc16, WsMaskMode::RequireUnmasked, false, 0,
                                proto::kRelayMaxOuterWsBytes).status == WsHeaderStatus::ProtocolError);
    const uint8_t nc64[10]{0x82, 127, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
    WS_CHECK(parseWsFrameHeader(nc64, WsMaskMode::RequireUnmasked, false, 0,
                                proto::kRelayMaxOuterWsBytes).status == WsHeaderStatus::ProtocolError);
    const uint8_t msb64[10]{0x82, 127, 0x80, 0, 0, 0, 0, 1, 0, 0};
    WS_CHECK(parseWsFrameHeader(msb64, WsMaskMode::RequireUnmasked, false, 0,
                                proto::kRelayMaxOuterWsBytes).status == WsHeaderStatus::ProtocolError);

    // RSV, text opcode, fragmented control, close len 1, and payload cap.
    const uint8_t rsv[2]{0xC2, 0x00};
    WS_CHECK(parseWsFrameHeader(rsv, WsMaskMode::RequireUnmasked, false, 0, 1024).status ==
             WsHeaderStatus::ProtocolError);
    const uint8_t txt[2]{0x81, 0x01};
    WS_CHECK(parseWsFrameHeader(txt, WsMaskMode::RequireUnmasked, false, 0, 1024).status ==
             WsHeaderStatus::UnsupportedData);
    const uint8_t frag_ping[2]{0x09, 0x00};
    WS_CHECK(parseWsFrameHeader(frag_ping, WsMaskMode::RequireUnmasked, false, 0, 1024).status ==
             WsHeaderStatus::ProtocolError);
    const uint8_t close_len1[2]{0x88, 0x01};
    WS_CHECK(parseWsFrameHeader(close_len1, WsMaskMode::RequireUnmasked, false, 0, 1024).status ==
             WsHeaderStatus::ProtocolError);
    const uint8_t too_big[4]{0x82, 126, 0x05, 0x00};
    WS_CHECK(parseWsFrameHeader(too_big, WsMaskMode::RequireUnmasked, false, 0, 1024).status ==
             WsHeaderStatus::MessageTooBig);

    const auto close_f = encodeWsCloseFrame(proto::kWsCloseNormal, "bye", true);
    auto hc = parseWsFrameHeader(close_f, WsMaskMode::RequireMasked, false, 0, 1024);
    WS_CHECK(hc.status == WsHeaderStatus::Ok && hc.opcode == kWsOpClose && hc.payload_len == 5u);

    // 4. CompactingRxBuffer & InnerFrameStreamDecoder pipelining + overflow bounds.
    proto::InnerFrameStreamDecoder inner_dec;
    std::vector<uint8_t> one_frame(proto::kInnerHeaderBytes + 1024u, 0x33);
    one_frame[0] = static_cast<uint8_t>(proto::FrameType::Ping);
    proto::writeU32BEAt(one_frame.data() + 1, 1024u);
    const uint8_t lead = one_frame[0];
    const std::span<const uint8_t> tail(one_frame.data() + 1, one_frame.size() - 1);
    std::vector<uint8_t> out;

    WS_CHECK(inner_dec.append(std::span<const uint8_t>(&lead, 1)));
    for (int i = 0; i < 4000; ++i) {
        WS_CHECK(inner_dec.append(tail));
        WS_CHECK(inner_dec.append(std::span<const uint8_t>(&lead, 1)));
        WS_CHECK(inner_dec.nextRawFrame(out) ==
                 proto::InnerFrameStreamDecoder::NextStatus::FrameReady);
        WS_CHECK(out.size() == one_frame.size());
    }
    WS_CHECK(inner_dec.bufferedCapacityForTest() <= 262144u);

    proto::InnerFrameStreamDecoder bad_len_dec;
    uint8_t bad_hdr[5]{0x0C, 0x00, 0x10, 0x00, 0x01}; // 1 MiB + 1
    WS_CHECK(bad_len_dec.append(bad_hdr));
    WS_CHECK(bad_len_dec.nextRawFrame(out) ==
             proto::InnerFrameStreamDecoder::NextStatus::FrameTooLarge);

    proto::InnerFrameStreamDecoder ovf_dec(2048);
    std::vector<uint8_t> big_chunk(3000, 0x11);
    WS_CHECK(!ovf_dec.append(big_chunk));
    WS_CHECK(ovf_dec.nextRawFrame(out) ==
             proto::InnerFrameStreamDecoder::NextStatus::BufferOverflow);

    // 5. CryptoUtil additions: UUIDv4, base64StdEncode, secureWipeString.
    auto uuid = proto::generateUuidV4();
    WS_CHECK(uuid && proto::isCanonicalUuid(uuid.value()) && uuid.value()[14] == '4');
    auto b64 = proto::base64StdEncode(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t *>("hello"), 5));
    WS_CHECK(b64 && b64.value() == "aGVsbG8=");
    std::string secret = "top-secret";
    proto::secureWipeString(secret);
    WS_CHECK(secret.empty());

    std::puts("net_ws_test: all checks passed");
    return 0;
}
