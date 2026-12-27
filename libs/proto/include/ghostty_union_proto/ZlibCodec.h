#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/Error.h"

namespace ghostty_union::proto {

Result<std::vector<uint8_t>> compressBytes(std::span<const uint8_t> input,
                                           CompressionCodec codec,
                                           int level = -1);

Result<std::vector<uint8_t>> decompressSingleFrame(
    std::span<const uint8_t> input,
    uint8_t raw_codec,
    size_t max_output_bytes = kMaxDeltaInflatedBytes,
    ProtocolEventCallback event_cb = {});

class StreamingSnapshotInflater {
public:
    StreamingSnapshotInflater();
    StreamingSnapshotInflater(const StreamingSnapshotInflater &) = delete;
    StreamingSnapshotInflater &operator=(const StreamingSnapshotInflater &) = delete;
    StreamingSnapshotInflater(StreamingSnapshotInflater &&) noexcept;
    StreamingSnapshotInflater &operator=(StreamingSnapshotInflater &&) noexcept;
    ~StreamingSnapshotInflater();

    Result<void> begin(uint8_t raw_codec,
                       size_t max_output_bytes = kMaxSnapshotInflatedBytes,
                       ProtocolEventCallback event_cb = {});

    Result<void> feedChunk(std::span<const uint8_t> chunk);

    Result<std::vector<uint8_t>> finish(const Sha256Digest &expected_sha256,
                                        uint64_t expected_uncompressed_size);

    [[nodiscard]] size_t totalInflatedBytes() const noexcept;
    [[nodiscard]] bool isPoisoned() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class StreamingSnapshotDeflater {
public:
    StreamingSnapshotDeflater();
    StreamingSnapshotDeflater(const StreamingSnapshotDeflater &) = delete;
    StreamingSnapshotDeflater &operator=(const StreamingSnapshotDeflater &) = delete;
    StreamingSnapshotDeflater(StreamingSnapshotDeflater &&) noexcept;
    StreamingSnapshotDeflater &operator=(StreamingSnapshotDeflater &&) noexcept;
    ~StreamingSnapshotDeflater();

    Result<void> begin(CompressionCodec codec, int level = -1);
    Result<std::vector<uint8_t>> update(std::span<const uint8_t> input);
    Result<std::vector<uint8_t>> finish(Sha256Digest &out_uncompressed_sha256,
                                        uint64_t &out_uncompressed_size);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace ghostty_union::proto
