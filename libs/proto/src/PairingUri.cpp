#include "ghostty_union_proto/PairingUri.h"

#include <cstring>
#include <limits>
#include <set>

#include "ghostty_union_proto/ByteBuffer.h"

namespace ghostty_union::proto {

namespace {

bool isUnreservedUriChar(unsigned char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
           (ch >= '0' && ch <= '9') || ch == '-' || ch == '.' ||
           ch == '_' || ch == '~';
}

std::string percentEncode(std::string_view input) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(input.size() * 3 / 2);
    for (const unsigned char ch : input) {
        if (isUnreservedUriChar(ch)) {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back('%');
            out.push_back(kHex[ch >> 4]);
            out.push_back(kHex[ch & 0x0Fu]);
        }
    }
    return out;
}

int hexVal(char ch) noexcept {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
    if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
    return -1;
}

Result<std::string> percentDecode(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '%') {
            if (i + 2 >= input.size()) {
                return Result<std::string>(ErrorCode::InvalidUri,
                                           "truncated percent escape");
            }
            const int hi = hexVal(input[i + 1]);
            const int lo = hexVal(input[i + 2]);
            if (hi < 0 || lo < 0) {
                return Result<std::string>(ErrorCode::InvalidUri,
                                           "invalid percent escape");
            }
            out.push_back(static_cast<char>((hi << 4) | lo));
            i += 2;
        } else {
            out.push_back(input[i]);
        }
    }
    return out;
}

bool isValidPort(std::string_view port_str) noexcept {
    if (port_str.empty() || port_str.size() > 5) return false;
    uint32_t val = 0;
    for (const char ch : port_str) {
        if (ch < '0' || ch > '9') return false;
        val = val * 10u + static_cast<uint32_t>(ch - '0');
    }
    return val >= 1u && val <= 65535u;
}

} // namespace

Result<void> validateRelayUrl(std::string_view relay_url,
                              RelayUrlValidationOptions options) {
    if (relay_url.empty() || relay_url.size() > 2048u) {
        return Result<void>(ErrorCode::InvalidUri, "relay_url length invalid");
    }
    for (const unsigned char ch : relay_url) {
        if (ch <= 0x20 || ch >= 0x7F || ch == '\\' || ch == '"' ||
            ch == '<' || ch == '>') {
            return Result<void>(ErrorCode::InvalidUri,
                                "relay_url contains forbidden character");
        }
    }
    if (relay_url.find('?') != std::string_view::npos ||
        relay_url.find('#') != std::string_view::npos) {
        return Result<void>(ErrorCode::InvalidUri,
                            "relay_url must not contain query or fragment");
    }

    bool is_ws = false;
    std::string_view rest;
    if (relay_url.starts_with("wss://")) {
        rest = relay_url.substr(6);
    } else if (relay_url.starts_with("ws://")) {
        if (!options.allow_loopback_ws) {
            return Result<void>(ErrorCode::InvalidUri,
                                "plaintext ws:// requires explicit loopback flag");
        }
        is_ws = true;
        rest = relay_url.substr(5);
    } else {
        return Result<void>(ErrorCode::InvalidUri, "relay_url must use wss://");
    }

    const size_t slash = rest.find('/');
    const std::string_view authority =
        (slash == std::string_view::npos) ? rest : rest.substr(0, slash);
    if (authority.empty()) {
        return Result<void>(ErrorCode::InvalidUri, "relay_url missing host");
    }
    if (authority.find('@') != std::string_view::npos) {
        return Result<void>(ErrorCode::InvalidUri,
                            "relay_url must not contain userinfo");
    }

    std::string_view host;
    if (authority.front() == '[') {
        const size_t close = authority.find(']');
        if (close == std::string_view::npos || close <= 1) {
            return Result<void>(ErrorCode::InvalidUri, "malformed IPv6 literal");
        }
        host = authority.substr(0, close + 1);
        const std::string_view tail = authority.substr(close + 1);
        if (!tail.empty() && (tail.front() != ':' || !isValidPort(tail.substr(1)))) {
            return Result<void>(ErrorCode::InvalidUri, "invalid relay port");
        }
    } else {
        if (authority.find(']') != std::string_view::npos) {
            return Result<void>(ErrorCode::InvalidUri, "malformed relay host");
        }
        const size_t colon = authority.find(':');
        if (colon != std::string_view::npos) {
            host = authority.substr(0, colon);
            if (!isValidPort(authority.substr(colon + 1))) {
                return Result<void>(ErrorCode::InvalidUri, "invalid relay port");
            }
        } else {
            host = authority;
        }
    }

    if (host.empty()) {
        return Result<void>(ErrorCode::InvalidUri, "empty relay host");
    }
    if (is_ws && host != "127.0.0.1" && host != "[::1]") {
        return Result<void>(ErrorCode::InvalidUri,
                            "plaintext ws:// restricted to 127.0.0.1 or [::1]");
    }
    return {};
}

