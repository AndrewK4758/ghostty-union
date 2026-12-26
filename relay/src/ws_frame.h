#pragma once

#include "relay_types.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace ghostty_union::relay {

enum class WsEventKind : uint8_t {
    NeedMoreData,
    BinaryMessage,
    Ping,
    Close,
    ProtocolError,
    UnsupportedData,
    MessageTooBig,
};

struct WsDecodedEvent {
    WsEventKind kind = WsEventKind::NeedMoreData;
    uint16_t close_code = kWsCloseNormal;
    std::string_view payload; // valid until next feed/clear call
    std::string_view reason;
};

class WsDecoder {
public:
    WsDecoder() = default;

    // Appends incoming bytes and extracts at most one complete event per call.
    // Call drainNext() in a loop until NeedMoreData (or an error/close event).
    void appendInput(const uint8_t* data, size_t len);
    WsDecodedEvent drainNext();
    void releaseMessageBufferIfLarge();
    void reset() noexcept;

private:
    bool parseFrameHeader(WsDecodedEvent& err);
    void shrinkInputIfLarge();

    std::vector<uint8_t> in_buf_;
    size_t in_offset_ = 0;

    bool have_header_ = false;
    bool cur_fin_ = false;
    uint8_t cur_opcode_ = 0;
    uint64_t cur_payload_len_ = 0;
    size_t cur_payload_read_ = 0;
    uint8_t cur_mask_[4]{};

    bool in_fragment_ = false;
    std::vector<uint8_t> msg_buf_;
    std::vector<uint8_t> ctrl_buf_;
};

std::vector<uint8_t> encodeWsFrame(uint8_t opcode, const uint8_t* payload, size_t len);
std::vector<uint8_t> encodeWsCloseFrame(uint16_t code, std::string_view reason);

} // namespace ghostty_union::relay
