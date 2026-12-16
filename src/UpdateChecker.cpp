#include "UpdateChecker.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

#ifndef GHOSTTY_UNION_VERSION
#define GHOSTTY_UNION_VERSION "0.0.0"
#endif

namespace GhosttyUnionUpdate {

namespace {

constexpr int kApiTimeoutMs = 5000;
constexpr const char kDefaultReleaseApiUrl[] =
    "https://api.github.com/repos/AndrewK4758/ghostty-union/releases/latest";

} // namespace

QString currentVersion() {
    return QStringLiteral(GHOSTTY_UNION_VERSION);
}

bool isSafeReleaseTag(const QString &tag) {
    const QString trimmed = tag.trimmed();
    if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('-')) ||
        trimmed.contains(QLatin1String(".."))) {
        return false;
    }
    static const QRegularExpression reTag(
        QStringLiteral("^v?[0-9]+\\.[0-9]+\\.[0-9]+([.-][0-9A-Za-z._-]+)?$"));
    return reTag.match(trimmed).hasMatch();
}

SemVer parseSemVer(const QString &raw) {
    QString s = raw.trimmed();
    if (s.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) {
        s.remove(0, 1);
    }
    const qsizetype plusIdx = s.indexOf(QLatin1Char('+'));
    if (plusIdx >= 0) {
        s.truncate(plusIdx);
    }

    static const QRegularExpression reVer(
        QStringLiteral("^([0-9]+)\\.([0-9]+)\\.([0-9]+)(?:-([0-9A-Za-z.-]+))?$"));
    const QRegularExpressionMatch m = reVer.match(s);
    if (!m.hasMatch()) {
        return {};
    }

    bool okMaj = false;
    bool okMin = false;
    bool okPat = false;
    const int maj = m.captured(1).toInt(&okMaj);
    const int min = m.captured(2).toInt(&okMin);
    const int pat = m.captured(3).toInt(&okPat);
    if (!okMaj || !okMin || !okPat) {
        return {};
    }

    SemVer out;
    out.major = maj;
    out.minor = min;
    out.patch = pat;
    out.prerelease = m.captured(4);
    out.valid = true;
    return out;
}

int compareSemVer(const SemVer &a, const SemVer &b) {
    if (a.major != b.major) {
        return a.major < b.major ? -1 : 1;
    }
    if (a.minor != b.minor) {
        return a.minor < b.minor ? -1 : 1;
    }
    if (a.patch != b.patch) {
        return a.patch < b.patch ? -1 : 1;
    }
    const bool aPre = !a.prerelease.isEmpty();
    const bool bPre = !b.prerelease.isEmpty();
    if (!aPre && !bPre) {
        return 0;
    }
    if (!aPre && bPre) {
        return 1;
    }
    if (aPre && !bPre) {
        return -1;
    }
    const int cmp = QString::compare(a.prerelease, b.prerelease, Qt::CaseSensitive);
    if (cmp == 0) {
        return 0;
    }
    return cmp < 0 ? -1 : 1;
}

bool isUpdateAvailable(const QString &installedVersion, const QString &latestTag) {
    if (!isSafeReleaseTag(latestTag)) {
        return false;
    }
    const SemVer installed = parseSemVer(installedVersion);
    const SemVer latest = parseSemVer(latestTag);
    if (!installed.valid || !latest.valid) {
        return false;
    }
    return compareSemVer(latest, installed) > 0;
}

ReleaseInfo parseGitHubLatestReleaseJson(const QByteArray &json) {
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return {};
    }
    const QJsonObject obj = doc.object();
    if (obj.value(QLatin1String("draft")).toBool(false) ||
        obj.value(QLatin1String("prerelease")).toBool(false)) {
        return {};
    }

    const QString tag = obj.value(QLatin1String("tag_name")).toString().trimmed();
    if (!isSafeReleaseTag(tag)) {
        return {};
    }
    const SemVer ver = parseSemVer(tag);
    if (!ver.valid) {
        return {};
    }

    QString normalized = QStringLiteral("%1.%2.%3").arg(ver.major).arg(ver.minor).arg(ver.patch);
    if (!ver.prerelease.isEmpty()) {
        normalized += QLatin1Char('-') + ver.prerelease;
    }

    QString htmlUrl;
    const QString rawUrl = obj.value(QLatin1String("html_url")).toString().trimmed();
    if (!rawUrl.isEmpty()) {
        const QUrl parsed(rawUrl, QUrl::StrictMode);
        if (!parsed.isValid() || parsed.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) != 0) {
            return {};
        }
        htmlUrl = parsed.toString();
    }

    ReleaseInfo info;
    info.tagName = tag;
    info.normalizedVersion = normalized;
    info.htmlUrl = htmlUrl;
    info.releaseName = obj.value(QLatin1String("name")).toString().trimmed();
    info.valid = true;
    return info;
}

