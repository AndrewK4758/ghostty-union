#include "ghostty_union_proto/WireFrames.h"

#include <cstring>

#include "ghostty_union_proto/ByteBuffer.h"

namespace ghostty_union::proto {

namespace {

Result<PromptState> parsePromptState(uint8_t raw) {
    if (raw > static_cast<uint8_t>(PromptState::WaitingForInput)) {
        return Result<PromptState>(ErrorCode::MalformedFrame,
                                   "invalid prompt_state");
    }
    return static_cast<PromptState>(raw);
}

Result<LeaseHolder> parseLeaseHolder(uint8_t raw) {
    if (raw > static_cast<uint8_t>(LeaseHolder::Mobile)) {
        return Result<LeaseHolder>(ErrorCode::MalformedFrame,
                                   "invalid lease_holder");
    }
    return static_cast<LeaseHolder>(raw);
}

Result<CompressionCodec> parseCodec(uint8_t raw) {
    if (!isSupportedCodec(raw)) {
        return Result<CompressionCodec>(ErrorCode::UnsupportedCodec,
                                        "unsupported compression codec");
    }
    return static_cast<CompressionCodec>(raw);
}

Result<SnapshotFormat> parseSnapshotFormat(uint8_t raw) {
    if (raw > static_cast<uint8_t>(SnapshotFormat::FormatterVt)) {
        return Result<SnapshotFormat>(ErrorCode::MalformedFrame,
                                      "invalid snapshot format");
    }
    return static_cast<SnapshotFormat>(raw);
}

} // namespace

Result<FrameVariant> decodeFrame(std::span<const uint8_t> raw) {
    auto inner = decodeRawInnerFrame(raw);
    if (!inner) return inner.error();

    const FrameType type = inner.value().type;
    if (static_cast<uint8_t>(type) >= 0x80) {
        return decodeLocalPayload(type, inner.value().payload);
    }

    ByteReader r(inner.value().payload);
    switch (type) {
        case FrameType::WorkspaceState: {
            auto count = r.readU16BE();
            if (!count) return count.error();
            if (count.value() > kMaxPaneCount) {
                return Result<FrameVariant>(ErrorCode::FrameTooLarge, "too many panes");
            }
            WorkspaceStateFrame f;
            f.panes.reserve(count.value());
            for (uint16_t i = 0; i < count.value(); ++i) {
                PaneSummary p;
                auto id = r.readUuid(); if (!id) return id.error();
                auto title = r.readString16(kMaxTitleBytes); if (!title) return title.error();
                auto cwd = r.readString16(kMaxPathBytes); if (!cwd) return cwd.error();
                auto cols = r.readU16BE(); if (!cols) return cols.error();
                auto rows = r.readU16BE(); if (!rows) return rows.error();
                auto ps_u8 = r.readU8(); if (!ps_u8) return ps_u8.error();
                auto ps = parsePromptState(ps_u8.value()); if (!ps) return ps.error();
                auto lh_u8 = r.readU8(); if (!lh_u8) return lh_u8.error();
                auto lh = parseLeaseHolder(lh_u8.value()); if (!lh) return lh.error();
                auto ep = r.readU64BE(); if (!ep) return ep.error();
                auto alive = r.readBoolByte(); if (!alive) return alive.error();
                auto tab_id = r.readUtf8String16(kMaxTabIdBytes); if (!tab_id) return tab_id.error();
                auto tab_title = r.readUtf8String16(kMaxTabTitleBytes);
                if (!tab_title) return tab_title.error();
                auto tab_index = r.readU32BE(); if (!tab_index) return tab_index.error();
                auto fg_proc = r.readUtf8String16(kMaxForegroundProcessBytes);
                if (!fg_proc) return fg_proc.error();
                p.pane_id = std::move(id.value());
                p.title = std::move(title.value());
                p.cwd = std::move(cwd.value());
                p.cols = cols.value();
                p.rows = rows.value();
                p.prompt_state = ps.value();
                p.lease_holder = lh.value();
                p.lease_epoch = ep.value();
                p.alive = alive.value();
                p.tab_id = std::move(tab_id.value());
                p.tab_title = std::move(tab_title.value());
                p.tab_index = tab_index.value();
                p.foreground_process = std::move(fg_proc.value());
                f.panes.push_back(std::move(p));
            }
            if (auto eof = r.expectEof(); !eof) return eof.error();
            return FrameVariant{std::move(f)};
        }
        case FrameType::PaneAttach: {
            PaneAttachFrame f;
            auto id = r.readUuid(); if (!id) return id.error();
            auto seq = r.readU64BE(); if (!seq) return seq.error();
            auto ver = r.readString16(kMaxVtVersionBytes); if (!ver) return ver.error();
            auto codecs = r.readU32BE(); if (!codecs) return codecs.error();
            auto inst = r.readUuid(); if (!inst) return inst.error();
            auto ff = r.readBoolByte(); if (!ff) return ff.error();
            auto last_in = r.readU64BE(); if (!last_in) return last_in.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            f.pane_id = std::move(id.value());
            f.last_seen_seq = seq.value();
            f.ghostty_vt_version = std::move(ver.value());
            f.supported_codecs = codecs.value();
            f.client_instance_id = std::move(inst.value());
            f.force_formatter = ff.value();
            f.last_applied_input_seq = last_in.value();
            return FrameVariant{std::move(f)};
        }
        case FrameType::PaneDelta: {
            PaneDeltaFrame f;
            auto id = r.readUuid(); if (!id) return id.error();
            auto seq = r.readU64BE(); if (!seq) return seq.error();
            auto c_u8 = r.readU8(); if (!c_u8) return c_u8.error();
            auto codec = parseCodec(c_u8.value()); if (!codec) return codec.error();
            auto data = r.readBytes32(); if (!data) return data.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            f.pane_id = std::move(id.value());
            f.seq = seq.value();
            f.codec = codec.value();
            f.data = std::move(data.value());
            return FrameVariant{std::move(f)};
        }
        case FrameType::PaneSnapshotBegin: {
            PaneSnapshotBeginFrame f;
            auto id = r.readUuid(); if (!id) return id.error();
            auto seq = r.readU64BE(); if (!seq) return seq.error();
            auto fmt_u8 = r.readU8(); if (!fmt_u8) return fmt_u8.error();
            auto fmt = parseSnapshotFormat(fmt_u8.value()); if (!fmt) return fmt.error();
            auto c_u8 = r.readU8(); if (!c_u8) return c_u8.error();
            auto codec = parseCodec(c_u8.value()); if (!codec) return codec.error();
            auto ver = r.readString16(kMaxVtVersionBytes); if (!ver) return ver.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            f.pane_id = std::move(id.value());
            f.snapshot_seq = seq.value();
            f.format = fmt.value();
            f.codec = codec.value();
            f.ghostty_vt_version = std::move(ver.value());
            return FrameVariant{std::move(f)};
        }
        case FrameType::PaneSnapshotChunk: {
            PaneSnapshotChunkFrame f;
            auto id = r.readUuid(); if (!id) return id.error();
            auto seq = r.readU64BE(); if (!seq) return seq.error();
            auto idx = r.readU32BE(); if (!idx) return idx.error();
            auto data = r.readBytes32(); if (!data) return data.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            f.pane_id = std::move(id.value());
            f.snapshot_seq = seq.value();
            f.chunk_index = idx.value();
            f.data = std::move(data.value());
            return FrameVariant{std::move(f)};
        }
        case FrameType::PaneSnapshotEnd: {
            PaneSnapshotEndFrame f;
            auto id = r.readUuid(); if (!id) return id.error();
            auto seq = r.readU64BE(); if (!seq) return seq.error();
            auto sha = r.readExact(kSha256Bytes); if (!sha) return sha.error();
            auto sz = r.readU64BE(); if (!sz) return sz.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            f.pane_id = std::move(id.value());
            f.snapshot_seq = seq.value();
            std::memcpy(f.uncompressed_sha256.data(), sha.value().data(), kSha256Bytes);
            f.uncompressed_size = sz.value();
            return FrameVariant{std::move(f)};
        }
        case FrameType::PaneInput: {
            PaneInputFrame f;
            auto id = r.readUuid(); if (!id) return id.error();
            auto inst = r.readUuid(); if (!inst) return inst.error();
            auto seq = r.readU64BE(); if (!seq) return seq.error();
            auto data = r.readBytes32(); if (!data) return data.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            f.pane_id = std::move(id.value());
            f.client_instance_id = std::move(inst.value());
            f.client_input_seq = seq.value();
            f.data = std::move(data.value());
            return FrameVariant{std::move(f)};
        }
        case FrameType::InputAck: {
            InputAckFrame f;
            auto id = r.readUuid(); if (!id) return id.error();
            auto inst = r.readUuid(); if (!inst) return inst.error();
            auto seq = r.readU64BE(); if (!seq) return seq.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            f.pane_id = std::move(id.value());
            f.client_instance_id = std::move(inst.value());
            f.last_applied_input_seq = seq.value();
            return FrameVariant{std::move(f)};
        }
        case FrameType::LeaseAcquire: {
            LeaseAcquireFrame f;
            auto id = r.readUuid(); if (!id) return id.error();
            auto ep = r.readU64BE(); if (!ep) return ep.error();
            auto cols = r.readU16BE(); if (!cols) return cols.error();
            auto rows = r.readU16BE(); if (!rows) return rows.error();
            auto force = r.readBoolByte(); if (!force) return force.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            f.pane_id = std::move(id.value());
            f.expected_epoch = ep.value();
            f.cols = cols.value();
            f.rows = rows.value();
            f.force = force.value();
            return FrameVariant{std::move(f)};
        }
        case FrameType::LeaseState: {
            LeaseStateFrame f;
            auto id = r.readUuid(); if (!id) return id.error();
            auto ep = r.readU64BE(); if (!ep) return ep.error();
            auto lh_u8 = r.readU8(); if (!lh_u8) return lh_u8.error();
            auto lh = parseLeaseHolder(lh_u8.value()); if (!lh) return lh.error();
            auto dev = r.readString16(kMaxDeviceIdBytes); if (!dev) return dev.error();
            auto cols = r.readU16BE(); if (!cols) return cols.error();
            auto rows = r.readU16BE(); if (!rows) return rows.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            f.pane_id = std::move(id.value());
            f.lease_epoch = ep.value();
            f.holder = lh.value();
            f.holder_device_id = std::move(dev.value());
            f.cols = cols.value();
            f.rows = rows.value();
            return FrameVariant{std::move(f)};
        }
        case FrameType::LeaseRelease: {
            LeaseReleaseFrame f;
            auto id = r.readUuid(); if (!id) return id.error();
            auto ep = r.readU64BE(); if (!ep) return ep.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            f.pane_id = std::move(id.value());
            f.lease_epoch = ep.value();
            return FrameVariant{std::move(f)};
        }
        case FrameType::Ping: {
            auto n = r.readU64BE(); if (!n) return n.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            return FrameVariant{PingFrame{n.value()}};
        }
        case FrameType::Pong: {
            auto n = r.readU64BE(); if (!n) return n.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            return FrameVariant{PongFrame{n.value()}};
        }
        case FrameType::Error: {
            auto code = r.readU16BE(); if (!code) return code.error();
            auto reason = r.readString16(kMaxErrorReasonBytes);
            if (!reason) return reason.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            if (!isValidUtf8(reason.value())) {
                return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                            "error reason is not valid UTF-8");
            }
            return FrameVariant{ErrorFrame{
                static_cast<ErrorCode>(code.value()),
                sanitizeReasonText(reason.value()),
            }};
        }
        case FrameType::RotatePrepare: {
            auto ep = r.readU64BE(); if (!ep) return ep.error();
            auto rid = r.readString16(32); if (!rid) return rid.error();
            auto rtok = r.readString16(64); if (!rtok) return rtok.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            if (!isLowerHex(rid.value(), 32) || !isLowerHex(rtok.value(), 64)) {
                return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                            "invalid rotate room hex");
            }
            return FrameVariant{RotatePrepareFrame{
                ep.value(), std::move(rid.value()), std::move(rtok.value()),
            }};
        }
        case FrameType::PaneManage: {
            auto op_u8 = r.readU8(); if (!op_u8) return op_u8.error();
            if (op_u8.value() > static_cast<uint8_t>(PaneManageOp::CloseExitedPane)) {
                return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                            "invalid pane manage op");
            }
            const auto op = static_cast<PaneManageOp>(op_u8.value());
            auto target = r.readString16(kUuidCanonicalLength);
            if (!target) return target.error();
            if (op == PaneManageOp::CreateTab) {
                if (!target.value().empty()) {
                    return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                                "CreateTab target_pane_id must be empty");
                }
            } else if (!isCanonicalUuid(target.value())) {
                return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                            "invalid canonical target_pane_id UUID");
            }
            auto cols = r.readU16BE(); if (!cols) return cols.error();
            auto rows = r.readU16BE(); if (!rows) return rows.error();
            auto split_v = r.readBoolByte(); if (!split_v) return split_v.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            return FrameVariant{PaneManageFrame{
                op, std::move(target.value()), cols.value(), rows.value(), split_v.value(),
            }};
        }
        case FrameType::PaneNotification: {
            auto pane_id = r.readUuid(); if (!pane_id) return pane_id.error();
            auto kind_u8 = r.readU8(); if (!kind_u8) return kind_u8.error();
            if (kind_u8.value() >
                static_cast<uint8_t>(PaneNotificationKind::TerminalNotification)) {
                return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                            "invalid pane notification kind");
            }
            auto has_exit = r.readBoolByte(); if (!has_exit) return has_exit.error();
            auto exit_u32 = r.readU32BE(); if (!exit_u32) return exit_u32.error();
            auto title = r.readString16(kMaxNotificationTitleBytes);
            if (!title) return title.error();
            auto body = r.readString16(kMaxNotificationBodyBytes);
            if (!body) return body.error();
            auto event_id = r.readU64BE(); if (!event_id) return event_id.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            if (!isValidUtf8(title.value()) || hasAsciiControlChar(title.value()) ||
                !isValidUtf8(body.value()) || hasAsciiControlChar(body.value())) {
                return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                            "invalid pane notification text");
            }
            return FrameVariant{PaneNotificationFrame{
                std::move(pane_id.value()),
                static_cast<PaneNotificationKind>(kind_u8.value()),
                has_exit.value(),
                static_cast<int32_t>(exit_u32.value()),
                std::move(title.value()),
                std::move(body.value()),
                event_id.value(),
            }};
        }
        case FrameType::FileOpenRequest: {
            auto pane_id = r.readString16(kUuidCanonicalLength); if (!pane_id) return pane_id.error();
            if (!pane_id.value().empty() && !isCanonicalUuid(pane_id.value())) {
                return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                            "invalid file request pane_id UUID");
            }
            auto path = r.readUtf8String16(kMaxPathBytes); if (!path) return path.error();
            if (path.value().empty() || hasAsciiControlChar(path.value())) {
                return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                            "invalid file request path");
            }
            auto req_id = r.readU64BE(); if (!req_id) return req_id.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            return FrameVariant{FileOpenRequestFrame{
                std::move(pane_id.value()),
                std::move(path.value()),
                req_id.value(),
            }};
        }
        case FrameType::FileOffer: {
            auto transfer_id = r.readUuid(); if (!transfer_id) return transfer_id.error();
            auto req_id = r.readU64BE(); if (!req_id) return req_id.error();
            auto filename = r.readUtf8String16(kMaxRemoteFileNameBytes);
            if (!filename) return filename.error();
            if (!isSafeRemoteFilename(filename.value())) {
                return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                            "unsafe remote filename");
            }
            auto mime = r.readString16(kMaxRemoteFileMimeBytes); if (!mime) return mime.error();
            if (mime.value().empty()) {
                return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                            "empty remote mime_type");
            }
            for (const unsigned char c : mime.value()) {
                if (c <= 0x20u || c >= 0x7Fu) {
                    return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                                "invalid char in remote mime_type");
                }
            }
            auto size = r.readU64BE(); if (!size) return size.error();
            if (size.value() > kMaxRemoteFileBytes) {
                return Result<FrameVariant>(ErrorCode::FrameTooLarge,
                                            "remote file exceeds 16 MiB cap");
            }
            auto c_u8 = r.readU8(); if (!c_u8) return c_u8.error();
            auto codec = parseCodec(c_u8.value()); if (!codec) return codec.error();
            auto sha = r.readExact(kSha256Bytes); if (!sha) return sha.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            FileOfferFrame f;
            f.transfer_id = std::move(transfer_id.value());
            f.request_id = req_id.value();
            f.filename = std::move(filename.value());
            f.mime_type = std::move(mime.value());
            f.uncompressed_size = size.value();
            f.codec = codec.value();
            std::memcpy(f.uncompressed_sha256.data(), sha.value().data(), kSha256Bytes);
            return FrameVariant{std::move(f)};
        }
        case FrameType::FileChunk: {
            auto transfer_id = r.readUuid(); if (!transfer_id) return transfer_id.error();
            auto idx = r.readU32BE(); if (!idx) return idx.error();
            auto is_last = r.readBoolByte(); if (!is_last) return is_last.error();
            auto data = r.readBytes32(); if (!data) return data.error();
            if (data.value().size() > kMaxRemoteFileChunkBytes) {
                return Result<FrameVariant>(ErrorCode::FrameTooLarge,
                                            "remote file chunk exceeds cap");
            }
            if (auto eof = r.expectEof(); !eof) return eof.error();
            return FrameVariant{FileChunkFrame{
                std::move(transfer_id.value()),
                idx.value(),
                is_last.value(),
                std::move(data.value()),
            }};
        }
        case FrameType::FileAck: {
            auto transfer_id = r.readUuid(); if (!transfer_id) return transfer_id.error();
            auto status_u8 = r.readU8(); if (!status_u8) return status_u8.error();
            if (status_u8.value() > static_cast<uint8_t>(FileAckStatus::Rejected)) {
                return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                            "invalid file ack status");
            }
            auto next_idx = r.readU32BE(); if (!next_idx) return next_idx.error();
            auto reason = r.readUtf8String16(kMaxRemoteFileReasonBytes);
            if (!reason) return reason.error();
            if (hasAsciiControlChar(reason.value())) {
                return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                            "file ack reason contains control chars");
            }
            if (auto eof = r.expectEof(); !eof) return eof.error();
            return FrameVariant{FileAckFrame{
                std::move(transfer_id.value()),
                static_cast<FileAckStatus>(status_u8.value()),
                next_idx.value(),
                std::move(reason.value()),
            }};
        }
        default:
            return Result<FrameVariant>(ErrorCode::UnknownFrameType,
                                        "unknown inner frame type");
    }
}

} // namespace ghostty_union::proto
