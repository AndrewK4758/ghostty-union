#include "ghostty_union_platform_fs/TextUtil.h"

#include <cstdio>

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/Constants.h"

namespace ghostty_union::platform_fs {

std::string escapeJsonString(std::string_view raw) {
    std::string out;
    out.reserve(raw.size() + 8);
    for (const unsigned char ch : raw) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20 || ch == 0x7F) {
                    char buf[7];
                    std::snprintf(buf, sizeof(buf), "\\u%04x",
                                  static_cast<unsigned int>(ch));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    return out;
}

std::string parseOsc7Path(std::string_view raw, bool allow_kitty_scheme) {
    if (raw.empty()) return {};
    std::string_view path_part = raw;
    if (raw.starts_with("file://")) {
        const size_t slash = raw.find('/', 7);
        if (slash == std::string_view::npos) return {};
        path_part = raw.substr(slash);
    } else if (raw.starts_with("kitty-shell-cwd://")) {
        if (!allow_kitty_scheme) return {};
        const size_t slash = raw.find('/', 18);
        if (slash == std::string_view::npos) return {};
        path_part = raw.substr(slash);
    }

    std::string decoded;
    decoded.reserve(path_part.size());
    for (size_t i = 0; i < path_part.size(); ++i) {
        if (path_part[i] == '%' && i + 2 < path_part.size()) {
            const int hi = proto::hexNibble(path_part[i + 1]);
            const int lo = proto::hexNibble(path_part[i + 2]);
            if (hi >= 0 && lo >= 0) {
                const char ch = static_cast<char>((hi << 4) | lo);
                if (ch == '\0') return {};
                decoded.push_back(ch);
                i += 2;
                continue;
            }
        }
        decoded.push_back(path_part[i]);
    }
    if (decoded.size() >= 2 &&
        (decoded[0] == '/' || decoded[0] == '\\') &&
        (decoded[1] == '/' || decoded[1] == '\\')) {
        return {};
    }
    if (decoded.size() > proto::kMaxPathBytes) decoded.resize(proto::kMaxPathBytes);
    if (!proto::isValidUtf8(decoded) || proto::hasAsciiControlChar(decoded)) return {};
    return decoded;
}

} // namespace ghostty_union::platform_fs
