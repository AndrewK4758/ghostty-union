#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ghostty_union::net_ws {

char toLowerAscii(char c) noexcept;
bool iequalsAscii(std::string_view a, std::string_view b) noexcept;
std::string_view trimHttpWs(std::string_view sv) noexcept;
bool isValidHttpHeaderName(std::string_view name) noexcept;
bool hasConnectionUpgradeToken(std::string_view value) noexcept;
size_t findHttpHeaderEnd(std::string_view buf) noexcept;
bool parsePortNumber(std::string_view psv, uint16_t &out_port) noexcept;

// Formats HTTP/1.1 101 Switching Protocols into caller stack buffer. Zero heap alloc.
bool buildWsUpgradeResponse(std::string_view client_key_b64,
                            char out_buf[256],
                            size_t &out_len) noexcept;

} // namespace ghostty_union::net_ws
