#include "WorkspaceStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextStream>
#ifdef Q_OS_WIN
#include <QThread>
#endif

#include <algorithm>

namespace GhosttyUnionWorkspace {

namespace {

constexpr int kLockStaleMs = 10000;
constexpr int kLockTimeoutMs = 1500;

bool ensureParentDirectory(const QString &filePath) {
    const QString parentDir = QFileInfo(filePath).absolutePath();
    if (parentDir.isEmpty()) {
        return false;
    }
    const bool existed = QDir(parentDir).exists();
    if (!QDir().mkpath(parentDir)) {
        return false;
    }
#ifndef Q_OS_WIN
    if (!existed) {
        QFile::setPermissions(parentDir,
                              QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }
#else
    (void)existed;
#endif
    return true;
}

bool backupCorruptFileOnce(const QString &sourcePath) {
    const QString backupPath = sourcePath + QStringLiteral(".corrupt");
    if (QFileInfo::exists(backupPath)) {
        return true;
    }
    const QFileInfo srcInfo(sourcePath);
    if (!srcInfo.exists() || !srcInfo.isFile()) {
        return false;
    }
    QFile in(sourcePath);
    if (!in.open(QIODevice::ReadOnly)) {
        return false;
    }
    QSaveFile out(backupPath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
#ifndef Q_OS_WIN
    out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    constexpr qint64 kMaxBackupBytes = kMaxWorkspacesFileBytes * 2;
    qint64 copied = 0;
    while (!in.atEnd() && copied < kMaxBackupBytes) {
        const qint64 toRead = std::min<qint64>(65536, kMaxBackupBytes - copied);
        const QByteArray chunk = in.read(toRead);
        if (chunk.isEmpty()) {
            break;
        }
        if (out.write(chunk) != chunk.size()) {
            out.cancelWriting();
            return false;
        }
        copied += chunk.size();
    }
    if (in.error() != QFileDevice::NoError) {
        out.cancelWriting();
        return false;
    }
    return out.commit();
}

bool atomicWriteBytes(const QString &path, const QByteArray &bytes, QString *diagnosticOut) {
#ifdef Q_OS_WIN
    constexpr int kMaxAttempts = 8;
#else
    constexpr int kMaxAttempts = 1;
#endif
    QString lastDiag;
    for (int attempt = 1; attempt <= kMaxAttempts; ++attempt) {
        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            lastDiag = QStringLiteral("Unable to open workspaces.json for atomic write.");
        } else {
#ifndef Q_OS_WIN
            out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
            if (out.write(bytes) != bytes.size()) {
                out.cancelWriting();
                lastDiag = QStringLiteral("Short write while saving workspaces.json.");
                break;
            }
            if (out.commit()) {
                return true;
            }
            lastDiag = QStringLiteral("Atomic commit failed while saving workspaces.json.");
        }
#ifdef Q_OS_WIN
        if (attempt < kMaxAttempts) {
            QThread::msleep(static_cast<unsigned long>(15 * attempt));
        }
#endif
    }
    if (diagnosticOut) {
        *diagnosticOut = lastDiag;
    }
    return false;
}

void logCorruptDegraded(const QString &path, const QString &reason) {
    QTextStream(stderr) << "ghostty-union: seam_type=BOUNDARY_FAULT"
                        << " event_name=workspace.store.corrupt_degraded"
                        << " reason=" << reason << " path=" << path << "\n";
}

void logStoreCommit(const QString &outcome, uint64_t revision, uint64_t epoch) {
    QTextStream(stderr) << "ghostty-union: seam_type=DELTA_AUDIT_GAP"
                        << " event_name=workspace.store.commit"
                        << " outcome=" << outcome << " revision=" << revision
                        << " epoch=" << epoch << "\n";
}

} // namespace

QString resolveWorkspacesFilePath(const QString &overridePath) {
    const QString trimmedOverride = overridePath.trimmed();
    if (!trimmedOverride.isEmpty()) {
        return trimmedOverride;
    }
    const QString envOverride = qEnvironmentVariable("GHOSTTY_UNION_WORKSPACES_PATH").trimmed();
    if (!envOverride.isEmpty()) {
        return envOverride;
    }
    QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (configDir.isEmpty()) {
        configDir = QDir::homePath() + QStringLiteral("/.config/ghostty-union");
    }
    return QDir(configDir).filePath(QStringLiteral("workspaces.json"));
}

WorkspaceLoadResult loadDocument(const QString &filePath) {
    WorkspaceLoadResult res;
    res.resolvedPath = resolveWorkspacesFilePath(filePath);
    const QFileInfo fi(res.resolvedPath);
    if (!fi.exists() && !fi.isSymLink()) {
        return res;
    }
    res.existed = true;
    if (fi.isDir() || fi.size() > kMaxWorkspacesFileBytes) {
        res.corrupt = true;
        res.diagnostic = QStringLiteral("Workspace presets file is oversized or unreadable: %1")
                             .arg(res.resolvedPath);
        logCorruptDegraded(res.resolvedPath, QStringLiteral("oversized_or_dir"));
        return res;
    }
    QFile file(res.resolvedPath);
    bool opened = file.open(QIODevice::ReadOnly);
#ifdef Q_OS_WIN
    for (int attempt = 1; !opened && attempt <= 5; ++attempt) {
        QThread::msleep(static_cast<unsigned long>(10 * attempt));
        opened = file.open(QIODevice::ReadOnly);
    }
#endif
    if (!opened) {
        res.corrupt = true;
        res.diagnostic = QStringLiteral("Unable to open workspace presets file: %1").arg(res.resolvedPath);
        logCorruptDegraded(res.resolvedPath, QStringLiteral("open_failed"));
        return res;
    }
    const QByteArray bytes = file.read(kMaxWorkspacesFileBytes + 1);
    if (bytes.size() > kMaxWorkspacesFileBytes) {
        res.corrupt = true;
        res.diagnostic = QStringLiteral("Workspace presets file exceeds 2 MiB limit: %1")
                             .arg(res.resolvedPath);
        logCorruptDegraded(res.resolvedPath, QStringLiteral("oversized"));
        return res;
    }
    res.contentSha256 = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    QJsonParseError parseErr{};
    const QJsonDocument jdoc = QJsonDocument::fromJson(bytes, &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !jdoc.isObject()) {
        res.corrupt = true;
        res.diagnostic = QStringLiteral("Malformed workspace presets JSON (%1): %2")
                             .arg(parseErr.errorString(), res.resolvedPath);
        logCorruptDegraded(res.resolvedPath, QStringLiteral("json_parse_error"));
        return res;
    }
    QString schemaErr;
    const auto parsed = documentFromJson(jdoc.object(), &schemaErr);
    if (!parsed.has_value()) {
        res.corrupt = true;
        res.diagnostic = schemaErr;
        logCorruptDegraded(res.resolvedPath, QStringLiteral("schema_invalid"));
        return res;
    }
    res.document = *parsed;
    return res;
}

WorkspaceSaveResult mutateDocumentLocked(
    const std::function<bool(WorkspaceDocument &, QString &)> &mutator,
    const QString &filePath,
    bool allowReplaceCorrupt,
    std::optional<uint64_t> expectedRevision,
    uint64_t epoch) {
    WorkspaceSaveResult res;
    const QString path = resolveWorkspacesFilePath(filePath);
    if (!ensureParentDirectory(path)) {
        res.diagnostic = QStringLiteral("Unable to create workspace config directory.");
        logStoreCommit(QStringLiteral("io_error"), 0, epoch);
        return res;
    }

    QLockFile lock(path + QStringLiteral(".lock"));
    lock.setStaleLockTime(kLockStaleMs);
    if (!lock.tryLock(kLockTimeoutMs)) {
        res.diagnostic = QStringLiteral("Timed out acquiring lock for workspace presets file.");
        logStoreCommit(QStringLiteral("lock_timeout"), 0, epoch);
        return res;
    }

    const WorkspaceLoadResult liveLoad = loadDocument(path);
    WorkspaceDocument doc;
    if (liveLoad.corrupt) {
        if (!allowReplaceCorrupt) {
            res.diagnostic =
                QStringLiteral("corrupt_on_disk: workspaces.json is corrupt; refusing silent overwrite.");
            logStoreCommit(QStringLiteral("corrupt_on_disk"), 0, epoch);
            return res;
        }
        if (!backupCorruptFileOnce(path)) {
            res.diagnostic = QStringLiteral("Failed to back up corrupt workspaces.json before saving.");
            logStoreCommit(QStringLiteral("io_error"), 0, epoch);
            return res;
        }
        doc = WorkspaceDocument{};
    } else {
        doc = liveLoad.document;
    }

    QString mutatorErr;
    if (!mutator(doc, mutatorErr)) {
        res.diagnostic = mutatorErr;
        return res;
    }

    doc.version = kCurrentWorkspacesVersion;
    ++doc.revision;
    const QByteArray bytes = QJsonDocument(documentToJson(doc)).toJson(QJsonDocument::Indented);

    QString writeDiag;
    if (!atomicWriteBytes(path, bytes, &writeDiag)) {
        res.diagnostic = writeDiag;
        logStoreCommit(QStringLiteral("io_error"), doc.revision, epoch);
        return res;
    }

    res.ok = true;
    res.conflictRetried = expectedRevision.has_value() && liveLoad.existed && !liveLoad.corrupt &&
                          liveLoad.document.revision != *expectedRevision;
    res.revision = doc.revision;
    res.contentSha256 = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    logStoreCommit(res.conflictRetried ? QStringLiteral("conflict_revalidated")
                                       : QStringLiteral("committed"),
                   res.revision,
                   epoch);
    return res;
}

} // namespace GhosttyUnionWorkspace
