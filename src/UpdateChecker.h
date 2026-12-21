#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>

#include "UpdatePackaging.h"

class QNetworkAccessManager;
class QNetworkReply;

namespace GhosttyUnionUpdate {

struct SemVer {
    int major = 0;
    int minor = 0;
    int patch = 0;
    QString prerelease;
    bool valid = false;
};

struct ReleaseInfo {
    QString tagName;
    QString normalizedVersion;
    QString htmlUrl;
    QString releaseName;
    bool valid = false;
};

struct UpdateState {
    qint64 lastCheckEpochSec = 0;
    QString skippedVersion;
};

[[nodiscard]] QString currentVersion();
[[nodiscard]] bool isSafeReleaseTag(const QString &tag);
[[nodiscard]] SemVer parseSemVer(const QString &raw);
[[nodiscard]] int compareSemVer(const SemVer &a, const SemVer &b);
[[nodiscard]] bool isUpdateAvailable(const QString &installedVersion, const QString &latestTag);
[[nodiscard]] ReleaseInfo parseGitHubLatestReleaseJson(const QByteArray &json);

[[nodiscard]] QString defaultUpdateStatePath();
[[nodiscard]] UpdateState loadUpdateState(const QString &path = {});
bool saveUpdateState(const UpdateState &state, const QString &path = {});
[[nodiscard]] bool shouldAutoCheck(const UpdateState &state,
                                    qint64 nowEpochSec,
                                    qint64 minIntervalSec = 86400);

[[nodiscard]] QString defaultReleaseApiUrl();
[[nodiscard]] QString resolveUpdateScriptPath(const QString &appDirPath = {});
[[nodiscard]] QString inferInstallPrefix(const QString &appDirPath = {});
[[nodiscard]] bool isDirectoryWritableForInstall(const QString &path);
[[nodiscard]] QString normalizeWindowsPath(const QString &path);
[[nodiscard]] QStringList buildWindowsUpdaterArguments(const QString &scriptPath,
                                                       const QString &targetRef,
                                                       const QString &installDir,
                                                       qint64 waitPid,
                                                       bool pauseOnError = true);
[[nodiscard]] QString selectWindowsPowerShellExecutable(
    const QStringList &candidates,
    const std::function<bool(const QString &)> &probe);
[[nodiscard]] QString resolveWindowsPowerShellExecutable();

class UpdateCheckClient final : public QObject {
    Q_OBJECT

public:
    explicit UpdateCheckClient(QObject *parent = nullptr);
    ~UpdateCheckClient() override;

    void checkForUpdate(bool ignoreThrottle = false,
                        bool ignoreSkipped = false,
                        qint64 minIntervalSec = 86400);
    void cancel();

Q_SIGNALS:
    void updateAvailable(const GhosttyUnionUpdate::ReleaseInfo &info);
    void upToDate(const QString &latestTag);
    void checkFailed(const QString &reason);

private:
    QNetworkAccessManager *m_netAccess = nullptr;
    QPointer<QNetworkReply> m_reply;
};

} // namespace GhosttyUnionUpdate
