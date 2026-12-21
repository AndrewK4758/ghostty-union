#pragma once

#include "ShellProfile.h"

#include <QMap>
#include <QString>
#include <QStringList>

#include <optional>

namespace GhosttyUnionShell {

enum class HistoryMode {
    None,
    ZshWrapper,
    BashRc,
    PowerShellPsReadLine,
};

enum class CwdPolicy {
    HostProcPreferred,
    Osc7Preferred,
    GuestOsc7Only,
};

struct ShellLaunchRequest {
    ShellProfile profile;
    QString workingDirectory;
    TargetOs targetOs = currentTargetOs();
    bool enablePaneHistory = false;
    QString paneHistoryPath;
    QString zshWrapperDir;
    QString ghosttyZshEnvPath;
    QString ghosttyZshDir;
    QString origZdotDir;
    QString bashRcPath;
    bool hasGhosttyTerminfo = false;
    bool hasGhosttyResources = false;
    QString ghosttyResourcesDir;
    QString ghosttyBinDir;
    bool disableOsc133Integration = false;
    QString terminfoOverride;
    QString ghosttyTerminfoDir;
};

struct RestoredCwdResult {
    QString path;
    bool usedFallback = false;
    QString diagnostic;
};

struct ShellLaunchPlan {
    bool valid = false;
    QString program;
    QStringList posixArgv;
    QString win32CommandLine;
    QString win32CurrentDirectory;
    QMap<QString, QString> envSet;
    QStringList envUnset;
    HistoryMode historyMode = HistoryMode::None;
    CwdPolicy cwdPolicy = CwdPolicy::HostProcPreferred;
    QString initialDisplayTitle;
    QString diagnosticMessage;
};

[[nodiscard]] CwdPolicy cwdPolicyForProfile(const ShellProfile &profile,
                                            TargetOs os = currentTargetOs());
[[nodiscard]] bool shouldAcceptOsc7Host(CwdPolicy policy);
[[nodiscard]] bool isValidWslGuestPath(const QString &path);
[[nodiscard]] QString quoteWin32Arg(const QString &arg);
[[nodiscard]] QString buildWin32CommandLine(const QString &program, const QStringList &args);

[[nodiscard]] RestoredCwdResult resolveRestoredCwdWithDiagnostic(
    const ShellProfile &profile,
    const QString &savedCwd,
    TargetOs os = currentTargetOs(),
    const QString &fallbackHome = {});

[[nodiscard]] QString resolveRestoredCwd(const ShellProfile &profile,
                                         const QString &savedCwd,
                                         TargetOs os = currentTargetOs(),
                                         const QString &fallbackHome = {});

[[nodiscard]] QString resolveInitialCwd(const ShellProfile &targetProfile,
                                        const QString &explicitCwd,
                                        const QString &inheritedCwd,
                                        std::optional<ShellKind> inheritedKind,
                                        TargetOs os = currentTargetOs(),
                                        const QString &fallbackHome = {});

[[nodiscard]] QString resolveLiveCwd(CwdPolicy policy,
                                     const QString &osc7Pwd,
                                     bool hasOsc7Pwd,
                                     const QString &procCwd);

[[nodiscard]] ShellLaunchPlan compileLaunchPlan(const ShellLaunchRequest &request);

} // namespace GhosttyUnionShell
