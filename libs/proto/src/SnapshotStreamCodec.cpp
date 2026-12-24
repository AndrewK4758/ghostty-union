#include "ghostty_union_proto/ZlibCodec.h"

#include <algorithm>
#include <array>
#include <limits>

#include <sodium/crypto_hash_sha256.h>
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

struct StreamingSnapshotInflater::Impl {
    ZInflateGuard z;
    crypto_hash_sha256_state sha{};
    CompressionCodec codec{CompressionCodec::Zlib};
    size_t max_output_bytes{kMaxSnapshotInflatedBytes};
    ProtocolEventCallback event_cb;
    std::vector<uint8_t> out;
    bool started{false};
    bool stream_end{false};
    bool poisoned{false};
};

StreamingSnapshotInflater::StreamingSnapshotInflater()
    : impl_(std::make_unique<Impl>()) {}
StreamingSnapshotInflater::StreamingSnapshotInflater(
    StreamingSnapshotInflater &&) noexcept = default;
StreamingSnapshotInflater &StreamingSnapshotInflater::operator=(
    StreamingSnapshotInflater &&) noexcept = default;
StreamingSnapshotInflater::~StreamingSnapshotInflater() = default;

Result<void> StreamingSnapshotInflater::begin(uint8_t raw_codec,
                                              size_t max_output_bytes,
                                              ProtocolEventCallback event_cb) {
    auto init = ensureCryptoInit();
    if (!init) return init.error();

    impl_ = std::make_unique<Impl>();
    impl_->max_output_bytes = max_output_bytes;
    impl_->event_cb = std::move(event_cb);

    if (!isSupportedCodec(raw_codec)) {
        impl_->poisoned = true;
        emitLimit(impl_->event_cb, "unsupported_snapshot_codec");
        return Result<void>(ErrorCode::UnsupportedCodec,
                            "unsupported snapshot codec");
    }
    impl_->codec = static_cast<CompressionCodec>(raw_codec);
    crypto_hash_sha256_init(&impl_->sha);

    if (impl_->codec == CompressionCodec::Zlib) {
        if (inflateInit2(&impl_->z.zs, kRfc1950WindowBits) != Z_OK) {
            impl_->poisoned = true;
            return Result<void>(ErrorCode::InternalError,
                                "zlib inflateInit2 failed");
        }
        impl_->z.active = true;
    }
    impl_->started = true;
    return {};
}

