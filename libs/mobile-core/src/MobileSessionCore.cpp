#include "ghostty_union_mobile_core/MobileSessionCore.h"

#include <utility>

namespace ghostty_union::mobile_core {

MobileSessionCore::MobileSessionCore(std::unique_ptr<MobileNoiseSession> noise,
                                     std::string client_instance_id)
    : noise_(std::move(noise)),
      client_instance_id_(std::move(client_instance_id)) {}

proto::Result<std::unique_ptr<MobileSessionCore>> MobileSessionCore::create(
    std::string_view client_private_key_b64url,
    std::string_view expected_host_pub_b64url,
    std::string_view client_instance_id,
    uint16_t initial_cols,
    uint16_t initial_rows) {
    if (client_instance_id.empty()) {
        return {proto::ErrorCode::InvalidArgument, "empty_client_instance_id"};
    }
    auto noise = MobileNoiseSession::create(client_private_key_b64url,
                                            expected_host_pub_b64url);
    if (!noise) return noise.error();

    auto session = std::unique_ptr<MobileSessionCore>(
        new MobileSessionCore(std::move(noise.value()), std::string(client_instance_id)));
    if (auto init = session->terminal_.initialize(initial_cols, initial_rows); !init) {
        return init.error();
    }
    return session;
}

proto::Result<std::vector<uint8_t>> MobileSessionCore::startXX() {
    return noise_->startXX();
}

proto::Result<std::vector<uint8_t>> MobileSessionCore::startIK() {
    return noise_->startIK();
}

proto::Result<std::vector<uint8_t>> MobileSessionCore::encryptInnerResult(
    const proto::Result<std::vector<uint8_t>> &inner_res) {
    if (!inner_res) return inner_res.error();
    if (!noise_->hasActiveTransport()) {
        return {proto::ErrorCode::InvalidState, "noise_transport_not_active"};
    }
    return noise_->encryptInnerFrame(inner_res.value());
}

proto::Result<MobileSessionStepOutput> MobileSessionCore::handleOuterMessage(
    std::span<const uint8_t> outer_bytes) {
    auto step_res = noise_->handleOuterMessage(outer_bytes);
    if (!step_res) return step_res.error();

    MobileSessionStepOutput out;
    out.handshake_completed = step_res.value().handshake_completed;
    out.promoted_pending = step_res.value().promoted_pending;
    out.has_active_transport = step_res.value().has_active_transport;
    if (step_res.value().outbound_outer.has_value()) {
        out.outbound_outer_frames.push_back(std::move(*step_res.value().outbound_outer));
    }

    if (!step_res.value().inner_frame.has_value()) {
        return out;
    }

    auto decoded = decodeRemoteFrameBridge(*step_res.value().inner_frame);
    if (!decoded) return decoded.error();

    const auto &variant = decoded.value();
    if (const auto *ws = std::get_if<proto::WorkspaceStateFrame>(&variant)) {
        MobileSessionEvent ev;
        ev.kind = MobileSessionEvent::Kind::WorkspaceState;
        ev.workspace_panes = ws->panes;
        out.events.push_back(std::move(ev));
    } else if (const auto *delta = std::get_if<proto::PaneDeltaFrame>(&variant)) {
        if (active_pane_id_.empty() || delta->pane_id == active_pane_id_) {
            auto plain = decompressDeltaBridge(
                delta->data, static_cast<uint8_t>(delta->codec));
            if (!plain) return plain.error();
            if (auto fed = terminal_.feedVtBytes(plain.value()); !fed) {
                return fed.error();
            }
            active_pane_id_ = delta->pane_id;
            last_seen_seq_ = delta->seq;
            MobileSessionEvent ev;
            ev.kind = MobileSessionEvent::Kind::RenderFrameReady;
            ev.pane_id = delta->pane_id;
            ev.seq = delta->seq;
            out.events.push_back(std::move(ev));
        }
    } else if (const auto *sb = std::get_if<proto::PaneSnapshotBeginFrame>(&variant)) {
        if (active_pane_id_.empty() || sb->pane_id == active_pane_id_) {
            if (auto r = snapshot_assembler_.begin(*sb); !r) return r.error();
        }
    } else if (const auto *sc = std::get_if<proto::PaneSnapshotChunkFrame>(&variant)) {
        if (active_pane_id_.empty() || sc->pane_id == active_pane_id_) {
            if (auto r = snapshot_assembler_.feedChunk(*sc); !r) return r.error();
        }
    } else if (const auto *se = std::get_if<proto::PaneSnapshotEndFrame>(&variant)) {
        if (active_pane_id_.empty() || se->pane_id == active_pane_id_) {
            auto done = snapshot_assembler_.finish(*se);
            if (!done) return done.error();
            const auto &snap = done.value();
            if (snap.format == proto::SnapshotFormat::GhosttySnapshot) {
                if (auto applied = terminal_.applyBinarySnapshot(snap.payload); !applied) {
                    MobileSessionEvent ev;
                    ev.kind = MobileSessionEvent::Kind::SnapshotFallbackRequested;
                    ev.pane_id = snap.pane_id;
                    ev.seq = snap.snapshot_seq;
                    out.events.push_back(std::move(ev));
                    return out;
                }
            } else {
                if (auto applied = terminal_.applyFormatterSnapshot(
                        snap.payload, terminal_.cols(), terminal_.rows());
                    !applied) {
                    return applied.error();
                }
            }
            active_pane_id_ = snap.pane_id;
            last_seen_seq_ = snap.snapshot_seq;
            MobileSessionEvent ev;
            ev.kind = MobileSessionEvent::Kind::RenderFrameReady;
            ev.pane_id = snap.pane_id;
            ev.seq = snap.snapshot_seq;
            out.events.push_back(std::move(ev));
        }
    } else if (const auto *ls = std::get_if<proto::LeaseStateFrame>(&variant)) {
        MobileSessionEvent ev;
        ev.kind = MobileSessionEvent::Kind::LeaseState;
        ev.lease_state = *ls;
        ev.pane_id = ls->pane_id;
        out.events.push_back(std::move(ev));
    } else if (const auto *ack = std::get_if<proto::InputAckFrame>(&variant)) {
        MobileSessionEvent ev;
        ev.kind = MobileSessionEvent::Kind::InputAck;
        ev.input_ack = *ack;
        ev.pane_id = ack->pane_id;
        out.events.push_back(std::move(ev));
    } else if (const auto *rot = std::get_if<proto::RotatePrepareFrame>(&variant)) {
        MobileSessionEvent ev;
        ev.kind = MobileSessionEvent::Kind::RotatePrepare;
        ev.rotate_prepare = *rot;
        out.events.push_back(std::move(ev));
    } else if (const auto *notif = std::get_if<proto::PaneNotificationFrame>(&variant)) {
        MobileSessionEvent ev;
        ev.kind = MobileSessionEvent::Kind::PaneNotification;
        ev.pane_notification = *notif;
        ev.pane_id = notif->pane_id;
        out.events.push_back(std::move(ev));
    } else if (const auto *err = std::get_if<proto::ErrorFrame>(&variant)) {
        MobileSessionEvent ev;
        ev.kind = MobileSessionEvent::Kind::RemoteError;
        ev.error_frame = *err;
        out.events.push_back(std::move(ev));
    } else if (const auto *ping = std::get_if<proto::PingFrame>(&variant)) {
        auto pong_outer = encryptInnerResult(encodePongBridge(ping->nonce));
        if (!pong_outer) return pong_outer.error();
        out.outbound_outer_frames.push_back(std::move(pong_outer.value()));
        MobileSessionEvent ev;
        ev.kind = MobileSessionEvent::Kind::PingReceived;
        ev.ping_pong_nonce = ping->nonce;
        out.events.push_back(std::move(ev));
    } else if (const auto *pong = std::get_if<proto::PongFrame>(&variant)) {
        MobileSessionEvent ev;
        ev.kind = MobileSessionEvent::Kind::PongReceived;
        ev.ping_pong_nonce = pong->nonce;
        out.events.push_back(std::move(ev));
    } else if (const auto *offer = std::get_if<proto::FileOfferFrame>(&variant)) {
        const auto ack = file_receiver_.handleOffer(*offer);
        auto ack_outer = encryptInnerResult(encodeFileAckBridge(
            ack.transfer_id, ack.status, ack.next_chunk_index, ack.reason));
        if (!ack_outer) return ack_outer.error();
        out.outbound_outer_frames.push_back(std::move(ack_outer.value()));
        MobileSessionEvent ev;
        ev.file_offer = *offer;
        ev.file_total_bytes = offer->uncompressed_size;
        if (ack.status == proto::FileAckStatus::Rejected) {
            ev.kind = MobileSessionEvent::Kind::FileTransferFailed;
            ev.file_error_reason = ack.reason;
        } else {
            ev.kind = MobileSessionEvent::Kind::FileOfferReceived;
        }
        out.events.push_back(std::move(ev));
    } else if (const auto *chunk = std::get_if<proto::FileChunkFrame>(&variant)) {
        auto step = file_receiver_.handleChunk(*chunk);
        auto ack_outer = encryptInnerResult(encodeFileAckBridge(
            step.ack.transfer_id, step.ack.status, step.ack.next_chunk_index, step.ack.reason));
        if (!ack_outer) return ack_outer.error();
        out.outbound_outer_frames.push_back(std::move(ack_outer.value()));
        MobileSessionEvent ev;
        ev.file_received_bytes = step.received_compressed_bytes;
        ev.file_total_bytes = step.expected_uncompressed_bytes;
        if (step.ack.status == proto::FileAckStatus::Rejected) {
            ev.kind = MobileSessionEvent::Kind::FileTransferFailed;
            ev.file_error_reason = step.ack.reason;
        } else if (step.completed.has_value()) {
            ev.kind = MobileSessionEvent::Kind::FileReceived;
            ev.completed_file = std::move(*step.completed);
        } else {
            ev.kind = MobileSessionEvent::Kind::FileTransferProgress;
        }
        out.events.push_back(std::move(ev));
    } else {
        return {proto::ErrorCode::AuthRejected, "unexpected_remote_frame_type"};
    }

    return out;
}

proto::Result<std::vector<uint8_t>> MobileSessionCore::attachPane(
    std::string_view pane_id,
    uint64_t last_seen_seq,
    bool force_formatter,
    uint64_t last_applied_input_seq) {
    auto outer = encryptInnerResult(encodePaneAttachBridge(
        pane_id, last_seen_seq, client_instance_id_, force_formatter, last_applied_input_seq));
    if (!outer) return outer.error();
    if (active_pane_id_ != pane_id) {
        snapshot_assembler_.reset();
        active_pane_id_ = std::string(pane_id);
    }
    last_seen_seq_ = last_seen_seq;
    return outer;
}

proto::Result<std::vector<uint8_t>> MobileSessionCore::sendPaneInput(
    std::string_view pane_id,
    std::span<const uint8_t> data,
    uint64_t *out_input_seq) {
    const uint64_t seq = next_input_seq_;
    auto outer = encryptInnerResult(
        encodePaneInputBridge(pane_id, client_instance_id_, seq, data));
    if (!outer) return outer.error();
    ++next_input_seq_;
    if (out_input_seq) *out_input_seq = seq;
    return outer;
}

proto::Result<std::vector<uint8_t>> MobileSessionCore::acquireLease(
    std::string_view pane_id,
    uint64_t expected_epoch,
    uint16_t cols,
    uint16_t rows,
    bool force) {
    return encryptInnerResult(
        encodeLeaseAcquireBridge(pane_id, expected_epoch, cols, rows, force));
}

proto::Result<std::vector<uint8_t>> MobileSessionCore::releaseLease(
    std::string_view pane_id,
    uint64_t lease_epoch) {
    return encryptInnerResult(encodeLeaseReleaseBridge(pane_id, lease_epoch));
}

proto::Result<std::vector<uint8_t>> MobileSessionCore::managePane(
    proto::PaneManageOp op,
    std::string_view target_pane_id,
    uint16_t cols,
    uint16_t rows,
    bool split_vertical) {
    return encryptInnerResult(
        encodePaneManageBridge(op, target_pane_id, cols, rows, split_vertical));
}

proto::Result<std::vector<uint8_t>> MobileSessionCore::sendPing(uint64_t nonce) {
    return encryptInnerResult(encodePingBridge(nonce));
}

proto::Result<std::vector<uint8_t>> MobileSessionCore::requestOpenFile(
    std::string_view pane_id,
    std::string_view path,
    uint64_t *out_request_id) {
    const uint64_t req_id = next_file_request_id_;
    auto outer = encryptInnerResult(encodeFileOpenRequestBridge(pane_id, path, req_id));
    if (!outer) return outer.error();
    ++next_file_request_id_;
    if (out_request_id) *out_request_id = req_id;
    return outer;
}

proto::Result<void> MobileSessionCore::resizeTerminal(uint16_t cols, uint16_t rows) {
    return terminal_.resize(cols, rows);
}

proto::Result<void> MobileSessionCore::scrollViewportDelta(int32_t delta_lines) {
    return terminal_.scrollViewportDelta(delta_lines);
}

proto::Result<void> MobileSessionCore::scrollToBottom() {
    return terminal_.scrollToBottom();
}

proto::Result<std::vector<uint8_t>> MobileSessionCore::encodePaste(
    std::string_view utf8_text,
    bool allow_unsafe) {
    return terminal_.encodePaste(utf8_text, allow_unsafe);
}

proto::Result<std::vector<uint8_t>> MobileSessionCore::encodeMouseEvent(
    uint8_t action,
    uint8_t button,
    uint16_t col,
    uint16_t row,
    uint16_t mods) {
    return terminal_.encodeMouseEvent(action, button, col, row, mods);
}

proto::Result<std::vector<uint8_t>> MobileSessionCore::packRenderFrame() {
    return terminal_.packRenderFrame();
}

bool MobileSessionCore::hasActiveTransport() const noexcept {
    return noise_ && noise_->hasActiveTransport();
}

} // namespace ghostty_union::mobile_core
