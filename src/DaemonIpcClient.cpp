#include "DaemonIpcClient.h"
#include "PairedDevicesWriter.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLocalSocket>
#include <QProcess>
#include <QStandardPaths>
#include <QTextStream>
#include <QThread>

#include <algorithm>
#include <span>

#include "ghostty_union_platform_fs/PrivateFileIo.h"
#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/Constants.h"

namespace GhosttyUnionHandoff {

namespace {

void logCodecLimit(const char *reason) {
    QTextStream(stderr) << "ghostty-union: seam_type=BOUNDARY_FAULT"
                        << " event_name=handoff.codec.limit_exceeded"
                        << " reason=" << reason << "\n";
}

void logIpcError(const char *reason) {
    QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION"
                        << " event_name=handoff.ipc.auth_or_protocol_error"
                        << " reason=" << reason << "\n";
}

} // namespace

DaemonIpcClient::DaemonIpcClient(QString socketPathOverride, QObject *parent)
    : QObject(parent),
      m_socketPathOverride(std::move(socketPathOverride)),
      m_socket(new QLocalSocket(this)) {
    connect(m_socket, &QLocalSocket::readyRead, this, &DaemonIpcClient::onSocketReadyRead);
    connect(m_socket, &QLocalSocket::disconnected, this, &DaemonIpcClient::onSocketDisconnected);
}

DaemonIpcClient::~DaemonIpcClient() {
    disconnectFromDaemon();
}

void DaemonIpcClient::setSocketPathOverride(const QString &path) {
    m_socketPathOverride = path;
}

QString DaemonIpcClient::socketPath() const {
    return resolveDaemonSocketPath(m_socketPathOverride);
}

bool DaemonIpcClient::isConnected() const {
    return m_socket && m_socket->state() == QLocalSocket::ConnectedState;
}

bool DaemonIpcClient::trySpawnSiblingDaemon() const {
    const QDir appDir(QCoreApplication::applicationDirPath());
#ifdef Q_OS_WIN
    const QString exeName = QStringLiteral("ghostty-uniond.exe");
#else
    const QString exeName = QStringLiteral("ghostty-uniond");
#endif
    QString binary = appDir.filePath(exeName);
    if (!QFileInfo::exists(binary)) {
        binary = QStandardPaths::findExecutable(exeName);
    }
    if (binary.isEmpty()) {
        return false;
    }
    return QProcess::startDetached(binary, {});
}

bool DaemonIpcClient::verifyConnectedPeerUid() const {
#ifdef Q_OS_WIN
    return m_socket && m_socket->state() == QLocalSocket::ConnectedState;
#else
    if (!m_socket || m_socket->state() != QLocalSocket::ConnectedState) return false;
    const auto sd = m_socket->socketDescriptor();
    if (sd < 0) return false;
    return ghostty_union::platform_fs::verifyUnixPeerUidMatchesSelf(static_cast<int>(sd));
#endif
}

bool DaemonIpcClient::connectToDaemon(bool autoSpawn, int timeoutMs) {
    if (isConnected()) {
        return true;
    }
    m_intentionalDisconnect = false;
    const QString path = socketPath();
    auto acceptConnected = [this]() -> bool {
        if (!verifyConnectedPeerUid()) {
            logIpcError("ipc_peer_uid_mismatch");
            m_intentionalDisconnect = true;
            m_socket->abort();
            m_intentionalDisconnect = false;
            return false;
        }
        Q_EMIT connectedChanged(true);
        return true;
    };
    m_socket->abort();
    m_socket->connectToServer(path);
    if (m_socket->waitForConnected(std::min(timeoutMs, 250))) {
        return acceptConnected();
    }
    if (!autoSpawn || !trySpawnSiblingDaemon()) {
        return false;
    }
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        m_socket->abort();
        m_socket->connectToServer(path);
        if (m_socket->waitForConnected(150)) {
            return acceptConnected();
        }
        QThread::msleep(40);
    }
    return false;
}

