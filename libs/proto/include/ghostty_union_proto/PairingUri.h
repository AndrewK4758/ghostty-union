#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/Error.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::proto {

struct PairingUriPayload {
    std::string relay_url;
    SecureBytes admit_key;             // 32 raw bytes
    Key32 host_static_pubkey{};        // 32 raw bytes
    SecureBytes room_derivation_secret;// 32 raw bytes
    std::string host_name;             // 1..64 UTF-8 bytes, no control chars
    std::string direct_endpoint;       // optional host:port or [ipv6]:port
};

struct RelayUrlValidationOptions {
    bool allow_loopback_ws{false};
};

Result<void> validateRelayUrl(std::string_view relay_url,
                              RelayUrlValidationOptions options = {});

Result<void> validateDirectEndpoint(std::string_view endpoint);

Result<std::string> serializePairingUri(const PairingUriPayload &payload,
                                        RelayUrlValidationOptions options = {});

Result<PairingUriPayload> parsePairingUri(std::string_view uri,
                                          RelayUrlValidationOptions options = {});

inline constexpr bool isPairingUriExpired(uint64_t minted_utc_s,
                                          uint64_t now_utc_s,
                                          uint64_t ttl_s = kPairingUriTtlSeconds) noexcept {
    if (now_utc_s < minted_utc_s) {
        return true;
    }
    return (now_utc_s - minted_utc_s) >= ttl_s;
}

// Canonical bridge between 32B PairingUri admit_key and lowercase hex64 Bearer / relay.env.
Result<std::string> admitKeyToBearerHex(std::span<const uint8_t> admit_key_32);
Result<SecureBytes> admitKeyFromHex(std::string_view hex64);

struct DerivedRoom {
    uint64_t epoch{0};
    std::string room_id;     // 32 lowercase hex chars
    std::string room_token;  // 64 lowercase hex chars
};

inline constexpr uint64_t roomEpochForUtc(uint64_t utc_seconds) noexcept {
    return utc_seconds / kRoomEpochSeconds;
}

std::vector<uint64_t> roomSkewEpochs(uint64_t center_epoch);

inline constexpr bool shouldRotatePrepare(uint64_t utc_seconds,
                                          uint64_t current_epoch) noexcept {
    const uint64_t next_boundary = (current_epoch + 1u) * kRoomEpochSeconds;
    if (next_boundary < kRotatePrepareLeadSeconds) {
        return true;
    }
    return utc_seconds >= (next_boundary - kRotatePrepareLeadSeconds);
}

Result<DerivedRoom> deriveRoom(const Key32 &room_derivation_secret,
                               uint64_t epoch);

Result<RotatePrepareFrame> buildRotatePrepare(
    const Key32 &room_derivation_secret,
    uint64_t current_epoch);

Result<void> verifyRotatePrepare(const Key32 &room_derivation_secret,
                                 uint64_t current_epoch,
                                 const RotatePrepareFrame &frame,
                                 ProtocolEventCallback event_cb = {});

} // namespace ghostty_union::proto
