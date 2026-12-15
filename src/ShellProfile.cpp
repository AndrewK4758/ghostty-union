#include "ShellProfile.h"

#include <QFileInfo>
#include <QTextStream>

#include <algorithm>

namespace GhosttyUnionShell {

namespace {

QString extractBaseName(const QString &programOrName) {
    QString trimmed = programOrName.trimmed();
    if (trimmed.size() >= 2 &&
        ((trimmed.front() == QLatin1Char('"') && trimmed.back() == QLatin1Char('"')) ||
         (trimmed.front() == QLatin1Char('\'') && trimmed.back() == QLatin1Char('\'')))) {
        trimmed = trimmed.mid(1, trimmed.size() - 2);
    }
    const qsizetype slashIdx = std::max(trimmed.lastIndexOf(QLatin1Char('/')),
                                        trimmed.lastIndexOf(QLatin1Char('\\')));
    return (slashIdx >= 0) ? trimmed.mid(slashIdx + 1) : trimmed;
}

QString stripExeSuffix(const QString &baseName) {
    if (baseName.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)) {
        return baseName.chopped(4);
    }
    return baseName;
}

bool isUtilityWslDistro(const QString &name) {
    return name.compare(QStringLiteral("docker-desktop"), Qt::CaseInsensitive) == 0 ||
           name.compare(QStringLiteral("docker-desktop-data"), Qt::CaseInsensitive) == 0;
}

QString friendlyDisplayNameForBase(const QString &baseLower) {
    if (baseLower == QLatin1String("zsh")) return QStringLiteral("Zsh");
    if (baseLower == QLatin1String("bash")) return QStringLiteral("Bash");
    if (baseLower == QLatin1String("fish")) return QStringLiteral("Fish");
    if (baseLower == QLatin1String("pwsh")) return QStringLiteral("PowerShell");
    if (baseLower == QLatin1String("powershell")) return QStringLiteral("Windows PowerShell");
    if (baseLower == QLatin1String("cmd")) return QStringLiteral("Command Prompt");
    if (baseLower == QLatin1String("nu")) return QStringLiteral("Nushell");
    if (baseLower == QLatin1String("sh")) return QStringLiteral("POSIX Shell (sh)");
    if (baseLower == QLatin1String("dash")) return QStringLiteral("Dash");
    return baseLower;
}

} // namespace

TargetOs currentTargetOs() {
#if defined(Q_OS_WIN)
    return TargetOs::Windows;
#elif defined(Q_OS_MACOS)
    return TargetOs::MacOS;
#else
    return TargetOs::Linux;
#endif
}

bool hasInvalidControlChars(const QString &value) {
    for (const QChar ch : value) {
        const ushort u = ch.unicode();
        if (u < 0x20 || u == 0x7F) {
            return true;
        }
    }
    return false;
}

bool isValidWslDistroName(const QString &name) {
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty() || hasInvalidControlChars(trimmed)) {
        return false;
    }
    if (trimmed.startsWith(QLatin1Char('-')) ||
        trimmed.contains(QLatin1Char('/')) ||
        trimmed.contains(QLatin1Char('\\'))) {
        return false;
    }
    for (const QChar ch : trimmed) {
        if (ch.isSpace()) {
            return false;
        }
    }
    return !isUtilityWslDistro(trimmed);
}

bool ShellProfile::isValid() const {
    if (id.trimmed().isEmpty() || hasInvalidControlChars(id)) {
        return false;
    }
    if (program.trimmed().isEmpty() || hasInvalidControlChars(program)) {
        return false;
    }
    if (hasInvalidControlChars(displayName) || hasInvalidControlChars(startingDirectory)) {
        return false;
    }
    if (kind == ShellKind::WindowsWsl && !wslDistro.isEmpty() && !isValidWslDistroName(wslDistro)) {
        return false;
    }
    for (const QString &a : args) {
        if (hasInvalidControlChars(a)) {
            return false;
        }
    }
    return true;
}

