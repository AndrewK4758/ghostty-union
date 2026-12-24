#include "relay_server.h"

#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sodium.h>
#include <sys/socket.h>
#include <unistd.h>

namespace ghostty_union::relay {
namespace {

constexpr int kRoomSendFlags =
#ifdef MSG_NOSIGNAL
    MSG_NOSIGNAL | MSG_DONTWAIT;
#else
    MSG_DONTWAIT;
#endif

constexpr std::string_view kHttp400 =
    "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
constexpr std::string_view kHttp403 =
    "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
constexpr std::string_view kHttp503 =
    "HTTP/1.1 503 Service Unavailable\r\nRetry-After: 5\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";

} // namespace

size_t RelayServer::activeRoomCount() const noexcept {
    size_t count = 0;
    for (const auto& r : rooms_) {
        if (r.active) ++count;
    }
    return count;
}

int RelayServer::allocateHeaderSlot() noexcept {
    for (size_t i = 0; i < header_in_use_.size(); ++i) {
        if (!header_in_use_[i]) {
            header_in_use_[i] = true;
            return static_cast<int>(i);
        }
    }
    return -1;
}

void RelayServer::releaseHeaderSlot(int slot) noexcept {
    if (slot >= 0 && static_cast<size_t>(slot) < header_bufs_.size()) {
        sodium_memzero(header_bufs_[slot].data(), header_bufs_[slot].size());
        header_in_use_[slot] = false;
    }
}

int RelayServer::allocateConnSlot(ConnState initial_state) noexcept {
    for (size_t i = 0; i < conns_.size(); ++i) {
        if (conns_[i].state == ConnState::Free) {
            conns_[i].state = initial_state;
            return static_cast<int>(i);
        }
    }
    return -1;
}

size_t RelayServer::preUpgradeCount() const noexcept {
    size_t n = 0;
    for (const auto& c : conns_) {
        if (c.state == ConnState::PreUpgrade) ++n;
    }
    return n;
}

void RelayServer::handleUpgradeRequest(int conn_idx, const ParsedRequest& req) {
    char prefix[kRoomPrefixLen + 1]{};
    std::memcpy(prefix, req.room_id.data(), kRoomPrefixLen);
    char resp[256];
    size_t resp_len = 0;
    const std::string_view key_sv(req.ws_key.data(), req.ws_key.size());
    const int64_t now = nowMs();

    int r = findRoom(req.room_id);
    if (r >= 0) {
        if (sodium_memcmp(req.token_sha256.data(), rooms_[r].token_sha256.data(), 32) != 0) {
            logger_.emit("handoff.auth.rejected", "UNSOUND_CONDITION", "room_token_mismatch",
                         403, 0, prefix, roleToString(req.role));
            sendRawHttpAndClose(conn_idx, kHttp403);
            return;
        }
        if (!buildWsUpgradeResponse(key_sv, resp, resp_len)) {
            sendRawHttpAndClose(conn_idx, kHttp400);
            return;
        }
        int& slot_ref = (req.role == PeerRole::Host) ? rooms_[r].host_conn : rooms_[r].client_conn;
        if (slot_ref >= 0) {
            const int old_idx = slot_ref;
            slot_ref = -1;
            conns_[old_idx].room_slot = -1;
            logger_.emit("relay.peer.role_replaced", "RULE_DIVERGENCE", "role_replaced",
                         0, kWsCloseRoleReplaced, prefix, roleToString(req.role));
            beginWsClose(old_idx, kWsCloseRoleReplaced, "role_replaced");
        }
        slot_ref = conn_idx;
        rooms_[r].single_peer_since_ms =
            (rooms_[r].host_conn >= 0 && rooms_[r].client_conn >= 0) ? 0 : now;
    } else {
        r = findFreeRoom();
        if (r < 0) {
            logger_.emit("relay.rooms.full", "BOUNDARY_FAULT", "max_rooms_reached", 503);
            sendRawHttpAndClose(conn_idx, kHttp503);
            return;
        }
        if (!buildWsUpgradeResponse(key_sv, resp, resp_len)) {
            sendRawHttpAndClose(conn_idx, kHttp400);
            return;
        }
        auto& room = rooms_[r];
        room.active = true;
        room.room_id = req.room_id;
        room.token_sha256 = req.token_sha256;
        room.host_conn = (req.role == PeerRole::Host) ? conn_idx : -1;
        room.client_conn = (req.role == PeerRole::Client) ? conn_idx : -1;
        room.created_at_ms = now;
        room.single_peer_since_ms = now;
    }

    auto& c = conns_[conn_idx];
    c.state = ConnState::Upgraded;
    c.room_slot = r;
    c.role = req.role;
    std::memcpy(c.room_prefix, prefix, sizeof(prefix));
    c.decoder.reset();
    std::vector<uint8_t> http_101(resp, resp + resp_len);
    enqueueFrame(conn_idx, std::move(http_101), true);
    if (conns_[conn_idx].state == ConnState::Upgraded) {
        logger_.emit("relay.peer.connected", {}, {}, 101, 0, c.room_prefix, roleToString(c.role));
    }
}

void RelayServer::sendRawHttpAndClose(int conn_idx, std::string_view response) {
    auto& c = conns_[conn_idx];
    clearSendQueue(c);
    c.state = ConnState::Closing;
    c.is_ws_close = false;
    c.close_deadline_ms = nowMs() + kCloseFlushDeadlineMs;
    c.static_resp = response.data();
    c.static_resp_len = response.size();
    c.static_resp_off = 0;
    handleWritable(conn_idx);
}

void RelayServer::enqueueFrame(int conn_idx, std::vector<uint8_t> frame, bool is_control_close) {
    auto& c = conns_[conn_idx];
    if (c.state == ConnState::Free || (c.state == ConnState::Closing && !is_control_close)) {
        return;
    }
    if (!is_control_close) {
        if (c.send_queue_bytes >= kMaxSendQueueBytes ||
            frame.size() > kMaxSendQueueBytes - c.send_queue_bytes ||
            global_send_queue_bytes_ >= kMaxGlobalSendQueueBytes ||
            frame.size() > kMaxGlobalSendQueueBytes - global_send_queue_bytes_) {
            logger_.emit("relay.client.slow_reader_closed", "BOUNDARY_FAULT", "send_queue_full",
                         0, kWsCloseSlowReader, c.room_prefix, roleToString(c.role));
            beginWsClose(conn_idx, kWsCloseSlowReader, "slow_reader");
            return;
        }
    }
    const size_t sz = frame.size();
    c.send_queue.push_back({std::move(frame)});
    c.send_queue_bytes += sz;
    global_send_queue_bytes_ += sz;
    handleWritable(conn_idx);
}

void RelayServer::detachFromRoom(int conn_idx, int64_t now_ms) noexcept {
    auto& c = conns_[conn_idx];
    const int r = c.room_slot;
    if (r < 0) return;
    c.room_slot = -1;
    auto& room = rooms_[r];
    if (room.host_conn == conn_idx) room.host_conn = -1;
    if (room.client_conn == conn_idx) room.client_conn = -1;
    if (room.host_conn < 0 && room.client_conn < 0) {
        sodium_memzero(room.token_sha256.data(), room.token_sha256.size());
        room.active = false;
        room.created_at_ms = 0;
        room.single_peer_since_ms = 0;
    } else {
        room.single_peer_since_ms = now_ms;
    }
}

void RelayServer::beginWsClose(int conn_idx, uint16_t code, std::string_view reason) {
    auto& c = conns_[conn_idx];
    if (c.state == ConnState::Free || c.state == ConnState::Closing) return;
    detachFromRoom(conn_idx, nowMs());
    if (c.in_flight_frame_offset > 0) {
        // Never splice WS Close bytes into a partially written frame.
        closeConnNow(conn_idx);
        return;
    }
    clearSendQueue(c);
    c.state = ConnState::Closing;
    c.is_ws_close = true;
    c.close_deadline_ms = nowMs() + kCloseFlushDeadlineMs;
    enqueueFrame(conn_idx, encodeWsCloseFrame(code, reason), true);
}

void RelayServer::clearSendQueue(Connection& c) noexcept {
    global_send_queue_bytes_ -= c.send_queue_bytes;
    c.send_queue.clear();
    c.send_queue_bytes = 0;
    c.in_flight_frame_offset = 0;
    c.static_resp = nullptr;
    c.static_resp_len = 0;
    c.static_resp_off = 0;
}

void RelayServer::closeConnNow(int conn_idx) noexcept {
    auto& c = conns_[conn_idx];
    if (c.state == ConnState::Free) return;
    const bool was_upgraded = (c.state == ConnState::Upgraded);
    detachFromRoom(conn_idx, nowMs());
    if (c.header_slot >= 0) {
        releaseHeaderSlot(c.header_slot);
        c.header_slot = -1;
    }
    clearSendQueue(c);
    c.decoder.reset();
    if (c.fd >= 0) {
        ::close(c.fd);
        c.fd = -1;
    }
    if (was_upgraded) {
        logger_.emit("relay.peer.disconnected", {}, {}, 0, 0, c.room_prefix, roleToString(c.role));
    }
    c.room_prefix[0] = '\0';
    c.header_len = 0;
    c.accept_time_ms = 0;
    c.close_deadline_ms = 0;
    c.is_ws_close = false;
    c.state = ConnState::Free;
}

void RelayServer::sweepTimers(int64_t now_ms) {
    for (size_t i = 0; i < conns_.size(); ++i) {
        const auto& c = conns_[i];
        if (c.state == ConnState::PreUpgrade && now_ms - c.accept_time_ms >= kHttpHeaderTimeoutMs) {
            closeConnNow(static_cast<int>(i));
        } else if (c.state == ConnState::Closing && now_ms >= c.close_deadline_ms) {
            closeConnNow(static_cast<int>(i));
        }
    }
    const int64_t idle_limit_ms = config_.idle_unmatched_seconds * 1000;
    for (size_t r = 0; r < config_.max_rooms; ++r) {
        const auto& room = rooms_[r];
        if (!room.active) continue;
        const bool has_host = room.host_conn >= 0;
        const bool has_client = room.client_conn >= 0;
        if (has_host != has_client && room.single_peer_since_ms > 0 &&
            now_ms - room.single_peer_since_ms >= idle_limit_ms) {
            char prefix[kRoomPrefixLen + 1]{};
            std::memcpy(prefix, room.room_id.data(), kRoomPrefixLen);
            logger_.emit("relay.room.reaped", {}, "idle_unmatched", 0, 0, prefix);
            const int lone_idx = has_host ? room.host_conn : room.client_conn;
            beginWsClose(lone_idx, kWsCloseNormal, "idle_timeout");
        }
    }
}

void RelayServer::handleWritable(int conn_idx) {
    auto& c = conns_[conn_idx];
    while (c.static_resp != nullptr) {
        const size_t rem = c.static_resp_len - c.static_resp_off;
        const ssize_t n = ::send(c.fd, c.static_resp + c.static_resp_off, rem, kRoomSendFlags);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;
            closeConnNow(conn_idx);
            return;
        }
        c.static_resp_off += static_cast<size_t>(n);
        if (c.static_resp_off == c.static_resp_len) {
            c.static_resp = nullptr;
            c.static_resp_len = 0;
            c.static_resp_off = 0;
        }
    }
    while (!c.send_queue.empty()) {
        const auto& front = c.send_queue.front().bytes;
        const size_t rem = front.size() - c.in_flight_frame_offset;
        const ssize_t n = ::send(c.fd, front.data() + c.in_flight_frame_offset, rem, kRoomSendFlags);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;
            closeConnNow(conn_idx);
            return;
        }
        c.in_flight_frame_offset += static_cast<size_t>(n);
        c.send_queue_bytes -= static_cast<size_t>(n);
        global_send_queue_bytes_ -= static_cast<size_t>(n);
        if (c.in_flight_frame_offset == front.size()) {
            c.send_queue.pop_front();
            c.in_flight_frame_offset = 0;
        }
    }
    if (c.state == ConnState::Closing) {
        if (c.is_ws_close) {
            (void)::shutdown(c.fd, SHUT_WR);
        } else {
            closeConnNow(conn_idx);
        }
    }
}

