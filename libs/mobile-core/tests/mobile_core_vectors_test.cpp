#include "ghostty_union_mobile_core/MobileCoreC.h"
#include "ghostty_union_mobile_core/ProtoBridge.h"

#include <cctype>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/WireFrames.h"

#ifndef GHOSTTY_UNION_TEST_VECTORS_DIR
#error "GHOSTTY_UNION_TEST_VECTORS_DIR must be defined"
#endif

namespace {

namespace mc = ghostty_union::mobile_core;
namespace proto = ghostty_union::proto;

int g_failures = 0;

void check(bool cond, const char *expr, int line, const std::string &ctx = {}) {
    if (!cond) {
        std::cerr << "FAIL line " << line << ": " << expr;
        if (!ctx.empty()) std::cerr << " [" << ctx << "]";
        std::cerr << '\n';
        ++g_failures;
    }
}

#define VEC_CHECK(x) check((x), #x, __LINE__)
#define VEC_CHECK_CTX(x, ctx) check((x), #x, __LINE__, (ctx))

struct JsonValue {
    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue>;
    std::variant<std::nullptr_t, bool, uint64_t, std::string, Array, Object> data;

    bool asBool() const { return std::get<bool>(data); }
    uint64_t asU64() const { return std::get<uint64_t>(data); }
    const std::string &asString() const { return std::get<std::string>(data); }
    const Array &asArray() const { return std::get<Array>(data); }
    const Object &asObject() const { return std::get<Object>(data); }
    const JsonValue &at(const std::string &key) const { return asObject().at(key); }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view src) : src_(src) {}

    JsonValue parse() {
        skipWs();
        auto val = parseValue();
        skipWs();
        return val;
    }

private:
    void skipWs() {
        while (pos_ < src_.size() &&
               std::isspace(static_cast<unsigned char>(src_[pos_]))) {
            ++pos_;
        }
    }

    char peek() const { return pos_ < src_.size() ? src_[pos_] : '\0'; }
    char get() { return pos_ < src_.size() ? src_[pos_++] : '\0'; }

    JsonValue parseValue() {
        skipWs();
        const char c = peek();
        if (c == '{') return parseObject();
        if (c == '[') return parseArray();
        if (c == '"') return JsonValue{parseString()};
        if (c == 't') {
            pos_ += 4;
            return JsonValue{true};
        }
        if (c == 'f') {
            pos_ += 5;
            return JsonValue{false};
        }
        if (c == 'n') {
            pos_ += 4;
            return JsonValue{nullptr};
        }
        return parseUint();
    }

