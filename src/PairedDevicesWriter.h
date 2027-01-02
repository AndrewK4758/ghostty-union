#pragma once

#include <QList>
#include <QString>

#include <cstdint>
#include <optional>
#include <string>

#include "ghostty_union_proto/CryptoUtil.h"

namespace GhosttyUnionHandoff {

namespace Detail {
void logHandoffStoreFailure(const char *reason);
void wipeQString(QString &s) noexcept;
} // namespace Detail

class DaemonIpcClient;

struct PairedDeviceEntry {
    QString deviceId;
    QString deviceName;
    QString staticPubkeyB64url;
    QString roomSecretB64url;
    QString relayUrl;
    QString pairedAtUtc;

    void wipeSecrets() noexcept;
};

struct PairedDevicesDoc {
    uint32_t version = 1;
    uint64_t revision = 0;
    QList<PairedDeviceEntry> devices;

    void wipeSecrets() noexcept;
};

struct RelayEnvSecret {
    QString relayUrl;
    ghostty_union::proto::SecureBytes admissionKey; // 32 raw bytes

    RelayEnvSecret() = default;
    RelayEnvSecret(RelayEnvSecret &&other) noexcept = default;
    RelayEnvSecret &operator=(RelayEnvSecret &&other) noexcept = default;
    RelayEnvSecret(const RelayEnvSecret &) = delete;
    RelayEnvSecret &operator=(const RelayEnvSecret &) = delete;
    ~RelayEnvSecret();

    [[nodiscard]] bool isValid() const noexcept {
        return admissionKey.size() == 32;
    }
    void wipe() noexcept;
};

struct PairedStoreResult {
    bool ok = false;
    uint64_t revision = 0;
    QString error;
    QStringList supersededDeviceIds;
};

struct RelayEnvLoadResult {
    bool ok = false;
    bool missing = false;
    RelayEnvSecret secret;
    QString error;
};

[[nodiscard]] QString resolveDefaultConfigDir();
[[nodiscard]] QString resolvePairedDevicesPath(const QString &overridePath = {});
[[nodiscard]] QString resolveRelayEnvPath(const QString &overridePath = {});
[[nodiscard]] QString resolveDaemonSocketPath(const QString &overridePath = {});

/**
 * Strictly read-only loader for 0600, non-symlink, owner-owned relay.env.
 * Prefers GHOSTTY_UNION_RELAY_ADMISSION_KEY / GHOSTTY_UNION_RELAY_URL with
 * fallback to RELAY_ADMISSION_KEY / RELAY_URL. Never logs secret values.
 */
[[nodiscard]] RelayEnvLoadResult loadRelayEnvStrict(const QString &overridePath = {},
                                                    bool allowLoopbackWs = false);

/**
 * Sole writer for paired-devices.json v1 using a 0700 parent directory,
 * symlink refusal (lstat), QLockFile, bounded <= 2 MiB read, post-lock
 * revision increment, and pre-write POSIX 0600 QSaveFile.
 */
class PairedDevicesWriter {
public:
    explicit PairedDevicesWriter(QString pathOverride = {}, bool allowLoopbackWs = false);

    [[nodiscard]] QString resolvedPath() const;
    [[nodiscard]] PairedDevicesDoc loadDevices(bool *okOut = nullptr,
                                               QString *errorOut = nullptr,
                                               bool *corruptOut = nullptr) const;
    [[nodiscard]] QList<PairedDeviceEntry> listDevicesPublic(bool *okOut = nullptr,
                                                             QString *errorOut = nullptr) const;

    PairedStoreResult commitPairedDevice(const PairedDeviceEntry &entry,
                                         DaemonIpcClient *ipcClient = nullptr);

    /**
     * Atomically removes ONLY `deviceId` from paired-devices.json AND ALWAYS
     * dispatches LOCAL_PAIR_CONTROL RevokeDevice over Local IPC (never ReloadDevices
     * alone) so ghostty-uniond closes the room, purges dedup, and releases leases.
     */
    PairedStoreResult revokeDevice(const QString &deviceId,
                                   DaemonIpcClient *ipcClient = nullptr);

private:
    QString m_pathOverride;
    bool m_allowLoopbackWs = false;
};

} // namespace GhosttyUnionHandoff
