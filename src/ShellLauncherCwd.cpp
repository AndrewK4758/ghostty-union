#include "ShellLauncher.h"

#include <QDir>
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

QString toWindowsSeparators(QString path) {
    path.replace(QLatin1Char('/'), QLatin1Char('\\'));
    return path;
}

QString defaultFallbackHome(const QString &fallbackHome) {
    return fallbackHome.isEmpty() ? QDir::homePath() : fallbackHome;
}

bool isValidNativeCwdForOs(const QString &path, TargetOs os) {
    if (path.isEmpty() || hasInvalidControlChars(path) || isUncOrNetworkSharePath(path)) {
        return false;
    }
    if (os == TargetOs::Windows) {
        if (isPosixGuestLikePath(path)) {
            return false;
        }
        if (os == currentTargetOs()) {
            const QFileInfo fi(path);
            return fi.exists() && fi.isDir();
        }
        return isWindowsDriveLikePath(path);
    }
    if (os == currentTargetOs()) {
        const QFileInfo fi(path);
        return fi.exists() && fi.isDir();
    }
    return path.startsWith(QLatin1Char('/'));
}

} // namespace

CwdPolicy cwdPolicyForProfile(const ShellProfile &profile, TargetOs os) {
    if (profile.kind == ShellKind::WindowsWsl) {
        return CwdPolicy::GuestOsc7Only;
    }
    if (profile.kind == ShellKind::PowerShell && os != TargetOs::Windows) {
        return CwdPolicy::Osc7Preferred;
    }
    return CwdPolicy::HostProcPreferred;
}

bool shouldAcceptOsc7Host(CwdPolicy policy) {
    return policy == CwdPolicy::GuestOsc7Only;
}

bool isValidWslGuestPath(const QString &path) {
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty() || hasInvalidControlChars(trimmed) ||
        trimmed.startsWith(QLatin1Char('-')) || isUncOrNetworkSharePath(trimmed)) {
        return false;
    }
    return trimmed.startsWith(QLatin1Char('/')) ||
           trimmed == QLatin1String("~") ||
           trimmed.startsWith(QLatin1String("~/"));
}

QString quoteWin32Arg(const QString &arg) {
    if (arg.isEmpty()) {
        return QStringLiteral("\"\"");
    }
    bool needsQuotes = false;
    for (const QChar ch : arg) {
        if (ch == QLatin1Char(' ') || ch == QLatin1Char('\t') || ch == QLatin1Char('"')) {
            needsQuotes = true;
            break;
        }
    }
    if (!needsQuotes) {
        return arg;
    }

    QString out;
    out.reserve(arg.size() + 4);
    out.append(QLatin1Char('"'));
    int backslashes = 0;
    for (const QChar ch : arg) {
        if (ch == QLatin1Char('\\')) {
            ++backslashes;
        } else if (ch == QLatin1Char('"')) {
            out.append(QString(backslashes * 2 + 1, QLatin1Char('\\')));
            out.append(QLatin1Char('"'));
            backslashes = 0;
        } else {
            if (backslashes > 0) {
                out.append(QString(backslashes, QLatin1Char('\\')));
                backslashes = 0;
            }
            out.append(ch);
        }
    }
    if (backslashes > 0) {
        out.append(QString(backslashes * 2, QLatin1Char('\\')));
    }
    out.append(QLatin1Char('"'));
    return out;
}

QString buildWin32CommandLine(const QString &program, const QStringList &args) {
    QString cmdLine = quoteWin32Arg(toWindowsSeparators(program));
    for (const QString &arg : args) {
        cmdLine.append(QLatin1Char(' '));
        cmdLine.append(quoteWin32Arg(arg));
    }
    return cmdLine;
}

