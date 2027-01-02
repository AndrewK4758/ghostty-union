#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "ghostty_union_daemon/DaemonLog.h"
#include "ghostty_union_proto/Error.h"

namespace ghostty_union::daemon {

struct LocalIpcPollEntry {
    int fd{-1};
    bool want_write{false};
};

class LocalIpcTxQueue {
public:
    bool enqueue(std::vector<uint8_t> bytes, size_t max_queued_bytes) {
        if (queued_bytes_ + bytes.size() > max_queued_bytes) return false;
        queued_bytes_ += bytes.size();
        queue_.push_back(std::move(bytes));
        return true;
    }

    [[nodiscard]] bool empty() const noexcept { return queue_.empty(); }
    [[nodiscard]] size_t queuedBytes() const noexcept { return queued_bytes_; }
    [[nodiscard]] const uint8_t *frontData() const noexcept {
        return queue_.empty() ? nullptr : queue_.front().data() + front_off_;
    }
    [[nodiscard]] size_t frontRemaining() const noexcept {
        return queue_.empty() ? 0 : queue_.front().size() - front_off_;
    }

    void consume(size_t count) noexcept {
        size_t rem = count;
        while (rem > 0 && !queue_.empty()) {
            const size_t avail = queue_.front().size() - front_off_;
            const size_t take = std::min(rem, avail);
            front_off_ += take;
            queued_bytes_ -= take;
            rem -= take;
            if (front_off_ >= queue_.front().size()) {
                queue_.pop_front();
                front_off_ = 0;
            }
        }
    }

    void clear() noexcept {
        queue_.clear();
        front_off_ = 0;
        queued_bytes_ = 0;
    }

private:
    std::deque<std::vector<uint8_t>> queue_;
    size_t front_off_{0};
    size_t queued_bytes_{0};
};

class ILocalIpcBackend {
public:
    struct Callbacks {
        std::function<bool(int peer_fd)> verify_peer_uid;
        std::function<void(uint64_t client_id)> on_client_connected;
        std::function<void(uint64_t client_id, std::span<const uint8_t> bytes)> on_client_bytes;
        std::function<void(uint64_t client_id)> on_client_disconnected;
    };

    virtual ~ILocalIpcBackend() = default;

    virtual void setCallbacks(Callbacks callbacks) = 0;
    virtual proto::Result<void> listen(std::string_view endpoint_path) = 0;
    virtual void close() noexcept = 0;
    [[nodiscard]] virtual bool isListening() const noexcept = 0;
    [[nodiscard]] virtual const std::string &endpointPath() const noexcept = 0;
    [[nodiscard]] virtual std::vector<LocalIpcPollEntry> pollEntries() const = 0;

    virtual void acceptPending(size_t current_clients, size_t max_clients) = 0;
    virtual void serviceReadyFds(const std::unordered_map<int, short> &revents) = 0;
    virtual void serviceWait(int timeout_ms) = 0;

    virtual bool enqueueWrite(uint64_t client_id, std::vector<uint8_t> bytes) = 0;
    // Silent OS teardown invoked by LocalIpcServer; must NOT re-invoke on_client_disconnected.
    virtual void dropClient(uint64_t client_id) = 0;
};

std::unique_ptr<ILocalIpcBackend> createPlatformLocalIpcBackend(const DaemonLogger *logger);

} // namespace ghostty_union::daemon
