#include "MobileHandoffController.h"
#include "AppConfigMobileParser.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHostInfo>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>

#if GHOSTTY_UNION_HAS_HANDOFF
#include "DaemonBackedSession.h"
#include "DaemonIpcClient.h"
#include "PairedDevicesWriter.h"

#include "ghostty_union_platform_fs/PlatformPaths.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/WireFrames.h"
#endif

namespace GhosttyUnionHandoff {

namespace {

QString sanitizeActionHostName(QString raw) {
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
    return sanitizeActionHostName(QHostInfo::localHostName());
}

void MobileHandoffController::applyConfig(
    const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config) {
    m_config = config;
#if GHOSTTY_UNION_HAS_HANDOFF
    if (m_ipc && m_ipc->isConnected() && m_config) {
        const QString effUrl = activeRelayUrl();
        (void)m_ipc->sendConfigUpdate(effUrl,
                                      static_cast<uint32_t>(m_config->mobile.idleTimeoutMinutes),
                                      m_config->session.daemonEnabled,
                                      m_config->mobile.allowRemotePaneManage,
                                      m_config->mobile.directListen,
                                      m_config->mobile.allowRemoteFileOpen);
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
    if (!hasPairedDevices()) m_handoffActive = false;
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
    const bool sent = m_ipc->sendPairControl(req);
    if (sent) m_handoffActive = true;
    return sent;
#endif
}

bool MobileHandoffController::stopHandoff(const QString &targetDeviceId) {
    m_handoffActive = false;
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

void MobileHandoffController::setHandoffOwner(QObject *owner) noexcept {
    m_handoffOwner = owner;
}

QObject *MobileHandoffController::handoffOwner() const noexcept {
    return m_handoffOwner.data();
}

void MobileHandoffController::clearHandoffOwnerIf(QObject *owner) noexcept {
    if (m_handoffOwner.data() == owner) {
        m_handoffOwner.clear();
    }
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

std::optional<bool> MobileHandoffController::queryDaemonAutostartEnabled() const {
#if !GHOSTTY_UNION_HAS_HANDOFF
    return std::nullopt;
#elif defined(Q_OS_WIN)
    const QString runSubkey = QStringLiteral("HKEY_CURRENT_USER\\") +
                              QString::fromLatin1(
                                  ghostty_union::platform_fs::kWinAutostartRunSubkey.data(),
                                  static_cast<qsizetype>(
                                      ghostty_union::platform_fs::kWinAutostartRunSubkey.size()));
    const QString runValue = QString::fromLatin1(
        ghostty_union::platform_fs::kWinAutostartRunValue.data(),
        static_cast<qsizetype>(ghostty_union::platform_fs::kWinAutostartRunValue.size()));
    QSettings runKey(runSubkey, QSettings::NativeFormat);
    return runKey.contains(runValue);
#elif defined(Q_OS_MACOS)
    const QString plistPath = QDir::home().filePath(QString::fromLatin1(
        ghostty_union::platform_fs::kMacOsAutostartPlistRelPath.data(),
        static_cast<qsizetype>(
            ghostty_union::platform_fs::kMacOsAutostartPlistRelPath.size())));
    const QFileInfo fi(plistPath);
    return fi.exists() && !fi.isSymLink() && fi.isFile();
#else
    QString cfgHome = qEnvironmentVariable("XDG_CONFIG_HOME").trimmed();
    if (cfgHome.isEmpty()) {
        cfgHome = QDir::home().filePath(QStringLiteral(".config"));
    }
    const QString unitPath = QDir(cfgHome).filePath(QString::fromLatin1(
        ghostty_union::platform_fs::kLinuxAutostartUnitRelPath.data(),
        static_cast<qsizetype>(
            ghostty_union::platform_fs::kLinuxAutostartUnitRelPath.size())));
    const QFileInfo fi(unitPath);
    return fi.exists() && !fi.isSymLink() && fi.isFile();
#endif
}

bool MobileHandoffController::setDaemonAutostart(bool enable, QString *detailOut) {
#if !GHOSTTY_UNION_HAS_HANDOFF
    (void)enable;
    if (detailOut) {
        *detailOut = QStringLiteral("Mobile handoff is disabled in this packaged build.");
    }
    return false;
#else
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
        if (detailOut) {
            *detailOut = QStringLiteral("Could not locate ghostty-uniond binary.");
        }
        Q_EMIT daemonError(QStringLiteral("Could not locate ghostty-uniond binary."));
        return false;
    }

    QStringList args;
    if (enable) {
        args.append(QStringLiteral("--install-autostart"));
        if (m_config && !m_config->mobile.directListen.trimmed().isEmpty()) {
            args.append(QStringLiteral("--direct-listen"));
            args.append(m_config->mobile.directListen.trimmed());
        }
    } else {
        args.append(QStringLiteral("--uninstall-autostart"));
    }

    QProcess proc;
    proc.start(binary, args);
    if (!proc.waitForFinished(5000) || proc.exitStatus() != QProcess::NormalExit ||
        proc.exitCode() != 0) {
        const QString err = QString::fromUtf8(proc.readAllStandardError()).trimmed();
        const QString msg = err.isEmpty()
                                ? QStringLiteral("Failed updating daemon login autostart.")
                                : err;
        if (detailOut) *detailOut = msg;
        Q_EMIT daemonError(msg);
        return false;
    }
    if (detailOut) {
        *detailOut = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
    }
    Q_EMIT daemonAutostartChanged(enable);
    return true;
#endif
}

bool MobileHandoffController::sendFileToPhone(const QString &filePath,
                                              const QString &targetDeviceId,
                                              QString *errorOut) {
#if !GHOSTTY_UNION_HAS_HANDOFF
    (void)filePath;
    (void)targetDeviceId;
    if (errorOut) {
        *errorOut = QStringLiteral("Mobile handoff is disabled in this packaged build.");
    }
    return false;
#else
    if (!m_ipc || !m_ipc->isConnected()) {
        if (errorOut) *errorOut = QStringLiteral("Not connected to ghostty-uniond.");
        return false;
    }
    const QString absPath = QFileInfo(filePath).absoluteFilePath();
    if (absPath.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("Invalid file path.");
        return false;
    }
    if (!m_ipc->sendFileToPhone(absPath, targetDeviceId)) {
        if (errorOut) *errorOut = QStringLiteral("Failed to send file request to daemon.");
        return false;
    }
    return true;
#endif
}

} // namespace GhosttyUnionHandoff