RestoredCwdResult resolveRestoredCwdWithDiagnostic(const ShellProfile &profile,
                                                     const QString &savedCwd,
                                                     TargetOs os,
                                                     const QString &fallbackHome) {
    const QString trimmed = savedCwd.trimmed();
    if (profile.kind == ShellKind::WindowsWsl && os == TargetOs::Windows) {
        if (isValidWslGuestPath(trimmed)) {
            return {trimmed, false, {}};
        }
        if (isValidNativeCwdForOs(trimmed, os)) {
            return {toWindowsSeparators(trimmed), false, {}};
        }
        if (trimmed.isEmpty()) {
            return {QStringLiteral("~"), false, {}};
        }
        return {QStringLiteral("~"),
                true,
                QStringLiteral("Working directory unavailable (%1); fell back to ~").arg(trimmed)};
    }

    if (isValidNativeCwdForOs(trimmed, os)) {
        const QString resolved =
            (os == currentTargetOs()) ? QFileInfo(trimmed).absoluteFilePath() : trimmed;
        return {resolved, false, {}};
    }
    const QString home = defaultFallbackHome(fallbackHome);
    if (trimmed.isEmpty()) {
        return {home, false, {}};
    }
    return {home,
            true,
            QStringLiteral("Working directory unavailable (%1); fell back to %2").arg(trimmed, home)};
}

QString resolveRestoredCwd(const ShellProfile &profile,
                           const QString &savedCwd,
                           TargetOs os,
                           const QString &fallbackHome) {
    return resolveRestoredCwdWithDiagnostic(profile, savedCwd, os, fallbackHome).path;
}

QString resolveInitialCwd(const ShellProfile &targetProfile,
                          const QString &explicitCwd,
                          const QString &inheritedCwd,
                          std::optional<ShellKind> inheritedKind,
                          TargetOs os,
                          const QString &fallbackHome) {
    const QString home = defaultFallbackHome(fallbackHome);
    const QString trimmedExplicit = explicitCwd.trimmed();
    const QString trimmedStart = targetProfile.startingDirectory.trimmed();
    const QString trimmedInherited = inheritedCwd.trimmed();

    auto validateForTarget = [&](const QString &candidate) -> QString {
        if (candidate.isEmpty() || hasInvalidControlChars(candidate)) {
            return {};
        }
        if (targetProfile.kind == ShellKind::WindowsWsl && os == TargetOs::Windows) {
            if (isValidWslGuestPath(candidate)) {
                return candidate;
            }
            if (isValidNativeCwdForOs(candidate, os)) {
                return toWindowsSeparators(candidate);
            }
            return {};
        }
        if (isValidNativeCwdForOs(candidate, os)) {
            return candidate;
        }
        return {};
    };

    if (!trimmedExplicit.isEmpty()) {
        if (const QString valid = validateForTarget(trimmedExplicit); !valid.isEmpty()) {
            return valid;
        }
    }

    if (!trimmedStart.isEmpty()) {
        if (const QString valid = validateForTarget(trimmedStart); !valid.isEmpty()) {
            return valid;
        }
    }

    if (!trimmedInherited.isEmpty()) {
        if (os == TargetOs::Windows && targetProfile.kind == ShellKind::WindowsWsl) {
            if (inheritedKind.has_value() && *inheritedKind == ShellKind::WindowsWsl) {
                if (const QString valid = validateForTarget(trimmedInherited); !valid.isEmpty()) {
                    return valid;
                }
            }
            return QStringLiteral("~");
        }
        if (os == TargetOs::Windows && targetProfile.kind != ShellKind::WindowsWsl) {
            if ((inheritedKind.has_value() && *inheritedKind == ShellKind::WindowsWsl) ||
                isPosixGuestLikePath(trimmedInherited)) {
                return home;
            }
        }
        if (const QString valid = validateForTarget(trimmedInherited); !valid.isEmpty()) {
            return valid;
        }
    }

    if (targetProfile.kind == ShellKind::WindowsWsl && os == TargetOs::Windows) {
        return QStringLiteral("~");
    }
    return home;
}

QString resolveLiveCwd(CwdPolicy policy,
                       const QString &osc7Pwd,
                       bool hasOsc7Pwd,
                       const QString &procCwd) {
    if (policy == CwdPolicy::GuestOsc7Only) {
        return osc7Pwd;
    }
    if (policy == CwdPolicy::Osc7Preferred && hasOsc7Pwd && !osc7Pwd.isEmpty()) {
        return osc7Pwd;
    }
    if (!procCwd.isEmpty()) {
        if (!osc7Pwd.isEmpty()) {
            const QFileInfo pwdInfo(osc7Pwd);
            const QFileInfo procInfo(procCwd);
            if (pwdInfo.exists() && pwdInfo.isDir() &&
                pwdInfo.canonicalFilePath() == procInfo.canonicalFilePath()) {
                return osc7Pwd;
            }
        }
        return procCwd;
    }
    return osc7Pwd;
}

} // namespace GhosttyUnionShell