QString ShellProfile::fallbackTitle() const {
    if (!displayName.trimmed().isEmpty()) {
        return displayName.trimmed();
    }
    const QString base = stripExeSuffix(extractBaseName(program));
    return base.isEmpty() ? QStringLiteral("shell") : base;
}

ShellKind classifyShellExecutable(const QString &programOrName) {
    const QString base = stripExeSuffix(extractBaseName(programOrName)).toLower();
    if (base == QLatin1String("zsh")) return ShellKind::PosixZsh;
    if (base == QLatin1String("bash")) return ShellKind::PosixBash;
    if (base == QLatin1String("fish")) return ShellKind::PosixFish;
    if (base == QLatin1String("sh") || base == QLatin1String("dash")) return ShellKind::PosixSh;
    if (base == QLatin1String("pwsh") || base == QLatin1String("powershell")) return ShellKind::PowerShell;
    if (base == QLatin1String("cmd")) return ShellKind::WindowsCmd;
    if (base == QLatin1String("wsl")) return ShellKind::WindowsWsl;
    return ShellKind::Custom;
}

QStringList tokenizeShellCommandString(const QString &raw) {
    QStringList tokens;
    QString current;
    bool inToken = false;
    QChar quoteChar;

    for (qsizetype i = 0; i < raw.size(); ++i) {
        const QChar ch = raw[i];
        if (!quoteChar.isNull()) {
            if (ch == quoteChar) {
                quoteChar = QChar();
            } else if (ch == QLatin1Char('\\') && quoteChar == QLatin1Char('"') &&
                       i + 1 < raw.size() && raw[i + 1] == QLatin1Char('"')) {
                current.append(QLatin1Char('"'));
                ++i;
            } else {
                current.append(ch);
            }
            continue;
        }
        if (ch.isSpace()) {
            if (inToken) {
                tokens.append(current);
                current.clear();
                inToken = false;
            }
            continue;
        }
        if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
            quoteChar = ch;
            inToken = true;
            continue;
        }
        current.append(ch);
        inToken = true;
    }
    if (inToken) {
        tokens.append(current);
    }
    return tokens;
}

ShellProfile profileFromCommandOverride(const QString &shellOverride, TargetOs os) {
    Q_UNUSED(os);
    const QString trimmed = shellOverride.trimmed();
    QStringList tokens;
    const QFileInfo directFi(trimmed);
    if (!trimmed.isEmpty() && directFi.exists() && directFi.isFile()) {
        tokens = QStringList{trimmed};
    } else {
        tokens = tokenizeShellCommandString(trimmed);
    }
    if (tokens.isEmpty()) {
        return {};
    }
    ShellProfile p;
    p.program = tokens.takeFirst();
    p.args = std::move(tokens);
    p.kind = classifyShellExecutable(p.program);
    const QString base = stripExeSuffix(extractBaseName(p.program)).toLower();
    if (p.kind == ShellKind::WindowsWsl) {
        for (int i = 0; i < p.args.size(); ++i) {
            if (p.args[i] == QLatin1String("-d") || p.args[i] == QLatin1String("--distribution")) {
                if (i + 1 >= p.args.size() || !isValidWslDistroName(p.args[i + 1])) return {};
                p.wslDistro = p.args[i + 1];
                p.args.removeAt(i + 1);
                p.args.removeAt(i);
                break;
            }
        }
    }
    if (p.wslDistro.isEmpty()) {
        p.id = QStringLiteral("adhoc:%1").arg(base.isEmpty() ? QStringLiteral("shell") : base);
    } else {
        p.id = p.args.isEmpty() ? QStringLiteral("wsl:%1").arg(p.wslDistro)
                                : QStringLiteral("adhoc:wsl:%1").arg(p.wslDistro);
    }
    p.displayName = p.wslDistro.isEmpty() ? friendlyDisplayNameForBase(base)
                                          : QStringLiteral("%1 (WSL)").arg(p.wslDistro);
    p.builtIn = false;
    return p;
}

