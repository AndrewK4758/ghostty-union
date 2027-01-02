#include "ws_frame.h"

#include <cstring>

#include "ghostty_union_net_ws/WsFrameCodec.h"

namespace ghostty_union::relay {
namespace {

bool isControlOpcode(uint8_t op) noexcept {
    return op == net_ws::kWsOpClose || op == net_ws::kWsOpPing || op == net_ws::kWsOpPong;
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
    const std::span<const uint8_t> avail_span(in_buf_.data() + in_offset_,
                                              in_buf_.size() - in_offset_);
    const auto h = net_ws::parseWsFrameHeader(
        avail_span, net_ws::WsMaskMode::RequireMasked, in_fragment_,
        msg_buf_.size(), kMaxWsBinaryPayloadBytes);
    if (h.status == net_ws::WsHeaderStatus::NeedMoreData) {
        return false;
    }
    if (h.status != net_ws::WsHeaderStatus::Ok) {
        WsEventKind kind = WsEventKind::ProtocolError;
        if (h.status == net_ws::WsHeaderStatus::UnsupportedData) {
            kind = WsEventKind::UnsupportedData;
        } else if (h.status == net_ws::WsHeaderStatus::MessageTooBig) {
            kind = WsEventKind::MessageTooBig;
        }
        err = {kind, h.close_code, {}, h.reason};
        return true;
    }

    std::memcpy(cur_mask_, h.mask_key, 4);
    in_offset_ += h.header_bytes;
    have_header_ = true;
    cur_fin_ = h.fin;
    cur_opcode_ = h.opcode;
    cur_payload_len_ = h.payload_len;
    cur_payload_read_ = 0;
    if (isControlOpcode(h.opcode)) {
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

        if (op == net_ws::kWsOpPing) {
            return {WsEventKind::Ping, kWsCloseNormal,
                    std::string_view(reinterpret_cast<const char*>(ctrl_buf_.data()), ctrl_buf_.size()),
                    "ping"};
        }
        if (op == net_ws::kWsOpPong) {
            ctrl_buf_.clear();
            continue; // ignore unsolicited Pong
        }
        if (op == net_ws::kWsOpClose) {
            uint16_t code = kWsCloseNormal;
            if (ctrl_buf_.size() >= 2) {
                code = static_cast<uint16_t>((static_cast<uint16_t>(ctrl_buf_[0]) << 8) | ctrl_buf_[1]);
                if (!net_ws::isValidWsCloseCode(code)) {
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
    return net_ws::encodeWsFrame(
        opcode,
        (len > 0 && payload != nullptr) ? std::span<const uint8_t>(payload, len)
                                        : std::span<const uint8_t>{},
        /*masked=*/false);
}

std::vector<uint8_t> encodeWsCloseFrame(uint16_t code, std::string_view reason) {
    return net_ws::encodeWsCloseFrame(code, reason, /*masked=*/false);
}

} // namespace ghostty_union::relay
