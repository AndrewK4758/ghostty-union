#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <ghostty/vt.h>

#include "ghostty_union_proto/Error.h"
#include "ghostty_union_proto/SnapshotCodec.h"

namespace ghostty_union::android_bridge {

class TerminalBridge {
public:
    TerminalBridge();
    ~TerminalBridge();

    TerminalBridge(const TerminalBridge &) = delete;
    TerminalBridge &operator=(const TerminalBridge &) = delete;

    proto::Result<void> initialize(uint16_t cols, uint16_t rows);

    // Feeds VT bytes with onWritePty strictly suppressed (zero VT device query replies).
    proto::Result<void> feedVtBytes(std::span<const uint8_t> bytes);

    // Decodes binary snapshot with COMPRESS_HISTORY=true, MAX_CONTINUATION_BYTES=1 MiB,
    // KITTY_IMAGE_STORAGE_LIMIT=16 MiB, and re-binds suppressed onWritePty.
    proto::Result<void> applyBinarySnapshot(std::span<const uint8_t> snapshot_bytes);

    // Replaces terminal with a fresh 16 MiB-capped handle and replays formatter VT bytes.
    proto::Result<void> applyFormatterSnapshot(std::span<const uint8_t> vt_bytes,
                                               uint16_t cols,
                                               uint16_t rows);

    // Encodes user-initiated clipboard paste via ghostty_terminal_paste (respects mode 2004).
    proto::Result<std::vector<uint8_t>> encodePaste(std::string_view utf8_text,
                                                    bool allow_unsafe);

    // Encodes a cell-space mouse event using live terminal mouse tracking state.
    // Returns an empty vector when mouse tracking is disabled or no sequence is emitted.
    proto::Result<std::vector<uint8_t>> encodeMouseEvent(uint8_t action,
                                                         uint8_t button,
                                                         uint16_t col,
                                                         uint16_t row,
                                                         uint16_t mods);

    proto::Result<void> resize(uint16_t cols, uint16_t rows);
    proto::Result<void> scrollViewportDelta(int32_t delta_lines);
    proto::Result<void> scrollToBottom();

    // Runtime check for GHOSTTY_SNAPSHOT_DECODER_OPT_COMPRESS_HISTORY support.
    [[nodiscard]] bool isCompressHistorySupported() const noexcept;

    // Number of suppressed VT query write callbacks dropped during feed/decode (for testing).
    [[nodiscard]] uint64_t suppressedWritePtyCount() const noexcept {
        return suppressed_write_pty_count_;
    }

    // Packs the current viewport cells, colors, styles, and cursor into a compact binary buffer.
    proto::Result<std::vector<uint8_t>> packRenderFrame();

    [[nodiscard]] uint16_t cols() const noexcept { return cols_; }
    [[nodiscard]] uint16_t rows() const noexcept { return rows_; }

private:
    proto::Result<void> configureMobileHandle(GhosttyTerminal term);
    static void onWritePtyStatic(GhosttyTerminal terminal,
                                 void *userdata,
                                 const uint8_t *data,
                                 size_t len);

    proto::TerminalHandle terminal_;
    GhosttyRenderState render_state_{nullptr};
    GhosttyRenderStateRowIterator row_iter_{nullptr};
    GhosttyRenderStateRowCells cells_iter_{nullptr};
    GhosttyMouseEncoder mouse_encoder_{nullptr};
    GhosttyMouseEvent mouse_event_{nullptr};
    uint16_t cols_{80};
    uint16_t rows_{24};
    bool allow_write_pty_{false};
    std::vector<uint8_t> captured_pty_write_;
    uint64_t suppressed_write_pty_count_{0};
};

} // namespace ghostty_union::android_bridge