Result<void> validateDirectEndpoint(std::string_view endpoint) {
    if (endpoint.empty() || endpoint.size() > kMaxDirectEndpointBytes) {
        return Result<void>(ErrorCode::InvalidUri, "direct endpoint length invalid");
    }
    for (const unsigned char ch : endpoint) {
        if (ch <= 0x20 || ch >= 0x7F || ch == '/' || ch == '?' || ch == '#' ||
            ch == '@' || ch == '\\' || ch == '"' || ch == '<' || ch == '>') {
            return Result<void>(ErrorCode::InvalidUri,
                                "direct endpoint contains forbidden character");
        }
    }
    std::string_view host;
    std::string_view port_str;
    if (endpoint.front() == '[') {
        const size_t close = endpoint.find(']');
        if (close == std::string_view::npos || close <= 1) {
            return Result<void>(ErrorCode::InvalidUri, "malformed IPv6 direct endpoint");
        }
        host = endpoint.substr(1, close - 1);
        if (close + 1 >= endpoint.size() || endpoint[close + 1] != ':') {
            return Result<void>(ErrorCode::InvalidUri, "direct endpoint missing port");
        }
        port_str = endpoint.substr(close + 2);
    } else {
        const size_t colon = endpoint.rfind(':');
        if (colon == std::string_view::npos || colon == 0) {
            return Result<void>(ErrorCode::InvalidUri, "direct endpoint must be host:port");
        }
        host = endpoint.substr(0, colon);
        if (host.find(':') != std::string_view::npos ||
            host.find('[') != std::string_view::npos ||
            host.find(']') != std::string_view::npos) {
            return Result<void>(ErrorCode::InvalidUri, "malformed direct endpoint host");
        }
        port_str = endpoint.substr(colon + 1);
    }
    if (host.empty() || !isValidPort(port_str)) {
        return Result<void>(ErrorCode::InvalidUri, "invalid direct endpoint host or port");
    }
    return {};
}

Result<std::string> serializePairingUri(const PairingUriPayload &payload,
                                        RelayUrlValidationOptions options) {
    if (auto r = validateRelayUrl(payload.relay_url, options); !r) return r.error();
    if (!payload.direct_endpoint.empty()) {
        if (auto r = validateDirectEndpoint(payload.direct_endpoint); !r) return r.error();
    }
    if (payload.admit_key.size() != kAdmitKeyBytes ||
        payload.room_derivation_secret.size() != kRoomSecretBytes) {
        return Result<std::string>(ErrorCode::InvalidArgument,
                                   "admit_key and secret must be 32 bytes");
    }
    if (payload.host_name.empty() || payload.host_name.size() > kMaxHostNameBytes ||
        hasAsciiControlChar(payload.host_name) || !isValidUtf8(payload.host_name)) {
        return Result<std::string>(ErrorCode::InvalidArgument,
                                   "host_name must be 1..64 valid UTF-8 bytes");
    }

    auto admit_b64 = base64UrlEncodeNoPad(payload.admit_key.span());
    auto pub_b64 = base64UrlEncodeNoPad(payload.host_static_pubkey);
    auto sec_b64 = base64UrlEncodeNoPad(payload.room_derivation_secret.span());
    if (!admit_b64) return admit_b64.error();
    if (!pub_b64) return pub_b64.error();
    if (!sec_b64) return sec_b64.error();

    std::string uri = std::string(kPairingUriPrefix) +
        "?relay=" + percentEncode(payload.relay_url) +
        "&admit=" + admit_b64.value() +
        "&pub=" + pub_b64.value() +
        "&secret=" + sec_b64.value() +
        "&name=" + percentEncode(payload.host_name);
    if (!payload.direct_endpoint.empty()) {
        uri += "&direct=" + percentEncode(payload.direct_endpoint);
    }

    secureZero(admit_b64.value().data(), admit_b64.value().size());
    secureZero(sec_b64.value().data(), sec_b64.value().size());
    return uri;
}