void DaemonIpcClient::disconnectFromDaemon() {
    m_intentionalDisconnect = true;
    m_pendingSnapshots.clear();
    m_rxDecoder.reset();
    if (m_socket && m_socket->state() != QLocalSocket::UnconnectedState) {
        m_socket->disconnectFromServer();
        if (m_socket->state() != QLocalSocket::UnconnectedState) {
            m_socket->abort();
        }
    }
}

bool DaemonIpcClient::sendFrame(const ghostty_union::proto::FrameVariant &frame) {
    if (!isConnected()) {
        return false;
    }
    auto encoded = ghostty_union::proto::encodeFrame(frame);
    if (!encoded) {
        logIpcError("encode_failed");
        return false;
    }
    const auto &buf = encoded.value();
    const qint64 written = m_socket->write(reinterpret_cast<const char *>(buf.data()),
                                           static_cast<qint64>(buf.size()));
    if (written != static_cast<qint64>(buf.size())) {
        logIpcError("short_write");
        return false;
    }
    m_socket->flush();
    return true;
}

bool DaemonIpcClient::sendSpawnPane(const ghostty_union::proto::LocalSpawnPaneFrame &f) {
    if (!sendFrame(f)) return false;
    Q_EMIT paneSpawnSent(QString::fromStdString(f.pane_id));
    return true;
}
bool DaemonIpcClient::sendAttachPane(const ghostty_union::proto::PaneAttachFrame &f) {
    if (!sendFrame(f)) return false;
    Q_EMIT paneAttachSent(QString::fromStdString(f.pane_id));
    return true;
}
bool DaemonIpcClient::sendPaneInput(const ghostty_union::proto::PaneInputFrame &f) { return sendFrame(f); }
bool DaemonIpcClient::sendLeaseAcquire(const ghostty_union::proto::LeaseAcquireFrame &f) { return sendFrame(f); }
bool DaemonIpcClient::sendLeaseRelease(const ghostty_union::proto::LeaseReleaseFrame &f) { return sendFrame(f); }
bool DaemonIpcClient::sendDetachPane(const QString &paneId) {
    return sendFrame(ghostty_union::proto::LocalDetachPaneFrame{paneId.toStdString()});
}
bool DaemonIpcClient::sendTerminatePane(const QString &paneId, int32_t signal) {
    return sendFrame(ghostty_union::proto::LocalTerminatePaneFrame{paneId.toStdString(), signal});
}
bool DaemonIpcClient::sendConfigUpdate(const QString &relayUrl,
                                       uint32_t idleTimeoutMinutes,
                                       bool daemonEnabled,
                                       bool allowRemotePaneManage,
                                       const QString &directListen,
                                       bool allowRemoteFileOpen) {
    return sendFrame(ghostty_union::proto::LocalConfigUpdateFrame{
        relayUrl.toStdString(),
        idleTimeoutMinutes,
        daemonEnabled,
        allowRemotePaneManage,
        directListen.toStdString(),
        allowRemoteFileOpen});
}
bool DaemonIpcClient::sendPairControl(const ghostty_union::proto::LocalPairControlFrame &f) { return sendFrame(f); }
bool DaemonIpcClient::sendWorkspaceState(const ghostty_union::proto::WorkspaceStateFrame &f) { return sendFrame(f); }
bool DaemonIpcClient::sendWorkspaceLayout(const ghostty_union::proto::LocalWorkspaceLayoutFrame &f) { return sendFrame(f); }
bool DaemonIpcClient::sendFileToPhone(const QString &path, const QString &targetDeviceId) {
    return sendFrame(ghostty_union::proto::LocalSendFileFrame{
        path.toStdString(), targetDeviceId.toStdString()});
}

