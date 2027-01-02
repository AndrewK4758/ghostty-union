#include "ghostty_union_net_ws/WsFrameCodec.h"

#include <algorithm>
#include <cstring>

#include <sodium/randombytes.h>

#include "ghostty_union_proto/CryptoUtil.h"

namespace ghostty_union::net_ws {

namespace {

bool isControlOpcode(uint8_t op) noexcept {
    return op == kWsOpClose || op == kWsOpPing || op == kWsOpPong;
}

bool isReservedOpcode(uint8_t op) noexcept {
    return (op >= 0x3 && op <= 0x7) || (op >= 0xB && op <= 0xF);
}

} // namespace

WsParsedHeader parseWsFrameHeader(std::span<const uint8_t> buf,
                                  WsMaskMode mask_mode,
                                  bool in_fragment,
                                  size_t current_frag_bytes,
                                  size_t max_binary_payload_bytes) noexcept {
    WsParsedHeader out;
    if (buf.size() < 2) {
        return out;
    }

    const uint8_t *p = buf.data();
    const bool fin = (p[0] & 0x80u) != 0;
    const uint8_t rsv = static_cast<uint8_t>(p[0] & 0x70u);
    const uint8_t op = static_cast<uint8_t>(p[0] & 0x0Fu);
    const bool masked = (p[1] & 0x80u) != 0;
    uint64_t len = static_cast<uint64_t>(p[1] & 0x7Fu);
    size_t hdr_len = 2;

    if (len == 126) {
        if (buf.size() < 4) return out;
        len = (static_cast<uint64_t>(p[2]) << 8) | static_cast<uint64_t>(p[3]);
        if (len < 126u) {
            out.status = WsHeaderStatus::ProtocolError;
            out.close_code = proto::kWsCloseProtocolError;
            out.reason = "non_canonical_len16";
            return out;
        }
        hdr_len = 4;
    } else if (len == 127) {
        if (buf.size() < 10) return out;
        if ((p[2] & 0x80u) != 0) {
            out.status = WsHeaderStatus::ProtocolError;
            out.close_code = proto::kWsCloseProtocolError;
            out.reason = "msb_len64";
            return out;
        }
        len = 0;
        for (int i = 0; i < 8; ++i) {
            len = (len << 8) | static_cast<uint64_t>(p[2 + i]);
        }
        if (len < 65536u) {
            out.status = WsHeaderStatus::ProtocolError;
            out.close_code = proto::kWsCloseProtocolError;
            out.reason = "non_canonical_len64";
            return out;
        }
        hdr_len = 10;
    }

    if (rsv != 0) {
        out.status = WsHeaderStatus::ProtocolError;
        out.close_code = proto::kWsCloseProtocolError;
        out.reason = "nonzero_rsv";
        return out;
    }
    if (mask_mode == WsMaskMode::RequireMasked && !masked) {
        out.status = WsHeaderStatus::ProtocolError;
        out.close_code = proto::kWsCloseProtocolError;
        out.reason = "unmasked_client_frame";
        return out;
    }
    if (mask_mode == WsMaskMode::RequireUnmasked && masked) {
        out.status = WsHeaderStatus::ProtocolError;
        out.close_code = proto::kWsCloseProtocolError;
        out.reason = "masked_server_frame";
        return out;
    }
    if (isReservedOpcode(op)) {
        out.status = WsHeaderStatus::ProtocolError;
        out.close_code = proto::kWsCloseProtocolError;
        out.reason = "reserved_opcode";
        return out;
    }
    if (op == kWsOpText) {
        out.status = WsHeaderStatus::UnsupportedData;
        out.close_code = proto::kWsCloseUnsupportedData;
        out.reason = "text_not_supported";
        return out;
    }
    if (isControlOpcode(op)) {
        if (!fin || len > proto::kMaxWsControlPayloadBytes) {
            out.status = WsHeaderStatus::ProtocolError;
            out.close_code = proto::kWsCloseProtocolError;
            out.reason = "invalid_control_frame";
            return out;
        }
        if (op == kWsOpClose && len == 1) {
            out.status = WsHeaderStatus::ProtocolError;
            out.close_code = proto::kWsCloseProtocolError;
            out.reason = "invalid_close_len";
            return out;
        }
    } else if (op == kWsOpBinary) {
        if (in_fragment) {
            out.status = WsHeaderStatus::ProtocolError;
            out.close_code = proto::kWsCloseProtocolError;
            out.reason = "binary_during_fragment";
            return out;
        }
        if (len > max_binary_payload_bytes) {
            out.status = WsHeaderStatus::MessageTooBig;
            out.close_code = proto::kWsCloseMessageTooBig;
            out.reason = "frame_too_large";
            return out;
        }
    } else if (op == kWsOpContinuation) {
        if (!in_fragment) {
            out.status = WsHeaderStatus::ProtocolError;
            out.close_code = proto::kWsCloseProtocolError;
            out.reason = "orphan_continuation";
            return out;
        }
        if (len > max_binary_payload_bytes ||
            current_frag_bytes > max_binary_payload_bytes - static_cast<size_t>(len)) {
            out.status = WsHeaderStatus::MessageTooBig;
            out.close_code = proto::kWsCloseMessageTooBig;
            out.reason = "fragment_too_large";
            return out;
        }
    }

    if (mask_mode == WsMaskMode::RequireMasked) {
        if (buf.size() < hdr_len + 4) return out;
        std::memcpy(out.mask_key, p + hdr_len, 4);
        hdr_len += 4;
    }

    out.status = WsHeaderStatus::Ok;
    out.fin = fin;
    out.opcode = op;
    out.payload_len = len;
    out.header_bytes = hdr_len;
    return out;
}

std::vector<uint8_t> encodeWsFrame(uint8_t opcode,
                                   std::span<const uint8_t> payload,
                                   bool masked) {
    const uint8_t mask_bit = masked ? 0x80u : 0x00u;
    std::vector<uint8_t> out;
    out.reserve(payload.size() + (masked ? 14u : 10u));
    out.push_back(static_cast<uint8_t>(0x80u | (opcode & 0x0Fu)));
    if (payload.size() <= 125u) {
        out.push_back(static_cast<uint8_t>(mask_bit | payload.size()));
    } else if (payload.size() <= 65535u) {
        out.push_back(static_cast<uint8_t>(mask_bit | 126u));
        out.push_back(static_cast<uint8_t>((payload.size() >> 8) & 0xFFu));
        out.push_back(static_cast<uint8_t>(payload.size() & 0xFFu));
    } else {
        out.push_back(static_cast<uint8_t>(mask_bit | 127u));
        const uint64_t n = static_cast<uint64_t>(payload.size());
        for (int shift = 56; shift >= 0; shift -= 8) {
            out.push_back(static_cast<uint8_t>((n >> shift) & 0xFFu));
        }
    }

    if (!masked) {
        if (!payload.empty()) {
            out.insert(out.end(), payload.begin(), payload.end());
        }
        return out;
    }

    (void)proto::ensureCryptoInit();
    uint8_t mask[4]{};
    randombytes_buf(mask, sizeof(mask));
    out.insert(out.end(), mask, mask + 4);
    const size_t body_start = out.size();
    out.resize(body_start + payload.size());
    for (size_t i = 0; i < payload.size(); ++i) {
        out[body_start + i] = static_cast<uint8_t>(payload[i] ^ mask[i & 3u]);
    }
    return out;
}

std::vector<uint8_t> encodeWsCloseFrame(uint16_t code,
                                        std::string_view reason,
                                        bool masked) {
    const size_t max_reason = proto::kMaxWsControlPayloadBytes - 2u;
    const size_t rlen = std::min<size_t>(reason.size(), max_reason);
    uint8_t body[proto::kMaxWsControlPayloadBytes]{};
    body[0] = static_cast<uint8_t>((code >> 8) & 0xFFu);
    body[1] = static_cast<uint8_t>(code & 0xFFu);
    if (rlen > 0) {
        std::memcpy(body + 2, reason.data(), rlen);
    }
    return encodeWsFrame(kWsOpClose, std::span<const uint8_t>(body, 2u + rlen), masked);
}

} // namespace ghostty_union::net_ws
