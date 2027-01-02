#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/Error.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::daemon {

struct ResolvedRemoteFile {
    std::string canonical_path;
    std::string filename;
    std::string mime_type;
    std::vector<uint8_t> bytes;
};

[[nodiscard]] std::string inferMimeTypeFromFilename(std::string_view filename);

// Resolves ~/, file://, optional :line[:col]/#L<line>, and relative paths against pane_cwd,
// enforces the hard secret deny-list on both requested and canonical paths, and reads regular
// files safely (O_NOFOLLOW + fstat on POSIX; FILE_TYPE_DISK on Windows) capped at 16 MiB.
proto::Result<ResolvedRemoteFile> resolveAndReadRemoteFile(std::string_view raw_path,
                                                           std::string_view pane_cwd);

// Pure deny-list check exposed for unit testing across POSIX and Windows path formats.
[[nodiscard]] bool isDeniedRemoteFilePath(std::string_view path,
                                          std::string_view home_dir = {});

class RemoteFileTransferManager {
public:
    static constexpr size_t kMaxActiveTransfersPerDevice = 2;
    static constexpr int64_t kTransferTimeoutSeconds = 60;

    proto::Result<proto::FileOfferFrame> startTransfer(std::string_view device_id,
                                                       uint64_t request_id,
                                                       std::string_view raw_path,
                                                       std::string_view pane_cwd,
                                                       int64_t now_utc_s);

    // Returns the next FileChunkFrame (or ErrorFrame on protocol/ownership violation),
    // or std::nullopt when Completed/Rejected cleaned up the transfer.
    std::optional<proto::FrameVariant> handleAck(std::string_view device_id,
                                                 const proto::FileAckFrame &ack,
                                                 int64_t now_utc_s);

    void pruneExpired(int64_t now_utc_s, int64_t ttl_s = kTransferTimeoutSeconds);
    void cancelTransfer(std::string_view transfer_id);
    void clearDevice(std::string_view device_id);
    [[nodiscard]] size_t activeTransferCount() const noexcept { return transfers_.size(); }

private:
    struct OutgoingTransfer {
        std::string device_id;
        std::string transfer_id;
        int64_t last_activity_utc_s{0};
        std::vector<std::vector<uint8_t>> chunks;
    };

    std::unordered_map<std::string, OutgoingTransfer> transfers_;
};

} // namespace ghostty_union::daemon
