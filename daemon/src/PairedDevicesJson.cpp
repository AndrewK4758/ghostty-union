#include "ghostty_union_daemon/PairedDevicesStore.h"
#include "PrivateFileUtil.h"

#include <cctype>
#include <cstring>
#include <unordered_set>

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/PairingUri.h"

namespace ghostty_union::daemon {

namespace {

class JsonCursor {
public:
    explicit JsonCursor(std::string_view text) : s_(text) {}

    void skipWs() {
        while (pos_ < s_.size() &&
               (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) {
            ++pos_;
        }
    }

    bool eof() { skipWs(); return pos_ == s_.size(); }
    bool peek(char ch) { skipWs(); return pos_ < s_.size() && s_[pos_] == ch; }
    bool consume(char ch) {
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == ch) { ++pos_; return true; }
        return false;
    }

    proto::Result<std::string> parseString(size_t max_len = 4096) {
        skipWs();
        if (pos_ >= s_.size() || s_[pos_] != '"') {
            return proto::Result<std::string>(proto::ErrorCode::MalformedFrame, "expected string");
        }
        ++pos_;
        std::string out;
        while (pos_ < s_.size()) {
            const unsigned char c = static_cast<unsigned char>(s_[pos_++]);
            if (c == '"') {
                if (!proto::isValidUtf8(out)) {
                    return proto::Result<std::string>(proto::ErrorCode::MalformedFrame, "invalid UTF-8");
                }
                return out;
            }
            if (c < 0x20) {
                return proto::Result<std::string>(proto::ErrorCode::MalformedFrame, "unescaped control");
            }
            if (c == '\\') {
                if (pos_ >= s_.size()) {
                    return proto::Result<std::string>(proto::ErrorCode::MalformedFrame, "truncated escape");
                }
                const char esc = s_[pos_++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    default:
                        return proto::Result<std::string>(proto::ErrorCode::MalformedFrame, "bad escape");
                }
            } else {
                out.push_back(static_cast<char>(c));
            }
            if (out.size() > max_len) {
                return proto::Result<std::string>(proto::ErrorCode::FrameTooLarge, "string too long");
            }
        }
        return proto::Result<std::string>(proto::ErrorCode::MalformedFrame, "unterminated string");
    }

    proto::Result<uint64_t> parseUint() {
        skipWs();
        if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') {
            return proto::Result<uint64_t>(proto::ErrorCode::MalformedFrame, "expected uint");
        }
        uint64_t val = 0;
        const size_t start = pos_;
        while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') {
            const uint64_t d = static_cast<uint64_t>(s_[pos_] - '0');
            if (val > (UINT64_MAX - d) / 10u) {
                return proto::Result<uint64_t>(proto::ErrorCode::MalformedFrame, "uint overflow");
            }
            val = val * 10u + d;
            ++pos_;
        }
        if (pos_ - start > 1 && s_[start] == '0') {
            return proto::Result<uint64_t>(proto::ErrorCode::MalformedFrame, "leading zero");
        }
        return val;
    }

    proto::Result<void> skipValue(int depth = 0) {
        if (depth > 16) return proto::Result<void>(proto::ErrorCode::MalformedFrame, "depth exceeded");
        skipWs();
        if (pos_ >= s_.size()) return proto::Result<void>(proto::ErrorCode::MalformedFrame, "EOF");
        const char ch = s_[pos_];
        if (ch == '"') {
            auto r = parseString(8192);
            return r ? proto::Result<void>{} : proto::Result<void>(r.error());
        }
        if (ch == '{') {
            ++pos_;
            if (consume('}')) return {};
            for (;;) {
                if (auto k = parseString(1024); !k) return k.error();
                if (!consume(':')) return proto::Result<void>(proto::ErrorCode::MalformedFrame, "expected ':'");
                if (auto v = skipValue(depth + 1); !v) return v.error();
                if (consume('}')) return {};
                if (!consume(',')) return proto::Result<void>(proto::ErrorCode::MalformedFrame, "expected ','");
            }
        }
        if (ch == '[') {
            ++pos_;
            if (consume(']')) return {};
            for (;;) {
                if (auto v = skipValue(depth + 1); !v) return v.error();
                if (consume(']')) return {};
                if (!consume(',')) return proto::Result<void>(proto::ErrorCode::MalformedFrame, "expected ','");
            }
        }
        if (s_.substr(pos_).starts_with("true")) { pos_ += 4; return {}; }
        if (s_.substr(pos_).starts_with("false")) { pos_ += 5; return {}; }
        if (s_.substr(pos_).starts_with("null")) { pos_ += 4; return {}; }
        if (ch == '-' || (ch >= '0' && ch <= '9')) {
            if (ch == '-') ++pos_;
            if (auto u = parseUint(); !u) return u.error();
            if (pos_ < s_.size() && s_[pos_] == '.') {
                ++pos_;
                if (auto frac = parseUint(); !frac) return frac.error();
            }
            return {};
        }
        return proto::Result<void>(proto::ErrorCode::MalformedFrame, "invalid JSON token");
    }

private:
    std::string_view s_;
    size_t pos_{0};
};

