#include "WsClientCodec.h"

#include <cctype>
#include <cstring>

#include <openssl/evp.h>
#include <sodium.h>

#include "ghostty_union_proto/ByteBuffer.h"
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

proto::Result<uint16_t> parsePortNumber(std::string_view psv) {
    if (psv.empty()) return proto::ErrorCode::InvalidUri;
    unsigned long pval = 0;
    for (char c : psv) {
        if (c < '0' || c > '9') return proto::ErrorCode::InvalidUri;
        pval = pval * 10 + static_cast<unsigned long>(c - '0');
        if (pval > 65535) return proto::ErrorCode::InvalidUri;
    }
    if (pval == 0) return proto::ErrorCode::InvalidUri;
    return static_cast<uint16_t>(pval);
}

} // namespace

proto::Result<ParsedRelayEndpoint> parseRelayEndpoint(const WsConnectParams &params) {
    if (auto uok = proto::validateRelayUrl(params.relay_url, {params.allow_loopback_ws}); !uok) {
        return uok.error();
    }
    if (!proto::isLowerHex(params.room_id, 32) ||
        !proto::isLowerHex(params.room_token, 64) ||
        !proto::isLowerHex(params.bearer_hex, 64)) {
        return {proto::ErrorCode::InvalidArgument, "invalid room or admission credentials"};
    }
    if (params.role != "host" && params.role != "client") {
        return {proto::ErrorCode::InvalidArgument, "invalid relay role"};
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
        return {proto::ErrorCode::InvalidUri, "bad scheme"};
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
        if (close_b == std::string_view::npos) return {proto::ErrorCode::InvalidUri, "bad ipv6"};
        ep.host = std::string(authority.substr(1, close_b - 1));
        if (close_b + 1 < authority.size()) {
            if (authority[close_b + 1] != ':') return {proto::ErrorCode::InvalidUri, "bad port"};
            auto pr = parsePortNumber(authority.substr(close_b + 2));
            if (!pr) return pr.error();
            ep.port = pr.value();
            explicit_port = true;
        }
        ep.host_header = explicit_port
            ? ("[" + ep.host + "]:" + std::to_string(ep.port))
            : ("[" + ep.host + "]");
    } else {
        const size_t colon = authority.rfind(':');
        if (colon != std::string_view::npos) {
            ep.host = std::string(authority.substr(0, colon));
            auto pr = parsePortNumber(authority.substr(colon + 1));
            if (!pr) return pr.error();
            ep.port = pr.value();
            explicit_port = true;
        } else {
            ep.host = std::string(authority);
        }
        ep.host_header = explicit_port ? (ep.host + ":" + std::to_string(ep.port)) : ep.host;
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
                for (size_t cpos = 0; cpos <= v.size();) {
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

} // namespace ghostty_union::daemon::ws_detail
