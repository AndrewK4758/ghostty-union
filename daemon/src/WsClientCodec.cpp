#include "WsClientCodec.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#include <openssl/evp.h>
#include <sodium.h>

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/PairingUri.h"

namespace ghostty_union::daemon::ws_detail {

namespace {

std::string base64StdEncode(std::span<const uint8_t> data) {
    const size_t max_len =
        sodium_base64_encoded_len(data.size(), sodium_base64_VARIANT_ORIGINAL);
    std::string out(max_len, '\0');
    sodium_bin2base64(out.data(), out.size(), data.data(), data.size(),
                      sodium_base64_VARIANT_ORIGINAL);
    out.resize(std::strlen(out.c_str()));
    return out;
}

std::string computeExpectedAccept(std::string_view key_b64) {
    static constexpr std::string_view kGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    std::string combined;
    combined.reserve(key_b64.size() + kGuid.size());
    combined.append(key_b64);
    combined.append(kGuid);
    unsigned char digest[20]{};
    unsigned int dlen = 0;
    EVP_Digest(combined.data(), combined.size(), digest, &dlen, EVP_sha1(), nullptr);
    return base64StdEncode(std::span<const uint8_t>(digest, 20));
}

bool iequalsAscii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::string_view trimSv(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t')) sv.remove_suffix(1);
    return sv;
}

} // namespace

proto::Result<ParsedRelayEndpoint> parseRelayEndpoint(const WsConnectParams &params) {
    if (auto uok = proto::validateRelayUrl(params.relay_url, {params.allow_loopback_ws}); !uok) {
        return uok.error();
    }
    if (!proto::isLowerHex(params.room_id, 32) ||
        !proto::isLowerHex(params.room_token, 64) ||
        !proto::isLowerHex(params.bearer_hex, 64)) {
        return proto::Result<ParsedRelayEndpoint>(proto::ErrorCode::InvalidArgument,
                                                  "invalid room or admission credentials");
    }
    if (params.role != "host" && params.role != "client") {
        return proto::Result<ParsedRelayEndpoint>(proto::ErrorCode::InvalidArgument,
                                                  "invalid relay role");
    }

    ParsedRelayEndpoint ep;
    std::string_view rest(params.relay_url);
    if (rest.starts_with("wss://")) {
        ep.use_tls = true;
        ep.port = 443;
        rest.remove_prefix(6);
    } else if (rest.starts_with("ws://")) {
        ep.use_tls = false;
        ep.port = 80;
        rest.remove_prefix(5);
    } else {
        return proto::Result<ParsedRelayEndpoint>(proto::ErrorCode::InvalidUri, "bad scheme");
    }

    const size_t slash = rest.find('/');
    const std::string_view authority =
        (slash == std::string_view::npos) ? rest : rest.substr(0, slash);
    std::string_view path =
        (slash == std::string_view::npos) ? std::string_view("/v1/relay") : rest.substr(slash);
    while (path.size() > 1 && path.back() == '/') path.remove_suffix(1);
    if (path.empty() || path == "/") path = "/v1/relay";

    bool explicit_port = false;
    if (!authority.empty() && authority.front() == '[') {
        const size_t close_b = authority.find(']');
        if (close_b == std::string_view::npos) {
            return proto::Result<ParsedRelayEndpoint>(proto::ErrorCode::InvalidUri, "bad ipv6");
        }
        ep.host = std::string(authority.substr(1, close_b - 1));
        if (close_b + 1 < authority.size()) {
            if (authority[close_b + 1] != ':') {
                return proto::Result<ParsedRelayEndpoint>(proto::ErrorCode::InvalidUri, "bad port");
            }
            const auto psv = authority.substr(close_b + 2);
            unsigned long pval = 0;
            for (char c : psv) {
                if (c < '0' || c > '9') return proto::ErrorCode::InvalidUri;
                pval = pval * 10 + static_cast<unsigned long>(c - '0');
                if (pval > 65535) return proto::ErrorCode::InvalidUri;
            }
            if (pval == 0) return proto::ErrorCode::InvalidUri;
            ep.port = static_cast<uint16_t>(pval);
            explicit_port = true;
        }
        ep.host_header = explicit_port
            ? ("[" + ep.host + "]:" + std::to_string(ep.port))
            : ("[" + ep.host + "]");
    } else {
        const size_t colon = authority.rfind(':');
        if (colon != std::string_view::npos) {
            ep.host = std::string(authority.substr(0, colon));
            const auto psv = authority.substr(colon + 1);
            unsigned long pval = 0;
            for (char c : psv) {
                if (c < '0' || c > '9') return proto::ErrorCode::InvalidUri;
                pval = pval * 10 + static_cast<unsigned long>(c - '0');
                if (pval > 65535) return proto::ErrorCode::InvalidUri;
            }
            if (pval == 0) return proto::ErrorCode::InvalidUri;
            ep.port = static_cast<uint16_t>(pval);
            explicit_port = true;
        } else {
            ep.host = std::string(authority);
        }
        ep.host_header = explicit_port
            ? (ep.host + ":" + std::to_string(ep.port))
            : ep.host;
    }

    ep.request_target = std::string(path) + "?room=" + params.room_id + "&role=" + params.role;
    return ep;
}

std::string buildWsUpgradeRequest(const ParsedRelayEndpoint &ep,
                                  const WsConnectParams &params,
                                  std::string &out_expected_accept) {
    uint8_t nonce[16]{};
    randombytes_buf(nonce, sizeof(nonce));
    const std::string ws_key = base64StdEncode(nonce);
    out_expected_accept = computeExpectedAccept(ws_key);

    std::string req;
    req.reserve(512);
    req += "GET " + ep.request_target + " HTTP/1.1\r\n";
    req += "Host: " + ep.host_header + "\r\n";
    req += "Upgrade: websocket\r\n";
    req += "Connection: Upgrade\r\n";
    req += "Sec-WebSocket-Key: " + ws_key + "\r\n";
    req += "Sec-WebSocket-Version: 13\r\n";
    req += "Authorization: Bearer " + params.bearer_hex + "\r\n";
    req += "X-Room-Token: " + params.room_token + "\r\n\r\n";
    return req;
}

HttpUpgradeParseResult parseHttpUpgradeResponse(std::span<const uint8_t> buf,
                                                std::string_view expected_accept) {
    HttpUpgradeParseResult res;
    const std::string_view sv(reinterpret_cast<const char *>(buf.data()), buf.size());
    const size_t end = sv.find("\r\n\r\n");
    if (end == std::string_view::npos) {
        if (buf.size() > 8192) {
            res.complete = true;
            res.error = "http_response_too_large";
        }
        return res;
    }
    res.complete = true;
    res.consumed_bytes = end + 4;
    const std::string_view head = sv.substr(0, end);
    const size_t line_end = head.find("\r\n");
    const std::string_view status_line =
        (line_end == std::string_view::npos) ? head : head.substr(0, line_end);
    const size_t sp1 = status_line.find(' ');
    if (sp1 == std::string_view::npos || sp1 + 4 > status_line.size()) {
        res.error = "malformed_status_line";
        return res;
    }
    int code = 0;
    for (size_t i = sp1 + 1; i < sp1 + 4; ++i) {
        if (status_line[i] < '0' || status_line[i] > '9') {
            res.error = "malformed_status_code";
            return res;
        }
        code = code * 10 + (status_line[i] - '0');
    }
    res.status_code = code;
    if (code != 101) return res;

    bool saw_accept = false;
    bool saw_upgrade_ws = false;
    bool saw_conn_upgrade = false;
    size_t pos = (line_end == std::string_view::npos) ? head.size() : line_end + 2;
    while (pos < head.size()) {
        const size_t nl = head.find("\r\n", pos);
        const std::string_view line =
            (nl == std::string_view::npos) ? head.substr(pos) : head.substr(pos, nl - pos);
        const size_t colon = line.find(':');
        if (colon != std::string_view::npos) {
            const std::string_view k = trimSv(line.substr(0, colon));
            const std::string_view v = trimSv(line.substr(colon + 1));
            if (iequalsAscii(k, "Sec-WebSocket-Accept")) {
                saw_accept = proto::constantTimeEqual(v, expected_accept);
            } else if (iequalsAscii(k, "Upgrade")) {
                saw_upgrade_ws = iequalsAscii(v, "websocket");
            } else if (iequalsAscii(k, "Connection")) {
                size_t cpos = 0;
                while (cpos <= v.size()) {
                    const size_t comma = v.find(',', cpos);
                    const auto tok = trimSv((comma == std::string_view::npos)
                                                ? v.substr(cpos)
                                                : v.substr(cpos, comma - cpos));
                    if (iequalsAscii(tok, "upgrade")) saw_conn_upgrade = true;
                    if (comma == std::string_view::npos) break;
                    cpos = comma + 1;
                }
            }
        }
        if (nl == std::string_view::npos) break;
        pos = nl + 2;
    }
    res.accept_valid = saw_accept && saw_upgrade_ws && saw_conn_upgrade;
    if (!res.accept_valid) res.error = "invalid_ws_upgrade_headers";
    return res;
}

std::vector<uint8_t> encodeMaskedClientFrame(uint8_t opcode,
                                             std::span<const uint8_t> payload) {
    uint8_t mask[4]{};
    randombytes_buf(mask, sizeof(mask));
    std::vector<uint8_t> out;
    out.reserve(14 + payload.size());
    out.push_back(static_cast<uint8_t>(0x80u | (opcode & 0x0Fu)));
    if (payload.size() <= 125) {
        out.push_back(static_cast<uint8_t>(0x80u | payload.size()));
    } else if (payload.size() <= 65535) {
        out.push_back(static_cast<uint8_t>(0x80u | 126u));
        out.push_back(static_cast<uint8_t>((payload.size() >> 8) & 0xFFu));
        out.push_back(static_cast<uint8_t>(payload.size() & 0xFFu));
    } else {
        out.push_back(static_cast<uint8_t>(0x80u | 127u));
        const uint64_t n = static_cast<uint64_t>(payload.size());
        for (int shift = 56; shift >= 0; shift -= 8) {
            out.push_back(static_cast<uint8_t>((n >> shift) & 0xFFu));
        }
    }
    out.insert(out.end(), mask, mask + 4);
    const size_t body_start = out.size();
    out.resize(body_start + payload.size());
    for (size_t i = 0; i < payload.size(); ++i) {
        out[body_start + i] = payload[i] ^ mask[i & 3u];
    }
    return out;
}

std::vector<uint8_t> encodeMaskedCloseFrame(uint16_t code, std::string_view reason) {
    const size_t rlen = std::min<size_t>(reason.size(), 123);
    std::vector<uint8_t> body(2 + rlen);
    body[0] = static_cast<uint8_t>((code >> 8) & 0xFFu);
    body[1] = static_cast<uint8_t>(code & 0xFFu);
    if (rlen > 0) std::memcpy(body.data() + 2, reason.data(), rlen);
    return encodeMaskedClientFrame(0x8, body);
}

void WsClientFrameDecoder::append(std::span<const uint8_t> bytes) {
    in_buf_.insert(in_buf_.end(), bytes.begin(), bytes.end());
}

void WsClientFrameDecoder::reset() noexcept {
    in_buf_.clear();
    in_off_ = 0;
    in_fragment_ = false;
    frag_buf_.clear();
}

WsClientFrameDecoder::Decoded WsClientFrameDecoder::drainNext() {
    for (;;) {
        const size_t avail = in_buf_.size() - in_off_;
        if (avail < 2) return {StepKind::NeedMoreData, 0, {}};
        const uint8_t *p = in_buf_.data() + in_off_;
        const bool fin = (p[0] & 0x80u) != 0;
        const uint8_t rsv = static_cast<uint8_t>(p[0] & 0x70u);
        const uint8_t op = static_cast<uint8_t>(p[0] & 0x0Fu);
        const bool masked = (p[1] & 0x80u) != 0;
        uint64_t len = static_cast<uint64_t>(p[1] & 0x7Fu);
        size_t hdr_len = 2;

        if (rsv != 0 || masked) {
            return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
        }
        if (len == 126) {
            if (avail < 4) return {StepKind::NeedMoreData, 0, {}};
            len = (static_cast<uint64_t>(p[2]) << 8) | p[3];
            hdr_len = 4;
        } else if (len == 127) {
            if (avail < 10) return {StepKind::NeedMoreData, 0, {}};
            if ((p[2] & 0x80u) != 0) {
                return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
            }
            len = 0;
            for (int i = 0; i < 8; ++i) len = (len << 8) | p[2 + i];
            hdr_len = 10;
        }

        const bool is_ctrl = (op & 0x08u) != 0;
        if (is_ctrl && (!fin || len > 125)) {
            return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
        }
        if (!is_ctrl && op == 0x1) {
            return {StepKind::UnsupportedData, kWsCloseUnsupportedData, {}};
        }
        if (!is_ctrl && op != 0x0 && op != 0x2) {
            return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
        }
        if (is_ctrl && op != 0x8 && op != 0x9 && op != 0xA) {
            return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
        }
        if (!is_ctrl && (len > proto::kRelayMaxOuterWsBytes ||
                         frag_buf_.size() + len > proto::kRelayMaxOuterWsBytes)) {
            return {StepKind::MessageTooBig, kWsCloseMessageTooBig, {}};
        }
        if (avail < hdr_len + len) return {StepKind::NeedMoreData, 0, {}};

        const uint8_t *body = p + hdr_len;
        const size_t body_len = static_cast<size_t>(len);
        in_off_ += hdr_len + body_len;
        if (in_off_ == in_buf_.size()) {
            in_buf_.clear();
            in_off_ = 0;
            if (in_buf_.capacity() > 65536) std::vector<uint8_t>{}.swap(in_buf_);
        }

        if (op == 0x8) {
            if (body_len == 1) return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
            uint16_t code = kWsCloseNormal;
            if (body_len >= 2) {
                code = static_cast<uint16_t>((static_cast<uint16_t>(body[0]) << 8) | body[1]);
            }
            return {StepKind::Close, code, {}};
        }
        if (op == 0x9) {
            return {StepKind::Ping, 0, std::vector<uint8_t>(body, body + body_len)};
        }
        if (op == 0xA) continue; // Ignore Pong silently.

        if (op == 0x0) {
            if (!in_fragment_) return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
            frag_buf_.insert(frag_buf_.end(), body, body + body_len);
            if (fin) {
                in_fragment_ = false;
                auto msg = std::move(frag_buf_);
                frag_buf_.clear();
                return {StepKind::BinaryMessage, 0, std::move(msg)};
            }
            continue;
        }
        // op == 0x2 (Binary)
        if (in_fragment_) return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
        if (fin) {
            return {StepKind::BinaryMessage, 0, std::vector<uint8_t>(body, body + body_len)};
        }
        in_fragment_ = true;
        frag_buf_.assign(body, body + body_len);
    }
}

} // namespace ghostty_union::daemon::ws_detail
