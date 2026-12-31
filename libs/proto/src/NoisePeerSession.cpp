#include "ghostty_union_proto/NoiseSession.h"

#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::proto {

NoisePeerSession::NoisePeerSession(NoiseRole role,
                                   const X25519Keypair &local_static,
                                   std::vector<Key32> allowed_remote_statics,
                                   ProtocolEventCallback event_cb)
    : role_(role),
      local_static_(local_static),
      allowed_remote_statics_(std::move(allowed_remote_statics)),
      event_cb_(std::move(event_cb)) {}

NoisePeerSession::~NoisePeerSession() {
    local_static_.wipe();
    if (xx_handshake_) xx_handshake_->wipe();
    if (ik_client_handshake_) ik_client_handshake_->wipe();
    if (active_transport_) active_transport_->wipe();
    if (pending_transport_) pending_transport_->wipe();
}

void NoisePeerSession::setAllowedRemoteStatics(std::vector<Key32> allowed) {
    allowed_remote_statics_ = std::move(allowed);
}

void NoisePeerSession::setEventCallback(ProtocolEventCallback cb) {
    event_cb_ = std::move(cb);
}

bool NoisePeerSession::isPeerAllowed(const Key32 &pubkey) const noexcept {
    bool found = false;
    for (const auto &allowed : allowed_remote_statics_) {
        if (constantTimeEqual(allowed, pubkey)) found = true;
    }
    return found;
}

void NoisePeerSession::emitEvent(EventCategory category,
                                 std::string name,
                                 std::string detail) {
    if (event_cb_) {
        event_cb_(ProtocolEvent{category, std::move(name), std::move(detail)});
    }
}

Result<std::vector<uint8_t>> NoisePeerSession::startXX(
    const Key32 &expected_responder_static,
    std::span<const uint8_t> payload) {
    if (role_ != NoiseRole::Initiator) {
        return Result<std::vector<uint8_t>>(ErrorCode::InvalidState,
                                            "only initiator calls startXX");
    }
    if (auto r = checkHandshakePayloadNonMutating(payload); !r) {
        emitEvent(EventCategory::AuthRejected, "handoff.auth.rejected",
                  "xx_handshake_payload_blocked");
        return r.error();
    }
    xx_handshake_ = std::make_unique<NoiseHandshake>(NoisePattern::XX,
                                                     NoiseRole::Initiator);
    expected_xx_remote_static_ = expected_responder_static;
    if (auto r = xx_handshake_->initialize(local_static_); !r) {
        xx_handshake_.reset();
        expected_xx_remote_static_.reset();
        return r.error();
    }
    auto body = xx_handshake_->writeMessage(payload);
    if (!body) {
        xx_handshake_.reset();
        expected_xx_remote_static_.reset();
        return body.error();
    }
    return encodeOuterEnvelope(OuterMessageType::NoiseXX, body.value());
}

Result<std::vector<uint8_t>> NoisePeerSession::startIK(
    const Key32 &responder_static,
    std::span<const uint8_t> payload) {
    if (role_ != NoiseRole::Initiator) {
        return Result<std::vector<uint8_t>>(ErrorCode::InvalidState,
                                            "only initiator calls startIK");
    }
    if (auto r = checkHandshakePayloadNonMutating(payload); !r) {
        emitEvent(EventCategory::AuthRejected, "handoff.auth.rejected",
                  "ik_handshake_payload_blocked");
        return r.error();
    }
    ik_client_handshake_ = std::make_unique<NoiseHandshake>(NoisePattern::IK,
                                                            NoiseRole::Initiator);
    if (auto r = ik_client_handshake_->initialize(local_static_, responder_static);
        !r) {
        ik_client_handshake_.reset();
        return r.error();
    }
    auto body = ik_client_handshake_->writeMessage(payload);
    if (!body) { ik_client_handshake_.reset(); return body.error(); }
    return encodeOuterEnvelope(OuterMessageType::NoiseIK, body.value());
}

Result<std::vector<uint8_t>> NoisePeerSession::encryptTransport(
    std::span<const uint8_t> inner_frame_bytes) {
    if (!active_transport_.has_value()) {
        return Result<std::vector<uint8_t>>(ErrorCode::HandshakeRequired,
                                            "transport session not established");
    }
    if (inner_frame_bytes.size() > kMaxInnerFrameBytes) {
        emitEvent(EventCategory::CodecLimitExceeded,
                  "handoff.codec.limit_exceeded", "inner_frame_exceeds_limit");
        return Result<std::vector<uint8_t>>(ErrorCode::FrameTooLarge,
                                            "inner frame exceeds 1 MiB ceiling");
    }
    if (!inner_frame_bytes.empty() && !isRemoteWireFrameType(inner_frame_bytes[0])) {
        emitEvent(EventCategory::AuthRejected, "handoff.auth.rejected",
                  "local_ipc_frame_blocked_on_send");
        return Result<std::vector<uint8_t>>(ErrorCode::AuthRejected,
                                            "local IPC frame disallowed over remote");
    }
    auto ct = active_transport_->send.encryptWithAd({}, inner_frame_bytes);
    if (!ct) {
        if (ct.code() == ErrorCode::NonceExhausted) {
            emitEvent(EventCategory::AuthRejected, "handoff.auth.rejected",
                      "nonce_exhausted");
        }
        return ct.error();
    }
    return encodeOuterEnvelope(OuterMessageType::NoiseTransport, ct.value());
}

