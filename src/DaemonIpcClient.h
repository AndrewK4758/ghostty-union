#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>

#include <cstdint>
#include <memory>

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/WireFrames.h"
#include "ghostty_union_proto/ZlibCodec.h"

class QLocalSocket;

namespace GhosttyUnionHandoff {

struct PendingSnapshot {
    uint64_t snapshotSeq = 0;
    uint8_t format = 0;
    ghostty_union::proto::StreamingSnapshotInflater inflater;
};

/**
 * Qt QLocalSocket client for Local Daemon IPC v1 (raw inner frames: u8 type + u32be len).
 * Enforces bounded RX compaction, delta inflation (1 MiB cap), and streaming snapshot
 * assembly (64 MiB cap + SHA-256 verification).
 */
class DaemonIpcClient final : public QObject {
    Q_OBJECT

public:
    explicit DaemonIpcClient(QString socketPathOverride = {}, QObject *parent = nullptr);
    ~DaemonIpcClient() override;

    void setSocketPathOverride(const QString &path);
    [[nodiscard]] QString socketPath() const;
    [[nodiscard]] bool isConnected() const;

    bool connectToDaemon(bool autoSpawn = true, int timeoutMs = 1500);
    void disconnectFromDaemon();

    bool sendFrame(const ghostty_union::proto::FrameVariant &frame);
    bool sendSpawnPane(const ghostty_union::proto::LocalSpawnPaneFrame &frame);
    bool sendAttachPane(const ghostty_union::proto::PaneAttachFrame &frame);
    bool sendPaneInput(const ghostty_union::proto::PaneInputFrame &frame);
    bool sendLeaseAcquire(const ghostty_union::proto::LeaseAcquireFrame &frame);
    bool sendLeaseRelease(const ghostty_union::proto::LeaseReleaseFrame &frame);
    bool sendDetachPane(const QString &paneId);
    bool sendTerminatePane(const QString &paneId, int32_t signal = 15);
    bool sendConfigUpdate(const QString &relayUrl,
                          uint32_t idleTimeoutMinutes,
                          bool daemonEnabled,
                          bool allowRemotePaneManage = true,
                          const QString &directListen = {},
                          bool allowRemoteFileOpen = false);
    bool sendPairControl(const ghostty_union::proto::LocalPairControlFrame &frame);
    bool sendWorkspaceState(const ghostty_union::proto::WorkspaceStateFrame &frame);
    bool sendWorkspaceLayout(const ghostty_union::proto::LocalWorkspaceLayoutFrame &frame);
    bool sendFileToPhone(const QString &path, const QString &targetDeviceId = {});

Q_SIGNALS:
    void connectedChanged(bool connected);
    void disconnectedUnexpectedly();
    void paneSpawnSent(const QString &paneId);
    void paneAttachSent(const QString &paneId);
    void paneDeltaReceived(const QString &paneId, uint64_t seq, const QByteArray &bytes);
    void paneSnapshotReady(const QString &paneId, uint64_t snapshotSeq, uint8_t format, const QByteArray &bytes);
    void paneLeaseStateReceived(const QString &paneId,
                                uint64_t leaseEpoch,
                                uint8_t holder,
                                const QString &holderDeviceId,
                                uint16_t cols,
                                uint16_t rows);
    void paneMetaReceived(const QString &paneId,
                          const QString &foregroundCwd,
                          bool echoOffCanonical,
                          uint8_t promptState,
                          int32_t exitCode,
                          bool exited,
                          const QString &foregroundProcess);
    void inputAckReceived(const QString &paneId, const QString &clientInstanceId, uint64_t lastAppliedSeq);
    void workspaceStateReceived(const ghostty_union::proto::WorkspaceStateFrame &frame);
    void pairControlReceived(const ghostty_union::proto::LocalPairControlFrame &frame);
    void remotePaneManageRequested(uint8_t op,
                                   const QString &targetPaneId,
                                   uint16_t cols,
                                   uint16_t rows,
                                   bool splitVertical);
    void localSendFileAckReceived(const QString &filename, const QString &deviceId);
    void errorReceived(uint16_t code, const QString &reason);

private:
    bool trySpawnSiblingDaemon() const;
    bool verifyConnectedPeerUid() const;
    void onSocketReadyRead();
    void onSocketDisconnected();
    void dispatchDecodedFrame(const ghostty_union::proto::FrameVariant &frame);
    void handleSnapshotBegin(const ghostty_union::proto::PaneSnapshotBeginFrame &frame);
    void handleSnapshotChunk(const ghostty_union::proto::PaneSnapshotChunkFrame &frame);
    void handleSnapshotEnd(const ghostty_union::proto::PaneSnapshotEndFrame &frame);

    QString m_socketPathOverride;
    QLocalSocket *m_socket = nullptr;
    ghostty_union::proto::InnerFrameStreamDecoder m_rxDecoder;
    bool m_intentionalDisconnect = false;
    QHash<QString, std::shared_ptr<PendingSnapshot>> m_pendingSnapshots;
};

} // namespace GhosttyUnionHandoff
