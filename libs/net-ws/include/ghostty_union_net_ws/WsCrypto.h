#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ghostty_union::net_ws {

// RFC 3174 SHA-1 used exclusively for RFC 6455 Sec-WebSocket-Accept derivation.
// Strictly zero heap allocations.
std::array<uint8_t, 20> sha1ForWsAccept(std::string_view data) noexcept;

// Canonical RFC 4648 base64 validation for 16-byte Sec-WebSocket-Key (24 chars, "==").
bool isValidWsKeyBase64(std::string_view key) noexcept;

// Encodes raw bytes to RFC 4648 base64 without trailing NUL.
void encodeBase64(const uint8_t *in, size_t len, char *out) noexcept;

// Computes RFC 6455 Sec-WebSocket-Accept base64 string (28 chars) into out[28].
// Strictly zero heap allocations.
bool computeWsAccept(std::string_view client_key_b64, char out[28]) noexcept;

} // namespace ghostty_union::net_ws