std::optional<ShellProfile> findProfileByIdOrName(const QList<ShellProfile> &profiles,
                                                  const QString &query) {
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty()) {
        return std::nullopt;
    }
    for (const ShellProfile &p : profiles) {
        if (p.id.compare(trimmed, Qt::CaseInsensitive) == 0) {
            return p;
        }
    }
    for (const ShellProfile &p : profiles) {
        if (p.displayName.compare(trimmed, Qt::CaseInsensitive) == 0) {
            return p;
        }
    }
    return std::nullopt;
}

ShellProfile resolveDefaultProfile(const ShellCatalog &catalog,
                                   const std::optional<QString> &envShellOverride,
                                   TargetOs os) {
    const QString rawEnv = envShellOverride.has_value()
                               ? envShellOverride->trimmed()
                               : qEnvironmentVariable("GHOSTTY_UNION_SHELL").trimmed();
    if (!rawEnv.isEmpty() && !hasInvalidControlChars(rawEnv)) {
        ShellProfile envProfile = profileFromCommandOverride(rawEnv, os);
        if (envProfile.isValid()) {
            if (envProfile.args.isEmpty() && envProfile.wslDistro.isEmpty()) {
                const QString envBase = stripExeSuffix(extractBaseName(envProfile.program)).toLower();
                for (const ShellProfile &p : catalog.allProfiles) {
                    const QString catBase = stripExeSuffix(extractBaseName(p.program)).toLower();
                    if (p.builtIn && p.args.isEmpty() &&
                        (p.program.compare(envProfile.program, Qt::CaseInsensitive) == 0 ||
                         (!envBase.isEmpty() && catBase == envBase))) {
                        ShellProfile matched = p;
                        if (envProfile.program.contains(QLatin1Char('/')) ||
                            envProfile.program.contains(QLatin1Char('\\'))) {
                            matched.program = envProfile.program;
                        }
                        return matched;
                    }
                }
            }
            return envProfile;
        }
    }

    if (!catalog.defaultProfileId.isEmpty()) {
        if (const auto found = findProfileByIdOrName(catalog.allProfiles, catalog.defaultProfileId)) {
            return *found;
        }
    }
    if (!catalog.visibleProfiles.isEmpty()) {
        return catalog.visibleProfiles.first();
    }
    if (!catalog.allProfiles.isEmpty()) {
        return catalog.allProfiles.first();
    }

    ShellProfile fallback;
    if (os == TargetOs::Windows) {
        fallback.id = QStringLiteral("cmd");
        fallback.displayName = QStringLiteral("Command Prompt");
        fallback.program = QStringLiteral("cmd.exe");
        fallback.kind = ShellKind::WindowsCmd;
    } else {
        fallback.id = QStringLiteral("sh");
        fallback.displayName = QStringLiteral("POSIX Shell (sh)");
        fallback.program = QStringLiteral("/bin/sh");
        fallback.kind = ShellKind::PosixSh;
    }
    fallback.builtIn = true;
    return fallback;
}

