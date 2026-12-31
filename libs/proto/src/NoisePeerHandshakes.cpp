#include "ghostty_union_proto/NoiseSession.h"

#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::proto {

Result<void> NoisePeerSession::checkHandshakePayloadNonMutating(
    std::span<const uint8_t> payload) {
    if (payload.empty()) return {};
    auto raw = decodeRawInnerFrame(payload);
    if (!raw) return raw.error();
    if (!isRemoteWireFrameType(static_cast<uint8_t>(raw.value().type))) {
        return Result<void>(ErrorCode::AuthRejected,
                            "local IPC frame rejected over remote transport");
    }
    if (isMutatingFrameType(raw.value().type)) {
        return Result<void>(ErrorCode::HandshakeRequired,
                            "mutating frame rejected outside transport state");
    }
    return {};
}

Result<PeerIncomingResult> NoisePeerSession::handleXXMessage(
    std::span<const uint8_t> body) {
    PeerIncomingResult result;
    if (role_ == NoiseRole::Responder) {
        if (!allow_xx_pairing_ || active_transport_.has_value()) {
            emitEvent(EventCategory::AuthRejected, "handoff.auth.rejected",
                      "xx_pairing_disallowed");
            return Result<PeerIncomingResult>(ErrorCode::AuthRejected,
                                              "Noise_XX pairing disallowed");
        }
        if (!xx_handshake_ || xx_handshake_->messagesProcessed() == 0) {
            xx_handshake_ = std::make_unique<NoiseHandshake>(NoisePattern::XX,
                                                             NoiseRole::Responder);
            if (auto r = xx_handshake_->initialize(local_static_); !r) {
                xx_handshake_.reset();
                return r.error();
            }
            auto pt = xx_handshake_->readMessage(body);
            if (!pt) { xx_handshake_.reset(); return pt.error(); }
            if (auto chk = checkHandshakePayloadNonMutating(pt.value()); !chk) {
                xx_handshake_.reset();
                emitEvent(EventCategory::AuthRejected, "handoff.auth.rejected",
                          "xx_msg1_payload_rejected");
                return chk.error();
            }
            auto msg2 = xx_handshake_->writeMessage({});
            if (!msg2) { xx_handshake_.reset(); return msg2.error(); }
            auto outer2 = encodeOuterEnvelope(OuterMessageType::NoiseXX, msg2.value());
            if (!outer2) { xx_handshake_.reset(); return outer2.error(); }
            result.outbound_outer_frame = std::move(outer2.value());
            if (!pt.value().empty()) result.inner_frame_bytes = std::move(pt.value());
            return result;
        }
        auto pt = xx_handshake_->readMessage(body);
        if (!pt) { xx_handshake_.reset(); return pt.error(); }
        if (auto chk = checkHandshakePayloadNonMutating(pt.value()); !chk) {
            xx_handshake_.reset();
            emitEvent(EventCategory::AuthRejected, "handoff.auth.rejected",
                      "xx_msg3_payload_rejected");
            return chk.error();
        }
        auto pair = xx_handshake_->split();
        xx_handshake_.reset();
        if (!pair) return pair.error();
        if (pending_transport_) { pending_transport_->wipe(); pending_transport_.reset(); }
        active_transport_ = std::move(pair.value());
        allow_xx_pairing_ = false;
        result.handshake_completed = true;
        if (!pt.value().empty()) result.inner_frame_bytes = std::move(pt.value());
        return result;
    }

    if (!xx_handshake_ || !expected_xx_remote_static_.has_value()) {
        return Result<PeerIncomingResult>(ErrorCode::InvalidState,
                                          "no active Noise_XX handshake");
    }
    auto abort_xx = [&]() {
        xx_handshake_.reset();
        expected_xx_remote_static_.reset();
    };
    auto pt = xx_handshake_->readMessage(body);
    if (!pt) { abort_xx(); return pt.error(); }
    const bool pin_matches =
        xx_handshake_->remoteStatic().has_value() &&
        constantTimeEqual(*xx_handshake_->remoteStatic(), *expected_xx_remote_static_) &&
        (allowed_remote_statics_.empty() || isPeerAllowed(*xx_handshake_->remoteStatic()));
    if (!pin_matches) {
        abort_xx();
        emitEvent(EventCategory::AuthRejected, "handoff.auth.rejected",
                  "xx_responder_static_pin_mismatch");
        return Result<PeerIncomingResult>(ErrorCode::AuthRejected,
                                          "responder static key mismatch");
    }
    if (auto chk = checkHandshakePayloadNonMutating(pt.value()); !chk) {
        abort_xx();
        emitEvent(EventCategory::AuthRejected, "handoff.auth.rejected",
                  "xx_msg2_payload_rejected");
        return chk.error();
    }
    auto msg3 = xx_handshake_->writeMessage({});
    if (!msg3) { abort_xx(); return msg3.error(); }
    auto outer3 = encodeOuterEnvelope(OuterMessageType::NoiseXX, msg3.value());
    if (!outer3) { abort_xx(); return outer3.error(); }
    auto pair = xx_handshake_->split();
    abort_xx();
    if (!pair) return pair.error();
    if (active_transport_) active_transport_->wipe();
    active_transport_ = std::move(pair.value());
    result.outbound_outer_frame = std::move(outer3.value());
    result.handshake_completed = true;
    if (!pt.value().empty()) result.inner_frame_bytes = std::move(pt.value());
    return result;
}

