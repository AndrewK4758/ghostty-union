#pragma once

#include "AppConfig.h"

#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <memory>
#include <optional>

namespace GhosttyUnionHandoff {

class DaemonBackedSession;
class DaemonIpcClient;
class PairedDevicesWriter;

struct PairedDeviceDisplayItem {
    QString deviceId;
    QString deviceName;
    QString relayUrl;
    QString pairedAtUtc;
};

struct PairingStartResult {
    bool ok = false;
    QString error;
    QString relayUrl;
    QString hostName;
};

/**
 * Coordinates desktop mobile-handoff lifecycle between MainWindow, config hot-reload,
 * the Local IPC daemon client, and the sole-writer paired-devices.json store.
 * Compiles cleanly with GHOSTTY_UNION_HAS_HANDOFF=0 (packaged builds).
 */
class MobileHandoffController final : public QObject {
    Q_OBJECT

public:
    explicit MobileHandoffController(QString socketPathOverride = {},
                                     QString pairedDevicesPathOverride = {},
                                     QString relayEnvPathOverride = {},
                                     bool allowLoopbackWs = false,
                                     QObject *parent = nullptr);
    ~MobileHandoffController() override;

    [[nodiscard]] static bool isCompiledWithHandoff() noexcept;
    [[nodiscard]] bool isDaemonEnabled() const noexcept;
    [[nodiscard]] bool isDaemonConnected() const;
    [[nodiscard]] bool isHandoffActive() const noexcept { return m_handoffActive; }
    void setHandoffOwner(QObject *owner) noexcept;
    [[nodiscard]] QObject *handoffOwner() const noexcept;
    void clearHandoffOwnerIf(QObject *owner) noexcept;
    [[nodiscard]] QString activeRelayUrl() const;
    [[nodiscard]] QString localHostDisplayName() const;

    void applyConfig(const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config);
    [[nodiscard]] bool hasPairedDevices() const;
    [[nodiscard]] QList<PairedDeviceDisplayItem> listPairedDevices(QString *errorOut = nullptr) const;
    [[nodiscard]] QString deviceNameForId(const QString &deviceId) const;

    PairingStartResult startPairing(const QString &deviceName = {});
    void cancelPairing();
    bool revokeDevice(const QString &deviceId, QString *errorOut = nullptr);
    bool startHandoff(const QString &targetDeviceId = {}, QString *errorOut = nullptr);
    bool stopHandoff(const QString &targetDeviceId = {});
    bool sendFileToPhone(const QString &filePath,
                         const QString &targetDeviceId = {},
                         QString *errorOut = nullptr);

    [[nodiscard]] DaemonBackedSession *createSession(const QString &paneId = {}, QObject *parent = nullptr);
    [[nodiscard]] DaemonIpcClient *ipcClient() const { return m_ipc; }
    [[nodiscard]] bool shouldSkipStartupHistoryPrune() const;
    [[nodiscard]] QStringList activeDaemonPaneIds() const;
    [[nodiscard]] std::optional<bool> queryDaemonAutostartEnabled() const;
    bool setDaemonAutostart(bool enable, QString *detailOut = nullptr);

Q_SIGNALS:
    void pairingUriReady(const QString &uri, const QString &relayUrl, const QString &hostName, int ttlSeconds);
    void pairingCompleted(const QString &deviceId, const QString &deviceName);
    void pairingFailed(const QString &reason);
    void pairingCancelled();
    void pairedDevicesChanged();
    void mobileSessionWoken(const QString &paneId);
    void daemonAutostartChanged(bool enabled);
    void daemonError(const QString &reason);

private:
    void clearPendingPairingSecrets() noexcept;

    std::shared_ptr<const GhosttyUnionConfig::AppConfig> m_config;
    QString m_socketPathOverride;
    QString m_pairedDevicesPathOverride;
    QString m_relayEnvPathOverride;
    bool m_allowLoopbackWs = false;
    QString m_pendingRelayUrl;
    QString m_pendingHostName;
    QByteArray m_pendingAdmitKeyBytes;
    QString m_pendingPairDeviceId;
    bool m_awaitingStartPairReply = false;
    bool m_pairingActive = false;
    bool m_handoffActive = false;
    QPointer<QObject> m_handoffOwner;
    QStringList m_cachedDaemonPaneIds;

    DaemonIpcClient *m_ipc = nullptr;
    PairedDevicesWriter *m_writer = nullptr;
};

} // namespace GhosttyUnionHandoff