proto::Result<PairedDeviceRecord> parseDeviceObject(JsonCursor &c, bool allow_loopback_ws) {
    if (!c.consume('{')) {
        return proto::Result<PairedDeviceRecord>(proto::ErrorCode::MalformedFrame, "expected device object");
    }
    PairedDeviceRecord rec;
    std::string pub_b64;
    std::string sec_b64;
    auto wipe_temps = [&]() {
        if (!sec_b64.empty()) proto::secureZero(sec_b64.data(), sec_b64.size());
    };
    if (!c.peek('}')) {
        for (;;) {
            auto key = c.parseString(128);
            if (!key) { wipe_temps(); return key.error(); }
            if (!c.consume(':')) {
                wipe_temps();
                return proto::Result<PairedDeviceRecord>(proto::ErrorCode::MalformedFrame, "expected ':'");
            }
            if (key.value() == "device_id") {
                auto v = c.parseString(proto::kMaxDeviceIdBytes);
                if (!v) { wipe_temps(); return v.error(); }
                rec.device_id = std::move(v.value());
            } else if (key.value() == "device_name") {
                auto v = c.parseString(proto::kMaxDeviceNameBytes);
                if (!v) { wipe_temps(); return v.error(); }
                rec.device_name = std::move(v.value());
            } else if (key.value() == "static_pubkey_b64url") {
                auto v = c.parseString(proto::kMaxKeyB64Bytes);
                if (!v) { wipe_temps(); return v.error(); }
                pub_b64 = std::move(v.value());
            } else if (key.value() == "room_derivation_secret_b64url") {
                auto v = c.parseString(proto::kMaxKeyB64Bytes);
                if (!v) { wipe_temps(); return v.error(); }
                sec_b64 = std::move(v.value());
            } else if (key.value() == "relay_url") {
                auto v = c.parseString(proto::kMaxRelayUrlBytes);
                if (!v) { wipe_temps(); return v.error(); }
                rec.relay_url = std::move(v.value());
            } else if (key.value() == "paired_at_utc") {
                if (c.peek('"')) {
                    auto v = c.parseString(64);
                    if (!v) { wipe_temps(); return v.error(); }
                    rec.paired_at_utc = std::move(v.value());
                } else {
                    auto v = c.parseUint();
                    if (!v) { wipe_temps(); return v.error(); }
                    rec.paired_at_utc = std::to_string(v.value());
                }
            } else {
                if (auto sk = c.skipValue(); !sk) { wipe_temps(); return sk.error(); }
            }
            if (c.consume('}')) break;
            if (!c.consume(',')) {
                wipe_temps();
                return proto::Result<PairedDeviceRecord>(proto::ErrorCode::MalformedFrame, "expected ','");
            }
        }
    } else {
        c.consume('}');
    }
    if (rec.device_id.empty() || rec.device_name.empty() ||
        proto::hasAsciiControlChar(rec.device_id) ||
        proto::hasAsciiControlChar(rec.device_name) ||
        isReservedDesktopDeviceId(rec.device_id)) {
        wipe_temps();
        return proto::Result<PairedDeviceRecord>(proto::ErrorCode::InvalidArgument,
                                                 "invalid or reserved device_id");
    }
    if (auto uok = proto::validateRelayUrl(rec.relay_url, {allow_loopback_ws}); !uok) {
        wipe_temps();
        return uok.error();
    }
    auto pub = proto::base64UrlDecodeNoPad(pub_b64, proto::kDhKeyBytes);
    auto sec = proto::base64UrlDecodeNoPad(sec_b64, proto::kRoomSecretBytes);
    wipe_temps();
    if (!pub || !sec) {
        return proto::Result<PairedDeviceRecord>(proto::ErrorCode::InvalidArgument,
                                                 "invalid device pubkey or room secret");
    }
    std::memcpy(rec.static_pubkey.data(), pub.value().data(), proto::kDhKeyBytes);
    std::memcpy(rec.room_derivation_secret.data(), sec.value().data(), proto::kRoomSecretBytes);
    return rec;
}

} // namespace

bool isReservedDesktopDeviceId(std::string_view device_id) noexcept {
    if (device_id.size() != kReservedDesktopDeviceId.size()) return false;
    for (size_t i = 0; i < device_id.size(); ++i) {
        const unsigned char a = static_cast<unsigned char>(device_id[i]);
        const unsigned char b = static_cast<unsigned char>(kReservedDesktopDeviceId[i]);
        if (std::tolower(a) != b) return false;
    }
    return true;
}

PairedDeviceRecord::PairedDeviceRecord(PairedDeviceRecord &&other) noexcept
    : device_id(std::move(other.device_id)),
      device_name(std::move(other.device_name)),
      static_pubkey(other.static_pubkey),
      room_derivation_secret(other.room_derivation_secret),
      relay_url(std::move(other.relay_url)),
      paired_at_utc(std::move(other.paired_at_utc)) {
    other.wipeSecrets();
}

