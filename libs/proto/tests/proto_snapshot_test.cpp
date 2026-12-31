#include "TestUtil.h"

#include <cstdint>
#include <string>
#include <vector>

#include <ghostty/vt.h>

#include "ghostty_union_proto/ResyncState.h"
#include "ghostty_union_proto/SnapshotCodec.h"
#include "ghostty_union_proto/ZlibCodec.h"

using namespace ghostty_union::proto;
using namespace ghostty_union::proto::test;

namespace {

std::string formatPlainText(GhosttyTerminal terminal) {
    GhosttyFormatter fmt = nullptr;
    if (ghostty_formatter_terminal_new(nullptr, &fmt, terminal) != GHOSTTY_SUCCESS) {
        return {};
    }
    uint8_t *buf = nullptr;
    size_t len = 0;
    const auto rc = ghostty_formatter_format_alloc(fmt, nullptr, &buf, &len);
    ghostty_formatter_free(fmt);
    if (rc != GHOSTTY_SUCCESS) return {};
    std::string out(reinterpret_cast<const char *>(buf), len);
    ghostty_free(nullptr, buf, len);
    return out;
}

void testContinuationCapAndSnapshotRoundTrip() {
    auto term_res = createSnapshotReadyTerminal(80, 24);
    PROTO_CHECK(term_res.ok());
    GhosttyTerminal term = term_res.value().get();

    // Verify CONTINUATION_MAX_BYTES == 1 MiB.
    size_t cont_max = 0;
    PROTO_CHECK_EQ(ghostty_terminal_get(term,
                                        GHOSTTY_TERMINAL_DATA_CONTINUATION_MAX_BYTES,
                                        &cont_max),
                   GHOSTTY_SUCCESS);
    PROTO_CHECK_EQ(cont_max, kContinuationMaxBytes);

    // Write scrollback lines + color + partial UTF-8 sequence for Euro sign U+20AC (\xE2\x82\xAC).
    for (int i = 0; i < 200; ++i) {
        std::string line = "scrollback-line-" + std::to_string(i) + "\r\n";
        ghostty_terminal_vt_write(term,
                                  reinterpret_cast<const uint8_t *>(line.data()),
                                  line.size());
    }
    const std::string colored_prefix = "\x1b[32mprice=\xE2\x82";
    ghostty_terminal_vt_write(term,
                              reinterpret_cast<const uint8_t *>(colored_prefix.data()),
                              colored_prefix.size());

    // Encode snapshot, stream-compress via zlib codec=1, chunk & inflate, verify SHA-256.
    auto snap = encodeTerminalSnapshot(term);
    PROTO_CHECK(snap.ok() && !snap.value().empty());

    StreamingSnapshotDeflater deflater;
    PROTO_CHECK(deflater.begin(CompressionCodec::Zlib).ok());
    auto c1 = deflater.update(snap.value());
    PROTO_CHECK(c1.ok());
    Sha256Digest sha{};
    uint64_t uncomp_size = 0;
    auto c2 = deflater.finish(sha, uncomp_size);
    PROTO_CHECK(c2.ok());
    std::vector<uint8_t> compressed = c1.value();
    compressed.insert(compressed.end(), c2.value().begin(), c2.value().end());

    StreamingSnapshotInflater inflater;
    PROTO_CHECK(inflater.begin(1, kMaxSnapshotInflatedBytes).ok());
    for (size_t off = 0; off < compressed.size(); off += 1024) {
        const size_t n = std::min<size_t>(1024, compressed.size() - off);
        PROTO_CHECK(inflater.feedChunk(
            std::span<const uint8_t>(compressed).subspan(off, n)).ok());
    }
    auto restored_bytes = inflater.finish(sha, uncomp_size);
    PROTO_CHECK(restored_bytes.ok());
    PROTO_CHECK(restored_bytes.value() == snap.value());

    // Decode snapshot with COMPRESS_HISTORY=true and 16 MiB mobile Kitty storage cap.
    SnapshotDecodeOptions opts;
    opts.max_continuation_bytes = kContinuationMaxBytes;
    opts.compress_history = true;
    opts.kitty_image_storage_limit = kMobileKittyImageStorageLimitBytes;
    auto decoded = decodeTerminalSnapshot(restored_bytes.value(), opts);
    PROTO_CHECK(decoded.ok());
    PROTO_CHECK(static_cast<bool>(decoded.value().terminal));
    PROTO_CHECK_EQ(decoded.value().bytes_consumed, restored_bytes.value().size());

    // Feed final UTF-8 byte \xAC and verify Euro sign + scrollback restored accurately.
    const uint8_t final_utf8[] = {0xAC, '9', '9'};
    ghostty_terminal_vt_write(decoded.value().terminal.get(),
                              final_utf8, sizeof(final_utf8));
    const std::string plain = formatPlainText(decoded.value().terminal.get());
    PROTO_CHECK(plain.find("price=\xE2\x82\xAC" "99") != std::string::npos);
    PROTO_CHECK(plain.find("scrollback-line-199") != std::string::npos);

    // Trailing uncompressed byte appended after FINISH must be rejected.
    auto with_trailing = restored_bytes.value();
    with_trailing.push_back(0x00);
    PROTO_CHECK_EQ(decodeTerminalSnapshot(with_trailing, opts).code(),
                   ErrorCode::SnapshotDecodeFailed);

    // Corrupt snapshot bytes must fail closed without crashing.
    const std::vector<uint8_t> garbage = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02};
    PROTO_CHECK_EQ(decodeTerminalSnapshot(garbage, opts).code(),
                   ErrorCode::SnapshotDecodeFailed);
}