RestoreProfileResult resolveProfileForRestore(const QString &savedProfileId,
                                              const QString &savedProgram,
                                              const QStringList &savedArgs,
                                              const ShellCatalog &catalog,
                                              const std::optional<QString> &envShellOverride,
                                              TargetOs os) {
    const QString trimmedId = savedProfileId.trimmed();
    const QString trimmedProg = savedProgram.trimmed();

    if (trimmedId.isEmpty() && trimmedProg.isEmpty()) {
        return {resolveDefaultProfile(catalog, envShellOverride, os), false, {}};
    }

    if (!trimmedId.isEmpty()) {
        if (const auto found = findProfileByIdOrName(catalog.allProfiles, trimmedId)) {
            return {*found, false, {}};
        }
    }

    if (!trimmedProg.isEmpty() && !hasInvalidControlChars(trimmedProg)) {
        const bool isAdHoc = trimmedId.isEmpty() || trimmedId.startsWith(QStringLiteral("adhoc:"));
        if (isAdHoc) {
            ShellProfile adhoc;
            adhoc.id = trimmedId.isEmpty()
                           ? QStringLiteral("adhoc:%1").arg(stripExeSuffix(extractBaseName(trimmedProg)).toLower())
                           : trimmedId;
            adhoc.program = trimmedProg;
            adhoc.args = savedArgs;
            adhoc.kind = classifyShellExecutable(trimmedProg);
            if (adhoc.kind == ShellKind::WindowsWsl) {
                for (int i = 0; i + 1 < adhoc.args.size(); ++i) {
                    if (adhoc.args[i] == QLatin1String("-d") || adhoc.args[i] == QLatin1String("--distribution")) {
                        if (isValidWslDistroName(adhoc.args[i + 1])) {
                            adhoc.wslDistro = adhoc.args[i + 1];
                            adhoc.args.removeAt(i + 1);
                            adhoc.args.removeAt(i);
                        }
                        break;
                    }
                }
            }
            adhoc.displayName = adhoc.wslDistro.isEmpty() ? adhoc.fallbackTitle()
                                                          : QStringLiteral("%1 (WSL)").arg(adhoc.wslDistro);
            adhoc.builtIn = false;
            if (adhoc.isValid()) {
                return {adhoc, false, {}};
            }
        }
    }

    const ShellProfile fallback = resolveDefaultProfile(catalog, envShellOverride, os);
    const QString diag = QStringLiteral(
        "seam_type=RULE_DIVERGENCE event_name=shell.profile.restore_fallback "
        "missing_id=%1 fallback_id=%2")
                             .arg(trimmedId.isEmpty() ? trimmedProg : trimmedId, fallback.id);
    QTextStream(stderr) << "ghostty-union: " << diag << "\n";
    return {fallback, true, diag};
}

CliProfileResult resolveCliProfile(const QString &profileArg,
                                   const QString &shellArg,
                                   const ShellCatalog &catalog,
                                   TargetOs os) {
    CliProfileResult res;
    const QString trimmedProfile = profileArg.trimmed();
    const QString trimmedShell = shellArg.trimmed();

    if (trimmedProfile.isEmpty() && trimmedShell.isEmpty()) {
        return res;
    }

    res.bypassSessionRestore = true;

    if (!trimmedShell.isEmpty()) {
        if (!trimmedProfile.isEmpty()) {
            res.warnings.append(QStringLiteral(
                "ghostty-union: both --shell and --profile specified; --shell '%1' takes precedence.")
                                    .arg(trimmedShell));
        }
        ShellProfile adhoc = profileFromCommandOverride(trimmedShell, os);
        if (adhoc.isValid()) {
            res.profile = std::move(adhoc);
            return res;
        }
        res.warnings.append(QStringLiteral(
            "ghostty-union: invalid --shell value '%1'; using default profile.").arg(trimmedShell));
        res.profile = resolveDefaultProfile(catalog, std::optional<QString>(QString()), os);
        return res;
    }

    if (const auto found = findProfileByIdOrName(catalog.allProfiles, trimmedProfile)) {
        res.profile = *found;
        return res;
    }

    QStringList availIds;
    for (const ShellProfile &p : catalog.allProfiles) {
        availIds.append(p.id);
    }
    res.warnings.append(QStringLiteral(
        "ghostty-union: unknown profile '%1' (available: %2); using default profile.")
                            .arg(trimmedProfile, availIds.join(QStringLiteral(", "))));
    res.profile = resolveDefaultProfile(catalog, std::optional<QString>(QString()), os);
    return res;
}

} // namespace GhosttyUnionShell
