#include "relay_log.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <sodium.h>

namespace ghostty_union::relay {

bool isLowerHex(std::string_view sv, size_t expected_len) noexcept {
    if (sv.size() != expected_len) return false;
    for (unsigned char c : sv) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

int64_t monotonicNowMs() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

void wipeString(std::string& s) noexcept {
    if (!s.empty()) {
        sodium_memzero(s.data(), s.size());
        s.clear();
    }
}

namespace {

struct FixedBuf {
    char* data;
    size_t cap;
    size_t len = 0;

    void put(char c) noexcept {
        if (len < cap) data[len++] = c;
    }
    void append(std::string_view sv) noexcept {
        const size_t avail = (len < cap) ? (cap - len) : 0;
        const size_t n = (sv.size() < avail) ? sv.size() : avail;
        if (n > 0) {
            std::memcpy(data + len, sv.data(), n);
            len += n;
        }
    }
    void appendJsonEscaped(std::string_view sv) noexcept {
        static constexpr char kHex[] = "0123456789abcdef";
        put('"');
        for (unsigned char c : sv) {
            switch (c) {
            case '"': append("\\\""); break;
            case '\\': append("\\\\"); break;
            case '\b': append("\\b"); break;
            case '\f': append("\\f"); break;
            case '\n': append("\\n"); break;
            case '\r': append("\\r"); break;
            case '\t': append("\\t"); break;
            default:
                if (c < 0x20) {
                    append("\\u00");
                    put(kHex[(c >> 4) & 0x0F]);
                    put(kHex[c & 0x0F]);
                } else {
                    put(static_cast<char>(c));
                }
                break;
            }
        }
        put('"');
    }
    void appendField(std::string_view key, std::string_view val) noexcept {
        put(',');
        appendJsonEscaped(key);
        put(':');
        appendJsonEscaped(val);
    }
    void appendIntField(std::string_view key, int val) noexcept {
        char num[16];
        const int n = std::snprintf(num, sizeof(num), "%d", val);
        if (n <= 0) return;
        put(',');
        appendJsonEscaped(key);
        put(':');
        append(std::string_view(num, static_cast<size_t>(n)));
    }
};

} // namespace

RelayLogger::RelayLogger(LogSinkFn sink) : sink_(std::move(sink)) {}

void RelayLogger::emit(std::string_view event,
                       std::string_view seam_type,
                       std::string_view reason,
                       int status,
                       int close_code,
                       std::string_view room_prefix,
                       std::string_view role) const {
    char stack_buf[512];
    FixedBuf fb{stack_buf, sizeof(stack_buf) - 2}; // reserve room for '}' + '\n'
    fb.append("{\"event\":");
    fb.appendJsonEscaped(event);
    if (!seam_type.empty()) fb.appendField("seam_type", seam_type);
    if (!reason.empty()) fb.appendField("reason", reason);
    if (status != 0) fb.appendIntField("status", status);
    if (close_code != 0) fb.appendIntField("close_code", close_code);
    if (!room_prefix.empty()) fb.appendField("room_prefix", room_prefix.substr(0, kRoomPrefixLen));
    if (!role.empty()) fb.appendField("role", role);
    fb.data[fb.len++] = '}';
    if (sink_) {
        sink_(std::string_view(fb.data, fb.len));
    } else {
        fb.data[fb.len++] = '\n';
        std::fwrite(fb.data, 1, fb.len, stdout);
        std::fflush(stdout);
    }
}

} // namespace ghostty_union::relay
