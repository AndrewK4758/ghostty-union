#include "ShellLauncher.h"
#include "PaneHistory.h"

#include <QFileInfo>

namespace GhosttyUnionShell {

namespace {

bool isUncOrNetworkSharePath(const QString &path) {
    return path.size() >= 2 &&
           (path[0] == QLatin1Char('/') || path[0] == QLatin1Char('\\')) &&
           (path[1] == QLatin1Char('/') || path[1] == QLatin1Char('\\'));
}

bool isWindowsDriveLikePath(const QString &path) {
    return path.size() >= 3 && path[0].isLetter() && path[1] == QLatin1Char(':') &&
           (path[2] == QLatin1Char('\\') || path[2] == QLatin1Char('/'));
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
    if (path.isEmpty() || hasInvalidControlChars(path) || isPosixGuestLikePath(path) ||
        isUncOrNetworkSharePath(path)) {
        return false;
    }
    if (currentTargetOs() == TargetOs::Windows) {
        const QFileInfo fi(path);
        return fi.exists() && fi.isDir();
    }
    return isWindowsDriveLikePath(path);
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

    const Qt::CaseSensitivity envCase =
        (request.targetOs == TargetOs::Windows) ? Qt::CaseInsensitive : Qt::CaseSensitive;
    auto eraseMatchingEnvSet = [&](const QString &key) {
        for (auto it = plan.envSet.begin(); it != plan.envSet.end();) {
            if (it.key().compare(key, envCase) == 0) {
                it = plan.envSet.erase(it);
            } else {
                ++it;
            }
        }
    };
    auto eraseMatchingEnvUnset = [&](const QString &key) {
        for (qsizetype i = plan.envUnset.size() - 1; i >= 0; --i) {
            if (plan.envUnset[i].compare(key, envCase) == 0) {
                plan.envUnset.removeAt(i);
            }
        }
    };
    auto setInternalEnv = [&](const QString &key, const QString &val) {
        eraseMatchingEnvSet(key);
        eraseMatchingEnvUnset(key);
        plan.envSet.insert(key, val);
    };
    auto unsetInternalEnv = [&](const QString &key) {
        eraseMatchingEnvSet(key);
        eraseMatchingEnvUnset(key);
        plan.envUnset.append(key);
    };

    // Apply profile-defined environment first; internal hooks apply afterward with final precedence.
    for (auto it = request.profile.env.constBegin(); it != request.profile.env.constEnd(); ++it) {
        if (!it.key().isEmpty() && !it.key().contains(QLatin1Char('=')) &&
            !hasInvalidControlChars(it.key()) && !hasInvalidControlChars(it.value())) {
            eraseMatchingEnvSet(it.key());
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
        setInternalEnv(QStringLiteral("TERM"), QStringLiteral("xterm-256color"));
        setInternalEnv(QStringLiteral("COLORTERM"), QStringLiteral("truecolor"));
        setInternalEnv(QStringLiteral("TERM_PROGRAM"), QStringLiteral("ghostty"));
        setInternalEnv(QStringLiteral("TERM_PROGRAM_VERSION"), QStringLiteral("1.4.0"));
        setInternalEnv(QStringLiteral("WT_SESSION"), QStringLiteral("ghostty-union"));

        if (plan.historyMode == HistoryMode::PowerShellPsReadLine && !request.paneHistoryPath.isEmpty()) {
            setInternalEnv(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE"),
                           toWindowsSeparators(request.paneHistoryPath));
        } else {
            unsetInternalEnv(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE"));
        }

        QStringList winArgs;
        if (request.profile.kind == ShellKind::WindowsWsl) {
            if (!request.profile.wslDistro.isEmpty()) {
                winArgs.append(QStringLiteral("-d"));
                winArgs.append(request.profile.wslDistro);
            }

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
    const QString customTi = request.terminfoOverride.trimmed();
    const bool useCustomTi = !customTi.isEmpty()
                             && customTi.compare(QLatin1String("auto"), Qt::CaseInsensitive) != 0;
    const QString effectiveTerm = useCustomTi
                                      ? customTi
                                      : (request.hasGhosttyTerminfo ? QStringLiteral("xterm-ghostty")
                                                                    : QStringLiteral("xterm-256color"));
    setInternalEnv(QStringLiteral("TERM"), effectiveTerm);
    if (effectiveTerm == QLatin1String("xterm-ghostty") && request.hasGhosttyTerminfo) {
        const QString tiDir = request.ghosttyTerminfoDir.trimmed().isEmpty()
                                  ? QStringLiteral("/usr/share/terminfo")
                                  : request.ghosttyTerminfoDir.trimmed();
        setInternalEnv(QStringLiteral("TERMINFO"), tiDir);
    }
    setInternalEnv(QStringLiteral("COLORTERM"), QStringLiteral("truecolor"));
    setInternalEnv(QStringLiteral("TERM_PROGRAM"), QStringLiteral("ghostty"));
    setInternalEnv(QStringLiteral("TERM_PROGRAM_VERSION"), QStringLiteral("1.4.0"));
    if (request.hasGhosttyResources) {
        setInternalEnv(QStringLiteral("GHOSTTY_RESOURCES_DIR"), QStringLiteral("/usr/share/ghostty"));
        setInternalEnv(QStringLiteral("GHOSTTY_BIN_DIR"), QStringLiteral("/usr/bin"));
        setInternalEnv(QStringLiteral("GHOSTTY_SHELL_FEATURES"), QStringLiteral("cursor,sudo,title,path"));
    }

    if (plan.historyMode != HistoryMode::None && !request.paneHistoryPath.isEmpty()) {
        setInternalEnv(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE"), request.paneHistoryPath);
    } else {
        unsetInternalEnv(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE"));
    }

    const bool osc133Disabled =
        request.disableOsc133Integration ||
        (request.profile.env.value(QStringLiteral("GHOSTTY_UNION_NO_OSC133")).trimmed() ==
         QLatin1String("1"));
    if (osc133Disabled) {
        setInternalEnv(QStringLiteral("GHOSTTY_UNION_NO_OSC133"), QStringLiteral("1"));
    }

    if (request.profile.kind == ShellKind::PosixZsh) {
        if (plan.historyMode == HistoryMode::ZshWrapper && !request.zshWrapperDir.isEmpty()) {
            setInternalEnv(QStringLiteral("ZDOTDIR"), request.zshWrapperDir);
            if (!osc133Disabled && !request.ghosttyZshEnvPath.isEmpty()) {
                setInternalEnv(QStringLiteral("GHOSTTY_UNION_GHOSTTY_ZSHENV"), request.ghosttyZshEnvPath);
                if (!request.origZdotDir.isEmpty()) {
                    setInternalEnv(QStringLiteral("GHOSTTY_ZSH_ZDOTDIR"), request.origZdotDir);
                } else {
                    unsetInternalEnv(QStringLiteral("GHOSTTY_ZSH_ZDOTDIR"));
                }
                unsetInternalEnv(QStringLiteral("GHOSTTY_UNION_ORIG_ZDOTDIR"));
            } else {
                unsetInternalEnv(QStringLiteral("GHOSTTY_UNION_GHOSTTY_ZSHENV"));
                unsetInternalEnv(QStringLiteral("GHOSTTY_ZSH_ZDOTDIR"));
                if (!request.origZdotDir.isEmpty()) {
                    setInternalEnv(QStringLiteral("GHOSTTY_UNION_ORIG_ZDOTDIR"), request.origZdotDir);
                } else {
                    unsetInternalEnv(QStringLiteral("GHOSTTY_UNION_ORIG_ZDOTDIR"));
                }
            }
        } else if (!osc133Disabled && !request.ghosttyZshDir.isEmpty()) {
            if (!request.origZdotDir.isEmpty()) {
                setInternalEnv(QStringLiteral("GHOSTTY_ZSH_ZDOTDIR"), request.origZdotDir);
            } else {
                unsetInternalEnv(QStringLiteral("GHOSTTY_ZSH_ZDOTDIR"));
            }
            setInternalEnv(QStringLiteral("ZDOTDIR"), request.ghosttyZshDir);
        } else if (osc133Disabled) {
            unsetInternalEnv(QStringLiteral("GHOSTTY_UNION_GHOSTTY_ZSHENV"));
            unsetInternalEnv(QStringLiteral("GHOSTTY_ZSH_ZDOTDIR"));
            if (!request.origZdotDir.isEmpty()) {
                setInternalEnv(QStringLiteral("ZDOTDIR"), request.origZdotDir);
            }
        }
    }

    unsetInternalEnv(QStringLiteral("LINES"));
    unsetInternalEnv(QStringLiteral("COLUMNS"));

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
