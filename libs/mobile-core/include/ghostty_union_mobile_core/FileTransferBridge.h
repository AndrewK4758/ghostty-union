#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/WireFrames.h"
#include "ghostty_union_proto/ZlibCodec.h"

namespace ghostty_union::mobile_core {

struct CompletedRemoteFile {
    std::string transfer_id;
    uint64_t request_id{0};
    std::string filename;
    std::string mime_type;
    std::vector<uint8_t> bytes;
};

struct FileChunkStepResult {
    proto::FileAckFrame ack;
    std::optional<CompletedRemoteFile> completed;
    uint64_t received_compressed_bytes{0};
    uint64_t expected_uncompressed_bytes{0};
};

// Pure sans-I/O receiver for ack-paced desktop-to-phone file transfers (0x13..0x15).
class MobileFileReceiver {
public:
    static constexpr size_t kMaxConcurrentTransfers = 2;

    MobileFileReceiver() = default;
    MobileFileReceiver(const MobileFileReceiver &) = delete;
    MobileFileReceiver &operator=(const MobileFileReceiver &) = delete;
    ~MobileFileReceiver() = default;

    proto::FileAckFrame handleOffer(const proto::FileOfferFrame &offer);
    FileChunkStepResult handleChunk(const proto::FileChunkFrame &chunk);

    void cancel(std::string_view transfer_id);
    void resetAll() noexcept;

    [[nodiscard]] size_t activeTransferCount() const noexcept { return active_.size(); }

private:
    struct ActiveTransfer {
        std::string transfer_id;
        uint64_t request_id{0};
        std::string filename;
        std::string mime_type;
        uint64_t uncompressed_size{0};
        uint64_t received_compressed_bytes{0};
        uint32_t expected_chunk_index{0};
        proto::Sha256Digest expected_sha256{};
        proto::StreamingSnapshotInflater inflater;
    };

    std::vector<ActiveTransfer> active_;
};

} // namespace ghostty_union::mobile_core