Result<PeerIncomingResult> NoisePeerSession::handleIKMessage(
    std::span<const uint8_t> body) {
    PeerIncomingResult result;
    if (role_ == NoiseRole::Responder) {
        NoiseHandshake staging(NoisePattern::IK, NoiseRole::Responder);
        if (auto r = staging.initialize(local_static_); !r) return r.error();
        auto pt = staging.readMessage(body);
        if (!pt || !staging.remoteStatic().has_value() ||
            !isPeerAllowed(*staging.remoteStatic())) {
            staging.wipe();
            emitEvent(EventCategory::AuthRejected, "handoff.auth.rejected",
                      "ik_unauthenticated_dropped_in_staging");
            return Result<PeerIncomingResult>(ErrorCode::AuthRejected,
                                              "unrecognized or invalid Noise_IK peer");
        }
        if (auto chk = checkHandshakePayloadNonMutating(pt.value()); !chk) {
            emitEvent(EventCategory::AuthRejected, "handoff.auth.rejected",
                      "ik_msg1_payload_rejected");
            auto err_inner = encodeFrame(ErrorFrame{chk.code(), chk.error().message});
            if (!err_inner) { staging.wipe(); return err_inner.error(); }
            auto msg2 = staging.writeMessage(err_inner.value());
            staging.wipe();
            if (!msg2) return msg2.error();
            auto outer2 = encodeOuterEnvelope(OuterMessageType::NoiseIK, msg2.value());
            if (!outer2) return outer2.error();
            result.outbound_outer_frame = std::move(outer2.value());
            return result;
        }
        auto msg2 = staging.writeMessage({});
        if (!msg2) { staging.wipe(); return msg2.error(); }
        auto pair = staging.split();
        staging.wipe();
        if (!pair) return pair.error();
        auto outer2 = encodeOuterEnvelope(OuterMessageType::NoiseIK, msg2.value());
        if (!outer2) { pair.value().wipe(); return outer2.error(); }
        if (pending_transport_) pending_transport_->wipe();
        pending_transport_ = std::move(pair.value());
        result.outbound_outer_frame = std::move(outer2.value());
        if (!pt.value().empty()) result.inner_frame_bytes = std::move(pt.value());
        return result;
    }

    if (!ik_client_handshake_) {
        return Result<PeerIncomingResult>(ErrorCode::InvalidState,
                                          "no active Noise_IK handshake");
    }
    auto pt = ik_client_handshake_->readMessage(body);
    if (!pt) { ik_client_handshake_.reset(); return pt.error(); }
    if (!pt.value().empty()) {
        auto parsed = decodeFrame(pt.value());
        if (parsed.ok() && std::holds_alternative<ErrorFrame>(parsed.value())) {
            const auto err_code = std::get<ErrorFrame>(parsed.value()).code;
            ik_client_handshake_.reset();
            return Result<PeerIncomingResult>(err_code, "peer rejected Noise_IK");
        }
        if (auto chk = checkHandshakePayloadNonMutating(pt.value()); !chk) {
            ik_client_handshake_.reset();
            return chk.error();
        }
    }
    auto pair = ik_client_handshake_->split();
    ik_client_handshake_.reset();
    if (!pair) return pair.error();
    if (active_transport_) active_transport_->wipe();
    active_transport_ = std::move(pair.value());
    result.handshake_completed = true;
    if (!pt.value().empty()) result.inner_frame_bytes = std::move(pt.value());
    return result;
}

} // namespace ghostty_union::proto
