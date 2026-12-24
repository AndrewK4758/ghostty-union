#include "MobileHandoffController.h"
#include "AppConfigMobileParser.h"

#include <QHostInfo>

#if GHOSTTY_UNION_HAS_HANDOFF
#include "DaemonBackedSession.h"
#include "DaemonIpcClient.h"
#include "PairedDevicesWriter.h"

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/PairingUri.h"
#include "ghostty_union_proto/WireFrames.h"

#include <cstring>
#endif

namespace GhosttyUnionHandoff {

namespace {

QString sanitizeHostName(QString raw) {
    raw = raw.trimmed();
    QString out;
    for (const QChar ch : raw) {
        if (ch.unicode() >= 0x20 && ch.unicode() != 0x7F) out.append(ch);
    }
    if (out.isEmpty()) out = QStringLiteral("ghostty-union-host");
    QByteArray utf8 = out.toUtf8();
    if (utf8.size() > 64) {
        utf8.truncate(64);
        out = QString::fromUtf8(utf8);
    }
    return out;
}

} // namespace

MobileHandoffController::MobileHandoffController(QString socketPathOverride,
                                                 QString pairedDevicesPathOverride,
                                                 QString relayEnvPathOverride,
                                                 bool allowLoopbackWs,
                                                 QObject *parent)
    : QObject(parent),
      m_socketPathOverride(std::move(socketPathOverride)),
      m_pairedDevicesPathOverride(std::move(pairedDevicesPathOverride)),
      m_relayEnvPathOverride(std::move(relayEnvPathOverride)),
      m_allowLoopbackWs(allowLoopbackWs) {
#if GHOSTTY_UNION_HAS_HANDOFF
    m_ipc = new DaemonIpcClient(m_socketPathOverride, this);
    m_writer = new PairedDevicesWriter(m_pairedDevicesPathOverride, m_allowLoopbackWs);

    connect(m_ipc, &DaemonIpcClient::workspaceStateReceived, this,
            [this](const ghostty_union::proto::WorkspaceStateFrame &ws) {
                QStringList ids;
                for (const auto &p : ws.panes) {
                    if (p.alive) ids.append(QString::fromStdString(p.pane_id));
                }
                m_cachedDaemonPaneIds = std::move(ids);
            });

    connect(m_ipc, &DaemonIpcClient::errorReceived, this,
            [this](uint16_t /*code*/, const QString &reason) {
                if (m_awaitingStartPairReply || m_pairingActive) {
                    m_awaitingStartPairReply = false;
                    m_pairingActive = false;
                    m_pendingPairDeviceId.clear();
                    clearPendingPairingSecrets();
                    Q_EMIT pairingFailed(reason);
                } else {
                    Q_EMIT daemonError(reason);
                }
            });

    connect(m_ipc, &DaemonIpcClient::pairControlReceived, this,
            [this](const ghostty_union::proto::LocalPairControlFrame &pc) {
                using namespace ghostty_union::proto;
                if (pc.op == PairControlOp::StartPair && m_awaitingStartPairReply) {
                    m_awaitingStartPairReply = false;
                    auto hostPub = base64UrlDecodeNoPad(pc.static_pubkey_b64url, kDhKeyBytes);
                    auto roomSec = base64UrlDecodeNoPad(pc.room_secret_b64url, kRoomSecretBytes);
                    if (!hostPub || !roomSec || m_pendingAdmitKeyBytes.size() != static_cast<qsizetype>(kAdmitKeyBytes)) {
                        if (roomSec) secureZero(roomSec.value().data(), roomSec.value().size());
                        clearPendingPairingSecrets();
                        Q_EMIT pairingFailed(QStringLiteral("Daemon returned incomplete pairing material."));
                        return;
                    }
                    PairingUriPayload payload;
                    payload.relay_url = pc.relay_url;
                    payload.admit_key.resize(kAdmitKeyBytes);
                    std::memcpy(payload.admit_key.data(), m_pendingAdmitKeyBytes.constData(), kAdmitKeyBytes);
                    std::memcpy(payload.host_static_pubkey.data(), hostPub.value().data(), kDhKeyBytes);
                    payload.room_derivation_secret = std::move(roomSec.value());
                    payload.host_name = m_pendingHostName.toStdString();

                    auto uriRes = serializePairingUri(payload, {m_allowLoopbackWs});
                    payload.admit_key.clear();
                    payload.room_derivation_secret.clear();
                    clearPendingPairingSecrets();

                    if (!uriRes) {
                        Q_EMIT pairingFailed(QString::fromStdString(uriRes.error().message));
                        return;
                    }
                    QString uri = QString::fromStdString(uriRes.value());
                    secureZero(uriRes.value().data(), uriRes.value().size());
                    m_pendingPairDeviceId = QString::fromStdString(pc.device_id);
                    m_pairingActive = !m_pendingPairDeviceId.isEmpty();
                    const QString relayUrl = QString::fromStdString(pc.relay_url);
                    const QString hostName = localHostDisplayName();
                    Q_EMIT pairingUriReady(uri, relayUrl, hostName,
                                           static_cast<int>(kPairingUriTtlSeconds));
                    secureZero(uri.data(), static_cast<size_t>(uri.size()) * sizeof(QChar));
                    return;
                }
                if (pc.op == PairControlOp::CommitPairedDevice && m_writer) {
                    if (!m_pairingActive || m_pendingPairDeviceId.isEmpty() ||
                        pc.device_id != m_pendingPairDeviceId.toStdString()) {
                        Q_EMIT daemonError(QStringLiteral("Rejected unsolicited pairing commit."));
                        return;
                    }
                    m_pairingActive = false;
                    m_pendingPairDeviceId.clear();
                    PairedDeviceEntry entry;
                    entry.deviceId = QString::fromStdString(pc.device_id);
                    entry.deviceName = QString::fromStdString(pc.device_name);
                    entry.relayUrl = QString::fromStdString(pc.relay_url);
                    entry.staticPubkeyB64url = QString::fromStdString(pc.static_pubkey_b64url);
                    entry.roomSecretB64url = QString::fromStdString(pc.room_secret_b64url);
                    const PairedStoreResult sr = m_writer->commitPairedDevice(entry, m_ipc);
                    entry.wipeSecrets();
                    if (!sr.ok) {
                        Q_EMIT pairingFailed(sr.error);
                        return;
                    }
                    Q_EMIT pairedDevicesChanged();
                    Q_EMIT pairingCompleted(entry.deviceId, entry.deviceName);
                }
            });
#endif
}

MobileHandoffController::~MobileHandoffController() {
    clearPendingPairingSecrets();
#if GHOSTTY_UNION_HAS_HANDOFF
    delete m_writer;
    m_writer = nullptr;
#endif
}

void MobileHandoffController::clearPendingPairingSecrets() noexcept {
#if GHOSTTY_UNION_HAS_HANDOFF
    if (!m_pendingAdmitKeyBytes.isEmpty()) {
        ghostty_union::proto::secureZero(m_pendingAdmitKeyBytes.data(),
                                         static_cast<size_t>(m_pendingAdmitKeyBytes.size()));
    }
#else
    m_pendingAdmitKeyBytes.fill('\0');
#endif
    m_pendingAdmitKeyBytes.clear();
    m_pendingRelayUrl.clear();
    m_pendingHostName.clear();
}

bool MobileHandoffController::isCompiledWithHandoff() noexcept {
    return GHOSTTY_UNION_HAS_HANDOFF != 0;
}

bool MobileHandoffController::isDaemonEnabled() const noexcept {
    return m_config && m_config->session.daemonEnabled;
}

bool MobileHandoffController::isDaemonConnected() const {
#if GHOSTTY_UNION_HAS_HANDOFF
    return m_ipc && m_ipc->isConnected();
#else
    return false;
#endif
}

QString MobileHandoffController::activeRelayUrl() const {
    const QString envUrl = qEnvironmentVariable("GHOSTTY_UNION_RELAY_URL");
    const QString cfgUrl = m_config ? m_config->mobile.relayUrl : QString();
    QString fileUrl;
#if GHOSTTY_UNION_HAS_HANDOFF
    auto envRes = loadRelayEnvStrict(m_relayEnvPathOverride, m_allowLoopbackWs);
    if (envRes.ok) {
        fileUrl = envRes.secret.relayUrl;
        envRes.secret.wipe();
    }
#endif
    return GhosttyUnionConfig::Detail::resolveEffectiveRelayUrl(
        envUrl, cfgUrl, fileUrl, m_allowLoopbackWs);
}

QString MobileHandoffController::localHostDisplayName() const {
    return sanitizeHostName(QHostInfo::localHostName());
}

void MobileHandoffController::applyConfig(
    const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config) {
    m_config = config;
#if GHOSTTY_UNION_HAS_HANDOFF
    if (m_ipc && m_ipc->isConnected() && m_config) {
        const QString effUrl = activeRelayUrl();
        (void)m_ipc->sendConfigUpdate(effUrl,
                                      static_cast<uint32_t>(m_config->mobile.idleTimeoutMinutes),
                                      m_config->session.daemonEnabled);
    }
#endif
}

bool MobileHandoffController::hasPairedDevices() const {
    return !listPairedDevices().isEmpty();
}

QList<PairedDeviceDisplayItem> MobileHandoffController::listPairedDevices(QString *errorOut) const {
    QList<PairedDeviceDisplayItem> out;
#if GHOSTTY_UNION_HAS_HANDOFF
    if (!m_writer) return out;
    bool ok = false;
    const auto list = m_writer->listDevicesPublic(&ok, errorOut);
    if (!ok) return out;
    for (const auto &d : list) {
        out.append(PairedDeviceDisplayItem{d.deviceId, d.deviceName, d.relayUrl, d.pairedAtUtc});
    }
#else
    if (errorOut) *errorOut = QStringLiteral("Mobile handoff is disabled in this packaged build.");
#endif
    return out;
}

QString MobileHandoffController::deviceNameForId(const QString &deviceId) const {
    if (deviceId.isEmpty()) return {};
    for (const auto &d : listPairedDevices()) {
        if (d.deviceId == deviceId) return d.deviceName;
    }
    return {};
}

PairingStartResult MobileHandoffController::startPairing(const QString &deviceName) {
    PairingStartResult res;
#if !GHOSTTY_UNION_HAS_HANDOFF
    (void)deviceName;
    res.error = QStringLiteral("Mobile handoff is disabled in this packaged build.");
    return res;
#else
    clearPendingPairingSecrets();
    RelayEnvLoadResult envRes = loadRelayEnvStrict(m_relayEnvPathOverride, m_allowLoopbackWs);
    if (!envRes.ok) {
        res.error = envRes.error;
        Q_EMIT pairingFailed(res.error);
        return res;
    }
    const QString effUrl = GhosttyUnionConfig::Detail::resolveEffectiveRelayUrl(
        qEnvironmentVariable("GHOSTTY_UNION_RELAY_URL"),
        m_config ? m_config->mobile.relayUrl : QString(),
        envRes.secret.relayUrl,
        m_allowLoopbackWs);
    if (effUrl.isEmpty()) {
        envRes.secret.wipe();
        res.error = QStringLiteral("No valid wss:// relay URL configured.");
        Q_EMIT pairingFailed(res.error);
        return res;
    }
    if (!m_ipc || (!m_ipc->isConnected() && !m_ipc->connectToDaemon(true))) {
        envRes.secret.wipe();
        res.error = QStringLiteral("Unable to connect to session daemon (ghostty-uniond).");
        Q_EMIT pairingFailed(res.error);
        return res;
    }

    m_pendingAdmitKeyBytes = QByteArray(
        reinterpret_cast<const char *>(envRes.secret.admissionKey.data()),
        static_cast<qsizetype>(envRes.secret.admissionKey.size()));
    envRes.secret.wipe();
    m_pendingRelayUrl = effUrl;
    m_pendingHostName = localHostDisplayName();
    m_pendingPairDeviceId.clear();
    m_pairingActive = false;
    m_awaitingStartPairReply = true;

    ghostty_union::proto::LocalPairControlFrame req;
    req.op = ghostty_union::proto::PairControlOp::StartPair;
    req.device_name = deviceName.trimmed().isEmpty()
                          ? std::string("Android Phone")
                          : deviceName.trimmed().toStdString();
    req.relay_url = effUrl.toStdString();
    if (!m_ipc->sendPairControl(req)) {
        m_awaitingStartPairReply = false;
        clearPendingPairingSecrets();
        res.error = QStringLiteral("Failed to send StartPair request to daemon.");
        Q_EMIT pairingFailed(res.error);
        return res;
    }
    res.ok = true;
    res.relayUrl = effUrl;
    res.hostName = m_pendingHostName;
    return res;
#endif
}

void MobileHandoffController::cancelPairing() {
    m_awaitingStartPairReply = false;
    m_pairingActive = false;
    m_pendingPairDeviceId.clear();
    clearPendingPairingSecrets();
#if GHOSTTY_UNION_HAS_HANDOFF
    if (m_ipc && m_ipc->isConnected()) {
        ghostty_union::proto::LocalPairControlFrame cancel;
        cancel.op = ghostty_union::proto::PairControlOp::CancelPair;
        (void)m_ipc->sendPairControl(cancel);
    }
#endif
    Q_EMIT pairingCancelled();
}

bool MobileHandoffController::revokeDevice(const QString &deviceId, QString *errorOut) {
#if !GHOSTTY_UNION_HAS_HANDOFF
    (void)deviceId;
    if (errorOut) *errorOut = QStringLiteral("Mobile handoff is disabled in this packaged build.");
    return false;
#else
    if (!m_writer) return false;
    if (m_ipc && !m_ipc->isConnected()) {
        // Connect without spawning so a running daemon always receives RevokeDevice.
        (void)m_ipc->connectToDaemon(/*autoSpawn=*/false, 300);
    }
    const PairedStoreResult sr = m_writer->revokeDevice(deviceId, m_ipc);
    if (!sr.ok) {
        if (errorOut) *errorOut = sr.error;
        return false;
    }
    Q_EMIT pairedDevicesChanged();
    return true;
#endif
}

bool MobileHandoffController::startHandoff(const QString &targetDeviceId, QString *errorOut) {
#if !GHOSTTY_UNION_HAS_HANDOFF
    (void)targetDeviceId;
    if (errorOut) *errorOut = QStringLiteral("Mobile handoff is disabled in this packaged build.");
    return false;
#else
    if (!m_ipc || (!m_ipc->isConnected() && !m_ipc->connectToDaemon(true))) {
        if (errorOut) *errorOut = QStringLiteral("Unable to connect to session daemon.");
        return false;
    }
    ghostty_union::proto::LocalPairControlFrame req;
    req.op = ghostty_union::proto::PairControlOp::StartHandoff;
    req.device_id = targetDeviceId.toStdString();
    return m_ipc->sendPairControl(req);
#endif
}

bool MobileHandoffController::stopHandoff(const QString &targetDeviceId) {
#if !GHOSTTY_UNION_HAS_HANDOFF
    (void)targetDeviceId;
    return false;
#else
    if (m_ipc && !m_ipc->isConnected()) {
        (void)m_ipc->connectToDaemon(/*autoSpawn=*/false, 300);
    }
    if (!m_ipc || !m_ipc->isConnected()) return false;
    ghostty_union::proto::LocalPairControlFrame req;
    req.op = ghostty_union::proto::PairControlOp::StopHandoff;
    req.device_id = targetDeviceId.toStdString();
    return m_ipc->sendPairControl(req);
#endif
}

DaemonBackedSession *MobileHandoffController::createSession(const QString &paneId, QObject *parent) {
#if GHOSTTY_UNION_HAS_HANDOFF
    if (!m_ipc) return nullptr;
    return new DaemonBackedSession(m_ipc, paneId, parent);
#else
    (void)paneId;
    (void)parent;
    return nullptr;
#endif
}

bool MobileHandoffController::shouldSkipStartupHistoryPrune() const {
    return isDaemonEnabled();
}

QStringList MobileHandoffController::activeDaemonPaneIds() const {
    return m_cachedDaemonPaneIds;
}

} // namespace GhosttyUnionHandoff
