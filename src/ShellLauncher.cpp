#include "ShellLauncher.h"
#include "PaneHistory.h"

#include <QFileInfo>

namespace GhosttyUnionShell {

namespace {

bool isWindowsDriveLikePath(const QString &path) {
    return path.size() >= 2 && path[0].isLetter() && path[1] == QLatin1Char(':');
}

bool isPosixGuestLikePath(const QString &path) {
    return path.startsWith(QLatin1Char('/')) || path == QLatin1String("~") ||
           path.startsWith(QLatin1String("~/"));
}

bool hasConflictingPowerShellHistoryArgs(const QStringList &args) {
    for (const QString &arg : args) {
        const QString lower = arg.trimmed().toLower();
        if (lower == QLatin1String("-command") || lower == QLatin1String("-c") ||
            lower == QLatin1String("-file") || lower == QLatin1String("-f") ||
            lower == QLatin1String("-encodedcommand") || lower == QLatin1String("-e") ||
            lower == QLatin1String("-ec")) {
            return true;
        }
    }
    return false;
}

bool hasConflictingBashHistoryArgs(const QStringList &args) {
    for (const QString &arg : args) {
        const QString lower = arg.trimmed().toLower();
        if (lower == QLatin1String("--rcfile") || lower == QLatin1String("--norc") ||
            lower == QLatin1String("-c") || lower == QLatin1String("-l") ||
            lower == QLatin1String("--login")) {
            return true;
        }
    }
    return false;
}

QString toWindowsSeparators(QString path) {
    path.replace(QLatin1Char('/'), QLatin1Char('\\'));
    return path;
}

bool isValidWindowsNativeDir(const QString &path) {
    if (path.isEmpty() || hasInvalidControlChars(path) || isPosixGuestLikePath(path)) {
        return false;
    }
    if (currentTargetOs() == TargetOs::Windows) {
        const QFileInfo fi(path);
        return fi.exists() && fi.isDir();
    }
    return isWindowsDriveLikePath(path) || path.startsWith(QLatin1String("\\\\"));
}

} // namespace

ShellLaunchPlan compileLaunchPlan(const ShellLaunchRequest &request) {
    ShellLaunchPlan plan;
    plan.cwdPolicy = cwdPolicyForProfile(request.profile, request.targetOs);
    plan.initialDisplayTitle = request.profile.fallbackTitle();

    if (!request.profile.isValid()) {
        plan.valid = false;
        plan.diagnosticMessage = QStringLiteral(
            "seam_type=UNSOUND_CONDITION event_name=shell.spawn.failed reason=invalid_profile id=%1")
                                     .arg(request.profile.id);
        return plan;
    }

    plan.program = request.profile.program;

    // Apply profile-defined environment first; internal hooks apply afterward with final precedence.
    for (auto it = request.profile.env.constBegin(); it != request.profile.env.constEnd(); ++it) {
        if (!it.key().isEmpty() && !it.key().contains(QLatin1Char('=')) &&
            !hasInvalidControlChars(it.key()) && !hasInvalidControlChars(it.value())) {
            plan.envSet.insert(it.key(), it.value());
        }
    }

    // Determine HistoryMode safely per shell family and custom-arg collision rules.
    if (request.enablePaneHistory) {
        if (request.profile.kind == ShellKind::PowerShell) {
            if (!hasConflictingPowerShellHistoryArgs(request.profile.args)) {
                plan.historyMode = HistoryMode::PowerShellPsReadLine;
            }
        } else if (request.targetOs != TargetOs::Windows &&
                   request.profile.kind == ShellKind::PosixZsh) {
            plan.historyMode = HistoryMode::ZshWrapper;
        } else if (request.targetOs != TargetOs::Windows &&
                   request.profile.kind == ShellKind::PosixBash) {
            if (!hasConflictingBashHistoryArgs(request.profile.args)) {
                plan.historyMode = HistoryMode::BashRc;
            }
        }
        if (plan.historyMode == HistoryMode::None) {
            plan.diagnosticMessage = QStringLiteral(
                "seam_type=DELTA_AUDIT_GAP event_name=shell.history.skipped_unsupported id=%1")
                                         .arg(request.profile.id);
        }
    }

    if (request.targetOs == TargetOs::Windows) {
        plan.envSet.insert(QStringLiteral("TERM"), QStringLiteral("xterm-256color"));
        plan.envSet.insert(QStringLiteral("COLORTERM"), QStringLiteral("truecolor"));
        plan.envSet.insert(QStringLiteral("TERM_PROGRAM"), QStringLiteral("ghostty"));
        plan.envSet.insert(QStringLiteral("TERM_PROGRAM_VERSION"), QStringLiteral("1.4.0"));
        plan.envSet.insert(QStringLiteral("WT_SESSION"), QStringLiteral("ghostty-union"));

        if (plan.historyMode == HistoryMode::PowerShellPsReadLine && !request.paneHistoryPath.isEmpty()) {
            plan.envSet.insert(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE"),
                               toWindowsSeparators(request.paneHistoryPath));
        } else {
            plan.envUnset.append(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE"));
        }

        QStringList winArgs;
        if (request.profile.kind == ShellKind::WindowsWsl) {
            winArgs.append(QStringLiteral("-d"));
            winArgs.append(request.profile.wslDistro);

            const QString trimmedCwd = request.workingDirectory.trimmed();
            QString wslCdArg = QStringLiteral("~");
            if (isValidWslGuestPath(trimmedCwd)) {
                wslCdArg = trimmedCwd;
            } else if (isValidWindowsNativeDir(trimmedCwd)) {
                wslCdArg = toWindowsSeparators(trimmedCwd);
            }
            winArgs.append(QStringLiteral("--cd"));
            winArgs.append(wslCdArg);
            winArgs.append(request.profile.args);
            plan.win32CurrentDirectory.clear();
        } else {
            winArgs = request.profile.args;
            if (plan.historyMode == HistoryMode::PowerShellPsReadLine && !request.paneHistoryPath.isEmpty()) {
                winArgs.append(QStringLiteral("-NoExit"));
                winArgs.append(QStringLiteral("-Command"));
                winArgs.append(GhosttyUnionHistory::powerShellInitCommand());
            }
            const QString trimmedCwd = request.workingDirectory.trimmed();
            if (isValidWindowsNativeDir(trimmedCwd)) {
                plan.win32CurrentDirectory = toWindowsSeparators(trimmedCwd);
            }
        }

        plan.win32CommandLine = buildWin32CommandLine(plan.program, winArgs);
        plan.valid = true;
        return plan;
    }

    // POSIX (Linux / macOS) launch plan
    plan.envSet.insert(QStringLiteral("TERM"),
                       request.hasGhosttyTerminfo ? QStringLiteral("xterm-ghostty")
                                                  : QStringLiteral("xterm-256color"));
    if (request.hasGhosttyTerminfo) {
        plan.envSet.insert(QStringLiteral("TERMINFO"), QStringLiteral("/usr/share/terminfo"));
    }
    plan.envSet.insert(QStringLiteral("COLORTERM"), QStringLiteral("truecolor"));
    plan.envSet.insert(QStringLiteral("TERM_PROGRAM"), QStringLiteral("ghostty"));
    plan.envSet.insert(QStringLiteral("TERM_PROGRAM_VERSION"), QStringLiteral("1.4.0"));
    if (request.hasGhosttyResources) {
        plan.envSet.insert(QStringLiteral("GHOSTTY_RESOURCES_DIR"), QStringLiteral("/usr/share/ghostty"));
        plan.envSet.insert(QStringLiteral("GHOSTTY_BIN_DIR"), QStringLiteral("/usr/bin"));
        plan.envSet.insert(QStringLiteral("GHOSTTY_SHELL_FEATURES"), QStringLiteral("cursor,sudo,title,path"));
    }

    if (plan.historyMode != HistoryMode::None && !request.paneHistoryPath.isEmpty()) {
        plan.envSet.insert(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE"), request.paneHistoryPath);
    } else {
        plan.envUnset.append(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE"));
    }

    if (request.profile.kind == ShellKind::PosixZsh) {
        if (plan.historyMode == HistoryMode::ZshWrapper && !request.zshWrapperDir.isEmpty()) {
            plan.envSet.insert(QStringLiteral("ZDOTDIR"), request.zshWrapperDir);
            if (!request.ghosttyZshEnvPath.isEmpty()) {
                plan.envSet.insert(QStringLiteral("GHOSTTY_UNION_GHOSTTY_ZSHENV"), request.ghosttyZshEnvPath);
                if (!request.origZdotDir.isEmpty()) {
                    plan.envSet.insert(QStringLiteral("GHOSTTY_ZSH_ZDOTDIR"), request.origZdotDir);
                } else {
                    plan.envUnset.append(QStringLiteral("GHOSTTY_ZSH_ZDOTDIR"));
                }
                plan.envUnset.append(QStringLiteral("GHOSTTY_UNION_ORIG_ZDOTDIR"));
            } else {
                plan.envUnset.append(QStringLiteral("GHOSTTY_UNION_GHOSTTY_ZSHENV"));
                plan.envUnset.append(QStringLiteral("GHOSTTY_ZSH_ZDOTDIR"));
                if (!request.origZdotDir.isEmpty()) {
                    plan.envSet.insert(QStringLiteral("GHOSTTY_UNION_ORIG_ZDOTDIR"), request.origZdotDir);
                } else {
                    plan.envUnset.append(QStringLiteral("GHOSTTY_UNION_ORIG_ZDOTDIR"));
                }
            }
        } else if (!request.ghosttyZshDir.isEmpty()) {
            if (!request.origZdotDir.isEmpty()) {
                plan.envSet.insert(QStringLiteral("GHOSTTY_ZSH_ZDOTDIR"), request.origZdotDir);
            } else {
                plan.envUnset.append(QStringLiteral("GHOSTTY_ZSH_ZDOTDIR"));
            }
            plan.envSet.insert(QStringLiteral("ZDOTDIR"), request.ghosttyZshDir);
        }
    }

    plan.envUnset.append(QStringLiteral("LINES"));
    plan.envUnset.append(QStringLiteral("COLUMNS"));

    plan.posixArgv.append(plan.program);
    if (plan.historyMode == HistoryMode::BashRc && !request.bashRcPath.isEmpty()) {
        plan.posixArgv.append(QStringLiteral("--rcfile"));
        plan.posixArgv.append(request.bashRcPath);
        plan.posixArgv.append(request.profile.args);
    } else if (plan.historyMode == HistoryMode::PowerShellPsReadLine && !request.paneHistoryPath.isEmpty()) {
        plan.posixArgv.append(request.profile.args);
        plan.posixArgv.append(QStringLiteral("-NoExit"));
        plan.posixArgv.append(QStringLiteral("-Command"));
        plan.posixArgv.append(GhosttyUnionHistory::powerShellInitCommand());
    } else {
        plan.posixArgv.append(request.profile.args);
    }

    plan.valid = true;
    return plan;
}

} // namespace GhosttyUnionShell
