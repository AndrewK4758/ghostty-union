#include "ghostty_union_net_ws/WsHttpUtil.h"
#include "ghostty_union_net_ws/WsCrypto.h"

#include <cstdio>

namespace ghostty_union::net_ws {

namespace {

bool isValidTokenChar(unsigned char c) noexcept {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
        return true;
    }
    switch (c) {
    case '!': case '#': case '$': case '%': case '&': case '\'': case '*':
    case '+': case '-': case '.': case '^': case '_': case '`': case '|': case '~':
        return true;
    default:
        return false;
    }
}

} // namespace

char toLowerAscii(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool iequalsAscii(std::string_view a, std::string_view b) noexcept {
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

bool isValidHttpHeaderName(std::string_view name) noexcept {
    if (name.empty()) return false;
    for (unsigned char c : name) {
        if (!isValidTokenChar(c)) return false;
    }
    return true;
}

bool hasConnectionUpgradeToken(std::string_view value) noexcept {
    while (!value.empty()) {
        const size_t comma = value.find(',');
        const std::string_view tok =
            trimHttpWs(comma == std::string_view::npos ? value : value.substr(0, comma));
        if (iequalsAscii(tok, "upgrade")) return true;
        if (comma == std::string_view::npos) break;
        value.remove_prefix(comma + 1);
    }
    return false;
}

size_t findHttpHeaderEnd(std::string_view buf) noexcept {
    const size_t pos = buf.find("\r\n\r\n");
    return (pos == std::string_view::npos) ? std::string_view::npos : (pos + 4);
}

bool parsePortNumber(std::string_view psv, uint16_t &out_port) noexcept {
    if (psv.empty()) return false;
    unsigned long pval = 0;
    for (char c : psv) {
        if (c < '0' || c > '9') return false;
        pval = pval * 10 + static_cast<unsigned long>(c - '0');
        if (pval > 65535) return false;
    }
    if (pval == 0) return false;
    out_port = static_cast<uint16_t>(pval);
    return true;
}

bool buildWsUpgradeResponse(std::string_view client_key_b64,
                            char out_buf[256],
                            size_t &out_len) noexcept {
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

} // namespace ghostty_union::net_ws