void testResyncPathSelectionAndFormatterFallback() {
    SeqRingBuffer ring(1024);
    const std::vector<uint8_t> chunk(600, 'A');
    ring.append(chunk);
    ring.append(chunk); // Evicts seq 1; oldest is now 2, latest is 2.

    std::vector<ProtocolEvent> events;
    auto cb = [&](const ProtocolEvent &ev) { events.push_back(ev); };

    // In-window -> DeltaReplay.
    PROTO_CHECK_EQ(selectResyncPath(ring, 2, GHOSTTY_VT_VERSION, false, cb),
                   ResyncPath::DeltaReplay);
    PROTO_CHECK_EQ(events.back().detail, "delta_replay");

    // Evicted + matching version -> SnapshotBinary.
    PROTO_CHECK_EQ(selectResyncPath(ring, 0, GHOSTTY_VT_VERSION, false, cb),
                   ResyncPath::SnapshotBinary);
    PROTO_CHECK_EQ(events.back().detail, "snapshot_binary");

    // Version skew -> FormatterFallback.
    PROTO_CHECK_EQ(selectResyncPath(ring, 0, "1.0.9", false, cb),
                   ResyncPath::FormatterFallback);
    PROTO_CHECK_EQ(events.back().detail, "formatter_fallback");

    // force_formatter=true -> FormatterFallback even when versions match.
    PROTO_CHECK_EQ(selectResyncPath(ring, 0, GHOSTTY_VT_VERSION, true, cb),
                   ResyncPath::FormatterFallback);
    PROTO_CHECK_EQ(events.back().detail, "formatter_fallback");

    // Verify encodeResyncPayload & formatter VT preserves lines, style, and cursor with TRIM=false.
    auto src_term = createSnapshotReadyTerminal(40, 10);
    PROTO_CHECK(src_term.ok());
    const std::string vt = "TOP-ROW\r\n\x1b[1;31mRED-ROW\x1b[0m\x1b[5;10HMARK";
    ghostty_terminal_vt_write(src_term.value().get(),
                              reinterpret_cast<const uint8_t *>(vt.data()),
                              vt.size());

    auto fallback = encodeResyncPayload(src_term.value().get(), "1.0.9", false);
    PROTO_CHECK(fallback.ok());
    PROTO_CHECK_EQ(fallback.value().format, SnapshotFormat::FormatterVt);
    PROTO_CHECK(!fallback.value().payload.empty());

    auto dst_term = createSnapshotReadyTerminal(40, 10);
    PROTO_CHECK(dst_term.ok());
    ghostty_terminal_vt_write(dst_term.value().get(),
                              fallback.value().payload.data(),
                              fallback.value().payload.size());
    const std::string dst_plain = formatPlainText(dst_term.value().get());
    PROTO_CHECK(dst_plain.find("TOP-ROW") != std::string::npos);
    PROTO_CHECK(dst_plain.find("RED-ROW") != std::string::npos);
    PROTO_CHECK(dst_plain.find("MARK") != std::string::npos);

    // Matching version encodes binary GhosttySnapshot.
    auto bin_res = encodeResyncPayload(src_term.value().get(),
                                       GHOSTTY_VT_VERSION, false);
    PROTO_CHECK(bin_res.ok());
    PROTO_CHECK_EQ(bin_res.value().format, SnapshotFormat::GhosttySnapshot);
}

} // namespace

int main() {
    testContinuationCapAndSnapshotRoundTrip();
    testResyncPathSelectionAndFormatterFallback();
    if (g_failures > 0) {
        std::cerr << "proto_snapshot_test: " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "proto_snapshot_test: PASS\n";
    return 0;
}