void DaemonIpcClient::onSocketReadyRead() {
    if (!m_socket) return;
    std::vector<uint8_t> raw;
    while (m_socket && m_socket->state() == QLocalSocket::ConnectedState) {
        if (m_socket->bytesAvailable() <= 0) {
            break;
        }
        const size_t room = m_rxDecoder.remainingRoom();
        const qint64 maxRead = static_cast<qint64>(std::min<size_t>(65536u, room + 1u));
        const QByteArray chunk = m_socket->read(maxRead);
        if (chunk.isEmpty()) break;
        const auto *ptr = reinterpret_cast<const uint8_t *>(chunk.constData());
        if (!m_rxDecoder.append(
                std::span<const uint8_t>(ptr, static_cast<size_t>(chunk.size())))) {
            logCodecLimit("ipc_rx_buffer_exceeded");
            m_socket->abort();
            return;
        }

        while (m_socket && m_socket->state() == QLocalSocket::ConnectedState) {
            const auto st = m_rxDecoder.nextRawFrame(raw);
            if (st == ghostty_union::proto::InnerFrameStreamDecoder::NextStatus::NeedMoreData) {
                break;
            }
            if (st == ghostty_union::proto::InnerFrameStreamDecoder::NextStatus::BufferOverflow) {
                logCodecLimit("ipc_rx_buffer_exceeded");
                m_socket->abort();
                return;
            }
            if (st == ghostty_union::proto::InnerFrameStreamDecoder::NextStatus::FrameTooLarge) {
                logCodecLimit("ipc_frame_too_large");
                m_socket->abort();
                return;
            }
            auto decoded = ghostty_union::proto::decodeFrame(raw);
            if (!decoded) {
                if (decoded.code() == ghostty_union::proto::ErrorCode::FrameTooLarge) {
                    logCodecLimit("ipc_decode_too_large");
                } else {
                    logIpcError("ipc_decode_failed");
                }
                continue;
            }
            dispatchDecodedFrame(decoded.value());
        }
    }
}

void DaemonIpcClient::onSocketDisconnected() {
    m_pendingSnapshots.clear();
    m_rxDecoder.reset();
    Q_EMIT connectedChanged(false);
    if (!m_intentionalDisconnect) {
        logIpcError("daemon_disconnected");
        Q_EMIT disconnectedUnexpectedly();
    }
}

void DaemonIpcClient::handleSnapshotBegin(const ghostty_union::proto::PaneSnapshotBeginFrame &f) {
    const QString paneId = QString::fromStdString(f.pane_id);
    auto pending = std::make_shared<PendingSnapshot>();
    pending->snapshotSeq = f.snapshot_seq;
    pending->format = static_cast<uint8_t>(f.format);
    auto br = pending->inflater.begin(
        static_cast<uint8_t>(f.codec),
        ghostty_union::proto::kMaxSnapshotInflatedBytes,
        [](const ghostty_union::proto::ProtocolEvent &) { logCodecLimit("snapshot_codec_event"); });
    if (!br) {
        logCodecLimit("snapshot_begin_rejected");
        return;
    }
    m_pendingSnapshots.insert(paneId, std::move(pending));
}

void DaemonIpcClient::handleSnapshotChunk(const ghostty_union::proto::PaneSnapshotChunkFrame &f) {
    const QString paneId = QString::fromStdString(f.pane_id);
    auto it = m_pendingSnapshots.find(paneId);
    if (it == m_pendingSnapshots.end() || (*it)->snapshotSeq != f.snapshot_seq) return;
    if (!(*it)->inflater.feedChunk(f.data)) {
        logCodecLimit("snapshot_chunk_rejected");
        m_pendingSnapshots.erase(it);
    }
}

