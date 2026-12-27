#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include <ghostty/vt.h>

#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/Error.h"
#include "ghostty_union_proto/ResyncState.h"

namespace ghostty_union::proto {

enum class ResyncPath : uint8_t {
    DeltaReplay = 0,
    SnapshotBinary = 1,
    FormatterFallback = 2,
};

inline constexpr std::string_view resyncPathName(ResyncPath path) noexcept {
    switch (path) {
        case ResyncPath::DeltaReplay: return "delta_replay";
        case ResyncPath::SnapshotBinary: return "snapshot_binary";
        case ResyncPath::FormatterFallback: return "formatter_fallback";
    }
    return "unknown";
}

// RAII wrapper for caller-owned GhosttyTerminal handles.
class TerminalHandle {
public:
    TerminalHandle() = default;
    explicit TerminalHandle(GhosttyTerminal handle) noexcept : handle_(handle) {}
    TerminalHandle(const TerminalHandle &) = delete;
    TerminalHandle &operator=(const TerminalHandle &) = delete;
    TerminalHandle(TerminalHandle &&other) noexcept;
    TerminalHandle &operator=(TerminalHandle &&other) noexcept;
    ~TerminalHandle();

    [[nodiscard]] GhosttyTerminal get() const noexcept { return handle_; }
    [[nodiscard]] explicit operator bool() const noexcept { return handle_ != nullptr; }
    [[nodiscard]] GhosttyTerminal release() noexcept;
    void reset(GhosttyTerminal next = nullptr) noexcept;

private:
    GhosttyTerminal handle_{nullptr};
};

struct SnapshotDecodeOptions {
    size_t max_continuation_bytes{kContinuationMaxBytes};
    bool compress_history{true};
    bool retain_continuation{false};
    std::optional<uint64_t> kitty_image_storage_limit;
};

struct SnapshotDecodeResult {
    TerminalHandle terminal;
    size_t history_pages_decoded{0};
    size_t image_records_decoded{0};
    size_t bytes_consumed{0};
};

// Configure GHOSTTY_TERMINAL_OPT_CONTINUATION_MAX_BYTES = 1 MiB prior to VT writes.
Result<void> configureTerminalForSnapshots(
    GhosttyTerminal terminal,
    size_t max_continuation_bytes = kContinuationMaxBytes);

// Create a GhosttyTerminal pre-configured with CONTINUATION_MAX_BYTES = 1 MiB.
Result<TerminalHandle> createSnapshotReadyTerminal(
    uint16_t cols,
    uint16_t rows,
    size_t max_continuation_bytes = kContinuationMaxBytes);

// Encode authoritative binary snapshot via ghostty_snapshot_encode_alloc.
Result<std::vector<uint8_t>> encodeTerminalSnapshot(GhosttyTerminal terminal);

// Encode fallback VT stream using GHOSTTY_FORMATTER_FORMAT_VT + EXTRAS_ALL + TRIM=false.
Result<std::vector<uint8_t>> encodeTerminalFormatterVt(GhosttyTerminal terminal);

// Decode snapshot via ghostty_snapshot_decoder_new_buf + ready() + next() loop,
// enforcing exact source consumption (zero trailing bytes).
Result<SnapshotDecodeResult> decodeTerminalSnapshot(
    std::span<const uint8_t> snapshot_bytes,
    const SnapshotDecodeOptions &options = {});

// Select resync strategy matching ring window, GHOSTTY_VT_VERSION, and force_formatter.
ResyncPath selectResyncPath(const SeqRingBuffer &ring,
                            uint64_t last_seen_seq,
                            std::string_view peer_vt_version,
                            bool force_formatter,
                            ProtocolEventCallback event_cb = {});

struct EncodedResyncPayload {
    SnapshotFormat format{SnapshotFormat::GhosttySnapshot};
    std::vector<uint8_t> payload;
};

// Encode binary snapshot if versions match and !force_formatter, else formatter VT fallback.
Result<EncodedResyncPayload> encodeResyncPayload(
    GhosttyTerminal terminal,
    std::string_view peer_vt_version,
    bool force_formatter);

} // namespace ghostty_union::proto