Result<PairingUriPayload> parsePairingUri(std::string_view uri,
                                          RelayUrlValidationOptions options) {
    if (uri.size() > 4096u || hasAsciiControlChar(uri)) {
        return Result<PairingUriPayload>(ErrorCode::InvalidUri,
                                         "pairing URI invalid length or chars");
    }
    const std::string prefix = std::string(kPairingUriPrefix) + "?";
    if (!uri.starts_with(prefix)) {
        return Result<PairingUriPayload>(ErrorCode::InvalidUri,
                                         "pairing URI prefix mismatch");
    }
    const std::string_view query = uri.substr(prefix.size());
    if (query.empty() || query.find('#') != std::string_view::npos) {
        return Result<PairingUriPayload>(ErrorCode::InvalidUri,
                                         "malformed pairing URI query");
    }

    std::set<std::string_view> seen;
    std::string_view raw_relay, raw_admit, raw_pub, raw_secret, raw_name, raw_direct;

    size_t pos = 0;
    while (pos <= query.size()) {
        const size_t amp = query.find('&', pos);
        const std::string_view part = (amp == std::string_view::npos)
            ? query.substr(pos)
            : query.substr(pos, amp - pos);
        const size_t eq = part.find('=');
        if (part.empty() || eq == std::string_view::npos || eq == 0 ||
            eq + 1 >= part.size()) {
            return Result<PairingUriPayload>(ErrorCode::InvalidUri,
                                             "malformed query parameter");
        }
        const std::string_view key = part.substr(0, eq);
        const std::string_view val = part.substr(eq + 1);
        if (!seen.insert(key).second) {
            return Result<PairingUriPayload>(ErrorCode::InvalidUri,
                                             "duplicate query parameter");
        }
        if (key == "relay") raw_relay = val;
        else if (key == "admit") raw_admit = val;
        else if (key == "pub") raw_pub = val;
        else if (key == "secret") raw_secret = val;
        else if (key == "name") raw_name = val;
        else if (key == "direct") raw_direct = val;
        else {
            return Result<PairingUriPayload>(ErrorCode::InvalidUri,
                                             "unknown pairing URI parameter");
        }
        if (amp == std::string_view::npos) break;
        pos = amp + 1;
    }

    const size_t required_seen =
        seen.count("relay") + seen.count("admit") + seen.count("pub") +
        seen.count("secret") + seen.count("name");
    if (required_seen != 5u) {
        return Result<PairingUriPayload>(ErrorCode::InvalidUri,
                                         "missing required pairing URI parameter");
    }

    std::string direct_endpoint;
    if (!raw_direct.empty()) {
        auto d = percentDecode(raw_direct);
        if (!d) return d.error();
        if (auto r = validateDirectEndpoint(d.value()); !r) return r.error();
        direct_endpoint = std::move(d.value());
    }

    auto relay = percentDecode(raw_relay);
    if (!relay) return relay.error();
    if (auto r = validateRelayUrl(relay.value(), options); !r) {
        return r.error();
    }
    auto name = percentDecode(raw_name);
    if (!name) return name.error();
    if (name.value().empty() || name.value().size() > kMaxHostNameBytes ||
        hasAsciiControlChar(name.value()) || !isValidUtf8(name.value())) {
        return Result<PairingUriPayload>(ErrorCode::InvalidUri,
                                         "invalid UTF-8 host name in pairing URI");
    }
    auto admit = base64UrlDecodeNoPad(raw_admit, kAdmitKeyBytes);
    if (!admit) return Result<PairingUriPayload>(ErrorCode::InvalidUri,
                                                 "invalid admit key");
    auto pub = base64UrlDecodeNoPad(raw_pub, kDhKeyBytes);
    if (!pub) return Result<PairingUriPayload>(ErrorCode::InvalidUri,
                                               "invalid pub key");
    auto secret = base64UrlDecodeNoPad(raw_secret, kRoomSecretBytes);
    if (!secret) return Result<PairingUriPayload>(ErrorCode::InvalidUri,
                                                  "invalid room secret");

    PairingUriPayload out;
    out.relay_url = std::move(relay.value());
    out.admit_key = std::move(admit.value());
    std::memcpy(out.host_static_pubkey.data(), pub.value().data(), kDhKeyBytes);
    out.room_derivation_secret = std::move(secret.value());
    out.host_name = std::move(name.value());
    out.direct_endpoint = std::move(direct_endpoint);
    return out;
}

