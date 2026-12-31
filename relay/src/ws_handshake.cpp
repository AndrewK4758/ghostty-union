#include "ws_handshake.h"
#include "ws_sha1.h"

#include <sodium.h>

#include <cstdio>
#include <cstring>

namespace ghostty_union::relay {
namespace {

char toLowerAscii(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool eqIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (toLowerAscii(a[i]) != toLowerAscii(b[i])) return false;
    }
    return true;
}

std::string_view trimHttpWs(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t')) sv.remove_suffix(1);
    return sv;
}

bool isValidTokenChar(unsigned char c) noexcept {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return true;
    switch (c) {
    case '!': case '#': case '$': case '%': case '&': case '\'': case '*':
    case '+': case '-': case '.': case '^': case '_': case '`': case '|': case '~':
        return true;
    default:
        return false;
    }
}

bool isValidHeaderName(std::string_view name) noexcept {
    if (name.empty()) return false;
    for (unsigned char c : name) {
        if (!isValidTokenChar(c)) return false;
    }
    return true;
}

bool hasConnectionUpgradeToken(std::string_view value) noexcept {
    while (!value.empty()) {
        const size_t comma = value.find(',');
        const std::string_view tok = trimHttpWs(comma == std::string_view::npos ? value : value.substr(0, comma));
        if (eqIgnoreCase(tok, "upgrade")) return true;
        if (comma == std::string_view::npos) break;
        value.remove_prefix(comma + 1);
    }
    return false;
}

bool parseZeroContentLength(std::string_view v) noexcept {
    if (v.empty()) return false;
    for (unsigned char c : v) {
        if (c != '0') return false;
    }
    return true;
}

bool parseQueryParams(std::string_view query,
                      std::array<char, kRoomIdHexLen>& room_out,
                      PeerRole& role_out) noexcept {
    if (query.empty()) return false;
    bool have_room = false;
    bool have_role = false;
    while (!query.empty()) {
        const size_t amp = query.find('&');
        const std::string_view pair = amp == std::string_view::npos ? query : query.substr(0, amp);
        const size_t eq = pair.find('=');
        if (pair.empty() || eq == std::string_view::npos || pair.find('%') != std::string_view::npos) {
            return false;
        }
        const std::string_view k = pair.substr(0, eq);
        const std::string_view v = pair.substr(eq + 1);
        if (k == "room") {
            if (have_room || !isLowerHex(v, kRoomIdHexLen)) return false;
            std::memcpy(room_out.data(), v.data(), kRoomIdHexLen);
            have_room = true;
        } else if (k == "role") {
            if (have_role || (v != "host" && v != "client")) return false;
            role_out = (v == "host") ? PeerRole::Host : PeerRole::Client;
            have_role = true;
        } else {
            return false;
        }
        if (amp == std::string_view::npos) break;
        query.remove_prefix(amp + 1);
    }
    return have_room && have_role;
}

} // namespace

bool computeWsAccept(std::string_view client_key_b64, char out[28]) noexcept {
    static constexpr std::string_view kGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    if (!isValidWsKeyBase64(client_key_b64)) return false;
    char combined[24 + 36];
    std::memcpy(combined, client_key_b64.data(), 24);
    std::memcpy(combined + 24, kGuid.data(), kGuid.size());
    const auto digest = sha1ForWsAccept(std::string_view(combined, sizeof(combined)));
    encodeBase64(digest.data(), digest.size(), out);
    return true;
}

size_t findHttpHeaderEnd(std::string_view buf) noexcept {
    const size_t pos = buf.find("\r\n\r\n");
    return (pos == std::string_view::npos) ? std::string_view::npos : (pos + 4);
}

bool buildWsUpgradeResponse(std::string_view client_key_b64,
                            char out_buf[256],
                            size_t& out_len) noexcept {
    char accept[29]{};
    if (!computeWsAccept(client_key_b64, accept)) return false;
    const int n = std::snprintf(
        out_buf, 256,
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: %.28s\r\n\r\n",
        accept);
    if (n <= 0 || n >= 256) return false;
    out_len = static_cast<size_t>(n);
    return true;
}

