#include "ghostty_union_mobile_core/TerminalBridge.h"

#include "ghostty_union_proto/Constants.h"

namespace ghostty_union::mobile_core {

namespace {

struct WritePtyAllowGuard {
    bool &flag;
    explicit WritePtyAllowGuard(bool &f) noexcept : flag(f) { flag = true; }
    ~WritePtyAllowGuard() { flag = false; }
};

struct PasteReaderCtx {
    std::string_view text;
};

bool pasteMimeReader(void *userdata, GhosttyString, GhosttyWriter writer) {
    const auto *ctx = static_cast<const PasteReaderCtx *>(userdata);
    if (!ctx) return false;
    if (ctx->text.empty()) return true;
    return writer.write(writer.userdata,
                        reinterpret_cast<const uint8_t *>(ctx->text.data()),
                        ctx->text.size());
}

} // namespace

TerminalBridge::TerminalBridge() = default;

TerminalBridge::~TerminalBridge() {
    if (mouse_event_) ghostty_mouse_event_free(mouse_event_);
    if (mouse_encoder_) ghostty_mouse_encoder_free(mouse_encoder_);
    if (cells_iter_) ghostty_render_state_row_cells_free(cells_iter_);
    if (row_iter_) ghostty_render_state_row_iterator_free(row_iter_);
    if (render_state_) ghostty_render_state_free(render_state_);
}

void TerminalBridge::onWritePtyStatic(GhosttyTerminal,
                                      void *userdata,
                                      const uint8_t *data,
                                      size_t len) {
    auto *self = static_cast<TerminalBridge *>(userdata);
    if (!self || data == nullptr || len == 0) return;
    if (!self->allow_write_pty_) {
        ++self->suppressed_write_pty_count_;
        return;
    }
    self->captured_pty_write_.insert(self->captured_pty_write_.end(), data, data + len);
}

proto::Result<void> TerminalBridge::configureMobileHandle(GhosttyTerminal term) {
    if (term == nullptr) {
        return {proto::ErrorCode::InvalidArgument, "null_terminal"};
    }
    if (auto cfg = proto::configureTerminalForSnapshots(term, proto::kContinuationMaxBytes);
        !cfg) {
        return cfg.error();
    }
    const uint64_t kitty_limit = proto::kMobileKittyImageStorageLimitBytes;
    if (ghostty_terminal_set(term, GHOSTTY_TERMINAL_OPT_KITTY_IMAGE_STORAGE_LIMIT,
                             &kitty_limit) != GHOSTTY_SUCCESS) {
        return {proto::ErrorCode::InternalError, "failed_kitty_storage_limit"};
    }
    void *ud = this;
    if (ghostty_terminal_set(term, GHOSTTY_TERMINAL_OPT_USERDATA, ud) != GHOSTTY_SUCCESS) {
        return {proto::ErrorCode::InternalError, "failed_terminal_userdata"};
    }
    const GhosttyTerminalWritePtyFn fn = &TerminalBridge::onWritePtyStatic;
    if (ghostty_terminal_set(term, GHOSTTY_TERMINAL_OPT_WRITE_PTY,
                             reinterpret_cast<const void *>(fn)) != GHOSTTY_SUCCESS) {
        return {proto::ErrorCode::InternalError, "failed_write_pty_cb"};
    }
    return {};
}

proto::Result<void> TerminalBridge::initialize(uint16_t cols, uint16_t rows) {
    if (cols == 0 || rows == 0) {
        return {proto::ErrorCode::InvalidArgument, "zero_dimensions"};
    }
    auto term = proto::createSnapshotReadyTerminal(cols, rows, proto::kContinuationMaxBytes);
    if (!term) return term.error();
    if (auto cfg = configureMobileHandle(term.value().get()); !cfg) return cfg.error();

    if (!render_state_ &&
        ghostty_render_state_new(nullptr, &render_state_) != GHOSTTY_SUCCESS) {
        return {proto::ErrorCode::InternalError, "render_state_new_failed"};
    }
    if (!row_iter_ &&
        ghostty_render_state_row_iterator_new(nullptr, &row_iter_) != GHOSTTY_SUCCESS) {
        return {proto::ErrorCode::InternalError, "row_iter_new_failed"};
    }
    if (!cells_iter_ &&
        ghostty_render_state_row_cells_new(nullptr, &cells_iter_) != GHOSTTY_SUCCESS) {
        return {proto::ErrorCode::InternalError, "cells_iter_new_failed"};
    }
    if (!mouse_encoder_) {
        if (ghostty_mouse_encoder_new(nullptr, &mouse_encoder_) != GHOSTTY_SUCCESS) {
            return {proto::ErrorCode::InternalError, "mouse_encoder_new_failed"};
        }
        constexpr bool track_last_cell = true;
        (void)ghostty_mouse_encoder_set(mouse_encoder_,
                                        GHOSTTY_MOUSE_ENCODER_OPT_TRACK_LAST_CELL,
                                        &track_last_cell);
    }
    if (!mouse_event_ &&
        ghostty_mouse_event_new(nullptr, &mouse_event_) != GHOSTTY_SUCCESS) {
        return {proto::ErrorCode::InternalError, "mouse_event_new_failed"};
    }

    terminal_ = std::move(term.value());
    cols_ = cols;
    rows_ = rows;
    return {};
}

proto::Result<void> TerminalBridge::feedVtBytes(std::span<const uint8_t> bytes) {
    if (!terminal_) return {proto::ErrorCode::InvalidState, "terminal_not_initialized"};
    allow_write_pty_ = false;
    if (!bytes.empty()) {
        ghostty_terminal_vt_write(terminal_.get(), bytes.data(), bytes.size());
    }
    return {};
}

proto::Result<void> TerminalBridge::applyBinarySnapshot(
    std::span<const uint8_t> snapshot_bytes) {
    if (!render_state_) {
        if (auto init = initialize(cols_, rows_); !init) return init.error();
    }
    proto::SnapshotDecodeOptions opts;
    opts.max_continuation_bytes = proto::kContinuationMaxBytes;
    opts.compress_history = true;
    opts.retain_continuation = false;
    opts.kitty_image_storage_limit = proto::kMobileKittyImageStorageLimitBytes;

    allow_write_pty_ = false;
    auto decoded = proto::decodeTerminalSnapshot(snapshot_bytes, opts);
    if (!decoded) return decoded.error();

    if (auto cfg = configureMobileHandle(decoded.value().terminal.get()); !cfg) {
        return cfg.error();
    }
    terminal_ = std::move(decoded.value().terminal);
    if (mouse_encoder_) {
        (void)ghostty_mouse_encoder_reset(mouse_encoder_);
    }

    uint16_t next_cols = cols_;
    uint16_t next_rows = rows_;
    if (ghostty_render_state_update(render_state_, terminal_.get()) == GHOSTTY_SUCCESS) {
        (void)ghostty_render_state_get(render_state_, GHOSTTY_RENDER_STATE_DATA_COLS, &next_cols);
        (void)ghostty_render_state_get(render_state_, GHOSTTY_RENDER_STATE_DATA_ROWS, &next_rows);
    }
    if (next_cols > 0) cols_ = next_cols;
    if (next_rows > 0) rows_ = next_rows;
    return {};
}

proto::Result<void> TerminalBridge::applyFormatterSnapshot(
    std::span<const uint8_t> vt_bytes,
    uint16_t cols,
    uint16_t rows) {
    const uint16_t c = cols > 0 ? cols : cols_;
    const uint16_t r = rows > 0 ? rows : rows_;
    auto fresh = proto::createSnapshotReadyTerminal(c, r, proto::kContinuationMaxBytes);
    if (!fresh) return fresh.error();
    if (auto cfg = configureMobileHandle(fresh.value().get()); !cfg) return cfg.error();

    if (!render_state_) {
        if (auto init = initialize(c, r); !init) return init.error();
    }

    allow_write_pty_ = false;
    if (!vt_bytes.empty()) {
        ghostty_terminal_vt_write(fresh.value().get(), vt_bytes.data(), vt_bytes.size());
    }
    terminal_ = std::move(fresh.value());
    if (mouse_encoder_) {
        (void)ghostty_mouse_encoder_reset(mouse_encoder_);
    }
    cols_ = c;
    rows_ = r;
    return {};
}

proto::Result<std::vector<uint8_t>> TerminalBridge::encodePaste(
    std::string_view utf8_text,
    bool allow_unsafe) {
    if (!terminal_) return {proto::ErrorCode::InvalidState, "terminal_not_initialized"};
    if (utf8_text.empty()) return std::vector<uint8_t>{};

    captured_pty_write_.clear();
    WritePtyAllowGuard guard(allow_write_pty_);

    static constexpr const char kTextPlain[] = "text/plain";
    GhosttyString mime{reinterpret_cast<const uint8_t *>(kTextPlain), sizeof(kTextPlain) - 1};
    PasteReaderCtx ctx{utf8_text};

    GhosttyPaste paste = GHOSTTY_INIT_SIZED(GhosttyPaste);
    paste.location = GHOSTTY_CLIPBOARD_LOCATION_STANDARD;
    paste.source = GHOSTTY_PASTE_SOURCE_CLIPBOARD;
    paste.mimes = &mime;
    paste.mimes_len = 1;
    paste.reader = GhosttyMimeReader{&pasteMimeReader, &ctx};
    paste.allow_unsafe = allow_unsafe;

    bool pasted = false;
    const GhosttyResult rc = ghostty_terminal_paste(terminal_.get(), &paste, &pasted);
    if (rc == GHOSTTY_REJECTED) {
        return {proto::ErrorCode::AuthRejected, "unsafe_paste_rejected"};
    }
    if (rc != GHOSTTY_SUCCESS) {
        return {proto::ErrorCode::InternalError, "terminal_paste_failed"};
    }
    return captured_pty_write_;
}

proto::Result<void> TerminalBridge::resize(uint16_t cols, uint16_t rows) {
    if (!terminal_) return {proto::ErrorCode::InvalidState, "terminal_not_initialized"};
    if (cols == 0 || rows == 0) {
        return {proto::ErrorCode::InvalidArgument, "zero_dimensions"};
    }
    if (ghostty_terminal_resize(terminal_.get(), cols, rows, 0, 0) != GHOSTTY_SUCCESS) {
        return {proto::ErrorCode::InternalError, "terminal_resize_failed"};
    }
    cols_ = cols;
    rows_ = rows;
    (void)scrollToBottom();
    return {};
}

proto::Result<void> TerminalBridge::scrollViewportDelta(int32_t delta_lines) {
    if (!terminal_) return {proto::ErrorCode::InvalidState, "terminal_not_initialized"};
    GhosttyTerminalScrollViewport sv{};
    sv.tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_DELTA;
    sv.value.delta = delta_lines;
    if (ghostty_terminal_scroll_viewport(terminal_.get(), sv) != GHOSTTY_SUCCESS) {
        return {proto::ErrorCode::InternalError, "scroll_viewport_failed"};
    }
    return {};
}

proto::Result<void> TerminalBridge::scrollToBottom() {
    if (!terminal_) return {proto::ErrorCode::InvalidState, "terminal_not_initialized"};
    GhosttyTerminalScrollViewport sv{};
    sv.tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_BOTTOM;
    if (ghostty_terminal_scroll_viewport(terminal_.get(), sv) != GHOSTTY_SUCCESS) {
        return {proto::ErrorCode::InternalError, "scroll_bottom_failed"};
    }
    return {};
}

bool TerminalBridge::isCompressHistorySupported() const noexcept {
    if (!terminal_) return false;
    GhosttyTerminalCompressionResult res = GHOSTTY_TERMINAL_COMPRESSION_RESULT_UNSUPPORTED;
    if (ghostty_terminal_compress(terminal_.get(), GHOSTTY_TERMINAL_COMPRESSION_MODE_FULL, &res) !=
        GHOSTTY_SUCCESS) {
        return false;
    }
    return res != GHOSTTY_TERMINAL_COMPRESSION_RESULT_UNSUPPORTED;
}

} // namespace ghostty_union::mobile_core
