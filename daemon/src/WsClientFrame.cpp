#include "WsClientCodec.h"

#include "ghostty_union_net_ws/WsFrameCodec.h"
#include "ghostty_union_proto/Constants.h"

namespace ghostty_union::daemon::ws_detail {

bool isValidWsCloseCode(uint16_t code) noexcept {
    return net_ws::isValidWsCloseCode(code);
}

std::vector<uint8_t> encodeMaskedClientFrame(uint8_t opcode,
                                             std::span<const uint8_t> payload) {
    return net_ws::encodeWsFrame(opcode, payload, /*masked=*/true);
}

std::vector<uint8_t> encodeMaskedCloseFrame(uint16_t code, std::string_view reason) {
    return net_ws::encodeWsCloseFrame(code, reason, /*masked=*/true);
}

void WsClientFrameDecoder::compactInputIfNeeded() {
    rx_.compactIfNeeded();
}

void WsClientFrameDecoder::append(std::span<const uint8_t> bytes) {
    if (rx_overflowed_ || bytes.empty()) return;
    if (!rx_.append(bytes)) {
        rx_overflowed_ = true;
    }
}

void WsClientFrameDecoder::reset() noexcept {
    rx_.clear();
    in_fragment_ = false;
    rx_overflowed_ = false;
    frag_buf_.clear();
}

WsClientFrameDecoder::Decoded WsClientFrameDecoder::drainNext() {
    if (rx_overflowed_) return {StepKind::MessageTooBig, kWsCloseMessageTooBig, {}};
    for (;;) {
        const auto view = rx_.readable();
        const auto h = net_ws::parseWsFrameHeader(
            view, net_ws::WsMaskMode::RequireUnmasked, in_fragment_,
            frag_buf_.size(), proto::kRelayMaxOuterWsBytes);
        if (h.status == net_ws::WsHeaderStatus::NeedMoreData) {
            return {StepKind::NeedMoreData, 0, {}};
        }
        if (h.status == net_ws::WsHeaderStatus::UnsupportedData) {
            return {StepKind::UnsupportedData, h.close_code, {}};
        }
        if (h.status == net_ws::WsHeaderStatus::MessageTooBig) {
            return {StepKind::MessageTooBig, h.close_code, {}};
        }
        if (h.status != net_ws::WsHeaderStatus::Ok) {
            return {StepKind::ProtocolError, h.close_code, {}};
        }

        const size_t body_len = static_cast<size_t>(h.payload_len);
        if (view.size() < h.header_bytes + body_len) {
            return {StepKind::NeedMoreData, 0, {}};
        }

        const uint8_t *body = view.data() + h.header_bytes;
        std::vector<uint8_t> body_copy(body, body + body_len);
        rx_.consume(h.header_bytes + body_len);

        if (h.opcode == net_ws::kWsOpClose) {
            uint16_t code = kWsCloseNormal;
            if (body_len >= 2) {
                code = static_cast<uint16_t>((static_cast<uint16_t>(body_copy[0]) << 8) |
                                             body_copy[1]);
                if (!net_ws::isValidWsCloseCode(code)) {
                    return {StepKind::ProtocolError, kWsCloseProtocolError, {}};
                }
            }
            return {StepKind::Close, code, {}};
        }
        if (h.opcode == net_ws::kWsOpPing) return {StepKind::Ping, 0, std::move(body_copy)};
        if (h.opcode == net_ws::kWsOpPong) return {StepKind::Pong, 0, std::move(body_copy)};

        if (h.opcode == net_ws::kWsOpContinuation) {
            frag_buf_.insert(frag_buf_.end(), body_copy.begin(), body_copy.end());
            if (h.fin) {
                in_fragment_ = false;
                auto msg = std::move(frag_buf_);
                frag_buf_.clear();
                return {StepKind::BinaryMessage, 0, std::move(msg)};
            }
            continue;
        }
        if (h.fin) return {StepKind::BinaryMessage, 0, std::move(body_copy)};
        in_fragment_ = true;
        frag_buf_ = std::move(body_copy);
    }
}

} // namespace ghostty_union::daemon::ws_detail
