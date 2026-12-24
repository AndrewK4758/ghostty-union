#pragma once

#include "relay_types.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ghostty_union::relay {

enum class ParseStatus : uint8_t {
    Healthz,
    UpgradeOk,
    Unauthorized,
    MethodNotAllowed,
    NotFound,
    BadRequest,
};

struct ParsedRequest {
    ParseStatus status = ParseStatus::BadRequest;
    std::string_view reason;
    std::array<char, kRoomIdHexLen> room_id{};
    std::array<uint8_t, 32> token_sha256{};
    std::array<char, 24> ws_key{};
    PeerRole role = PeerRole::Host;
};

// RFC 3174 SHA-1 used exclusively for RFC 6455 Sec-WebSocket-Accept derivation.
std::array<uint8_t, 20> sha1ForWsAccept(std::string_view data) noexcept;

// Computes RFC 6455 Sec-WebSocket-Accept base64 string (28 chars) into out[28].
bool computeWsAccept(std::string_view client_key_b64, char out[28]) noexcept;

// Zero-allocation HTTP/1.1 upgrade & /healthz parser.
// Validates Authorization: Bearer <hex64> via sodium_memcmp before query/upgrade parsing.
void parseHttpUpgradeRequest(std::string_view header_block,
                             size_t trailing_bytes,
                             std::string_view expected_admission_key,
                             ParsedRequest& out) noexcept;

// Formats HTTP/1.1 101 Switching Protocols into caller stack buffer. Zero heap alloc.
bool buildWsUpgradeResponse(std::string_view client_key_b64,
                            char out_buf[256],
                            size_t& out_len) noexcept;

// Finds end of HTTP headers ("\r\n\r\n"); returns offset right after it, or npos.
size_t findHttpHeaderEnd(std::string_view buf) noexcept;

} // namespace ghostty_union::relay
