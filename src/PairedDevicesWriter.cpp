#include "PairedDevicesWriter.h"
#include "AppConfigMobileParser.h"
#include "DaemonIpcClient.h"
#include "PrivateFileIo.h"

#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>

#include <algorithm>

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/WireFrames.h"

#ifndef Q_OS_WIN
#include <sys/stat.h>
#endif

namespace GhosttyUnionHandoff {

namespace {

constexpr qint64 kMaxPairedDevicesBytes = 2LL * 1024LL * 1024LL;
constexpr int kMaxPairedDevicesCount = 64;
constexpr int kLockStaleMs = 10000;
constexpr int kLockTimeoutMs = 1500;

bool isReservedDesktopId(const QString &id) {
    return id.compare(QStringLiteral("desktop"), Qt::CaseInsensitive) == 0;
}

void backupCorruptOnce(const QString &path) {
    const QString backup = path + QStringLiteral(".corrupt");
#ifndef Q_OS_WIN
    struct stat bst {};
    if (::lstat(QFile::encodeName(backup).constData(), &bst) == 0) return;
#else
    if (QFileInfo::exists(backup)) return;
#endif
    QByteArray raw;
    bool missing = false;
    QString err;
    if (Detail::readStrictPrivateBytes(path, kMaxPairedDevicesBytes * 2, false, raw, missing, err) && !missing) {
        QString bErr;
        (void)Detail::atomicWrite0600(backup, raw, bErr);
        ghostty_union::proto::secureZero(raw.data(), static_cast<size_t>(raw.size()));
    }
}

bool validateEntry(const PairedDeviceEntry &e, bool allowLoopbackWs, QString &errOut) {
    if (e.deviceId.isEmpty() || e.deviceName.isEmpty() || isReservedDesktopId(e.deviceId)) {
        errOut = QStringLiteral("Invalid or reserved device_id.");
        return false;
    }
    if (GhosttyUnionShell::hasInvalidControlChars(e.deviceId) ||
        GhosttyUnionShell::hasInvalidControlChars(e.deviceName)) {
        errOut = QStringLiteral("Device identifiers contain control characters.");
        return false;
    }
    if (!GhosttyUnionConfig::Detail::isValidRelayUrl(e.relayUrl, allowLoopbackWs, &errOut)) {
        return false;
    }
    auto pub = ghostty_union::proto::base64UrlDecodeNoPad(
        e.staticPubkeyB64url.toStdString(), ghostty_union::proto::kDhKeyBytes);
    auto sec = ghostty_union::proto::base64UrlDecodeNoPad(
        e.roomSecretB64url.toStdString(), ghostty_union::proto::kRoomSecretBytes);
    if (sec) ghostty_union::proto::secureZero(sec.value().data(), sec.value().size());
    if (!pub || !sec) {
        errOut = QStringLiteral("Invalid pairing key encoding.");
        return false;
    }
    return true;
}

QByteArray serializeDoc(const PairedDevicesDoc &doc) {
    QJsonArray arr;
    for (const auto &d : doc.devices) {
        QJsonObject o;
        o.insert(QStringLiteral("device_id"), d.deviceId);
        o.insert(QStringLiteral("device_name"), d.deviceName);
        o.insert(QStringLiteral("static_pubkey_b64url"), d.staticPubkeyB64url);
        o.insert(QStringLiteral("room_derivation_secret_b64url"), d.roomSecretB64url);
        o.insert(QStringLiteral("relay_url"), d.relayUrl);
        o.insert(QStringLiteral("paired_at_utc"), d.pairedAtUtc);
        arr.append(o);
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("revision"), static_cast<qint64>(doc.revision));
    root.insert(QStringLiteral("devices"), arr);
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

} // namespace

void PairedDeviceEntry::wipeSecrets() noexcept { Detail::wipeQString(roomSecretB64url); }
void PairedDevicesDoc::wipeSecrets() noexcept {
    for (auto &d : devices) d.wipeSecrets();
}

PairedDevicesWriter::PairedDevicesWriter(QString pathOverride, bool allowLoopbackWs)
    : m_pathOverride(std::move(pathOverride)), m_allowLoopbackWs(allowLoopbackWs) {}

QString PairedDevicesWriter::resolvedPath() const { return resolvePairedDevicesPath(m_pathOverride); }

PairedDevicesDoc PairedDevicesWriter::loadDevices(bool *okOut, QString *errorOut, bool *corruptOut) const {
    if (okOut) *okOut = false;
    if (corruptOut) *corruptOut = false;
    PairedDevicesDoc doc;
    QByteArray raw;
    bool missing = false;
    QString err;
    if (!Detail::readStrictPrivateBytes(resolvedPath(), kMaxPairedDevicesBytes, true, raw, missing, err)) {
        if (errorOut) *errorOut = err;
        if (corruptOut) *corruptOut = true;
        return doc;
    }
    if (missing) { if (okOut) *okOut = true; return doc; }
    QJsonParseError jerr{};
    const QJsonDocument jdoc = QJsonDocument::fromJson(raw, &jerr);
    ghostty_union::proto::secureZero(raw.data(), static_cast<size_t>(raw.size()));
    if (jerr.error != QJsonParseError::NoError || !jdoc.isObject()) {
        if (errorOut) *errorOut = QStringLiteral("Malformed paired-devices.json.");
        if (corruptOut) *corruptOut = true;
        return doc;
    }
    const QJsonObject root = jdoc.object();
    if (root.value(QStringLiteral("version")).toInt(-1) != 1 || !root.value(QStringLiteral("devices")).isArray()) {
        if (errorOut) *errorOut = QStringLiteral("Unsupported paired-devices.json schema.");
        if (corruptOut) *corruptOut = true;
        return doc;
    }
    doc.revision = static_cast<uint64_t>(std::max<qint64>(0, root.value(QStringLiteral("revision")).toInteger(0)));
    const QJsonArray arr = root.value(QStringLiteral("devices")).toArray();
    if (arr.size() > kMaxPairedDevicesCount) {
        if (errorOut) *errorOut = QStringLiteral("paired-devices.json exceeds maximum device count.");
        if (corruptOut) *corruptOut = true;
        return doc;
    }
    QSet<QString> seen;
    for (const QJsonValue &val : arr) {
        if (!val.isObject()) { if (corruptOut) *corruptOut = true; doc.wipeSecrets(); return {}; }
        const QJsonObject o = val.toObject();
        PairedDeviceEntry e{o.value(QStringLiteral("device_id")).toString(),
                            o.value(QStringLiteral("device_name")).toString(),
                            o.value(QStringLiteral("static_pubkey_b64url")).toString(),
                            o.value(QStringLiteral("room_derivation_secret_b64url")).toString(),
                            o.value(QStringLiteral("relay_url")).toString(),
                            o.value(QStringLiteral("paired_at_utc")).toString()};
        if (!validateEntry(e, m_allowLoopbackWs, err) || seen.contains(e.deviceId)) {
            e.wipeSecrets();
            doc.wipeSecrets();
            if (errorOut) *errorOut = err.isEmpty() ? QStringLiteral("Duplicate device_id.") : err;
            if (corruptOut) *corruptOut = true;
            return {};
        }
        seen.insert(e.deviceId);
        doc.devices.append(std::move(e));
    }
    if (okOut) *okOut = true;
    return doc;
}

QList<PairedDeviceEntry> PairedDevicesWriter::listDevicesPublic(bool *okOut, QString *errorOut) const {
    PairedDevicesDoc doc = loadDevices(okOut, errorOut);
    for (auto &d : doc.devices) d.wipeSecrets();
    return doc.devices;
}

PairedStoreResult PairedDevicesWriter::commitPairedDevice(const PairedDeviceEntry &entry, DaemonIpcClient *ipcClient) {
    PairedStoreResult res;
    if (!validateEntry(entry, m_allowLoopbackWs, res.error)) { Detail::logHandoffStoreFailure("invalid_entry"); return res; }
    const QString path = resolvedPath();
    if (!Detail::ensureSecureParentDir(path, res.error)) { Detail::logHandoffStoreFailure("parent_dir"); return res; }
    QLockFile lock(path + QStringLiteral(".lock"));
    lock.setStaleLockTime(kLockStaleMs);
    if (!lock.tryLock(kLockTimeoutMs)) {
        res.error = QStringLiteral("Timed out acquiring paired-devices.json lock.");
        Detail::logHandoffStoreFailure("lock_timeout");
        return res;
    }
    bool ok = false, corrupt = false;
    PairedDevicesDoc doc = loadDevices(&ok, &res.error, &corrupt);
    if (!ok) {
        if (corrupt) backupCorruptOnce(path);
        Detail::logHandoffStoreFailure("corrupt_or_unreadable");
        return res;
    }
    PairedDeviceEntry copy = entry;
    if (copy.pairedAtUtc.isEmpty()) copy.pairedAtUtc = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    const QString trimmedName = copy.deviceName.trimmed();
    bool replaced = false;
    for (qsizetype i = doc.devices.size() - 1; i >= 0; --i) {
        auto &existing = doc.devices[i];
        if (existing.deviceId == copy.deviceId) {
            existing.wipeSecrets();
            existing = std::move(copy);
            replaced = true;
            continue;
        }
        const bool samePubkey =
            !copy.staticPubkeyB64url.isEmpty() &&
            existing.staticPubkeyB64url == copy.staticPubkeyB64url;
        const bool sameName =
            !trimmedName.isEmpty() &&
            existing.deviceName.trimmed().compare(trimmedName, Qt::CaseInsensitive) == 0;
        if (samePubkey || sameName) {
            res.supersededDeviceIds.append(existing.deviceId);
            existing.wipeSecrets();
            doc.devices.removeAt(i);
        }
    }
    if (!replaced) {
        if (doc.devices.size() >= kMaxPairedDevicesCount) {
            copy.wipeSecrets();
            doc.wipeSecrets();
            res.error = QStringLiteral("Maximum paired device limit reached.");
            Detail::logHandoffStoreFailure("limit_exceeded");
            return res;
        }
        doc.devices.append(std::move(copy));
    }
    ++doc.revision;
    QByteArray serialized = serializeDoc(doc);
    doc.wipeSecrets();
    if (!Detail::atomicWrite0600(path, serialized, res.error)) {
        ghostty_union::proto::secureZero(serialized.data(), static_cast<size_t>(serialized.size()));
        Detail::logHandoffStoreFailure("commit_io_error");
        return res;
    }
    ghostty_union::proto::secureZero(serialized.data(), static_cast<size_t>(serialized.size()));
    res.ok = true;
    res.revision = doc.revision;
    if (ipcClient && ipcClient->isConnected()) {
        for (const QString &oldId : std::as_const(res.supersededDeviceIds)) {
            ghostty_union::proto::LocalPairControlFrame revoke;
            revoke.op = ghostty_union::proto::PairControlOp::RevokeDevice;
            revoke.device_id = oldId.toStdString();
            (void)ipcClient->sendPairControl(revoke);
        }
        ghostty_union::proto::LocalPairControlFrame reload;
        reload.op = ghostty_union::proto::PairControlOp::ReloadDevices;
        (void)ipcClient->sendPairControl(reload);
    }
    return res;
}

PairedStoreResult PairedDevicesWriter::revokeDevice(const QString &deviceId, DaemonIpcClient *ipcClient) {
    PairedStoreResult res;
    if (deviceId.isEmpty() || isReservedDesktopId(deviceId)) {
        res.error = QStringLiteral("Invalid device_id for revocation.");
        return res;
    }
    const QString path = resolvedPath();
    if (!Detail::ensureSecureParentDir(path, res.error)) { Detail::logHandoffStoreFailure("parent_dir"); return res; }
    QLockFile lock(path + QStringLiteral(".lock"));
    lock.setStaleLockTime(kLockStaleMs);
    if (!lock.tryLock(kLockTimeoutMs)) {
        res.error = QStringLiteral("Timed out acquiring paired-devices.json lock.");
        Detail::logHandoffStoreFailure("lock_timeout");
        return res;
    }
    bool ok = false, corrupt = false;
    PairedDevicesDoc doc = loadDevices(&ok, &res.error, &corrupt);
    if (!ok) {
        if (corrupt) backupCorruptOnce(path);
        Detail::logHandoffStoreFailure("corrupt_or_unreadable");
        return res;
    }
    for (qsizetype i = doc.devices.size() - 1; i >= 0; --i) {
        if (doc.devices[i].deviceId == deviceId) {
            doc.devices[i].wipeSecrets();
            doc.devices.removeAt(i);
        }
    }
    ++doc.revision;
    QByteArray serialized = serializeDoc(doc);
    doc.wipeSecrets();
    if (!Detail::atomicWrite0600(path, serialized, res.error)) {
        ghostty_union::proto::secureZero(serialized.data(), static_cast<size_t>(serialized.size()));
        Detail::logHandoffStoreFailure("revoke_io_error");
        return res;
    }
    ghostty_union::proto::secureZero(serialized.data(), static_cast<size_t>(serialized.size()));
    res.ok = true;
    res.revision = doc.revision;
    if (ipcClient && ipcClient->isConnected()) {
        // Always send RevokeDevice (never ReloadDevices alone) so daemon closes the room,
        // purges InputDedupLedger, and fires handoff_stopped_cb_ to release active leases.
        ghostty_union::proto::LocalPairControlFrame revoke;
        revoke.op = ghostty_union::proto::PairControlOp::RevokeDevice;
        revoke.device_id = deviceId.toStdString();
        (void)ipcClient->sendPairControl(revoke);
    }
    return res;
}

} // namespace GhosttyUnionHandoff