Result<PeerIncomingResult> NoisePeerSession::handleOuterMessage(
    std::span<const uint8_t> outer_frame) {
    if (outer_frame.empty()) {
        return Result<PeerIncomingResult>(ErrorCode::MalformedFrame,
                                          "empty outer WS message");
    }
    const uint8_t tag = outer_frame[0];
    const auto body = outer_frame.subspan(1);
    if (tag == static_cast<uint8_t>(OuterMessageType::NoiseXX) ||
        tag == static_cast<uint8_t>(OuterMessageType::NoiseIK)) {
        if (body.size() > kMaxHandshakeMessageBytes) {
            emitEvent(EventCategory::CodecLimitExceeded,
                      "handoff.codec.limit_exceeded", "handshake_too_large");
            return Result<PeerIncomingResult>(ErrorCode::FrameTooLarge,
                                              "handshake message exceeds 65535 B");
        }
        return (tag == static_cast<uint8_t>(OuterMessageType::NoiseXX))
            ? handleXXMessage(body)
            : handleIKMessage(body);
    }
    if (tag == static_cast<uint8_t>(OuterMessageType::NoiseTransport)) {
        if (outer_frame.size() > kMaxValidTransportOuterBytes) {
            emitEvent(EventCategory::CodecLimitExceeded,
                      "handoff.codec.limit_exceeded", "transport_frame_too_large");
            return Result<PeerIncomingResult>(
                ErrorCode::FrameTooLarge,
                "NOISE_TRANSPORT frame exceeds 1,048,598 B ceiling");
        }
        return handleTransportMessage(body);
    }
    return Result<PeerIncomingResult>(ErrorCode::UnknownFrameType,
                                      "unknown outer WS tag");
}

Result<PeerIncomingResult> NoisePeerSession::handleTransportMessage(
    std::span<const uint8_t> body) {
    if (!pending_transport_.has_value() && !active_transport_.has_value()) {
        return Result<PeerIncomingResult>(ErrorCode::HandshakeRequired,
                                          "transport message before handshake");
    }
    auto validate_inner = [&](const std::vector<uint8_t> &pt) -> Result<void> {
        if (pt.size() > kMaxInnerFrameBytes) {
            emitEvent(EventCategory::CodecLimitExceeded,
                      "handoff.codec.limit_exceeded", "inner_frame_too_large");
            return Result<void>(ErrorCode::FrameTooLarge,
                                "decrypted inner frame exceeds 1 MiB ceiling");
        }
        auto raw = decodeRawInnerFrame(pt);
        if (!raw) {
            if (raw.code() == ErrorCode::FrameTooLarge) {
                emitEvent(EventCategory::CodecLimitExceeded,
                          "handoff.codec.limit_exceeded", "inner_frame_too_large");
            }
            return Result<void>(raw.error());
        }
        if (!isRemoteWireFrameType(static_cast<uint8_t>(raw.value().type))) {
            emitEvent(EventCategory::AuthRejected, "handoff.auth.rejected",
                      "local_ipc_frame_over_remote");
            return Result<void>(ErrorCode::AuthRejected,
                                "local IPC frame rejected over remote transport");
        }
        return Result<void>{};
    };

    if (pending_transport_.has_value()) {
        auto pt = pending_transport_->recv.decryptWithAd({}, body);
        if (pt.ok()) {
            if (auto chk = validate_inner(pt.value()); !chk) return chk.error();
            if (active_transport_) active_transport_->wipe();
            active_transport_ = std::move(*pending_transport_);
            pending_transport_.reset();
            PeerIncomingResult res;
            res.inner_frame_bytes = std::move(pt.value());
            res.promoted_pending_transport = true;
            return res;
        }
        if (pt.code() == ErrorCode::NonceExhausted && !active_transport_.has_value()) {
            return pt.error();
        }
    }
    if (active_transport_.has_value()) {
        auto pt = active_transport_->recv.decryptWithAd({}, body);
        if (!pt) {
            if (pt.code() == ErrorCode::NonceExhausted) {
                emitEvent(EventCategory::AuthRejected, "handoff.auth.rejected",
                          "recv_nonce_exhausted");
            }
            return pt.error();
        }
        if (auto chk = validate_inner(pt.value()); !chk) return chk.error();
        PeerIncomingResult res;
        res.inner_frame_bytes = std::move(pt.value());
        return res;
    }
    emitEvent(EventCategory::AuthRejected, "handoff.auth.rejected",
              "transport_decrypt_failed");
    return Result<PeerIncomingResult>(ErrorCode::CryptoFailure,
                                      "transport AEAD decrypt failed");
}

std::optional<Key32> NoisePeerSession::activeRemoteStatic() const noexcept {
    return active_transport_ ? std::optional<Key32>(active_transport_->remote_static)
                             : std::nullopt;
}

std::optional<Hash64> NoisePeerSession::activeHandshakeHash() const noexcept {
    return active_transport_ ? std::optional<Hash64>(active_transport_->handshake_hash)
                             : std::nullopt;
}

void NoisePeerSession::setActiveSendNonceForTest(uint64_t nonce) noexcept {
    if (active_transport_.has_value()) active_transport_->send.setNonceForTest(nonce);
}

} // namespace ghostty_union::proto
