#include "ghostty_union_proto/SnapshotCodec.h"

#include <ghostty/vt.h>

namespace ghostty_union::proto {

namespace {

struct DecoderGuard {
    GhosttySnapshotDecoder handle{nullptr};
    ~DecoderGuard() {
        if (handle != nullptr) {
            ghostty_snapshot_decoder_free(handle);
        }
    }
};

struct FormatterGuard {
    GhosttyFormatter handle{nullptr};
    ~FormatterGuard() {
        if (handle != nullptr) {
            ghostty_formatter_free(handle);
        }
    }
};

} // namespace

TerminalHandle::TerminalHandle(TerminalHandle &&other) noexcept
    : handle_(other.handle_) {
    other.handle_ = nullptr;
}

TerminalHandle &TerminalHandle::operator=(TerminalHandle &&other) noexcept {
    if (this != &other) {
        reset(other.release());
    }
    return *this;
}

TerminalHandle::~TerminalHandle() { reset(nullptr); }

GhosttyTerminal TerminalHandle::release() noexcept {
    GhosttyTerminal out = handle_;
    handle_ = nullptr;
    return out;
}

void TerminalHandle::reset(GhosttyTerminal next) noexcept {
    if (handle_ != nullptr) {
        ghostty_terminal_free(handle_);
    }
    handle_ = next;
}

Result<void> configureTerminalForSnapshots(GhosttyTerminal terminal,
                                           size_t max_continuation_bytes) {
    if (terminal == nullptr) {
        return Result<void>(ErrorCode::InvalidArgument, "null GhosttyTerminal");
    }
    const size_t limit = max_continuation_bytes;
    const GhosttyResult rc = ghostty_terminal_set(
        terminal, GHOSTTY_TERMINAL_OPT_CONTINUATION_MAX_BYTES, &limit);
    if (rc != GHOSTTY_SUCCESS) {
        return Result<void>(ErrorCode::InternalError,
                            "failed to configure CONTINUATION_MAX_BYTES");
    }
    return {};
}

Result<TerminalHandle> createSnapshotReadyTerminal(
    uint16_t cols,
    uint16_t rows,
    size_t max_continuation_bytes) {
    if (cols == 0 || rows == 0) {
        return Result<TerminalHandle>(ErrorCode::InvalidArgument,
                                      "terminal dimensions must be non-zero");
    }
    GhosttyTerminal raw = nullptr;
    if (ghostty_terminal_new(nullptr, &raw, cols, rows) != GHOSTTY_SUCCESS ||
        raw == nullptr) {
        return Result<TerminalHandle>(ErrorCode::InternalError,
                                      "ghostty_terminal_new failed");
    }
    TerminalHandle handle(raw);
    if (auto cfg = configureTerminalForSnapshots(handle.get(),
                                                 max_continuation_bytes);
        !cfg) {
        return cfg.error();
    }
    return handle;
}

Result<std::vector<uint8_t>> encodeTerminalSnapshot(GhosttyTerminal terminal) {
    if (terminal == nullptr) {
        return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                            "null GhosttyTerminal");
    }
    uint8_t *buf = nullptr;
    size_t len = 0;
    const GhosttyResult rc =
        ghostty_snapshot_encode_alloc(terminal, nullptr, &buf, &len);
    if (rc != GHOSTTY_SUCCESS) {
        if (buf != nullptr) ghostty_free(nullptr, buf, len);
        return Result<std::vector<uint8_t>>(ErrorCode::InternalError,
                                            "ghostty_snapshot_encode_alloc failed");
    }
    std::vector<uint8_t> out;
    if (buf != nullptr && len > 0) {
        out.assign(buf, buf + len);
    }
    ghostty_free(nullptr, buf, len);
    return out;
}

