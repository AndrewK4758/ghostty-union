#include "ghostty_union_proto/ZlibCodec.h"

#include <algorithm>
#include <array>
#include <limits>

#include <zlib.h>

namespace ghostty_union::proto {

namespace {

constexpr size_t kScratchChunkBytes = 65536;
constexpr int kRfc1950WindowBits = 15;

void emitLimit(const ProtocolEventCallback &cb, std::string detail) {
    if (cb) {
        cb(ProtocolEvent{EventCategory::CodecLimitExceeded,
                         "handoff.codec.limit_exceeded",
                         std::move(detail)});
    }
}

struct ZDeflateGuard {
    z_stream zs{};
    bool active{false};
    ~ZDeflateGuard() {
        if (active) deflateEnd(&zs);
    }
};

struct ZInflateGuard {
    z_stream zs{};
    bool active{false};
    ~ZInflateGuard() {
        if (active) inflateEnd(&zs);
    }
};

} // namespace

Result<std::vector<uint8_t>> compressBytes(std::span<const uint8_t> input,
                                           CompressionCodec codec,
                                           int level) {
    if (codec == CompressionCodec::Raw) {
        return std::vector<uint8_t>(input.begin(), input.end());
    }
    if (codec != CompressionCodec::Zlib) {
        return Result<std::vector<uint8_t>>(ErrorCode::UnsupportedCodec,
                                            "unsupported compression codec");
    }

    const int zlevel = (level < 0) ? Z_DEFAULT_COMPRESSION : level;
    ZDeflateGuard g;
    if (deflateInit2(&g.zs, zlevel, Z_DEFLATED, kRfc1950WindowBits, 8,
                     Z_DEFAULT_STRATEGY) != Z_OK) {
        return Result<std::vector<uint8_t>>(ErrorCode::InternalError,
                                            "zlib deflateInit2 failed");
    }
    g.active = true;

    std::vector<uint8_t> out;
    std::array<uint8_t, kScratchChunkBytes> scratch{};
    size_t offset = 0;

    while (true) {
        const size_t rem = input.size() - offset;
        const size_t step = std::min<size_t>(rem, std::numeric_limits<uInt>::max());
        g.zs.next_in = (step > 0) ? const_cast<Bytef *>(input.data() + offset)
                                  : nullptr;
        g.zs.avail_in = static_cast<uInt>(step);
        const int flush = (offset + step == input.size()) ? Z_FINISH : Z_NO_FLUSH;

        int rc = Z_OK;
        do {
            g.zs.next_out = scratch.data();
            g.zs.avail_out = static_cast<uInt>(scratch.size());
            rc = deflate(&g.zs, flush);
            if (rc != Z_OK && rc != Z_STREAM_END && rc != Z_BUF_ERROR) {
                return Result<std::vector<uint8_t>>(ErrorCode::InternalError,
                                                    "zlib deflate failed");
            }
            const size_t produced = scratch.size() - g.zs.avail_out;
            out.insert(out.end(), scratch.data(), scratch.data() + produced);
        } while (g.zs.avail_out == 0);

        offset += step - g.zs.avail_in;
        if (rc == Z_STREAM_END) {
            break;
        }
        if (offset == input.size() && flush == Z_FINISH && rc != Z_STREAM_END) {
            return Result<std::vector<uint8_t>>(ErrorCode::InternalError,
                                                "zlib deflate incomplete");
        }
    }
    return out;
}

Result<std::vector<uint8_t>> decompressSingleFrame(
    std::span<const uint8_t> input,
    uint8_t raw_codec,
    size_t max_output_bytes,
    ProtocolEventCallback event_cb) {
    if (!isSupportedCodec(raw_codec)) {
        emitLimit(event_cb, "unsupported_codec");
        return Result<std::vector<uint8_t>>(ErrorCode::UnsupportedCodec,
                                            "unsupported compression codec");
    }
    if (raw_codec == static_cast<uint8_t>(CompressionCodec::Raw)) {
        if (input.size() > max_output_bytes) {
            emitLimit(event_cb, "raw_frame_limit_exceeded");
            return Result<std::vector<uint8_t>>(ErrorCode::DecompressionLimitExceeded,
                                                "raw payload exceeds ceiling");
        }
        return std::vector<uint8_t>(input.begin(), input.end());
    }

    ZInflateGuard g;
    if (inflateInit2(&g.zs, kRfc1950WindowBits) != Z_OK) {
        return Result<std::vector<uint8_t>>(ErrorCode::InternalError,
                                            "zlib inflateInit2 failed");
    }
    g.active = true;

    std::vector<uint8_t> out;
    std::array<uint8_t, kScratchChunkBytes> scratch{};
    size_t offset = 0;
    bool stream_end = false;

    while (!stream_end) {
        const size_t rem = input.size() - offset;
        const size_t step = std::min<size_t>(rem, std::numeric_limits<uInt>::max());
        g.zs.next_in = (step > 0) ? const_cast<Bytef *>(input.data() + offset)
                                  : nullptr;
        g.zs.avail_in = static_cast<uInt>(step);

        while (true) {
            const size_t allowed_rem = max_output_bytes - out.size();
            const size_t probe_cap = (allowed_rem < scratch.size())
                ? (allowed_rem + 1) : scratch.size();
            g.zs.next_out = scratch.data();
            g.zs.avail_out = static_cast<uInt>(probe_cap);

            const int rc = inflate(&g.zs, Z_NO_FLUSH);
            const size_t produced = probe_cap - g.zs.avail_out;
            if (produced > allowed_rem) {
                emitLimit(event_cb, "delta_inflate_limit_exceeded");
                return Result<std::vector<uint8_t>>(
                    ErrorCode::DecompressionLimitExceeded,
                    "decompressed frame exceeds ceiling");
            }
            out.insert(out.end(), scratch.data(), scratch.data() + produced);

            if (rc == Z_STREAM_END) {
                stream_end = true;
                offset += step - g.zs.avail_in;
                if (offset != input.size()) {
                    emitLimit(event_cb, "trailing_bytes_after_zlib_stream");
                    return Result<std::vector<uint8_t>>(
                        ErrorCode::MalformedFrame,
                        "trailing non-stream bytes after Z_STREAM_END");
                }
                break;
            }
            if (rc == Z_BUF_ERROR && g.zs.avail_in == 0 && produced == 0) {
                break;
            }
            if (rc != Z_OK) {
                return Result<std::vector<uint8_t>>(ErrorCode::MalformedFrame,
                                                    "zlib inflate error");
            }
            if (g.zs.avail_out != 0 && g.zs.avail_in == 0) {
                break;
            }
        }
        if (!stream_end) {
            offset += step - g.zs.avail_in;
            if (offset == input.size()) {
                return Result<std::vector<uint8_t>>(
                    ErrorCode::MalformedFrame,
                    "truncated zlib stream missing Z_STREAM_END");
            }
        }
    }
    return out;
}

} // namespace ghostty_union::proto