void RelayServer::drainShutdown() {
    for (size_t i = 0; i < conns_.size(); ++i) {
        if (conns_[i].state == ConnState::Upgraded) {
            beginWsClose(static_cast<int>(i), kWsCloseGoingAway, "server_shutdown");
        }
    }
    const int64_t drain_end = nowMs() + kShutdownDrainMs;
    std::vector<pollfd> pfds;
    std::vector<int> pfd_to_conn;
    pfds.reserve(kMaxTotalConnections);
    pfd_to_conn.reserve(kMaxTotalConnections);
    while (nowMs() < drain_end) {
        pfds.clear();
        pfd_to_conn.clear();
        for (size_t i = 0; i < conns_.size(); ++i) {
            if (conns_[i].state == ConnState::Closing &&
                (conns_[i].static_resp != nullptr || !conns_[i].send_queue.empty())) {
                pfds.push_back({conns_[i].fd, POLLOUT, 0});
                pfd_to_conn.push_back(static_cast<int>(i));
            }
        }
        if (pfds.empty()) break;
        const int wait_ms = static_cast<int>(drain_end - nowMs());
        if (::poll(pfds.data(), static_cast<nfds_t>(pfds.size()), wait_ms > 0 ? wait_ms : 1) <= 0) break;
        for (size_t k = 0; k < pfds.size(); ++k) {
            const int idx = pfd_to_conn[k];
            if (pfds[k].revents & (POLLERR | POLLNVAL)) closeConnNow(idx);
            else if (pfds[k].revents & POLLOUT) handleWritable(idx);
        }
    }
}

int RelayServer::findRoom(const std::array<char, kRoomIdHexLen>& room_id) const noexcept {
    for (size_t i = 0; i < config_.max_rooms; ++i) {
        if (rooms_[i].active && std::memcmp(rooms_[i].room_id.data(), room_id.data(), kRoomIdHexLen) == 0) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int RelayServer::findFreeRoom() const noexcept {
    for (size_t i = 0; i < config_.max_rooms; ++i) {
        if (!rooms_[i].active) return static_cast<int>(i);
    }
    return -1;
}

} // namespace ghostty_union::relay
