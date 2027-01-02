#include "ghostty_union_proto/WireFrames.h"

#include "ghostty_union_proto/ByteBuffer.h"

namespace ghostty_union::proto {

Result<std::vector<uint8_t>> encodeOuterEnvelope(OuterMessageType type,
                                                 std::span<const uint8_t> body) {
    const size_t max_body = (type == OuterMessageType::NoiseTransport)
        ? (kMaxValidTransportOuterBytes - kOuterHeaderBytes)
        : kMaxHandshakeMessageBytes;
    if (body.size() > max_body) {
        return Result<std::vector<uint8_t>>(ErrorCode::FrameTooLarge,
                                            "outer envelope body exceeds limit");
    }
    std::vector<uint8_t> out;
    out.reserve(kOuterHeaderBytes + body.size());
    out.push_back(static_cast<uint8_t>(type));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

Result<OuterEnvelopeView> parseOuterEnvelope(std::span<const uint8_t> raw) {
    if (raw.empty()) {
        return Result<OuterEnvelopeView>(ErrorCode::MalformedFrame,
                                         "empty outer WS message");
    }
    const uint8_t tag = raw[0];
    if (tag < 0x01 || tag > 0x03) {
        return Result<OuterEnvelopeView>(ErrorCode::UnknownFrameType,
                                         "unknown outer WS tag");
    }
    const auto type = static_cast<OuterMessageType>(tag);
    const auto body = raw.subspan(1);
    if (type == OuterMessageType::NoiseTransport) {
        if (raw.size() > kMaxValidTransportOuterBytes) {
            return Result<OuterEnvelopeView>(ErrorCode::FrameTooLarge,
                                             "transport frame exceeds ceiling");
        }
    } else if (body.size() > kMaxHandshakeMessageBytes) {
        return Result<OuterEnvelopeView>(ErrorCode::FrameTooLarge,
                                         "handshake frame exceeds 65535 B");
    }
    return OuterEnvelopeView{type, body};
}

Result<std::vector<uint8_t>> encodeRawInnerFrame(
    FrameType type,
    std::span<const uint8_t> payload) {
    if (!isKnownFrameType(static_cast<uint8_t>(type))) {
        return Result<std::vector<uint8_t>>(ErrorCode::UnknownFrameType,
                                            "unknown inner frame type");
    }
    if (payload.size() > kMaxInnerPayloadBytes) {
        return Result<std::vector<uint8_t>>(ErrorCode::FrameTooLarge,
                                            "inner payload exceeds 1 MiB");
    }
    ByteWriter w(kInnerHeaderBytes + payload.size());
    w.writeU8(static_cast<uint8_t>(type));
    w.writeU32BE(static_cast<uint32_t>(payload.size()));
    w.writeBytes(payload);
    return w.take();
}

Result<RawInnerFrame> decodeRawInnerFrame(std::span<const uint8_t> raw) {
    if (raw.size() < kInnerHeaderBytes) {
        return Result<RawInnerFrame>(ErrorCode::MalformedFrame,
                                     "truncated inner frame header");
    }
    ByteReader r(raw);
    const uint8_t raw_type = r.readU8().value();
    if (!isKnownFrameType(raw_type)) {
        return Result<RawInnerFrame>(ErrorCode::UnknownFrameType,
                                     "unknown inner frame type");
    }
    const uint32_t len = r.readU32BE().value();
    if (len > kMaxInnerPayloadBytes) {
        return Result<RawInnerFrame>(ErrorCode::FrameTooLarge,
                                     "inner frame length exceeds 1 MiB");
    }
    if (r.remaining() != len) {
        return Result<RawInnerFrame>(ErrorCode::MalformedFrame,
                                     "inner frame length mismatch");
    }
    auto slice = r.readExact(len);
    if (!slice) return slice.error();
    return RawInnerFrame{
        static_cast<FrameType>(raw_type),
        std::vector<uint8_t>(slice.value().begin(), slice.value().end()),
    };
}

Result<std::vector<uint8_t>> encodeFrame(const FrameVariant &frame) {
    ByteWriter w;
    FrameType type = FrameType::Ping;

    if (const auto *f = std::get_if<WorkspaceStateFrame>(&frame)) {
        type = FrameType::WorkspaceState;
        if (f->panes.size() > kMaxPaneCount) {
            return Result<std::vector<uint8_t>>(ErrorCode::FrameTooLarge,
                                                "too many panes");
        }
        w.writeU16BE(static_cast<uint16_t>(f->panes.size()));
        for (const auto &p : f->panes) {
            if (auto r = w.writeUuid(p.pane_id); !r) return r.error();
            if (auto r = w.writeString16(p.title, kMaxTitleBytes); !r) return r.error();
            if (auto r = w.writeString16(p.cwd, kMaxPathBytes); !r) return r.error();
            w.writeU16BE(p.cols);
            w.writeU16BE(p.rows);
            w.writeU8(static_cast<uint8_t>(p.prompt_state));
            w.writeU8(static_cast<uint8_t>(p.lease_holder));
            w.writeU64BE(p.lease_epoch);
            w.writeU8(p.alive ? 1 : 0);
            if (auto r = w.writeUtf8String16(p.tab_id, kMaxTabIdBytes); !r) return r.error();
            if (auto r = w.writeUtf8String16(p.tab_title, kMaxTabTitleBytes); !r) {
                return r.error();
            }
            w.writeU32BE(p.tab_index);
            if (auto r = w.writeUtf8String16(p.foreground_process,
                                             kMaxForegroundProcessBytes); !r) {
                return r.error();
            }
        }
    } else if (const auto *f = std::get_if<PaneAttachFrame>(&frame)) {
        type = FrameType::PaneAttach;
        if (auto r = w.writeUuid(f->pane_id); !r) return r.error();
        w.writeU64BE(f->last_seen_seq);
        if (auto r = w.writeString16(f->ghostty_vt_version, kMaxVtVersionBytes); !r) {
            return r.error();
        }
        w.writeU32BE(f->supported_codecs);
        if (auto r = w.writeUuid(f->client_instance_id); !r) return r.error();
        w.writeU8(f->force_formatter ? 1 : 0);
        w.writeU64BE(f->last_applied_input_seq);
    } else if (const auto *f = std::get_if<PaneDeltaFrame>(&frame)) {
        type = FrameType::PaneDelta;
        if (!isSupportedCodec(static_cast<uint8_t>(f->codec))) {
            return Result<std::vector<uint8_t>>(ErrorCode::UnsupportedCodec,
                                                "unsupported delta codec");
        }
        if (auto r = w.writeUuid(f->pane_id); !r) return r.error();
        w.writeU64BE(f->seq);
        w.writeU8(static_cast<uint8_t>(f->codec));
        if (auto r = w.writeBytes32(f->data); !r) return r.error();
    } else if (const auto *f = std::get_if<PaneSnapshotBeginFrame>(&frame)) {
        type = FrameType::PaneSnapshotBegin;
        if (!isSupportedCodec(static_cast<uint8_t>(f->codec))) {
            return Result<std::vector<uint8_t>>(ErrorCode::UnsupportedCodec,
                                                "unsupported snapshot codec");
        }
        if (auto r = w.writeUuid(f->pane_id); !r) return r.error();
        w.writeU64BE(f->snapshot_seq);
        w.writeU8(static_cast<uint8_t>(f->format));
        w.writeU8(static_cast<uint8_t>(f->codec));
        if (auto r = w.writeString16(f->ghostty_vt_version, kMaxVtVersionBytes); !r) {
            return r.error();
        }
    } else if (const auto *f = std::get_if<PaneSnapshotChunkFrame>(&frame)) {
        type = FrameType::PaneSnapshotChunk;
        if (auto r = w.writeUuid(f->pane_id); !r) return r.error();
        w.writeU64BE(f->snapshot_seq);
        w.writeU32BE(f->chunk_index);
        if (auto r = w.writeBytes32(f->data); !r) return r.error();
    } else if (const auto *f = std::get_if<PaneSnapshotEndFrame>(&frame)) {
        type = FrameType::PaneSnapshotEnd;
        if (auto r = w.writeUuid(f->pane_id); !r) return r.error();
        w.writeU64BE(f->snapshot_seq);
        w.writeBytes(f->uncompressed_sha256);
        w.writeU64BE(f->uncompressed_size);
    } else if (const auto *f = std::get_if<PaneInputFrame>(&frame)) {
        type = FrameType::PaneInput;
        if (auto r = w.writeUuid(f->pane_id); !r) return r.error();
        if (auto r = w.writeUuid(f->client_instance_id); !r) return r.error();
        w.writeU64BE(f->client_input_seq);
        if (auto r = w.writeBytes32(f->data); !r) return r.error();
    } else if (const auto *f = std::get_if<InputAckFrame>(&frame)) {
        type = FrameType::InputAck;
        if (auto r = w.writeUuid(f->pane_id); !r) return r.error();
        if (auto r = w.writeUuid(f->client_instance_id); !r) return r.error();
        w.writeU64BE(f->last_applied_input_seq);
    } else if (const auto *f = std::get_if<LeaseAcquireFrame>(&frame)) {
        type = FrameType::LeaseAcquire;
        if (auto r = w.writeUuid(f->pane_id); !r) return r.error();
        w.writeU64BE(f->expected_epoch);
        w.writeU16BE(f->cols);
        w.writeU16BE(f->rows);
        w.writeU8(f->force ? 1 : 0);
    } else if (const auto *f = std::get_if<LeaseStateFrame>(&frame)) {
        type = FrameType::LeaseState;
        if (auto r = w.writeUuid(f->pane_id); !r) return r.error();
        w.writeU64BE(f->lease_epoch);
        w.writeU8(static_cast<uint8_t>(f->holder));
        if (auto r = w.writeString16(f->holder_device_id, kMaxDeviceIdBytes); !r) {
            return r.error();
        }
        w.writeU16BE(f->cols);
        w.writeU16BE(f->rows);
    } else if (const auto *f = std::get_if<LeaseReleaseFrame>(&frame)) {
        type = FrameType::LeaseRelease;
        if (auto r = w.writeUuid(f->pane_id); !r) return r.error();
        w.writeU64BE(f->lease_epoch);
    } else if (const auto *f = std::get_if<PingFrame>(&frame)) {
        type = FrameType::Ping;
        w.writeU64BE(f->nonce);
    } else if (const auto *f = std::get_if<PongFrame>(&frame)) {
        type = FrameType::Pong;
        w.writeU64BE(f->nonce);
    } else if (const auto *f = std::get_if<ErrorFrame>(&frame)) {
        type = FrameType::Error;
        w.writeU16BE(static_cast<uint16_t>(f->code));
        if (auto r = w.writeString16(sanitizeReasonText(f->reason),
                                     kMaxErrorReasonBytes); !r) {
            return r.error();
        }
    } else if (const auto *f = std::get_if<RotatePrepareFrame>(&frame)) {
        type = FrameType::RotatePrepare;
        if (!isLowerHex(f->next_room_id, 32) || !isLowerHex(f->next_room_token, 64)) {
            return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                                "invalid rotate room hex");
        }
        w.writeU64BE(f->next_epoch);
        if (auto r = w.writeString16(f->next_room_id); !r) return r.error();
        if (auto r = w.writeString16(f->next_room_token); !r) return r.error();
    } else if (const auto *f = std::get_if<PaneManageFrame>(&frame)) {
        type = FrameType::PaneManage;
        const uint8_t op_u8 = static_cast<uint8_t>(f->op);
        if (op_u8 > static_cast<uint8_t>(PaneManageOp::CloseExitedPane)) {
            return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                                "invalid pane manage op");
        }
        if (f->op == PaneManageOp::CreateTab) {
            if (!f->target_pane_id.empty()) {
                return Result<std::vector<uint8_t>>(
                    ErrorCode::InvalidArgument, "CreateTab target_pane_id must be empty");
            }
        } else if (!isCanonicalUuid(f->target_pane_id)) {
            return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                                "invalid canonical target_pane_id UUID");
        }
        w.writeU8(op_u8);
        if (auto r = w.writeString16(f->target_pane_id, kUuidCanonicalLength); !r) {
            return r.error();
        }
        w.writeU16BE(f->cols);
        w.writeU16BE(f->rows);
        w.writeU8(f->split_vertical ? 1 : 0);
    } else if (const auto *f = std::get_if<PaneNotificationFrame>(&frame)) {
        type = FrameType::PaneNotification;
        const uint8_t kind_u8 = static_cast<uint8_t>(f->kind);
        if (kind_u8 > static_cast<uint8_t>(PaneNotificationKind::TerminalNotification)) {
            return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                                "invalid pane notification kind");
        }
        if (auto r = w.writeUuid(f->pane_id); !r) return r.error();
        w.writeU8(kind_u8);
        w.writeU8(f->has_exit_code ? 1 : 0);
        w.writeU32BE(static_cast<uint32_t>(f->exit_code));
        if (hasAsciiControlChar(f->title) || hasAsciiControlChar(f->body)) {
            return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                                "pane notification text contains control chars");
        }
        if (auto r = w.writeUtf8String16(f->title, kMaxNotificationTitleBytes); !r) {
            return r.error();
        }
        if (auto r = w.writeUtf8String16(f->body, kMaxNotificationBodyBytes); !r) {
            return r.error();
        }
        w.writeU64BE(f->event_id);
    } else if (const auto *f = std::get_if<FileOpenRequestFrame>(&frame)) {
        type = FrameType::FileOpenRequest;
        if (!f->pane_id.empty() && !isCanonicalUuid(f->pane_id)) {
            return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                                "invalid file request pane_id UUID");
        }
        if (f->path.empty() || hasAsciiControlChar(f->path)) {
            return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                                "invalid file request path");
        }
        if (auto r = w.writeString16(f->pane_id, kUuidCanonicalLength); !r) return r.error();
        if (auto r = w.writeUtf8String16(f->path, kMaxPathBytes); !r) return r.error();
        w.writeU64BE(f->request_id);
    } else if (const auto *f = std::get_if<FileOfferFrame>(&frame)) {
        type = FrameType::FileOffer;
        if (auto r = w.writeUuid(f->transfer_id); !r) return r.error();
        w.writeU64BE(f->request_id);
        if (!isSafeRemoteFilename(f->filename)) {
            return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                                "unsafe remote filename");
        }
        if (auto r = w.writeUtf8String16(f->filename, kMaxRemoteFileNameBytes); !r) {
            return r.error();
        }
        if (f->mime_type.empty() || f->mime_type.size() > kMaxRemoteFileMimeBytes) {
            return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                                "invalid remote mime_type length");
        }
        for (const unsigned char c : f->mime_type) {
            if (c <= 0x20u || c >= 0x7Fu) {
                return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                                    "invalid char in remote mime_type");
            }
        }
        if (auto r = w.writeString16(f->mime_type, kMaxRemoteFileMimeBytes); !r) {
            return r.error();
        }
        if (f->uncompressed_size > kMaxRemoteFileBytes) {
            return Result<std::vector<uint8_t>>(ErrorCode::FrameTooLarge,
                                                "remote file exceeds 16 MiB cap");
        }
        if (!isSupportedCodec(static_cast<uint8_t>(f->codec))) {
            return Result<std::vector<uint8_t>>(ErrorCode::UnsupportedCodec,
                                                "unsupported remote file codec");
        }
        w.writeU64BE(f->uncompressed_size);
        w.writeU8(static_cast<uint8_t>(f->codec));
        w.writeBytes(f->uncompressed_sha256);
    } else if (const auto *f = std::get_if<FileChunkFrame>(&frame)) {
        type = FrameType::FileChunk;
        if (auto r = w.writeUuid(f->transfer_id); !r) return r.error();
        if (f->data.size() > kMaxRemoteFileChunkBytes) {
            return Result<std::vector<uint8_t>>(ErrorCode::FrameTooLarge,
                                                "remote file chunk exceeds cap");
        }
        w.writeU32BE(f->chunk_index);
        w.writeU8(f->is_last ? 1 : 0);
        if (auto r = w.writeBytes32(f->data); !r) return r.error();
    } else if (const auto *f = std::get_if<FileAckFrame>(&frame)) {
        type = FrameType::FileAck;
        if (auto r = w.writeUuid(f->transfer_id); !r) return r.error();
        const uint8_t status_u8 = static_cast<uint8_t>(f->status);
        if (status_u8 > static_cast<uint8_t>(FileAckStatus::Rejected)) {
            return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                                "invalid file ack status");
        }
        if (hasAsciiControlChar(f->reason)) {
            return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                                "file ack reason contains control chars");
        }
        w.writeU8(status_u8);
        w.writeU32BE(f->next_chunk_index);
        if (auto r = w.writeUtf8String16(f->reason, kMaxRemoteFileReasonBytes); !r) {
            return r.error();
        }
    } else {
        auto local = encodeLocalPayload(frame, type);
        if (!local) return local.error();
        return encodeRawInnerFrame(type, local.value());
    }

    return encodeRawInnerFrame(type, w.data());
}

} // namespace ghostty_union::proto
