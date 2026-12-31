#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <list>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/Error.h"

namespace ghostty_union::proto {

struct SeqChunk {
    uint64_t seq{0};
    std::vector<uint8_t> bytes;
};

enum class ReplayStatus : uint8_t {
    UpToDate = 0,
    DeltasAvailable = 1,
    SnapshotRequired = 2,
};

struct ReplayResult {
    ReplayStatus status{ReplayStatus::SnapshotRequired};
    std::vector<SeqChunk> chunks;
    uint64_t latest_seq{0};
};

class SeqRingBuffer {
public:
    explicit SeqRingBuffer(size_t capacity_bytes = kDefaultSeqRingCapacityBytes);

    // Appends bytes and returns the monotonically assigned sequence number (>= 1).
    uint64_t append(std::span<const uint8_t> bytes);

    [[nodiscard]] bool canReplayFrom(uint64_t last_seen_seq) const noexcept;
    [[nodiscard]] ReplayResult replaySince(uint64_t last_seen_seq) const;

    [[nodiscard]] uint64_t latestSeq() const noexcept { return latest_seq_; }
    [[nodiscard]] uint64_t oldestBufferedSeq() const noexcept;
    [[nodiscard]] size_t bufferedBytes() const noexcept { return total_bytes_; }
    [[nodiscard]] size_t capacityBytes() const noexcept { return capacity_bytes_; }
    [[nodiscard]] size_t chunkCount() const noexcept { return entries_.size(); }

    void clear() noexcept;

private:
    size_t capacity_bytes_;
    size_t total_bytes_{0};
    uint64_t latest_seq_{0};
    bool has_evicted_{false};
    std::deque<SeqChunk> entries_;
};

struct InputDedupKey {
    std::string device_id;
    std::string client_instance_id;
    std::string pane_id;

    bool operator==(const InputDedupKey &other) const noexcept = default;
};

struct InputDedupKeyHash {
    size_t operator()(const InputDedupKey &k) const noexcept;
};

enum class InputDedupDecision : uint8_t {
    Accept = 0,
    Duplicate = 1,
    InvalidSeq = 2,
};

class InputDedupLedger {
public:
    explicit InputDedupLedger(size_t max_entries = kMaxDedupLedgerEntries);

    InputDedupDecision checkAndRecord(const InputDedupKey &key,
                                      uint64_t client_input_seq);

    [[nodiscard]] uint64_t lastAppliedSeq(const InputDedupKey &key) const noexcept;
    size_t removeDevice(std::string_view device_id);
    size_t removePane(std::string_view pane_id);
    void clear() noexcept;

    [[nodiscard]] size_t size() const noexcept { return map_.size(); }
    [[nodiscard]] size_t maxEntries() const noexcept { return max_entries_; }

private:
    struct Entry {
        InputDedupKey key;
        uint64_t last_applied_seq{0};
    };

    size_t max_entries_;
    std::list<Entry> lru_;
    std::unordered_map<InputDedupKey, std::list<Entry>::iterator, InputDedupKeyHash> map_;
};

} // namespace ghostty_union::proto