Result<void> StreamingSnapshotInflater::feedChunk(
    std::span<const uint8_t> chunk) {
    if (!impl_ || !impl_->started || impl_->poisoned) {
        return Result<void>(ErrorCode::InvalidState, "inflater not active");
    }
    if (impl_->codec == CompressionCodec::Raw) {
        if (chunk.size() > impl_->max_output_bytes - impl_->out.size()) {
            impl_->poisoned = true;
            emitLimit(impl_->event_cb, "snapshot_raw_limit_exceeded");
            return Result<void>(ErrorCode::DecompressionLimitExceeded,
                                "raw snapshot exceeds ceiling");
        }
        if (!chunk.empty()) {
            impl_->out.insert(impl_->out.end(), chunk.begin(), chunk.end());
            crypto_hash_sha256_update(&impl_->sha, chunk.data(), chunk.size());
        }
        return {};
    }

    if (impl_->stream_end) {
        if (!chunk.empty()) {
            impl_->poisoned = true;
            emitLimit(impl_->event_cb, "snapshot_trailing_chunk_after_eof");
            return Result<void>(ErrorCode::MalformedFrame,
                                "trailing bytes after snapshot Z_STREAM_END");
        }
        return {};
    }

    std::array<uint8_t, kScratchChunkBytes> scratch{};
    size_t offset = 0;
    while (offset < chunk.size()) {
        const size_t step = std::min<size_t>(chunk.size() - offset,
                                             std::numeric_limits<uInt>::max());
        impl_->z.zs.next_in = const_cast<Bytef *>(chunk.data() + offset);
        impl_->z.zs.avail_in = static_cast<uInt>(step);

        while (true) {
            const size_t allowed_rem = impl_->max_output_bytes - impl_->out.size();
            const size_t probe_cap = (allowed_rem < scratch.size())
                ? (allowed_rem + 1) : scratch.size();
            impl_->z.zs.next_out = scratch.data();
            impl_->z.zs.avail_out = static_cast<uInt>(probe_cap);

            const int rc = inflate(&impl_->z.zs, Z_NO_FLUSH);
            const size_t produced = probe_cap - impl_->z.zs.avail_out;
            if (produced > allowed_rem) {
                impl_->poisoned = true;
                emitLimit(impl_->event_cb, "snapshot_inflate_limit_exceeded");
                return Result<void>(ErrorCode::DecompressionLimitExceeded,
                                    "snapshot inflate exceeds 64 MiB ceiling");
            }
            if (produced > 0) {
                impl_->out.insert(impl_->out.end(),
                                  scratch.data(), scratch.data() + produced);
                crypto_hash_sha256_update(&impl_->sha, scratch.data(), produced);
            }
            if (rc == Z_STREAM_END) {
                impl_->stream_end = true;
                offset += step - impl_->z.zs.avail_in;
                if (offset != chunk.size()) {
                    impl_->poisoned = true;
                    emitLimit(impl_->event_cb, "snapshot_trailing_bytes");
                    return Result<void>(
                        ErrorCode::MalformedFrame,
                        "trailing non-stream bytes after Z_STREAM_END");
                }
                return {};
            }
            if (rc == Z_BUF_ERROR && impl_->z.zs.avail_in == 0 && produced == 0) {
                break;
            }
            if (rc != Z_OK) {
                impl_->poisoned = true;
                return Result<void>(ErrorCode::MalformedFrame,
                                    "snapshot zlib inflate error");
            }
            if (impl_->z.zs.avail_out != 0 && impl_->z.zs.avail_in == 0) {
                break;
            }
        }
        offset += step - impl_->z.zs.avail_in;
    }
    return {};
}

Result<std::vector<uint8_t>> StreamingSnapshotInflater::finish(
    const Sha256Digest &expected_sha256,
    uint64_t expected_uncompressed_size) {
    if (!impl_ || !impl_->started || impl_->poisoned) {
        return Result<std::vector<uint8_t>>(ErrorCode::InvalidState,
                                            "inflater not active");
    }
    if (impl_->codec == CompressionCodec::Zlib && !impl_->stream_end) {
        impl_->poisoned = true;
        return Result<std::vector<uint8_t>>(
            ErrorCode::MalformedFrame,
            "snapshot stream ended before Z_STREAM_END");
    }
    Sha256Digest actual{};
    crypto_hash_sha256_final(&impl_->sha, actual.data());
    impl_->started = false;
    if (impl_->out.size() != expected_uncompressed_size ||
        !constantTimeEqual(actual, expected_sha256)) {
        impl_->poisoned = true;
        return Result<std::vector<uint8_t>>(ErrorCode::ChecksumMismatch,
                                            "snapshot SHA-256 or size mismatch");
    }
    return std::move(impl_->out);
}

size_t StreamingSnapshotInflater::totalInflatedBytes() const noexcept {
    return impl_ ? impl_->out.size() : 0;
}

bool StreamingSnapshotInflater::isPoisoned() const noexcept {
    return !impl_ || impl_->poisoned;
}

struct StreamingSnapshotDeflater::Impl {
    ZDeflateGuard z;
    crypto_hash_sha256_state sha{};
    CompressionCodec codec{CompressionCodec::Zlib};
    uint64_t total_in{0};
    bool started{false};
};

StreamingSnapshotDeflater::StreamingSnapshotDeflater()
    : impl_(std::make_unique<Impl>()) {}
StreamingSnapshotDeflater::StreamingSnapshotDeflater(
    StreamingSnapshotDeflater &&) noexcept = default;
StreamingSnapshotDeflater &StreamingSnapshotDeflater::operator=(
    StreamingSnapshotDeflater &&) noexcept = default;
StreamingSnapshotDeflater::~StreamingSnapshotDeflater() = default;