void DaemonIpcClient::handleSnapshotEnd(const ghostty_union::proto::PaneSnapshotEndFrame &f) {
    const QString paneId = QString::fromStdString(f.pane_id);
    auto it = m_pendingSnapshots.find(paneId);
    if (it == m_pendingSnapshots.end() || (*it)->snapshotSeq != f.snapshot_seq) return;
    const auto pending = *it;
    m_pendingSnapshots.erase(it);
    auto out = pending->inflater.finish(f.uncompressed_sha256, f.uncompressed_size);
    if (!out) {
        logCodecLimit("snapshot_finish_rejected");
        return;
    }
    QByteArray bytes(reinterpret_cast<const char *>(out.value().data()),
                     static_cast<qsizetype>(out.value().size()));
    Q_EMIT paneSnapshotReady(paneId, f.snapshot_seq, pending->format, bytes);
}

void DaemonIpcClient::dispatchDecodedFrame(const ghostty_union::proto::FrameVariant &frame) {
    using namespace ghostty_union::proto;
    if (const auto *d = std::get_if<PaneDeltaFrame>(&frame)) {
        auto raw = decompressSingleFrame(
            d->data, static_cast<uint8_t>(d->codec), kMaxDeltaInflatedBytes,
            [](const ProtocolEvent &) { logCodecLimit("delta_codec_event"); });
        if (!raw) { logCodecLimit("delta_decompress_failed"); return; }
        Q_EMIT paneDeltaReceived(QString::fromStdString(d->pane_id), d->seq,
                                 QByteArray(reinterpret_cast<const char *>(raw.value().data()),
                                            static_cast<qsizetype>(raw.value().size())));
    } else if (const auto *b = std::get_if<PaneSnapshotBeginFrame>(&frame)) {
        handleSnapshotBegin(*b);
    } else if (const auto *c = std::get_if<PaneSnapshotChunkFrame>(&frame)) {
        handleSnapshotChunk(*c);
    } else if (const auto *e = std::get_if<PaneSnapshotEndFrame>(&frame)) {
        handleSnapshotEnd(*e);
    } else if (const auto *l = std::get_if<LeaseStateFrame>(&frame)) {
        Q_EMIT paneLeaseStateReceived(QString::fromStdString(l->pane_id), l->lease_epoch,
                                      static_cast<uint8_t>(l->holder),
                                      QString::fromStdString(l->holder_device_id),
                                      l->cols, l->rows);
    } else if (const auto *m = std::get_if<LocalPaneMetaFrame>(&frame)) {
        Q_EMIT paneMetaReceived(QString::fromStdString(m->pane_id),
                                QString::fromStdString(m->foreground_cwd),
                                m->echo_off_canonical, static_cast<uint8_t>(m->prompt_state),
                                m->exit_code, m->exited,
                                QString::fromStdString(m->foreground_process));
    } else if (const auto *a = std::get_if<InputAckFrame>(&frame)) {
        Q_EMIT inputAckReceived(QString::fromStdString(a->pane_id),
                                QString::fromStdString(a->client_instance_id),
                                a->last_applied_input_seq);
    } else if (const auto *ws = std::get_if<WorkspaceStateFrame>(&frame)) {
        Q_EMIT workspaceStateReceived(*ws);
    } else if (const auto *pc = std::get_if<LocalPairControlFrame>(&frame)) {
        Q_EMIT pairControlReceived(*pc);
    } else if (const auto *pm = std::get_if<PaneManageFrame>(&frame)) {
        Q_EMIT remotePaneManageRequested(static_cast<uint8_t>(pm->op),
                                         QString::fromStdString(pm->target_pane_id),
                                         pm->cols, pm->rows, pm->split_vertical);
    } else if (const auto *sf = std::get_if<LocalSendFileFrame>(&frame)) {
        Q_EMIT localSendFileAckReceived(QString::fromStdString(sf->path),
                                        QString::fromStdString(sf->target_device_id));
    } else if (const auto *err = std::get_if<ErrorFrame>(&frame)) {
        logIpcError("daemon_error_frame");
        Q_EMIT errorReceived(static_cast<uint16_t>(err->code), QString::fromStdString(err->reason));
    }
}

} // namespace GhosttyUnionHandoff
