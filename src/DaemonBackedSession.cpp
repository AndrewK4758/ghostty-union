#include "DaemonBackedSession.h"
#include "DaemonIpcClient.h"

#include <QUuid>
#include <ghostty/vt.h>

#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/WireFrames.h"

namespace GhosttyUnionHandoff {

DaemonBackedSession::DaemonBackedSession(DaemonIpcClient *ipcClient,
                                         QString paneId,
                                         QObject *parent)
    : TerminalBackend(parent),
      m_ipc(ipcClient),
      m_paneId(std::move(paneId)),
      m_clientInstanceId(QUuid::createUuid().toString(QUuid::WithoutBraces).toLower()) {
    wireIpcSignals();
}

void DaemonBackedSession::wireIpcSignals() {
    if (!m_ipc) return;
    connect(m_ipc, &DaemonIpcClient::paneDeltaReceived, this,
            [this](const QString &pid, uint64_t seq, const QByteArray &bytes) {
                if (pid != m_paneId || bytes.isEmpty() || seq <= m_lastSeenSeq) return;
                m_lastSeenSeq = seq;
                Q_EMIT outputReceived(bytes);
            });
    connect(m_ipc, &DaemonIpcClient::paneSnapshotReady, this,
            [this](const QString &pid, uint64_t snapSeq, uint8_t format, const QByteArray &bytes) {
                if (pid != m_paneId || snapSeq < m_lastSeenSeq) return;
                m_lastSeenSeq = snapSeq;
                Q_EMIT snapshotReceived(format, bytes);
            });
    connect(m_ipc, &DaemonIpcClient::paneLeaseStateReceived, this,
            [this](const QString &pid, uint64_t epoch, uint8_t holder,
                   const QString &devId, uint16_t cols, uint16_t rows) {
                if (pid != m_paneId) return;
                if (holder != static_cast<uint8_t>(ghostty_union::proto::LeaseHolder::None)) {
                    m_startingSpawn = false;
                }
                m_leaseEpoch = epoch;
                m_mobileLeased = (holder == static_cast<uint8_t>(ghostty_union::proto::LeaseHolder::Mobile));
                m_holderDeviceId = m_mobileLeased ? devId : QString();
                m_leasedDims = (cols > 0 && rows > 0) ? QSize(cols, rows) : QSize();
                Q_EMIT leaseStateChanged(m_mobileLeased, epoch, cols, rows, m_holderDeviceId);
                if (m_acquireIfFreeOnReattach &&
                    holder == static_cast<uint8_t>(ghostty_union::proto::LeaseHolder::None)) {
                    m_acquireIfFreeOnReattach = false;
                    requestAcquireLease(m_reattachCols, m_reattachRows, false);
                } else if (m_acquireIfFreeOnReattach) {
                    m_acquireIfFreeOnReattach = false;
                }
            });
    connect(m_ipc, &DaemonIpcClient::errorReceived, this,
            [this](uint16_t code, const QString &reason) {
                if (m_startingSpawn &&
                    code == static_cast<uint16_t>(ghostty_union::proto::ErrorCode::InvalidState) &&
                    reason.contains(QLatin1String("duplicate pane_id"))) {
                    m_startingSpawn = false;
                    m_acquireIfFreeOnReattach = true;
                    (void)attachExisting(m_paneId, false);
                }
            });
    connect(m_ipc, &DaemonIpcClient::paneMetaReceived, this,
            [this](const QString &pid, const QString &cwd, bool echoOff,
                   uint8_t promptState, int32_t exitCode, bool isExited,
                   const QString &fgProcess) {
                if (pid != m_paneId) return;
                if (!cwd.isEmpty()) m_foregroundCwd = cwd;
                m_echoOffCanonical = echoOff;
                m_foregroundProcess = fgProcess;
                Q_EMIT metadataUpdated(m_foregroundCwd, m_echoOffCanonical, promptState);
                if (isExited && !m_exited) {
                    m_exited = true;
                    Q_EMIT exited(exitCode);
                }
            });
    connect(m_ipc, &DaemonIpcClient::inputAckReceived, this,
            [this](const QString &pid, const QString &instId, uint64_t lastSeq) {
                if (pid != m_paneId || instId != m_clientInstanceId) return;
                if (lastSeq > m_lastAppliedInputSeq) m_lastAppliedInputSeq = lastSeq;
                if (lastSeq >= m_nextInputSeq) m_nextInputSeq = lastSeq + 1;
            });
    connect(m_ipc, &DaemonIpcClient::disconnectedUnexpectedly, this, [this]() {
        handleDisconnect();
    });
    connect(m_ipc, &DaemonIpcClient::connectedChanged, this, [this](bool connected) {
        if (!connected && m_started && !m_exited) {
            handleDisconnect();
        } else if (connected && m_disconnected && !m_paneId.isEmpty()) {
            m_disconnected = false;
            (void)attachExisting(m_paneId, false);
        }
    });
}

void DaemonBackedSession::handleDisconnect() {
    m_echoOffCanonical = true; // fail closed when IPC is stale or down
    m_foregroundProcess.clear();
    if (!m_disconnected) {
        m_disconnected = true;
        Q_EMIT daemonDisconnected();
    }
}

bool DaemonBackedSession::start(const ShellLaunchPlan &plan,
                                const QString &paneId,
                                const QString &historyPath,
                                uint16_t cols,
                                uint16_t rows) {
    if (!m_ipc || (!m_ipc->isConnected() && !m_ipc->connectToDaemon(true))) {
        handleDisconnect();
        Q_EMIT errorOccurred(QStringLiteral("Unable to connect to session daemon."));
        return false;
    }
    m_paneId = paneId;
    m_foregroundCwd = plan.cwd;
    m_disconnected = false;
    m_exited = false;

    ghostty_union::proto::LocalSpawnPaneFrame req;
    req.pane_id = m_paneId.toStdString();
    req.program = plan.program.toStdString();
    for (const QString &a : plan.argv) req.argv.push_back(a.toStdString());
    for (const auto &kv : plan.env) req.env.emplace_back(kv.first.toStdString(), kv.second.toStdString());
    req.cwd = plan.cwd.toStdString();
    req.history_path = historyPath.toStdString();
    req.cols = cols;
    req.rows = rows;
    m_reattachCols = cols;
    m_reattachRows = rows;
    m_startingSpawn = true;
    m_acquireIfFreeOnReattach = false;
    if (!m_ipc->sendSpawnPane(req)) {
        m_startingSpawn = false;
        handleDisconnect();
        return false;
    }
    m_started = true;
    return true;
}

bool DaemonBackedSession::attachExisting(const QString &paneId, bool forceFormatter) {
    if (!m_ipc || !m_ipc->isConnected()) {
        handleDisconnect();
        return false;
    }
    m_paneId = paneId;
    ghostty_union::proto::PaneAttachFrame att;
    att.pane_id = m_paneId.toStdString();
    att.last_seen_seq = forceFormatter ? 0 : m_lastSeenSeq;
    att.ghostty_vt_version = GHOSTTY_VT_VERSION;
    att.supported_codecs = ghostty_union::proto::kCodecBitRaw | ghostty_union::proto::kCodecBitZlib;
    att.client_instance_id = m_clientInstanceId.toStdString();
    att.force_formatter = forceFormatter;
    att.last_applied_input_seq = m_lastAppliedInputSeq;
    if (!m_ipc->sendAttachPane(att)) {
        handleDisconnect();
        return false;
    }
    m_started = true;
    m_disconnected = false;
    return true;
}

void DaemonBackedSession::stop(bool detachOnly) {
    if (!m_started || m_paneId.isEmpty() || !m_ipc || !m_ipc->isConnected()) {
        return;
    }
    if (detachOnly) {
        (void)m_ipc->sendDetachPane(m_paneId);
    } else {
        (void)m_ipc->sendTerminatePane(m_paneId, 15);
    }
    m_started = false;
}

bool DaemonBackedSession::isActive() const noexcept {
    return m_started && !m_exited && !m_disconnected && m_ipc && m_ipc->isConnected();
}

bool DaemonBackedSession::isEchoOffCanonical() const {
    if (!isActive()) {
        return true; // fail closed when IPC stale or disconnected
    }
    return m_echoOffCanonical;
}

void DaemonBackedSession::writeBytes(const uint8_t *data, size_t len) {
    if (!data || len == 0 || m_mobileLeased || !isActive()) {
        return;
    }
    ghostty_union::proto::PaneInputFrame in;
    in.pane_id = m_paneId.toStdString();
    in.client_instance_id = m_clientInstanceId.toStdString();
    in.client_input_seq = m_nextInputSeq++;
    in.data.assign(data, data + len);
    (void)m_ipc->sendPaneInput(in);
}

void DaemonBackedSession::resize(uint16_t cols, uint16_t rows, uint32_t /*xpixel*/, uint32_t /*ypixel*/) {
    if (m_mobileLeased || !isActive() || cols == 0 || rows == 0) {
        return;
    }
    requestAcquireLease(cols, rows, false);
}

void DaemonBackedSession::requestAcquireLease(uint16_t cols, uint16_t rows, bool force) {
    if (!m_ipc || !m_ipc->isConnected() || m_paneId.isEmpty() || cols == 0 || rows == 0) {
        return;
    }
    ghostty_union::proto::LeaseAcquireFrame acq;
    acq.pane_id = m_paneId.toStdString();
    acq.expected_epoch = m_leaseEpoch;
    acq.cols = cols;
    acq.rows = rows;
    acq.force = force;
    (void)m_ipc->sendLeaseAcquire(acq);
}

void DaemonBackedSession::requestReleaseLease() {
    if (!m_ipc || !m_ipc->isConnected() || m_paneId.isEmpty() || m_mobileLeased) {
        return;
    }
    ghostty_union::proto::LeaseReleaseFrame rel;
    rel.pane_id = m_paneId.toStdString();
    rel.lease_epoch = m_leaseEpoch;
    (void)m_ipc->sendLeaseRelease(rel);
}

void DaemonBackedSession::retryAttachWithFormatter() {
    if (!m_paneId.isEmpty()) {
        (void)attachExisting(m_paneId, /*forceFormatter=*/true);
    }
}

} // namespace GhosttyUnionHandoff