    std::string parseString() {
        (void)get(); // opening '"'
        std::string out;
        while (pos_ < src_.size()) {
            const char c = get();
            if (c == '"') break;
            if (c == '\\') {
                const char esc = get();
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    default: out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return out;
    }

    JsonValue parseUint() {
        uint64_t val = 0;
        while (pos_ < src_.size() &&
               std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
            val = val * 10u + static_cast<uint64_t>(src_[pos_] - '0');
            ++pos_;
        }
        return JsonValue{val};
    }

    JsonValue parseArray() {
        (void)get(); // '['
        JsonValue::Array arr;
        skipWs();
        if (peek() == ']') {
            (void)get();
            return JsonValue{std::move(arr)};
        }
        while (pos_ < src_.size()) {
            arr.push_back(parseValue());
            skipWs();
            const char c = get();
            if (c == ']') break;
        }
        return JsonValue{std::move(arr)};
    }

    JsonValue parseObject() {
        (void)get(); // '{'
        JsonValue::Object obj;
        skipWs();
        if (peek() == '}') {
            (void)get();
            return JsonValue{std::move(obj)};
        }
        while (pos_ < src_.size()) {
            skipWs();
            std::string key = parseString();
            skipWs();
            (void)get(); // ':'
            obj.emplace(std::move(key), parseValue());
            skipWs();
            const char c = get();
            if (c == '}') break;
        }
        return JsonValue{std::move(obj)};
    }

    std::string_view src_;
    size_t pos_{0};
};

JsonValue loadJson(const std::string &path) {
    std::ifstream ifs(path);
    VEC_CHECK_CTX(ifs.is_open(), path);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return JsonParser(oss.str()).parse();
}

std::vector<uint8_t> decodeHex(const std::string &hex) {
    if (hex.empty()) return {};
    auto r = proto::lowerHexToBytes(hex, hex.size() / 2);
    VEC_CHECK_CTX(r.ok(), hex);
    return r.ok() ? r.value() : std::vector<uint8_t>{};
}

void testPairingVectors(const std::string &dir) {
    const JsonValue doc = loadJson(dir + "/pairing_uri_vectors.json");

    for (const auto &v : doc.at("valid").asArray()) {
        const std::string &name = v.at("name").asString();
        const std::string &uri = v.at("uri").asString();
        const bool allow_lb = v.at("allow_loopback_ws").asBool();

        auto cpp_res = mc::parsePairingUriBridge(uri, allow_lb);
        VEC_CHECK_CTX(cpp_res.ok(), name);
        if (cpp_res.ok()) {
            const auto &p = cpp_res.value();
            VEC_CHECK_CTX(p.relay_url == v.at("relay_url").asString(), name);
            VEC_CHECK_CTX(p.admit_hex64 == v.at("admit_hex64").asString(), name);
            VEC_CHECK_CTX(p.host_pub_b64url == v.at("host_pub_b64url").asString(), name);
            VEC_CHECK_CTX(p.room_secret_b64url == v.at("room_secret_b64url").asString(), name);
            VEC_CHECK_CTX(p.host_name == v.at("host_name").asString(), name);
            VEC_CHECK_CTX(p.direct_endpoint == v.at("direct_endpoint").asString(), name);

            auto room = mc::deriveRoomBridge(p.room_secret_b64url, v.at("epoch").asU64());
            VEC_CHECK_CTX(room.ok(), name);
            if (room.ok()) {
                VEC_CHECK_CTX(room.value().room_id == v.at("expected_room_id").asString(), name);
                VEC_CHECK_CTX(room.value().room_token == v.at("expected_room_token").asString(), name);
            }
        }

        GuMobilePairingInfo info{};
        GuMobileString err{};
        VEC_CHECK_CTX(gu_mobile_parse_pairing_uri(uri.c_str(), allow_lb, &info, &err), name);
        if (info.relay_url) {
            VEC_CHECK_CTX(std::string(info.relay_url) == v.at("relay_url").asString(), name);
            VEC_CHECK_CTX(std::string(info.direct_endpoint) == v.at("direct_endpoint").asString(), name);
            GuMobileDerivedRoom croom{};
            VEC_CHECK_CTX(gu_mobile_derive_room(info.room_secret_b64url, v.at("epoch").asU64(), &croom, &err), name);
            if (croom.room_id && croom.room_token) {
                VEC_CHECK_CTX(std::string(croom.room_id) == v.at("expected_room_id").asString(), name);
                VEC_CHECK_CTX(std::string(croom.room_token) == v.at("expected_room_token").asString(), name);
            }
            gu_mobile_free_derived_room(&croom);
        }
        gu_mobile_free_string(&err);
        gu_mobile_free_pairing_info(&info);
    }

    for (const auto &v : doc.at("invalid").asArray()) {
        const std::string &name = v.at("name").asString();
        const std::string &uri = v.at("uri").asString();
        const bool allow_lb = v.at("allow_loopback_ws").asBool();
        VEC_CHECK_CTX(!mc::parsePairingUriBridge(uri, allow_lb).ok(), name);
        GuMobilePairingInfo info{};
        GuMobileString err{};
        VEC_CHECK_CTX(!gu_mobile_parse_pairing_uri(uri.c_str(), allow_lb, &info, &err), name);
        gu_mobile_free_string(&err);
        gu_mobile_free_pairing_info(&info);
    }

    const auto &eps = doc.at("direct_endpoints");
    for (const auto &ep : eps.at("valid").asArray()) {
        VEC_CHECK_CTX(mc::validateDirectEndpointBridge(ep.asString()), ep.asString());
        VEC_CHECK_CTX(gu_mobile_validate_direct_endpoint(ep.asString().c_str()), ep.asString());
    }
    for (const auto &ep : eps.at("invalid").asArray()) {
        VEC_CHECK_CTX(!mc::validateDirectEndpointBridge(ep.asString()), ep.asString());
        VEC_CHECK_CTX(!gu_mobile_validate_direct_endpoint(ep.asString().c_str()), ep.asString());
    }
}

void testWireFrameVectors(const std::string &dir) {
    const JsonValue doc = loadJson(dir + "/wire_frame_vectors.json");

    for (const auto &v : doc.at("valid").asArray()) {
        const std::string &name = v.at("name").asString();
        const std::vector<uint8_t> bytes = decodeHex(v.at("hex").asString());
        VEC_CHECK_CTX(!bytes.empty(), name);
        if (bytes.empty()) continue;

        VEC_CHECK_CTX(bytes[0] == static_cast<uint8_t>(v.at("frame_type").asU64()), name);
        auto dec = mc::decodeRemoteFrameBridge(bytes);
        VEC_CHECK_CTX(dec.ok(), name);
        if (!dec.ok()) continue;

        // Re-encode canonical bytes and verify byte-for-byte round-trip.
        auto reenc = proto::encodeFrame(dec.value());
        VEC_CHECK_CTX(reenc.ok() && reenc.value() == bytes, name);
    }

    for (const auto &v : doc.at("invalid_frames").asArray()) {
        const std::string &name = v.at("name").asString();
        const std::vector<uint8_t> bytes = decodeHex(v.at("hex").asString());
        VEC_CHECK_CTX(!mc::decodeRemoteFrameBridge(bytes).ok(), name);
    }
}

} // namespace

int main() {
    if (!proto::ensureCryptoInit().ok()) return 2;
    const std::string dir = GHOSTTY_UNION_TEST_VECTORS_DIR;
    testPairingVectors(dir);
    testWireFrameVectors(dir);
    if (g_failures > 0) {
        std::cerr << "mobile_core_vectors_test: " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "mobile_core_vectors_test: PASS\n";
    return 0;
}
