#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include "ghostty_union_proto/Constants.h"

namespace ghostty_union::relay {

inline constexpr uint16_t kDefaultPort = 8080;
inline constexpr size_t kMaxRooms = 256;
inline constexpr size_t kMaxUpgradedConnections = kMaxRooms * 2;
inline constexpr size_t kMaxPreUpgradeConnections = 64;
inline constexpr size_t kMaxTotalConnections = kMaxUpgradedConnections + kMaxPreUpgradeConnections;

inline constexpr size_t kMaxHttpHeaderBytes = 8192;
inline constexpr int64_t kHttpHeaderTimeoutMs = 10000;
inline constexpr int64_t kCloseFlushDeadlineMs = 1000;
inline constexpr int64_t kShutdownDrainMs = 250;
inline constexpr size_t kMaxReadsPerPollTurn = 4;
inline constexpr int kPollTimeoutMs = 250;

inline constexpr size_t kAdmissionKeyHexLen = 64;
inline constexpr size_t kRoomIdHexLen = 32;
inline constexpr size_t kRoomTokenHexLen = 64;
inline constexpr size_t kRoomPrefixLen = 8;

inline constexpr size_t kMaxWsBinaryPayloadBytes = proto::kRelayMaxOuterWsBytes; // 1 MiB + 64 B headroom
inline constexpr size_t kMaxWsControlPayloadBytes = proto::kMaxWsControlPayloadBytes;
inline constexpr size_t kMaxSendQueueBytes = 4u * 1024u * 1024u;        // 4 MiB per socket
inline constexpr size_t kMaxGlobalSendQueueBytes = 64u * 1024u * 1024u; // 64 MiB global
inline constexpr size_t kBufferShrinkThresholdBytes = 64u * 1024u;      // 64 KiB

inline constexpr int64_t kDefaultIdleUnmatchedSeconds = 300;
inline constexpr int64_t kMinIdleUnmatchedSeconds = 1;
inline constexpr int64_t kMaxIdleUnmatchedSeconds = 3600;

using proto::kWsCloseGoingAway;
using proto::kWsCloseMessageTooBig;
using proto::kWsCloseNormal;
using proto::kWsCloseProtocolError;
using proto::kWsCloseRoleReplaced;
using proto::kWsCloseSlowReader;
using proto::kWsCloseUnsupportedData;

enum class PeerRole : uint8_t {
    Host = 0,
    Client = 1,
};

inline constexpr std::string_view roleToString(PeerRole role) noexcept {
    return role == PeerRole::Host ? "host" : "client";
}

struct RelayConfig {
    std::string bind_host = "0.0.0.0";
    uint16_t port = kDefaultPort;
    std::string admission_key; // exact 64 lowercase hex chars
    int64_t idle_unmatched_seconds = kDefaultIdleUnmatchedSeconds;
    size_t max_rooms = kMaxRooms;
};

using ClockFn = std::function<int64_t()>;
using LogSinkFn = std::function<void(std::string_view)>;

bool isLowerHex(std::string_view sv, size_t expected_len) noexcept;
int64_t monotonicNowMs() noexcept;
void wipeString(std::string& s) noexcept;

} // namespace ghostty_union::relay
