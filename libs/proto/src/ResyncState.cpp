#include "ghostty_union_proto/ResyncState.h"

#include <functional>

namespace ghostty_union::proto {

SeqRingBuffer::SeqRingBuffer(size_t capacity_bytes)
    : capacity_bytes_(capacity_bytes > 0 ? capacity_bytes
                                         : kDefaultSeqRingCapacityBytes) {}

uint64_t SeqRingBuffer::append(std::span<const uint8_t> bytes) {
    const uint64_t next_seq = ++latest_seq_;
    if (bytes.size() > capacity_bytes_) {
        entries_.clear();
        total_bytes_ = 0;
        has_evicted_ = true;
        return next_seq;
    }

    while (!entries_.empty() && total_bytes_ + bytes.size() > capacity_bytes_) {
        total_bytes_ -= entries_.front().bytes.size();
        entries_.pop_front();
        has_evicted_ = true;
    }

    SeqChunk chunk;
    chunk.seq = next_seq;
    chunk.bytes.assign(bytes.begin(), bytes.end());
    total_bytes_ += chunk.bytes.size();
    entries_.push_back(std::move(chunk));
    return next_seq;
}

bool SeqRingBuffer::canReplayFrom(uint64_t last_seen_seq) const noexcept {
    if (last_seen_seq > latest_seq_) {
        return false;
    }
    if (last_seen_seq == latest_seq_) {
        return true;
    }
    if (entries_.empty()) {
        return false;
    }
    return (last_seen_seq + 1u) >= entries_.front().seq;
}

ReplayResult SeqRingBuffer::replaySince(uint64_t last_seen_seq) const {
    ReplayResult res;
    res.latest_seq = latest_seq_;
    if (last_seen_seq > latest_seq_) {
        res.status = ReplayStatus::SnapshotRequired;
        return res;
    }
    if (last_seen_seq == latest_seq_) {
        res.status = ReplayStatus::UpToDate;
        return res;
    }
    if (!canReplayFrom(last_seen_seq)) {
        res.status = ReplayStatus::SnapshotRequired;
        return res;
    }

    res.status = ReplayStatus::DeltasAvailable;
    for (const auto &entry : entries_) {
        if (entry.seq > last_seen_seq) {
            res.chunks.push_back(entry);
        }
    }
    return res;
}

uint64_t SeqRingBuffer::oldestBufferedSeq() const noexcept {
    return entries_.empty() ? 0u : entries_.front().seq;
}

void SeqRingBuffer::clear() noexcept {
    entries_.clear();
    total_bytes_ = 0;
    latest_seq_ = 0;
    has_evicted_ = false;
}

size_t InputDedupKeyHash::operator()(const InputDedupKey &k) const noexcept {
    const size_t h1 = std::hash<std::string>{}(k.device_id);
    const size_t h2 = std::hash<std::string>{}(k.client_instance_id);
    const size_t h3 = std::hash<std::string>{}(k.pane_id);
    size_t seed = h1;
    seed ^= h2 + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2);
    seed ^= h3 + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2);
    return seed;
}

InputDedupLedger::InputDedupLedger(size_t max_entries)
    : max_entries_(max_entries > 0 ? max_entries : kMaxDedupLedgerEntries) {}

InputDedupDecision InputDedupLedger::checkAndRecord(const InputDedupKey &key,
                                                    uint64_t client_input_seq) {
    if (client_input_seq == 0) {
        return InputDedupDecision::InvalidSeq;
    }

    auto it = map_.find(key);
    if (it != map_.end()) {
        lru_.splice(lru_.begin(), lru_, it->second);
        if (client_input_seq <= it->second->last_applied_seq) {
            return InputDedupDecision::Duplicate;
        }
        it->second->last_applied_seq = client_input_seq;
        return InputDedupDecision::Accept;
    }

    while (map_.size() >= max_entries_ && !lru_.empty()) {
        map_.erase(lru_.back().key);
        lru_.pop_back();
    }

    lru_.push_front(Entry{key, client_input_seq});
    map_.emplace(lru_.front().key, lru_.begin());
    return InputDedupDecision::Accept;
}

uint64_t InputDedupLedger::lastAppliedSeq(const InputDedupKey &key) const noexcept {
    const auto it = map_.find(key);
    return (it == map_.end()) ? 0u : it->second->last_applied_seq;
}

size_t InputDedupLedger::removeDevice(std::string_view device_id) {
    size_t removed = 0;
    for (auto it = lru_.begin(); it != lru_.end(); ) {
        if (it->key.device_id == device_id) {
            map_.erase(it->key);
            it = lru_.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    return removed;
}

size_t InputDedupLedger::removePane(std::string_view pane_id) {
    size_t removed = 0;
    for (auto it = lru_.begin(); it != lru_.end(); ) {
        if (it->key.pane_id == pane_id) {
            map_.erase(it->key);
            it = lru_.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    return removed;
}

void InputDedupLedger::clear() noexcept {
    map_.clear();
    lru_.clear();
}

} // namespace ghostty_union::proto