Result<std::vector<uint8_t>> encodeTerminalFormatterVt(GhosttyTerminal terminal) {
    if (terminal == nullptr) {
        return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                            "null GhosttyTerminal");
    }
    FormatterGuard fg;
    if (ghostty_formatter_terminal_new(nullptr, &fg.handle, terminal) !=
            GHOSTTY_SUCCESS ||
        fg.handle == nullptr) {
        return Result<std::vector<uint8_t>>(ErrorCode::InternalError,
                                            "ghostty_formatter_terminal_new failed");
    }

    const GhosttyFormatterFormat emit = GHOSTTY_FORMATTER_FORMAT_VT;
    const GhosttyFormatterExtras extras = GHOSTTY_FORMATTER_EXTRAS_ALL;
    const bool trim = false;
    if (ghostty_formatter_set(fg.handle, GHOSTTY_FORMATTER_OPT_EMIT, &emit) !=
            GHOSTTY_SUCCESS ||
        ghostty_formatter_set(fg.handle, GHOSTTY_FORMATTER_OPT_EXTRAS, &extras) !=
            GHOSTTY_SUCCESS ||
        ghostty_formatter_set(fg.handle, GHOSTTY_FORMATTER_OPT_TRIM, &trim) !=
            GHOSTTY_SUCCESS) {
        return Result<std::vector<uint8_t>>(ErrorCode::InternalError,
                                            "ghostty_formatter_set failed");
    }

    uint8_t *buf = nullptr;
    size_t len = 0;
    const GhosttyResult rc =
        ghostty_formatter_format_alloc(fg.handle, nullptr, &buf, &len);
    if (rc != GHOSTTY_SUCCESS) {
        if (buf != nullptr) ghostty_free(nullptr, buf, len);
        return Result<std::vector<uint8_t>>(ErrorCode::InternalError,
                                            "ghostty_formatter_format_alloc failed");
    }
    std::vector<uint8_t> out;
    if (buf != nullptr && len > 0) {
        out.assign(buf, buf + len);
    }
    ghostty_free(nullptr, buf, len);
    return out;
}