void parseHttpUpgradeRequest(std::string_view header_block,
                             size_t trailing_bytes,
                             std::string_view expected_admission_key,
                             ParsedRequest& out) noexcept {
    out = ParsedRequest{};
    if (header_block.size() < 4 || header_block.substr(header_block.size() - 4) != "\r\n\r\n") {
        out.reason = "incomplete_headers";
        return;
    }
    if (header_block.find('\0') != std::string_view::npos) {
        out.reason = "nul_in_headers";
        return;
    }
    const size_t line_end = header_block.find("\r\n");
    const std::string_view req_line = header_block.substr(0, line_end);
    const size_t sp1 = req_line.find(' ');
    const size_t sp2 = (sp1 == std::string_view::npos) ? std::string_view::npos : req_line.find(' ', sp1 + 1);
    if (sp1 == std::string_view::npos || sp2 == std::string_view::npos ||
        req_line.find(' ', sp2 + 1) != std::string_view::npos) {
        out.reason = "bad_request_line";
        return;
    }
    const std::string_view method = req_line.substr(0, sp1);
    const std::string_view target = req_line.substr(sp1 + 1, sp2 - sp1 - 1);
    const std::string_view version = req_line.substr(sp2 + 1);
    if (version != "HTTP/1.1" || target.empty() || target.find('#') != std::string_view::npos) {
        out.reason = "bad_request_target";
        return;
    }
    if (method != "GET") {
        out.status = ParseStatus::MethodNotAllowed;
        out.reason = "method_not_allowed";
        return;
    }
    const size_t qpos = target.find('?');
    const std::string_view path = (qpos == std::string_view::npos) ? target : target.substr(0, qpos);
    const std::string_view query = (qpos == std::string_view::npos) ? std::string_view{} : target.substr(qpos + 1);
    if ((path == "/healthz" || path == "/health") && qpos == std::string_view::npos) {
        out.status = ParseStatus::Healthz;
        return;
    }
    if (path != "/v1/relay") {
        out.status = ParseStatus::NotFound;
        out.reason = "not_found";
        return;
    }

    // Parse header lines strictly zero-alloc; check Authorization FIRST.
    std::string_view headers = header_block.substr(line_end + 2, header_block.size() - line_end - 4);
    int auth_count = 0, host_count = 0, upgrade_count = 0, key_count = 0, ver_count = 0;
    int room_tok_count = 0, cl_count = 0, te_count = 0;
    bool conn_upgrade = false;
    std::string_view auth_val, host_val, upgrade_val, key_val, ver_val, room_tok_val, cl_val;
    while (!headers.empty()) {
        const size_t next = headers.find("\r\n");
        const std::string_view line = (next == std::string_view::npos) ? headers : headers.substr(0, next);
        if (line.empty()) break;
        if (line.front() == ' ' || line.front() == '\t') { out.reason = "obs_fold"; return; }
        const size_t colon = line.find(':');
        if (colon == std::string_view::npos) { out.reason = "bad_header"; return; }
        const std::string_view name = line.substr(0, colon);
        if (!isValidHeaderName(name)) { out.reason = "bad_header_name"; return; }
        const std::string_view val = trimHttpWs(line.substr(colon + 1));
        if (eqIgnoreCase(name, "Authorization")) { ++auth_count; auth_val = val; }
        else if (eqIgnoreCase(name, "Host")) { ++host_count; host_val = val; }
        else if (eqIgnoreCase(name, "Upgrade")) { ++upgrade_count; upgrade_val = val; }
        else if (eqIgnoreCase(name, "Connection")) { conn_upgrade = conn_upgrade || hasConnectionUpgradeToken(val); }
        else if (eqIgnoreCase(name, "Sec-WebSocket-Key")) { ++key_count; key_val = val; }
        else if (eqIgnoreCase(name, "Sec-WebSocket-Version")) { ++ver_count; ver_val = val; }
        else if (eqIgnoreCase(name, "X-Room-Token")) { ++room_tok_count; room_tok_val = val; }
        else if (eqIgnoreCase(name, "Content-Length")) { ++cl_count; cl_val = val; }
        else if (eqIgnoreCase(name, "Transfer-Encoding")) { ++te_count; }
        if (next == std::string_view::npos) break;
        headers.remove_prefix(next + 2);
    }

    // Constant-time Bearer validation before query parsing or room lookup.
    static constexpr uint8_t kZero64[kAdmissionKeyHexLen]{};
    const bool bearer_shape_ok = (auth_count == 1 &&
                                  auth_val.size() == 7 + kAdmissionKeyHexLen &&
                                  auth_val.substr(0, 7) == "Bearer " &&
                                  expected_admission_key.size() == kAdmissionKeyHexLen);
    const void* candidate = bearer_shape_ok ? static_cast<const void*>(auth_val.data() + 7)
                                            : static_cast<const void*>(kZero64);
    const void* expected = (expected_admission_key.size() == kAdmissionKeyHexLen)
                               ? static_cast<const void*>(expected_admission_key.data())
                               : static_cast<const void*>(kZero64);
    const int diff = sodium_memcmp(candidate, expected, kAdmissionKeyHexLen);
    if (!bearer_shape_ok || diff != 0) {
        out.status = ParseStatus::Unauthorized;
        out.reason = "invalid_bearer";
        return;
    }

    if (trailing_bytes > 0) { out.reason = "trailing_bytes"; return; }
    if (te_count > 0 || cl_count > 1 || (cl_count == 1 && !parseZeroContentLength(cl_val))) {
        out.reason = "unexpected_body_header"; return;
    }
    if (host_count != 1 || host_val.empty() || upgrade_count != 1 || key_count != 1 ||
        ver_count != 1 || room_tok_count != 1) {
        out.reason = "missing_or_duplicate_header"; return;
    }
    if (!eqIgnoreCase(upgrade_val, "websocket") || !conn_upgrade || ver_val != "13" ||
        !isValidWsKeyBase64(key_val)) {
        out.reason = "invalid_ws_upgrade"; return;
    }
    if (qpos == std::string_view::npos || !parseQueryParams(query, out.room_id, out.role)) {
        out.reason = "invalid_query"; return;
    }
    if (!isLowerHex(room_tok_val, kRoomTokenHexLen)) {
        out.reason = "invalid_room_token"; return;
    }
    crypto_hash_sha256(out.token_sha256.data(),
                       reinterpret_cast<const unsigned char*>(room_tok_val.data()),
                       room_tok_val.size());
    std::memcpy(out.ws_key.data(), key_val.data(), 24);
    out.status = ParseStatus::UpgradeOk;
}

} // namespace ghostty_union::relay
