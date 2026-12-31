#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace ghostty_union::relay {

// RFC 3174 SHA-1 used exclusively for RFC 6455 Sec-WebSocket-Accept derivation.
std::array<uint8_t, 20> sha1ForWsAccept(std::string_view data) noexcept;

// Canonical RFC 4648 base64 validation for 16-byte Sec-WebSocket-Key (24 chars, "==").
bool isValidWsKeyBase64(std::string_view key) noexcept;

// Encodes raw bytes to RFC 4648 base64 without trailing NUL.
void encodeBase64(const uint8_t* in, size_t len, char* out) noexcept;

} // namespace ghostty_union::relay