QString defaultUpdateStatePath() {
    const QString envOverride = qEnvironmentVariable("GHOSTTY_UNION_UPDATE_STATE_PATH").trimmed();
    if (!envOverride.isEmpty()) {
        return envOverride;
    }
    QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (configDir.isEmpty()) {
        configDir = QDir::homePath() + QStringLiteral("/.config/ghostty-union");
    }
    return QDir(configDir).filePath(QStringLiteral("update-state.json"));
}

UpdateState loadUpdateState(const QString &path) {
    const QString resolved = path.isEmpty() ? defaultUpdateStatePath() : path;
    QFile file(resolved);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return {};
    }
    const QJsonObject obj = doc.object();
    UpdateState state;
    state.lastCheckEpochSec = obj.value(QLatin1String("lastCheckEpochSec")).toInteger(0);
    state.skippedVersion = obj.value(QLatin1String("skippedVersion")).toString().trimmed();
    return state;
}

bool saveUpdateState(const UpdateState &state, const QString &path) {
    const QString resolved = path.isEmpty() ? defaultUpdateStatePath() : path;
    const QFileInfo fi(resolved);
    if (!fi.dir().exists() && !QDir().mkpath(fi.dir().absolutePath())) {
        return false;
    }

    QJsonObject obj;
    obj.insert(QStringLiteral("lastCheckEpochSec"), state.lastCheckEpochSec);
    if (!state.skippedVersion.isEmpty()) {
        obj.insert(QStringLiteral("skippedVersion"), state.skippedVersion);
    }

    QSaveFile out(resolved);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }
    const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    if (out.write(payload) != payload.size()) {
        out.cancelWriting();
        return false;
    }
    return out.commit();
}

bool shouldAutoCheck(const UpdateState &state, qint64 nowEpochSec, qint64 minIntervalSec) {
    if (state.lastCheckEpochSec <= 0 || nowEpochSec < state.lastCheckEpochSec) {
        return true;
    }
    return (nowEpochSec - state.lastCheckEpochSec) >= minIntervalSec;
}

QString defaultReleaseApiUrl() {
    const QString envOverride = qEnvironmentVariable("GHOSTTY_UNION_UPDATE_API_URL").trimmed();
    if (!envOverride.isEmpty()) {
        return envOverride;
    }
    return QString::fromLatin1(kDefaultReleaseApiUrl);
}

QString resolveUpdateScriptPath(const QString &appDirPath) {
    const QString baseDir = appDirPath.isEmpty() ? QCoreApplication::applicationDirPath() : appDirPath;
#if defined(Q_OS_WIN)
    if (!baseDir.isEmpty()) {
        const QDir dir(baseDir);
        for (const QString &rel : {
                 QStringLiteral("update.ps1"),
                 QStringLiteral("../scripts/update.ps1"),
                 QStringLiteral("../../scripts/update.ps1"),
             }) {
            const QString candidate = QDir::cleanPath(dir.filePath(rel));
            if (QFileInfo::exists(candidate) && QFileInfo(candidate).isFile()) {
                return candidate;
            }
        }
    }
    return {};
#else
    if (!baseDir.isEmpty()) {
        const QDir dir(baseDir);
        const QString bundled = QDir::cleanPath(dir.filePath(QStringLiteral("ghostty-union-update")));
        if (QFileInfo::exists(bundled) && QFileInfo(bundled).isExecutable()) {
            return bundled;
        }
    }
    const QString inPath = QStandardPaths::findExecutable(QStringLiteral("ghostty-union-update"));
    if (!inPath.isEmpty()) {
        return inPath;
    }
    if (!baseDir.isEmpty()) {
        const QDir dir(baseDir);
        for (const QString &rel : {
                 QStringLiteral("../scripts/update.sh"),
                 QStringLiteral("../../scripts/update.sh"),
             }) {
            const QString candidate = QDir::cleanPath(dir.filePath(rel));
            if (QFileInfo::exists(candidate) && QFileInfo(candidate).isFile()) {
                return candidate;
            }
        }
    }
    return {};
#endif
}

