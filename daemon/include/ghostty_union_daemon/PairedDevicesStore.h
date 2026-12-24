#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/Error.h"

namespace ghostty_union::daemon {

inline constexpr std::string_view kReservedDesktopDeviceId = "desktop";
inline constexpr size_t kMaxPairedDevicesFileBytes = 2u * 1024u * 1024u;
inline constexpr size_t kMaxPairedDevicesCount = 64;
inline constexpr size_t kMaxRelayEnvFileBytes = 64u * 1024u;

bool isReservedDesktopDeviceId(std::string_view device_id) noexcept;

struct PairedDeviceRecord {
    std::string device_id;
    std::string device_name;
    proto::Key32 static_pubkey{};
    proto::Key32 room_derivation_secret{};
    std::string relay_url;
    std::string paired_at_utc;

    PairedDeviceRecord() = default;
    PairedDeviceRecord(const PairedDeviceRecord &) = default;
    PairedDeviceRecord &operator=(const PairedDeviceRecord &) = default;
    PairedDeviceRecord(PairedDeviceRecord &&other) noexcept;
    PairedDeviceRecord &operator=(PairedDeviceRecord &&other) noexcept;
    ~PairedDeviceRecord();

    void wipeSecrets() noexcept;
};

struct PairedDevicesSnapshot {
    uint32_t version{1};
    uint64_t revision{0};
    std::vector<PairedDeviceRecord> devices;

    [[nodiscard]] const PairedDeviceRecord *findById(
        std::string_view device_id) const noexcept;
    [[nodiscard]] const PairedDeviceRecord *findByPubkey(
        const proto::Key32 &pubkey) const noexcept;
};

struct RelayEnvConfig {
    std::string relay_url;
    proto::SecureBytes admission_key; // 32 raw bytes

    [[nodiscard]] bool valid() const noexcept {
        return !relay_url.empty() && admission_key.size() == proto::kAdmitKeyBytes;
    }
};

// Strictly read-only parser for paired-devices.json v1 (Desktop is sole writer).
// Returns empty snapshot when file does not exist; fails closed on insecure mode,
// symlink, >2 MiB size, reserved "desktop" device_id, or corrupt JSON.
proto::Result<PairedDevicesSnapshot> loadPairedDevicesReadOnly(
    std::string_view path,
    bool allow_loopback_ws = false);

// Strictly read-only parser for 0600 relay.env (prefers GHOSTTY_UNION_RELAY_*
// with fallback to RELAY_*; validates wss:// and strict 64-char hex admission key).
// Returns std::nullopt when absent (ENOENT); fails closed on insecure mode, symlink, or invalid content.
proto::Result<std::optional<RelayEnvConfig>> loadRelayEnvReadOnly(
    std::string_view path,
    bool allow_loopback_ws = false);

// Loads or atomically generates daemon-owned 0600 host X25519 identity key.
proto::Result<proto::X25519Keypair> loadOrCreateHostIdentityKey(
    std::string_view path);

} // namespace ghostty_union::daemon