PairedDeviceRecord &PairedDeviceRecord::operator=(PairedDeviceRecord &&other) noexcept {
    if (this != &other) {
        wipeSecrets();
        device_id = std::move(other.device_id);
        device_name = std::move(other.device_name);
        static_pubkey = other.static_pubkey;
        room_derivation_secret = other.room_derivation_secret;
        relay_url = std::move(other.relay_url);
        paired_at_utc = std::move(other.paired_at_utc);
        other.wipeSecrets();
    }
    return *this;
}

PairedDeviceRecord::~PairedDeviceRecord() { wipeSecrets(); }

void PairedDeviceRecord::wipeSecrets() noexcept {
    proto::secureZero(room_derivation_secret.data(), room_derivation_secret.size());
}

const PairedDeviceRecord *PairedDevicesSnapshot::findById(
    std::string_view device_id) const noexcept {
    for (const auto &d : devices) {
        if (d.device_id == device_id) return &d;
    }
    return nullptr;
}

const PairedDeviceRecord *PairedDevicesSnapshot::findByPubkey(
    const proto::Key32 &pubkey) const noexcept {
    const PairedDeviceRecord *found = nullptr;
    for (const auto &d : devices) {
        if (proto::constantTimeEqual(d.static_pubkey, pubkey)) found = &d;
    }
    return found;
}

proto::Result<PairedDevicesSnapshot> loadPairedDevicesReadOnly(
    std::string_view path,
    bool allow_loopback_ws) {
    if (auto init = proto::ensureCryptoInit(); !init) return init.error();
    auto raw = detail::readStrictPrivateFile(path, kMaxPairedDevicesFileBytes);
    if (!raw) return raw.error();
    if (!raw.value().has_value()) return PairedDevicesSnapshot{};

    std::string text = std::move(*raw.value());
    auto wipe_text = [&]() { proto::secureZero(text.data(), text.size()); };
    JsonCursor c(text);
    if (!c.consume('{')) {
        wipe_text();
        return proto::Result<PairedDevicesSnapshot>(proto::ErrorCode::MalformedFrame,
                                                    "paired-devices root must be object");
    }
    PairedDevicesSnapshot snap;
    bool saw_version = false;
    bool saw_devices = false;
    std::unordered_set<std::string> seen_ids;
    if (!c.peek('}')) {
        for (;;) {
            auto key = c.parseString(128);
            if (!key) { wipe_text(); return key.error(); }
            if (!c.consume(':')) {
                wipe_text();
                return proto::Result<PairedDevicesSnapshot>(proto::ErrorCode::MalformedFrame,
                                                            "expected ':'");
            }
            if (key.value() == "version") {
                auto v = c.parseUint();
                if (!v || v.value() != 1) {
                    wipe_text();
                    return proto::Result<PairedDevicesSnapshot>(proto::ErrorCode::MalformedFrame,
                                                                "unsupported version");
                }
                snap.version = 1;
                saw_version = true;
            } else if (key.value() == "revision") {
                auto v = c.parseUint();
                if (!v) { wipe_text(); return v.error(); }
                snap.revision = v.value();
            } else if (key.value() == "devices") {
                if (!c.consume('[')) {
                    wipe_text();
                    return proto::Result<PairedDevicesSnapshot>(proto::ErrorCode::MalformedFrame,
                                                                "devices must be array");
                }
                saw_devices = true;
                if (!c.peek(']')) {
                    for (;;) {
                        if (snap.devices.size() >= kMaxPairedDevicesCount) {
                            wipe_text();
                            return proto::Result<PairedDevicesSnapshot>(
                                proto::ErrorCode::FrameTooLarge, "too many paired devices");
                        }
                        auto rec = parseDeviceObject(c, allow_loopback_ws);
                        if (!rec) { wipe_text(); return rec.error(); }
                        if (!seen_ids.insert(rec.value().device_id).second) {
                            wipe_text();
                            return proto::Result<PairedDevicesSnapshot>(
                                proto::ErrorCode::MalformedFrame, "duplicate device_id");
                        }
                        snap.devices.push_back(std::move(rec.value()));
                        if (c.consume(']')) break;
                        if (!c.consume(',')) {
                            wipe_text();
                            return proto::Result<PairedDevicesSnapshot>(
                                proto::ErrorCode::MalformedFrame, "expected ',' in devices");
                        }
                    }
                } else {
                    c.consume(']');
                }
            } else {
                if (auto sk = c.skipValue(); !sk) { wipe_text(); return sk.error(); }
            }
            if (c.consume('}')) break;
            if (!c.consume(',')) {
                wipe_text();
                return proto::Result<PairedDevicesSnapshot>(proto::ErrorCode::MalformedFrame,
                                                            "expected ',' in root");
            }
        }
    } else {
        c.consume('}');
    }
    const bool at_eof = c.eof();
    wipe_text();
    if (!at_eof || !saw_version || !saw_devices) {
        return proto::Result<PairedDevicesSnapshot>(proto::ErrorCode::MalformedFrame,
                                                    "incomplete or trailing paired-devices JSON");
    }
    return snap;
}

} // namespace ghostty_union::daemon