QString inferInstallPrefix(const QString &appDirPath) {
    const QString baseDir = appDirPath.isEmpty() ? QCoreApplication::applicationDirPath() : appDirPath;
    const QString clean = QDir::cleanPath(baseDir);
    if (clean.isEmpty()) {
        return {};
    }
#if defined(Q_OS_WIN)
    return clean;
#else
    const QFileInfo fi(clean);
    if (fi.fileName() == QLatin1String("bin")) {
        const QString parent = QDir::cleanPath(fi.dir().absolutePath());
        return parent.isEmpty() ? clean : parent;
    }
    return clean;
#endif
}

bool isDirectoryWritableForInstall(const QString &path) {
    if (path.trimmed().isEmpty()) {
        return false;
    }
    QDir probe(QDir::cleanPath(path));
    while (!probe.exists()) {
        const QString current = probe.absolutePath();
        if (!probe.cdUp() || probe.absolutePath() == current) {
            return false;
        }
    }
    const QFileInfo fi(probe.absolutePath());
    return fi.isDir() && fi.isWritable();
}

QString normalizeWindowsPath(const QString &path) {
    QString out = path.trimmed();
    if (out.isEmpty()) {
        return {};
    }
    out.replace(QLatin1Char('/'), QLatin1Char('\\'));
    const bool isUnc = out.startsWith(QLatin1String("\\\\"));
    while (out.size() > 1 && out.endsWith(QLatin1Char('\\'))) {
        if (out.size() == 3 && out[0].isLetter() && out[1] == QLatin1Char(':')) {
            break;
        }
        if (isUnc && out.size() == 2) {
            break;
        }
        out.chop(1);
    }
    return out;
}

QStringList buildWindowsUpdaterArguments(const QString &scriptPath,
                                         const QString &targetRef,
                                         const QString &installDir,
                                         qint64 waitPid,
                                         bool pauseOnError) {
    QStringList args{
        QStringLiteral("-NoProfile"),
        QStringLiteral("-ExecutionPolicy"),
        QStringLiteral("Bypass"),
        QStringLiteral("-File"),
        normalizeWindowsPath(scriptPath),
        QStringLiteral("-Yes"),
        QStringLiteral("-Ref"),
        targetRef.trimmed(),
        QStringLiteral("-InstallDir"),
        normalizeWindowsPath(installDir),
        QStringLiteral("-WaitPid"),
        QString::number(waitPid),
        QStringLiteral("-Relaunch"),
    };
    if (pauseOnError) {
        args.append(QStringLiteral("-PauseOnError"));
    }
    return args;
}

QString selectWindowsPowerShellExecutable(
    const QStringList &candidates,
    const std::function<bool(const QString &)> &probe) {
    QStringList seen;
    for (const QString &raw : candidates) {
        const QString trimmed = raw.trimmed();
        if (trimmed.isEmpty()) {
            continue;
        }
        const QString key = normalizeWindowsPath(trimmed).toLower();
        if (seen.contains(key)) {
            continue;
        }
        seen.append(key);
        if (!probe || probe(trimmed)) {
            return trimmed;
        }
    }
    return {};
}