Result<SnapshotDecodeResult> decodeTerminalSnapshot(
    std::span<const uint8_t> snapshot_bytes,
    const SnapshotDecodeOptions &options) {
    if (snapshot_bytes.empty()) {
        return Result<SnapshotDecodeResult>(ErrorCode::SnapshotDecodeFailed,
                                            "empty snapshot buffer");
    }

    DecoderGuard dg;
    if (ghostty_snapshot_decoder_new_buf(nullptr, &dg.handle,
                                         snapshot_bytes.data(),
                                         snapshot_bytes.size()) != GHOSTTY_SUCCESS ||
        dg.handle == nullptr) {
        return Result<SnapshotDecodeResult>(ErrorCode::SnapshotDecodeFailed,
                                            "snapshot decoder init failed");
    }

    const size_t max_cont = options.max_continuation_bytes;
    const bool compress = options.compress_history;
    const bool retain = options.retain_continuation;
    if (ghostty_snapshot_decoder_set(
            dg.handle, GHOSTTY_SNAPSHOT_DECODER_OPT_MAX_CONTINUATION_BYTES,
            &max_cont) != GHOSTTY_SUCCESS ||
        ghostty_snapshot_decoder_set(
            dg.handle, GHOSTTY_SNAPSHOT_DECODER_OPT_COMPRESS_HISTORY,
            &compress) != GHOSTTY_SUCCESS ||
        ghostty_snapshot_decoder_set(
            dg.handle, GHOSTTY_SNAPSHOT_DECODER_OPT_RETAIN_CONTINUATION,
            &retain) != GHOSTTY_SUCCESS) {
        return Result<SnapshotDecodeResult>(ErrorCode::SnapshotDecodeFailed,
                                            "snapshot decoder option setup failed");
    }
    if (options.kitty_image_storage_limit.has_value()) {
        const uint64_t kitty_limit = *options.kitty_image_storage_limit;
        if (ghostty_snapshot_decoder_set(
                dg.handle, GHOSTTY_SNAPSHOT_DECODER_OPT_KITTY_IMAGE_STORAGE_LIMIT,
                &kitty_limit) != GHOSTTY_SUCCESS) {
            return Result<SnapshotDecodeResult>(
                ErrorCode::SnapshotDecodeFailed,
                "snapshot Kitty storage limit option failed");
        }
    }

    GhosttyTerminal raw_term = nullptr;
    if (ghostty_snapshot_decoder_ready(dg.handle, &raw_term) != GHOSTTY_SUCCESS ||
        raw_term == nullptr) {
        return Result<SnapshotDecodeResult>(ErrorCode::SnapshotDecodeFailed,
                                            "snapshot decoder ready() failed");
    }

    SnapshotDecodeResult res;
    res.terminal.reset(raw_term);

    GhosttyResult step_rc = GHOSTTY_SUCCESS;
    while ((step_rc = ghostty_snapshot_decoder_next(dg.handle)) == GHOSTTY_SUCCESS) {
        GhosttySnapshotDecoderProgressKind kind =
            GHOSTTY_SNAPSHOT_DECODER_PROGRESS_KIND_PAGE;
        if (ghostty_snapshot_decoder_get(
                dg.handle, GHOSTTY_SNAPSHOT_DECODER_DATA_PROGRESS_KIND, &kind) ==
            GHOSTTY_SUCCESS) {
            if (kind == GHOSTTY_SNAPSHOT_DECODER_PROGRESS_KIND_PAGE) {
                ++res.history_pages_decoded;
            } else {
                ++res.image_records_decoded;
            }
        }
    }
    if (step_rc != GHOSTTY_NO_VALUE) {
        return Result<SnapshotDecodeResult>(ErrorCode::SnapshotDecodeFailed,
                                            "snapshot decoder next() failed");
    }

    size_t consumed = 0;
    if (ghostty_snapshot_decoder_get(
            dg.handle, GHOSTTY_SNAPSHOT_DECODER_DATA_SOURCE_OFFSET, &consumed) !=
            GHOSTTY_SUCCESS ||
        consumed != snapshot_bytes.size()) {
        return Result<SnapshotDecodeResult>(
            ErrorCode::SnapshotDecodeFailed,
            "snapshot contains unconsumed trailing bytes");
    }
    res.bytes_consumed = consumed;
    return res;
}

ResyncPath selectResyncPath(const SeqRingBuffer &ring,
                            uint64_t last_seen_seq,
                            std::string_view peer_vt_version,
                            bool force_formatter,
                            ProtocolEventCallback event_cb) {
    ResyncPath chosen = ResyncPath::FormatterFallback;
    if (ring.canReplayFrom(last_seen_seq)) {
        chosen = ResyncPath::DeltaReplay;
    } else if (!force_formatter && peer_vt_version == GHOSTTY_VT_VERSION) {
        chosen = ResyncPath::SnapshotBinary;
    } else {
        chosen = ResyncPath::FormatterFallback;
    }
    if (event_cb) {
        event_cb(ProtocolEvent{EventCategory::ResyncPathSelected,
                               "handoff.resync.path",
                               std::string(resyncPathName(chosen))});
    }
    return chosen;
}

Result<EncodedResyncPayload> encodeResyncPayload(
    GhosttyTerminal terminal,
    std::string_view peer_vt_version,
    bool force_formatter) {
    if (!force_formatter && peer_vt_version == GHOSTTY_VT_VERSION) {
        auto snap = encodeTerminalSnapshot(terminal);
        if (snap.ok()) {
            return EncodedResyncPayload{SnapshotFormat::GhosttySnapshot,
                                        std::move(snap.value())};
        }
    }
    auto vt = encodeTerminalFormatterVt(terminal);
    if (!vt) return vt.error();
    return EncodedResyncPayload{SnapshotFormat::FormatterVt,
                                std::move(vt.value())};
}

} // namespace ghostty_union::proto
