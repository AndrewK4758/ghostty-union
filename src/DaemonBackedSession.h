#pragma once

#include "TerminalBackend.h"

#include <QPointer>
#include <QString>

#include <cstdint>

namespace GhosttyUnionHandoff {

class DaemonIpcClient;

/**
 * TerminalBackend backed by a persistent ghostty-uniond pane over Local IPC v1.
 * Caches asynchronous foreground cwd and echo-off canonical state, failing closed
 * to isEchoOffCanonical() == true whenever IPC is stale or disconnected.
 */
class DaemonBackedSession final : public TerminalBackend {
    Q_OBJECT

public:
    explicit DaemonBackedSession(DaemonIpcClient *ipcClient,
                                 QString paneId = {},
                                 QObject *parent = nullptr);
    ~DaemonBackedSession() override = default;

    [[nodiscard]] Kind kind() const noexcept override { return Kind::DaemonBacked; }
    bool start(const ShellLaunchPlan &plan,
               const QString &paneId,
               const QString &historyPath,
               uint16_t cols,
               uint16_t rows) override;
    bool attachExisting(const QString &paneId, bool forceFormatter = false);
    void stop(bool detachOnly) override;
    [[nodiscard]] bool isActive() const noexcept override;
    void writeBytes(const uint8_t *data, size_t len) override;
    void resize(uint16_t cols, uint16_t rows, uint32_t xpixel, uint32_t ypixel) override;

    [[nodiscard]] QString foregroundCwd() const override { return m_foregroundCwd; }
    [[nodiscard]] QString foregroundProcess() const { return m_foregroundProcess; }
    [[nodiscard]] bool isEchoOffCanonical() const override;

    [[nodiscard]] bool isMobileLeased() const noexcept override { return m_mobileLeased; }
    [[nodiscard]] uint64_t leaseEpoch() const noexcept override { return m_leaseEpoch; }
    [[nodiscard]] QSize leasedDimensions() const noexcept override { return m_leasedDims; }
    [[nodiscard]] QString leaseHolderDeviceId() const override { return m_holderDeviceId; }
    [[nodiscard]] QString paneId() const { return m_paneId; }
    [[nodiscard]] QString clientInstanceId() const { return m_clientInstanceId; }
    [[nodiscard]] uint64_t lastSeenSeq() const noexcept { return m_lastSeenSeq; }
    [[nodiscard]] uint64_t lastAppliedInputSeq() const noexcept { return m_lastAppliedInputSeq; }
    [[nodiscard]] bool isDisconnected() const noexcept { return m_disconnected; }

    void requestAcquireLease(uint16_t cols, uint16_t rows, bool force = false) override;
    void requestReleaseLease() override;
    void retryAttachWithFormatter() override;

private:
    void wireIpcSignals();
    void handleDisconnect();

    QPointer<DaemonIpcClient> m_ipc;
    QString m_paneId;
    QString m_clientInstanceId;
    QString m_foregroundCwd;
    QString m_foregroundProcess;
    bool m_echoOffCanonical = true; // fail-closed until daemon reports live termios
    bool m_started = false;
    bool m_exited = false;
    bool m_disconnected = false;
    bool m_mobileLeased = false;
    uint64_t m_leaseEpoch = 0;
    QSize m_leasedDims;
    QString m_holderDeviceId;
    uint64_t m_lastSeenSeq = 0;
    uint64_t m_nextInputSeq = 1;
    uint64_t m_lastAppliedInputSeq = 0;
    uint16_t m_reattachCols = 80;
    uint16_t m_reattachRows = 24;
    bool m_startingSpawn = false;
    bool m_acquireIfFreeOnReattach = false;
};

} // namespace GhosttyUnionHandoff
