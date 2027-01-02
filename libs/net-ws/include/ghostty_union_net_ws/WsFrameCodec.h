#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "ghostty_union_proto/Constants.h"

namespace ghostty_union::net_ws {

inline constexpr uint8_t kWsOpContinuation = 0x0;
inline constexpr uint8_t kWsOpText = 0x1;
inline constexpr uint8_t kWsOpBinary = 0x2;
inline constexpr uint8_t kWsOpClose = 0x8;
inline constexpr uint8_t kWsOpPing = 0x9;
inline constexpr uint8_t kWsOpPong = 0xA;

inline constexpr bool isValidWsCloseCode(uint16_t code) noexcept {
    return (code >= 1000 && code <= 1003) ||
           (code >= 1007 && code <= 1011) ||
           (code >= 3000 && code <= 4999);
}

enum class WsMaskMode : uint8_t {
    RequireMasked,
    RequireUnmasked,
};

enum class WsHeaderStatus : uint8_t {
    NeedMoreData,
    Ok,
    ProtocolError,
    UnsupportedData,
    MessageTooBig,
};

struct WsParsedHeader {
    WsHeaderStatus status{WsHeaderStatus::NeedMoreData};
    uint16_t close_code{0};
    std::string_view reason;
    bool fin{false};
    uint8_t opcode{0};
    uint64_t payload_len{0};
    size_t header_bytes{0};
    uint8_t mask_key[4]{};
};

// Zero-allocation RFC 6455 frame header validator.
// In RequireMasked mode, waits for and extracts the 4-byte mask key into mask_key[].
WsParsedHeader parseWsFrameHeader(std::span<const uint8_t> buf,
                                  WsMaskMode mask_mode,
                                  bool in_fragment,
                                  size_t current_frag_bytes,
                                  size_t max_binary_payload_bytes) noexcept;

std::vector<uint8_t> encodeWsFrame(uint8_t opcode,
                                   std::span<const uint8_t> payload,
                                   bool masked);

std::vector<uint8_t> encodeWsCloseFrame(uint16_t code,
                                        std::string_view reason,
                                        bool masked);

} // namespace ghostty_union::net_ws
