#include "WsClientCodec.h"

#include <algorithm>
#include <cstring>

#include <sodium.h>

#include "ghostty_union_proto/Constants.h"

namespace ghostty_union::daemon::ws_detail {

bool isValidWsCloseCode(uint16_t code) noexcept {
    return (code >= 1000 && code <= 1003) ||
           (code >= 1007 && code <= 1011) ||
           (code >= 3000 && code <= 4999);
}

std::vector<uint8_t> encodeMaskedClientFrame(uint8_t opcode,
                                             std::span<const uint8_t> payload) {
    uint8_t mask[4]{};
    randombytes_buf(mask, sizeof(mask));
    std::vector<uint8_t> out;
    out.reserve(14 + payload.size());
    out.push_back(static_cast<uint8_t>(0x80u | (opcode & 0x0Fu)));
    if (payload.size() <= 125) {
        out.push_back(static_cast<uint8_t>(0x80u | payload.size()));
    } else if (payload.size() <= 65535) {
        out.push_back(static_cast<uint8_t>(0x80u | 126u));
        out.push_back(static_cast<uint8_t>((payload.size() >> 8) & 0xFFu));
        out.push_back(static_cast<uint8_t>(payload.size() & 0xFFu));
    } else {
        out.push_back(static_cast<uint8_t>(0x80u | 127u));
        const uint64_t n = static_cast<uint64_t>(payload.size());
        for (int shift = 56; shift >= 0; shift -= 8) {
            out.push_back(static_cast<uint8_t>((n >> shift) & 0xFFu));
        }
    }
    out.insert(out.end(), mask, mask + 4);
    const size_t body_start = out.size();
    out.resize(body_start + payload.size());
    for (size_t i = 0; i < payload.size(); ++i) {
        out[body_start + i] = payload[i] ^ mask[i & 3u];
    }
    return out;
}

std::vector<uint8_t> encodeMaskedCloseFrame(uint16_t code, std::string_view reason) {
    const size_t rlen = std::min<size_t>(reason.size(), 123);
    std::vector<uint8_t> body(2 + rlen);
    body[0] = static_cast<uint8_t>((code >> 8) & 0xFFu);
    body[1] = static_cast<uint8_t>(code & 0xFFu);
    if (rlen > 0) std::memcpy(body.data() + 2, reason.data(), rlen);
    return encodeMaskedClientFrame(0x8, body);
}

void WsClientFrameDecoder::compactInputIfNeeded() {
    if (in_off_ == 0) return;
    if (in_off_ >= in_buf_.size()) {
        in_buf_.clear();
        in_off_ = 0;
        if (in_buf_.capacity() > 65536) std::vector<uint8_t>{}.swap(in_buf_);
        return;
    }
    if (in_off_ >= 65536 || in_off_ * 2 >= in_buf_.size()) {
        const size_t rem = in_buf_.size() - in_off_;
        std::memmove(in_buf_.data(), in_buf_.data() + in_off_, rem);
        in_buf_.resize(rem);
        in_off_ = 0;
        if (in_buf_.capacity() > 131072 && rem < 65536) {
            in_buf_.shrink_to_fit();
        }
    }
}

void WsClientFrameDecoder::append(std::span<const uint8_t> bytes) {
    if (rx_overflowed_ || bytes.empty()) return;
    compactInputIfNeeded();
    const size_t unread = in_buf_.size() - in_off_;
    if (unread + bytes.size() > proto::kRelayMaxOuterWsBytes + 131072) {
        rx_overflowed_ = true;
        return;
    }
    in_buf_.insert(in_buf_.end(), bytes.begin(), bytes.end());
}

void WsClientFrameDecoder::reset() noexcept {
    in_buf_.clear();
    in_off_ = 0;
    in_fragment_ = false;
    rx_overflowed_ = false;
    frag_buf_.clear();
}

WsClientFrameDecoder::Decoded WsClientFrameDecoder::drainNext() {
    if (rx_overflowed_) return {StepKind::MessageTooBig, kWsCloseMessageTooBig, {}};
    for (;;) {
        const size_t avail = in_buf_.size() - in_off_;
        if (avail < 2) return {StepKind::NeedMoreData, 0, {}};
        const uint8_t *p = in_buf_.data() + in_off_;
        const bool fin = (p[0] & 0x80u) != 0;
        const uint8_t rsv = static_cast<uint8_t>(p[0] & 0x70u);
        const uint8_t op = static_cast<uint8_t>(p[0] & 0x0Fu);
        const bool masked = (p[1] & 0x80u) != 0;
        uint64_t len = static_cast<uint64_t>(p[1] & 0x7Fu);
        size_t hdr_len = 2;

        if (rsv != 0 || masked) return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
        if (len == 126) {
            if (avail < 4) return {StepKind::NeedMoreData, 0, {}};
            len = (static_cast<uint64_t>(p[2]) << 8) | p[3];
            if (len < 126u) return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
            hdr_len = 4;
        } else if (len == 127) {
            if (avail < 10) return {StepKind::NeedMoreData, 0, {}};
            if ((p[2] & 0x80u) != 0) return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
            len = 0;
            for (int i = 0; i < 8; ++i) len = (len << 8) | p[2 + i];
            if (len < 65536u) return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
            hdr_len = 10;
        }

        const bool is_ctrl = (op & 0x08u) != 0;
        if (is_ctrl && (!fin || len > 125)) {
            return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
        }
        if (!is_ctrl && op == 0x1) return {StepKind::UnsupportedData, kWsCloseUnsupportedData, {}};
        if (!is_ctrl && op != 0x0 && op != 0x2) {
            return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
        }
        if (is_ctrl && op != 0x8 && op != 0x9 && op != 0xA) {
            return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
        }
        if (!is_ctrl && (len > proto::kRelayMaxOuterWsBytes ||
                         frag_buf_.size() + len > proto::kRelayMaxOuterWsBytes)) {
            return {StepKind::MessageTooBig, kWsCloseMessageTooBig, {}};
        }
        if (avail < hdr_len + len) return {StepKind::NeedMoreData, 0, {}};

        const uint8_t *body = p + hdr_len;
        const size_t body_len = static_cast<size_t>(len);
        std::vector<uint8_t> body_copy(body, body + body_len);
        in_off_ += hdr_len + body_len;
        compactInputIfNeeded();

        if (op == 0x8) {
            if (body_len == 1) return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
            uint16_t code = kWsCloseNormal;
            if (body_len >= 2) {
                code = static_cast<uint16_t>((static_cast<uint16_t>(body_copy[0]) << 8) |
                                             body_copy[1]);
                if (!isValidWsCloseCode(code)) {
                    return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
                }
            }
            return {StepKind::Close, code, {}};
        }
        if (op == 0x9) return {StepKind::Ping, 0, std::move(body_copy)};
        if (op == 0xA) return {StepKind::Pong, 0, std::move(body_copy)};

        if (op == 0x0) {
            if (!in_fragment_) return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
            frag_buf_.insert(frag_buf_.end(), body_copy.begin(), body_copy.end());
            if (fin) {
                in_fragment_ = false;
                auto msg = std::move(frag_buf_);
                frag_buf_.clear();
                return {StepKind::BinaryMessage, 0, std::move(msg)};
            }
            continue;
        }
        if (in_fragment_) return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
        if (fin) return {StepKind::BinaryMessage, 0, std::move(body_copy)};
        in_fragment_ = true;
        frag_buf_ = std::move(body_copy);
    }
}

} // namespace ghostty_union::daemon::ws_detail
