#include "ws_frame.h"

#include <cstring>
#include <limits>

namespace ghostty_union::relay {
namespace {

constexpr uint8_t kOpContinuation = 0x0;
constexpr uint8_t kOpText = 0x1;
constexpr uint8_t kOpBinary = 0x2;
constexpr uint8_t kOpClose = 0x8;
constexpr uint8_t kOpPing = 0x9;
constexpr uint8_t kOpPong = 0xA;

bool isControlOpcode(uint8_t op) noexcept {
    return op == kOpClose || op == kOpPing || op == kOpPong;
}

bool isReservedOpcode(uint8_t op) noexcept {
    return (op >= 0x3 && op <= 0x7) || (op >= 0xB && op <= 0xF);
}

void shrinkVectorIfLarge(std::vector<uint8_t>& v) {
    if (v.capacity() > kBufferShrinkThresholdBytes) {
        std::vector<uint8_t>().swap(v);
    } else {
        v.clear();
    }
}

} // namespace

void WsDecoder::appendInput(const uint8_t* data, size_t len) {
    if (len == 0) {
        return;
    }
    if (in_offset_ > 0 && in_offset_ == in_buf_.size()) {
        in_buf_.clear();
        in_offset_ = 0;
    } else if (in_offset_ > kBufferShrinkThresholdBytes) {
        in_buf_.erase(in_buf_.begin(), in_buf_.begin() + static_cast<ptrdiff_t>(in_offset_));
        in_offset_ = 0;
    }
    in_buf_.insert(in_buf_.end(), data, data + len);
}

void WsDecoder::reset() noexcept {
    in_buf_.clear();
    in_offset_ = 0;
    have_header_ = false;
    cur_fin_ = false;
    cur_opcode_ = 0;
    cur_payload_len_ = 0;
    cur_payload_read_ = 0;
    in_fragment_ = false;
    msg_buf_.clear();
    ctrl_buf_.clear();
}

void WsDecoder::releaseMessageBufferIfLarge() {
    shrinkVectorIfLarge(msg_buf_);
    shrinkInputIfLarge();
}

void WsDecoder::shrinkInputIfLarge() {
    if (in_offset_ == in_buf_.size()) {
        if (in_buf_.capacity() > kBufferShrinkThresholdBytes) {
            std::vector<uint8_t>().swap(in_buf_);
        } else {
            in_buf_.clear();
        }
        in_offset_ = 0;
    }
}

bool WsDecoder::parseFrameHeader(WsDecodedEvent& err) {
    const size_t avail = in_buf_.size() - in_offset_;
    if (avail < 2) {
        return false;
    }
    const uint8_t* p = in_buf_.data() + in_offset_;
    const bool fin = (p[0] & 0x80u) != 0;
    const uint8_t rsv = p[0] & 0x70u;
    const uint8_t op = p[0] & 0x0Fu;
    const bool masked = (p[1] & 0x80u) != 0;
    uint64_t len = p[1] & 0x7Fu;
    size_t hdr_len = 2;

    if (len == 126) {
        if (avail < 4) return false;
        len = (static_cast<uint64_t>(p[2]) << 8) | static_cast<uint64_t>(p[3]);
        if (len < 126) {
            err = {WsEventKind::ProtocolError, kWsCloseProtocolError, {}, "non_canonical_len16"};
            return true;
        }
        hdr_len = 4;
    } else if (len == 127) {
        if (avail < 10) return false;
        if ((p[2] & 0x80u) != 0) {
            err = {WsEventKind::ProtocolError, kWsCloseProtocolError, {}, "msb_len64"};
            return true;
        }
        len = 0;
        for (int i = 0; i < 8; ++i) {
            len = (len << 8) | static_cast<uint64_t>(p[2 + i]);
        }
        if (len < 65536) {
            err = {WsEventKind::ProtocolError, kWsCloseProtocolError, {}, "non_canonical_len64"};
            return true;
        }
        hdr_len = 10;
    }

    if (rsv != 0) {
        err = {WsEventKind::ProtocolError, kWsCloseProtocolError, {}, "nonzero_rsv"};
        return true;
    }
    if (!masked) {
        err = {WsEventKind::ProtocolError, kWsCloseProtocolError, {}, "unmasked_client_frame"};
        return true;
    }
    if (isReservedOpcode(op)) {
        err = {WsEventKind::ProtocolError, kWsCloseProtocolError, {}, "reserved_opcode"};
        return true;
    }
    if (op == kOpText) {
        err = {WsEventKind::UnsupportedData, kWsCloseUnsupportedData, {}, "text_not_supported"};
        return true;
    }
    if (isControlOpcode(op)) {
        if (!fin || len > kMaxWsControlPayloadBytes) {
            err = {WsEventKind::ProtocolError, kWsCloseProtocolError, {}, "invalid_control_frame"};
            return true;
        }
        if (op == kOpClose && len == 1) {
            err = {WsEventKind::ProtocolError, kWsCloseProtocolError, {}, "invalid_close_len"};
            return true;
        }
    } else if (op == kOpBinary) {
        if (in_fragment_) {
            err = {WsEventKind::ProtocolError, kWsCloseProtocolError, {}, "binary_during_fragment"};
            return true;
        }
        if (len > kMaxWsBinaryPayloadBytes) {
            err = {WsEventKind::MessageTooBig, kWsCloseMessageTooBig, {}, "frame_too_large"};
            return true;
        }
    } else if (op == kOpContinuation) {
        if (!in_fragment_) {
            err = {WsEventKind::ProtocolError, kWsCloseProtocolError, {}, "orphan_continuation"};
            return true;
        }
        if (len > kMaxWsBinaryPayloadBytes || msg_buf_.size() > kMaxWsBinaryPayloadBytes - len) {
            err = {WsEventKind::MessageTooBig, kWsCloseMessageTooBig, {}, "fragment_too_large"};
            return true;
        }
    }

    if (avail < hdr_len + 4) {
        return false;
    }

    std::memcpy(cur_mask_, p + hdr_len, 4);
    in_offset_ += hdr_len + 4;
    have_header_ = true;
    cur_fin_ = fin;
    cur_opcode_ = op;
    cur_payload_len_ = len;
    cur_payload_read_ = 0;
    if (isControlOpcode(op)) {
        ctrl_buf_.clear();
    }
    return false;
}

WsDecodedEvent WsDecoder::drainNext() {
    while (true) {
        if (!have_header_) {
            WsDecodedEvent err;
            if (parseFrameHeader(err)) {
                return err;
            }
            if (!have_header_) {
                shrinkInputIfLarge();
                return {};
            }
        }

        const size_t avail = in_buf_.size() - in_offset_;
        const uint64_t remaining = cur_payload_len_ - cur_payload_read_;
        const size_t take = static_cast<size_t>(remaining < avail ? remaining : avail);
        std::vector<uint8_t>& dst = isControlOpcode(cur_opcode_) ? ctrl_buf_ : msg_buf_;
        if (take > 0) {
            const size_t old_size = dst.size();
            dst.resize(old_size + take);
            for (size_t i = 0; i < take; ++i) {
                dst[old_size + i] = static_cast<uint8_t>(
                    in_buf_[in_offset_ + i] ^ cur_mask_[(cur_payload_read_ + i) & 3u]);
            }
            in_offset_ += take;
            cur_payload_read_ += take;
        }

        if (cur_payload_read_ < cur_payload_len_) {
            shrinkInputIfLarge();
            return {};
        }

        const uint8_t op = cur_opcode_;
        const bool fin = cur_fin_;
        have_header_ = false;
        cur_payload_len_ = 0;
        cur_payload_read_ = 0;

        if (op == kOpPing) {
            return {WsEventKind::Ping, kWsCloseNormal,
                    std::string_view(reinterpret_cast<const char*>(ctrl_buf_.data()), ctrl_buf_.size()),
                    "ping"};
        }
        if (op == kOpPong) {
            ctrl_buf_.clear();
            continue; // ignore unsolicited Pong
        }
        if (op == kOpClose) {
            uint16_t code = kWsCloseNormal;
            if (ctrl_buf_.size() >= 2) {
                code = static_cast<uint16_t>((static_cast<uint16_t>(ctrl_buf_[0]) << 8) | ctrl_buf_[1]);
                const bool valid_code =
                    (code >= 1000 && code <= 1003) ||
                    (code >= 1007 && code <= 1011) ||
                    (code >= 3000 && code <= 4999);
                if (!valid_code) {
                    return {WsEventKind::ProtocolError, kWsCloseProtocolError, {}, "invalid_close_code"};
                }
            }
            return {WsEventKind::Close, code, {}, "client_close"};
        }

        if (fin) {
            in_fragment_ = false;
            return {WsEventKind::BinaryMessage, kWsCloseNormal,
                    std::string_view(reinterpret_cast<const char*>(msg_buf_.data()), msg_buf_.size()),
                    {}};
        }
        in_fragment_ = true;
    }
}

std::vector<uint8_t> encodeWsFrame(uint8_t opcode, const uint8_t* payload, size_t len) {
    std::vector<uint8_t> out;
    out.reserve(len + 10);
    out.push_back(static_cast<uint8_t>(0x80u | (opcode & 0x0Fu)));
    if (len < 126) {
        out.push_back(static_cast<uint8_t>(len));
    } else if (len <= 65535) {
        out.push_back(126);
        out.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
        out.push_back(static_cast<uint8_t>(len & 0xFFu));
    } else {
        out.push_back(127);
        const uint64_t v = static_cast<uint64_t>(len);
        for (int i = 7; i >= 0; --i) {
            out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
        }
    }
    if (len > 0 && payload != nullptr) {
        out.insert(out.end(), payload, payload + len);
    }
    return out;
}

std::vector<uint8_t> encodeWsCloseFrame(uint16_t code, std::string_view reason) {
    const size_t rlen = reason.size() > (kMaxWsControlPayloadBytes - 2)
                            ? (kMaxWsControlPayloadBytes - 2)
                            : reason.size();
    uint8_t buf[kMaxWsControlPayloadBytes];
    buf[0] = static_cast<uint8_t>((code >> 8) & 0xFFu);
    buf[1] = static_cast<uint8_t>(code & 0xFFu);
    if (rlen > 0) {
        std::memcpy(buf + 2, reason.data(), rlen);
    }
    return encodeWsFrame(kOpClose, buf, 2 + rlen);
}

} // namespace ghostty_union::relay
