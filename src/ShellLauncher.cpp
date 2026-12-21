#include "ShellLauncher.h"
#include "PaneHistory.h"
#include "ShellIntegrationScripts.h"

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
        const QString trimmed = arg.trimmed();
        if (trimmed.size() < 2 ||
            (trimmed.at(0) != QLatin1Char('-') && trimmed.at(0) != QLatin1Char('/'))) {
            continue;
        }
        const qsizetype colonIdx = trimmed.indexOf(QLatin1Char(':'), 1);
        const QString flag =
            (colonIdx > 1 ? trimmed.mid(1, colonIdx - 1) : trimmed.mid(1)).toLower();
        if (flag.isEmpty()) {
            continue;
        }
        const bool isCmd = (flag == QLatin1String("cmd")) ||
                           QLatin1String("command").startsWith(flag);
        const bool isCmdWithArgs = (flag == QLatin1String("cwa")) ||
                                   (flag.size() >= 8 && QLatin1String("commandwithargs").startsWith(flag));
        const bool isFile = QLatin1String("file").startsWith(flag);
        const bool isEncoded = (flag == QLatin1String("e") || flag == QLatin1String("ec")) ||
                               (flag.size() >= 2 && QLatin1String("encodedcommand").startsWith(flag));
        const bool isNonInteractive =
            flag.size() >= 4 && QLatin1String("noninteractive").startsWith(flag);
        if (isCmd || isCmdWithArgs || isFile || isEncoded || isNonInteractive) {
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

    auto appendDiagnostic = [&](const QString &line) {
        if (line.isEmpty()) {
            return;
        }
        if (!plan.diagnosticMessage.isEmpty()) {
            plan.diagnosticMessage.append(QLatin1Char('\n'));
        }
        plan.diagnosticMessage.append(line);
    };

    // Apply profile-defined environment first; internal hooks apply afterward with final precedence.
    for (auto it = request.profile.env.constBegin(); it != request.profile.env.constEnd(); ++it) {
        if (!it.key().isEmpty() && !it.key().contains(QLatin1Char('=')) &&
            !hasInvalidControlChars(it.key()) && !hasInvalidControlChars(it.value())) {
            eraseMatchingEnvSet(it.key());
            plan.envSet.insert(it.key(), it.value());
        }
    }

    // Resolve OSC 133 opt-out uniformly across Windows, Linux, and macOS with profile env precedence.
    bool osc133Disabled = request.disableOsc133Integration;
    for (auto it = plan.envSet.constBegin(); it != plan.envSet.constEnd(); ++it) {
        if (it.key().compare(QLatin1String("GHOSTTY_UNION_NO_OSC133"), envCase) == 0) {
            osc133Disabled = (it.value().trimmed() == QLatin1String("1"));
            break;
        }
    }
    if (osc133Disabled) {
        setInternalEnv(QStringLiteral("GHOSTTY_UNION_NO_OSC133"), QStringLiteral("1"));
    }

    // Determine HistoryMode safely per shell family and custom-arg collision rules.
    const bool isPowerShell = (request.profile.kind == ShellKind::PowerShell);
    const bool psConflict = isPowerShell && hasConflictingPowerShellHistoryArgs(request.profile.args);
    if (request.enablePaneHistory) {
        if (isPowerShell) {
            if (!psConflict) {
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
            appendDiagnostic(QStringLiteral(
                "seam_type=DELTA_AUDIT_GAP event_name=shell.history.skipped_unsupported id=%1")
                                 .arg(request.profile.id));
        }
    }

    const bool wantPsHistory =
        isPowerShell && plan.historyMode == HistoryMode::PowerShellPsReadLine &&
        !request.paneHistoryPath.isEmpty();
    const bool wantPsOsc133 = isPowerShell && !psConflict && !osc133Disabled;
    if (isPowerShell && !wantPsOsc133) {
        const QString reason = psConflict ? QStringLiteral("conflicting_args") : QStringLiteral("opt_out");
        appendDiagnostic(QStringLiteral(
            "seam_type=BOUNDARY_FAULT event_name=shell.launch.osc133_skipped reason=%1 id=%2")
                             .arg(reason, request.profile.id));
    }
    const QString psEncodedInit =
        (wantPsHistory || wantPsOsc133)
            ? GhosttyUnionHistory::encodePowerShellCommand(
                  GhosttyUnionHistory::powerShellInitScript(wantPsHistory, wantPsOsc133))
            : QString();

    if (request.targetOs == TargetOs::Windows) {
        setInternalEnv(QStringLiteral("TERM"), QStringLiteral("xterm-256color"));
        setInternalEnv(QStringLiteral("COLORTERM"), QStringLiteral("truecolor"));
        setInternalEnv(QStringLiteral("TERM_PROGRAM"), QStringLiteral("ghostty"));
        setInternalEnv(QStringLiteral("TERM_PROGRAM_VERSION"), QStringLiteral("1.4.0"));
        setInternalEnv(QStringLiteral("WT_SESSION"), QStringLiteral("ghostty-union"));

        if (wantPsHistory) {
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
            if (!psEncodedInit.isEmpty()) {
                winArgs.append(QStringLiteral("-NoExit"));
                winArgs.append(QStringLiteral("-EncodedCommand"));
                winArgs.append(psEncodedInit);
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
        const QString defaultRes = (request.targetOs == TargetOs::MacOS)
                                       ? QStringLiteral("/Applications/Ghostty.app/Contents/Resources/ghostty")
                                       : QStringLiteral("/usr/share/ghostty");
        const QString defaultBin = (request.targetOs == TargetOs::MacOS)
                                       ? QStringLiteral("/Applications/Ghostty.app/Contents/MacOS")
                                       : QStringLiteral("/usr/bin");
        const QString resDir = request.ghosttyResourcesDir.trimmed().isEmpty()
                                   ? defaultRes
                                   : request.ghosttyResourcesDir.trimmed();
        const QString binDir = request.ghosttyBinDir.trimmed().isEmpty()
                                   ? defaultBin
                                   : request.ghosttyBinDir.trimmed();
        setInternalEnv(QStringLiteral("GHOSTTY_RESOURCES_DIR"), resDir);
        setInternalEnv(QStringLiteral("GHOSTTY_BIN_DIR"), binDir);
        setInternalEnv(QStringLiteral("GHOSTTY_SHELL_FEATURES"), QStringLiteral("cursor,sudo,title,path"));
    }

    if (plan.historyMode != HistoryMode::None && !request.paneHistoryPath.isEmpty()) {
        setInternalEnv(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE"), request.paneHistoryPath);
    } else {
        unsetInternalEnv(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE"));
    }

    if (request.profile.kind == ShellKind::PosixZsh) {
        const bool useZshWrapper =
            (plan.historyMode == HistoryMode::ZshWrapper || !osc133Disabled) &&
            !request.zshWrapperDir.isEmpty();
        if (useZshWrapper) {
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
    } else if (!psEncodedInit.isEmpty()) {
        plan.posixArgv.append(request.profile.args);
        plan.posixArgv.append(QStringLiteral("-NoExit"));
        plan.posixArgv.append(QStringLiteral("-EncodedCommand"));
        plan.posixArgv.append(psEncodedInit);
    } else {
        plan.posixArgv.append(request.profile.args);
    }

    plan.valid = true;
    return plan;
}

} // namespace GhosttyUnionShell