Result<void> StreamingSnapshotDeflater::begin(CompressionCodec codec, int level) {
    auto init = ensureCryptoInit();
    if (!init) return init.error();
    if (!isSupportedCodec(static_cast<uint8_t>(codec))) {
        return Result<void>(ErrorCode::UnsupportedCodec,
                            "unsupported compression codec");
    }
    impl_ = std::make_unique<Impl>();
    impl_->codec = codec;
    crypto_hash_sha256_init(&impl_->sha);
    if (codec == CompressionCodec::Zlib) {
        const int zlevel = (level < 0) ? Z_DEFAULT_COMPRESSION : level;
        if (deflateInit2(&impl_->z.zs, zlevel, Z_DEFLATED, kRfc1950WindowBits,
                         8, Z_DEFAULT_STRATEGY) != Z_OK) {
            return Result<void>(ErrorCode::InternalError,
                                "zlib deflateInit2 failed");
        }
        impl_->z.active = true;
    }
    impl_->started = true;
    return {};
}

Result<std::vector<uint8_t>> StreamingSnapshotDeflater::update(
    std::span<const uint8_t> input) {
    if (!impl_ || !impl_->started) {
        return Result<std::vector<uint8_t>>(ErrorCode::InvalidState,
                                            "deflater not started");
    }
    if (!input.empty()) {
        crypto_hash_sha256_update(&impl_->sha, input.data(), input.size());
        impl_->total_in += input.size();
    }
    if (impl_->codec == CompressionCodec::Raw) {
        return std::vector<uint8_t>(input.begin(), input.end());
    }
    std::vector<uint8_t> out;
    std::array<uint8_t, kScratchChunkBytes> scratch{};
    size_t offset = 0;
    while (offset < input.size()) {
        const size_t step = std::min<size_t>(input.size() - offset,
                                             std::numeric_limits<uInt>::max());
        impl_->z.zs.next_in = const_cast<Bytef *>(input.data() + offset);
        impl_->z.zs.avail_in = static_cast<uInt>(step);
        do {
            impl_->z.zs.next_out = scratch.data();
            impl_->z.zs.avail_out = static_cast<uInt>(scratch.size());
            const int rc = deflate(&impl_->z.zs, Z_NO_FLUSH);
            if (rc != Z_OK && rc != Z_BUF_ERROR) {
                return Result<std::vector<uint8_t>>(ErrorCode::InternalError,
                                                    "zlib deflate update failed");
            }
            const size_t produced = scratch.size() - impl_->z.zs.avail_out;
            out.insert(out.end(), scratch.data(), scratch.data() + produced);
        } while (impl_->z.zs.avail_out == 0);
        offset += step - impl_->z.zs.avail_in;
    }
    return out;
}

Result<std::vector<uint8_t>> StreamingSnapshotDeflater::finish(
    Sha256Digest &out_uncompressed_sha256,
    uint64_t &out_uncompressed_size) {
    if (!impl_ || !impl_->started) {
        return Result<std::vector<uint8_t>>(ErrorCode::InvalidState,
                                            "deflater not started");
    }
    crypto_hash_sha256_final(&impl_->sha, out_uncompressed_sha256.data());
    out_uncompressed_size = impl_->total_in;
    impl_->started = false;
    if (impl_->codec == CompressionCodec::Raw) {
        return std::vector<uint8_t>{};
    }
    std::vector<uint8_t> out;
    std::array<uint8_t, kScratchChunkBytes> scratch{};
    impl_->z.zs.next_in = nullptr;
    impl_->z.zs.avail_in = 0;
    int rc = Z_OK;
    do {
        impl_->z.zs.next_out = scratch.data();
        impl_->z.zs.avail_out = static_cast<uInt>(scratch.size());
        rc = deflate(&impl_->z.zs, Z_FINISH);
        if (rc != Z_OK && rc != Z_STREAM_END && rc != Z_BUF_ERROR) {
            return Result<std::vector<uint8_t>>(ErrorCode::InternalError,
                                                "zlib deflate finish failed");
        }
        const size_t produced = scratch.size() - impl_->z.zs.avail_out;
        out.insert(out.end(), scratch.data(), scratch.data() + produced);
    } while (rc != Z_STREAM_END);
    return out;
}

} // namespace ghostty_union::proto