QString resolveWindowsPowerShellExecutable() {
#if defined(Q_OS_WIN)
    QStringList candidates;
    const auto addIfNonEmpty = [&candidates](const QString &p) {
        if (!p.trimmed().isEmpty()) {
            candidates.append(normalizeWindowsPath(p));
        }
    };
    const auto addIfExists = [&addIfNonEmpty](const QString &p) {
        if (!p.isEmpty() && QFileInfo::exists(p) && QFileInfo(p).isFile()) {
            addIfNonEmpty(p);
        }
    };

    addIfNonEmpty(QStandardPaths::findExecutable(QStringLiteral("pwsh.exe")));
    const QString progFiles = qEnvironmentVariable("ProgramFiles");
    if (!progFiles.isEmpty()) {
        addIfExists(QDir(progFiles).filePath(QStringLiteral("PowerShell/7/pwsh.exe")));
    }
    addIfNonEmpty(QStandardPaths::findExecutable(QStringLiteral("powershell.exe")));
    const QString sysRoot = qEnvironmentVariable("SystemRoot");
    if (!sysRoot.isEmpty()) {
        addIfExists(QDir(sysRoot).filePath(
            QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe")));
    }

    auto canExecutePowerShell = [](const QString &exe) -> bool {
        QProcess probe;
        probe.start(exe, {
            QStringLiteral("-NoLogo"),
            QStringLiteral("-NoProfile"),
            QStringLiteral("-Command"),
            QStringLiteral("exit 0"),
        });
        return probe.waitForStarted(2000) &&
               probe.waitForFinished(4000) &&
               probe.exitStatus() == QProcess::NormalExit &&
               probe.exitCode() == 0;
    };
    return selectWindowsPowerShellExecutable(candidates, canExecutePowerShell);
#else
    return {};
#endif
}

UpdateCheckClient::UpdateCheckClient(QObject *parent)
    : QObject(parent)
    , m_netAccess(new QNetworkAccessManager(this)) {
}

UpdateCheckClient::~UpdateCheckClient() {
    cancel();
}

void UpdateCheckClient::cancel() {
    if (m_reply) {
        static_cast<void>(m_reply->disconnect(this));
        m_reply->abort();
        m_reply->deleteLater();
        m_reply.clear();
    }
}

void UpdateCheckClient::checkForUpdate(bool ignoreThrottle, bool ignoreSkipped, qint64 minIntervalSec) {
    if (m_reply) {
        if (!ignoreSkipped) {
            return;
        }
        cancel();
    }

    const qint64 nowSec = QDateTime::currentSecsSinceEpoch();
    const UpdateState state = loadUpdateState();
    if (!ignoreThrottle && !shouldAutoCheck(state, nowSec, minIntervalSec)) {
        Q_EMIT upToDate(QString());
        return;
    }

    const QUrl url(defaultReleaseApiUrl());
    if (!url.isValid()) {
        Q_EMIT checkFailed(QStringLiteral("Invalid update API URL"));
        return;
    }

    QNetworkRequest req(url);
    req.setTransferTimeout(kApiTimeoutMs);
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QStringLiteral("ghostty-union/") + currentVersion());
    req.setRawHeader("Accept", "application/vnd.github+json");

    QNetworkReply *reply = m_netAccess->get(req);
    m_reply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, ignoreSkipped]() {
        if (m_reply == reply) {
            m_reply.clear();
        }
        const auto networkErr = reply->error();
        const int statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        const QString errStr = reply->errorString();
        reply->deleteLater();

        if (networkErr != QNetworkReply::NoError || (statusCode != 0 && statusCode != 200)) {
            Q_EMIT checkFailed(errStr.isEmpty() ? QStringLiteral("HTTP %1").arg(statusCode) : errStr);
            return;
        }

        UpdateState nextState = loadUpdateState();
        nextState.lastCheckEpochSec = QDateTime::currentSecsSinceEpoch();
        static_cast<void>(saveUpdateState(nextState));

        const ReleaseInfo info = parseGitHubLatestReleaseJson(body);
        const bool isSkipped = !ignoreSkipped &&
                               !nextState.skippedVersion.isEmpty() &&
                               (nextState.skippedVersion == info.tagName ||
                                nextState.skippedVersion == info.normalizedVersion);
        if (info.valid && isUpdateAvailable(currentVersion(), info.tagName) && !isSkipped) {
            Q_EMIT updateAvailable(info);
        } else {
            Q_EMIT upToDate(info.valid ? info.tagName : QString());
        }
    });
}

} // namespace GhosttyUnionUpdate
