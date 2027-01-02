#include "PairedDevicesWriter.h"

#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTextStream>

#include "ghostty_union_platform_fs/PlatformPaths.h"
#include "ghostty_union_platform_fs/RelayEnvParser.h"
#include "ghostty_union_proto/CryptoUtil.h"

namespace GhosttyUnionHandoff {

namespace Detail {

void logHandoffStoreFailure(const char *reason) {
    QTextStream(stderr) << "ghostty-union: seam_type=DELTA_AUDIT_GAP"
                        << " event_name=handoff.store.commit_failed"
                        << " reason=" << reason << "\n";
}

void wipeQString(QString &s) noexcept {
    if (!s.isEmpty()) {
        ghostty_union::proto::secureZero(s.data(), static_cast<size_t>(s.size()) * sizeof(QChar));
        s.clear();
    }
}

} // namespace Detail

RelayEnvSecret::~RelayEnvSecret() { wipe(); }
void RelayEnvSecret::wipe() noexcept { admissionKey.clear(); relayUrl.clear(); }

QString resolveDefaultConfigDir() {
    if (auto res = ghostty_union::platform_fs::resolveConfigDir(); res) {
        return QString::fromStdString(res.value());
    }
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    return base.isEmpty() ? (QDir::homePath() + QStringLiteral("/.config/ghostty-union"))
                          : QDir(base).filePath(QStringLiteral("ghostty-union"));
}

QString resolvePairedDevicesPath(const QString &overridePath) {
    const std::string ov = overridePath.trimmed().toStdString();
    if (auto res = ghostty_union::platform_fs::resolvePairedDevicesPath(ov); res) {
        return QString::fromStdString(res.value());
    }
    return QDir(resolveDefaultConfigDir()).filePath(QStringLiteral("paired-devices.json"));
}

QString resolveRelayEnvPath(const QString &overridePath) {
    const std::string ov = overridePath.trimmed().toStdString();
    if (auto res = ghostty_union::platform_fs::resolveRelayEnvPath(ov); res) {
        return QString::fromStdString(res.value());
    }
    return QDir(resolveDefaultConfigDir()).filePath(QStringLiteral("relay.env"));
}

QString resolveDaemonSocketPath(const QString &overridePath) {
    const std::string ov = overridePath.trimmed().toStdString();
    if (auto res = ghostty_union::platform_fs::resolveSocketPath(ov); res) {
        return QString::fromStdString(res.value());
    }
    return QString();
}

RelayEnvLoadResult loadRelayEnvStrict(const QString &overridePath, bool allowLoopbackWs) {
    RelayEnvLoadResult res;
    const QString resolved = resolveRelayEnvPath(overridePath);
    const std::string pathStd = resolved.toStdString();
    auto loaded = ghostty_union::platform_fs::loadRelayEnvStrict(
        pathStd, allowLoopbackWs, /*require_relay_url=*/false);
    if (!loaded) {
        Detail::logHandoffStoreFailure("relay_env_rejected");
        res.error = QString::fromStdString(loaded.error().message);
        return res;
    }
    if (!loaded.value().has_value()) {
        res.missing = true;
        res.error = QStringLiteral("relay.env not found.");
        return res;
    }
    res.secret.relayUrl = QString::fromStdString(loaded.value()->relay_url);
    res.secret.admissionKey = std::move(loaded.value()->admission_key);
    res.ok = true;
    return res;
}

} // namespace GhosttyUnionHandoff