Result<std::string> admitKeyToBearerHex(std::span<const uint8_t> admit_key_32) {
    if (admit_key_32.size() != kAdmitKeyBytes) {
        return Result<std::string>(ErrorCode::InvalidArgument,
                                   "admit key must be exactly 32 bytes");
    }
    return bytesToLowerHex(admit_key_32);
}

Result<SecureBytes> admitKeyFromHex(std::string_view hex64) {
    auto bytes = lowerHexToBytes(hex64, kAdmitKeyBytes);
    if (!bytes) return bytes.error();
    SecureBytes out(bytes.value());
    secureZero(bytes.value().data(), bytes.value().size());
    return out;
}

std::vector<uint64_t> roomSkewEpochs(uint64_t center_epoch) {
    std::vector<uint64_t> epochs;
    epochs.reserve(3);
    if (center_epoch > 0) {
        epochs.push_back(center_epoch - 1);
    }
    epochs.push_back(center_epoch);
    if (center_epoch < std::numeric_limits<uint64_t>::max()) {
        epochs.push_back(center_epoch + 1);
    }
    return epochs;
}

Result<DerivedRoom> deriveRoom(const Key32 &room_derivation_secret,
                               uint64_t epoch) {
    ByteWriter id_in(kRoomIdDomain.size() + 8);
    id_in.writeBytes(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t *>(kRoomIdDomain.data()),
        kRoomIdDomain.size()));
    id_in.writeU64BE(epoch);

    ByteWriter tok_in(kRoomTokenDomain.size() + 8);
    tok_in.writeBytes(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t *>(kRoomTokenDomain.data()),
        kRoomTokenDomain.size()));
    tok_in.writeU64BE(epoch);

    auto id_mac = hmacSha256(room_derivation_secret, id_in.data());
    if (!id_mac) return id_mac.error();
    auto tok_mac = hmacSha256(room_derivation_secret, tok_in.data());
    if (!tok_mac) {
        secureZero(id_mac.value().data(), id_mac.value().size());
        return tok_mac.error();
    }

    auto room_id = bytesToLowerHex(std::span<const uint8_t>(id_mac.value()).first(16));
    auto room_token = bytesToLowerHex(tok_mac.value());
    secureZero(id_mac.value().data(), id_mac.value().size());
    secureZero(tok_mac.value().data(), tok_mac.value().size());
    if (!room_id) return room_id.error();
    if (!room_token) return room_token.error();

    return DerivedRoom{epoch, std::move(room_id.value()),
                       std::move(room_token.value())};
}

Result<RotatePrepareFrame> buildRotatePrepare(
    const Key32 &room_derivation_secret,
    uint64_t current_epoch) {
    if (current_epoch == std::numeric_limits<uint64_t>::max()) {
        return Result<RotatePrepareFrame>(ErrorCode::InvalidArgument,
                                          "epoch overflow");
    }
    auto derived = deriveRoom(room_derivation_secret, current_epoch + 1);
    if (!derived) return derived.error();
    return RotatePrepareFrame{
        derived.value().epoch,
        std::move(derived.value().room_id),
        std::move(derived.value().room_token),
    };
}

Result<void> verifyRotatePrepare(const Key32 &room_derivation_secret,
                                 uint64_t current_epoch,
                                 const RotatePrepareFrame &frame,
                                 ProtocolEventCallback event_cb) {
    auto reject = [&](std::string detail) -> Result<void> {
        if (event_cb) {
            event_cb(ProtocolEvent{EventCategory::AuthRejected,
                                   "handoff.auth.rejected",
                                   std::move(detail)});
        }
        return Result<void>(ErrorCode::AuthRejected,
                            "ROTATE_PREPARE verification failed");
    };
    if (current_epoch == std::numeric_limits<uint64_t>::max() ||
        frame.next_epoch != current_epoch + 1) {
        return reject("rotate_epoch_mismatch");
    }
    auto expected = deriveRoom(room_derivation_secret, frame.next_epoch);
    if (!expected) return expected.error();

    const bool id_ok = constantTimeEqual(expected.value().room_id, frame.next_room_id);
    const bool tok_ok = constantTimeEqual(expected.value().room_token,
                                          frame.next_room_token);
    secureZero(expected.value().room_token.data(),
               expected.value().room_token.size());
    if (!id_ok || !tok_ok) {
        return reject("rotate_room_hmac_mismatch");
    }
    return {};
}

} // namespace ghostty_union::proto
