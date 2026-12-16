#include "ShellProfile.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>
#include <iterator>
#include <string>

#ifdef Q_OS_WIN
#include <windows.h>
#include <winreg.h>
#endif

namespace GhosttyUnionShell {

namespace {

QString extractBaseName(const QString &programOrName) {
    QString s = programOrName.trimmed();
    if (s.size() >= 2 && ((s.front() == QLatin1Char('"') && s.back() == QLatin1Char('"')) ||
                          (s.front() == QLatin1Char('\'') && s.back() == QLatin1Char('\'')))) {
        s = s.mid(1, s.size() - 2);
    }
    const qsizetype idx = std::max(s.lastIndexOf(QLatin1Char('/')), s.lastIndexOf(QLatin1Char('\\')));
    return (idx >= 0) ? s.mid(idx + 1) : s;
}

QString stripExeSuffix(const QString &baseName) {
    return baseName.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive) ? baseName.chopped(4) : baseName;
}

QString posixDisplayNameForBase(const QString &baseLower) {
    if (baseLower == QLatin1String("zsh")) return QStringLiteral("Zsh");
    if (baseLower == QLatin1String("bash")) return QStringLiteral("Bash");
    if (baseLower == QLatin1String("fish")) return QStringLiteral("Fish");
    if (baseLower == QLatin1String("pwsh")) return QStringLiteral("PowerShell");
    if (baseLower == QLatin1String("nu")) return QStringLiteral("Nushell");
    if (baseLower == QLatin1String("sh")) return QStringLiteral("POSIX Shell (sh)");
    if (baseLower == QLatin1String("dash")) return QStringLiteral("Dash");
    return baseLower;
}

bool isUsableExecutableFile(const QString &path) {
    if (path.isEmpty() || hasInvalidControlChars(path)) return false;
    const QFileInfo fi(path);
    return fi.exists() && fi.isFile() && fi.isExecutable();
}

#ifdef Q_OS_WIN
QList<LxssDistroRecord> readWindowsLxssRegistry() {
    QList<LxssDistroRecord> records;
    HKEY rootKey = nullptr;
    if (::RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Lxss",
                        0, KEY_READ, &rootKey) != ERROR_SUCCESS) {
        return records;
    }

    auto readRegString = [](HKEY key, LPCWSTR valueName) -> QString {
        DWORD type = 0, sizeBytes = 0;
        if (::RegQueryValueExW(key, valueName, nullptr, &type, nullptr, &sizeBytes) != ERROR_SUCCESS ||
            (type != REG_SZ && type != REG_EXPAND_SZ) || sizeBytes == 0) {
            return {};
        }
        std::wstring buf((sizeBytes / sizeof(wchar_t)) + 2, L'\0');
        if (::RegQueryValueExW(key, valueName, nullptr, &type,
                               reinterpret_cast<LPBYTE>(buf.data()), &sizeBytes) != ERROR_SUCCESS) {
            return {};
        }
        return QString::fromWCharArray(buf.c_str()).trimmed();
    };

    const QString defaultGuid = readRegString(rootKey, L"DefaultDistribution");
    for (DWORD idx = 0;; ++idx) {
        wchar_t subName[256];
        DWORD subNameLen = static_cast<DWORD>(std::size(subName));
        const LONG res = ::RegEnumKeyExW(rootKey, idx, subName, &subNameLen, nullptr, nullptr, nullptr, nullptr);
        if (res == ERROR_NO_MORE_ITEMS) break;
        if (res != ERROR_SUCCESS) continue;

        HKEY subKey = nullptr;
        if (::RegOpenKeyExW(rootKey, subName, 0, KEY_READ, &subKey) != ERROR_SUCCESS) continue;
        const QString distroName = readRegString(subKey, L"DistributionName");
        DWORD state = 1, stateType = 0, stateSize = sizeof(state);
        if (::RegQueryValueExW(subKey, L"State", nullptr, &stateType,
                               reinterpret_cast<LPBYTE>(&state), &stateSize) != ERROR_SUCCESS ||
            stateType != REG_DWORD) {
            state = 1;
        }
        ::RegCloseKey(subKey);

        if (!distroName.isEmpty()) {
            const QString guidStr = QString::fromWCharArray(subName, static_cast<qsizetype>(subNameLen));
            records.append(LxssDistroRecord{
                distroName,
                !defaultGuid.isEmpty() && guidStr.compare(defaultGuid, Qt::CaseInsensitive) == 0,
                static_cast<int>(state),
            });
        }
    }
    ::RegCloseKey(rootKey);
    return records;
}
#endif

QList<ShellProfile> discoverPosixBuiltIns(const ShellDiscoveryContext &ctx) {
    QList<ShellProfile> out;
    QSet<QString> seenCanonical, seenIds;

    auto addCandidate = [&](const QString &rawPath, bool verifyExecutable) {
        const QString path = rawPath.trimmed();
        if (path.isEmpty() || hasInvalidControlChars(path) ||
            (verifyExecutable && !isUsableExecutableFile(path))) {
            return;
        }
        const QFileInfo fi(path);
        const QString canonical = fi.exists() ? fi.canonicalFilePath() : path;
        const QString canonicalKey = canonical.isEmpty() ? path : canonical;
        const QString baseLower = stripExeSuffix(extractBaseName(path)).toLower();
        const QString canonicalScopedKey = baseLower + QLatin1Char(':') + canonicalKey;
        if (seenCanonical.contains(canonicalScopedKey) || seenIds.contains(baseLower) || baseLower.isEmpty() ||
            baseLower == QLatin1String("rbash") || baseLower == QLatin1String("git-shell") ||
            baseLower == QLatin1String("nologin") || baseLower == QLatin1String("false") ||
            baseLower.contains(QLatin1String("fallback"))) {
            return;
        }
        seenCanonical.insert(canonicalScopedKey);
        seenIds.insert(baseLower);
        ShellProfile p;
        p.id = baseLower;
        p.displayName = posixDisplayNameForBase(baseLower);
        p.program = path;
        p.kind = classifyShellExecutable(path);
        p.builtIn = true;
        out.append(std::move(p));
    };

    if (ctx.posixShellCandidatesOverride.has_value()) {
        if (ctx.posixEnvShellOverride.has_value() && !ctx.posixEnvShellOverride->trimmed().isEmpty()) {
            addCandidate(*ctx.posixEnvShellOverride, false);
        }
        for (const QString &cand : *ctx.posixShellCandidatesOverride) addCandidate(cand, false);
    } else {
        const QString envShell = ctx.posixEnvShellOverride.has_value()
                                     ? ctx.posixEnvShellOverride->trimmed()
                                     : qEnvironmentVariable("SHELL").trimmed();
        if (!envShell.isEmpty()) addCandidate(envShell, true);
        for (const char *name : {"zsh", "bash", "fish", "pwsh", "nu", "sh"}) {
            if (const QString found = QStandardPaths::findExecutable(QString::fromLatin1(name)); !found.isEmpty()) {
                addCandidate(found, true);
            }
        }
        QFile etcShells(QStringLiteral("/etc/shells"));
        if (etcShells.open(QIODevice::ReadOnly | QIODevice::Text)) {
            while (!etcShells.atEnd()) {
                const QString line = QString::fromUtf8(etcShells.readLine()).trimmed();
                if (!line.isEmpty() && !line.startsWith(QLatin1Char('#'))) addCandidate(line, true);
            }
        }
    }

    if (out.isEmpty()) {
        ShellProfile fallback;
        fallback.id = QStringLiteral("sh");
        fallback.displayName = QStringLiteral("POSIX Shell (sh)");
        fallback.program = QStringLiteral("/bin/sh");
        fallback.kind = ShellKind::PosixSh;
        fallback.builtIn = true;
        out.append(std::move(fallback));
    }
    return out;
}

QList<ShellProfile> discoverWindowsBuiltIns(const ShellDiscoveryContext &ctx) {
    QList<ShellProfile> out;
    auto addWinShell = [&](const QString &id, const QString &name, const QString &prog, ShellKind kind) {
        if (prog.isEmpty()) return;
        ShellProfile p;
        p.id = id;
        p.displayName = name;
        p.program = prog;
        p.kind = kind;
        p.builtIn = true;
        out.append(std::move(p));
    };

#ifdef Q_OS_WIN
    QString pwshExe = QStandardPaths::findExecutable(QStringLiteral("pwsh.exe"));
    if (pwshExe.isEmpty()) {
        const QString progFiles = qEnvironmentVariable("ProgramFiles");
        const QString cand = progFiles.isEmpty() ? QString() : QDir(progFiles).filePath(QStringLiteral("PowerShell/7/pwsh.exe"));
        if (!cand.isEmpty() && QFileInfo::exists(cand)) pwshExe = QDir::toNativeSeparators(cand);
    }
    addWinShell(QStringLiteral("pwsh"), QStringLiteral("PowerShell 7"), pwshExe, ShellKind::PowerShell);
    addWinShell(QStringLiteral("powershell"), QStringLiteral("Windows PowerShell"),
                QStandardPaths::findExecutable(QStringLiteral("powershell.exe")), ShellKind::PowerShell);
    QString cmdExe = qEnvironmentVariable("COMSPEC").trimmed();
    if (cmdExe.isEmpty()) cmdExe = QStandardPaths::findExecutable(QStringLiteral("cmd.exe"));
    addWinShell(QStringLiteral("cmd"), QStringLiteral("Command Prompt"),
                cmdExe.isEmpty() ? QStringLiteral("cmd.exe") : cmdExe, ShellKind::WindowsCmd);
    QStringList gitBases;
    if (const QString progFiles = qEnvironmentVariable("ProgramFiles"); !progFiles.isEmpty()) {
        gitBases.append(progFiles);
    }
    if (const QString localAppData = qEnvironmentVariable("LOCALAPPDATA"); !localAppData.isEmpty()) {
        gitBases.append(QDir(localAppData).filePath(QStringLiteral("Programs")));
    }
    for (const QString &base : gitBases) {
        const QString cand = QDir(base).filePath(QStringLiteral("Git/bin/bash.exe"));
        if (QFileInfo(cand).isFile()) {
            addWinShell(QStringLiteral("git-bash"), QStringLiteral("Git Bash"),
                        QDir::toNativeSeparators(cand), ShellKind::PosixBash);
            break;
        }
    }
    QString wslExe = QStandardPaths::findExecutable(QStringLiteral("wsl.exe"));
    if (wslExe.isEmpty()) wslExe = QStringLiteral("wsl.exe");
    const auto lxss = ctx.lxssRecordsOverride.has_value() ? *ctx.lxssRecordsOverride : readWindowsLxssRegistry();
    for (ShellProfile &wsl : parseLxssDistros(lxss, wslExe)) out.append(std::move(wsl));
#else
    addWinShell(QStringLiteral("pwsh"), QStringLiteral("PowerShell 7"), QStringLiteral("pwsh.exe"), ShellKind::PowerShell);
    addWinShell(QStringLiteral("powershell"), QStringLiteral("Windows PowerShell"), QStringLiteral("powershell.exe"), ShellKind::PowerShell);
    addWinShell(QStringLiteral("cmd"), QStringLiteral("Command Prompt"), QStringLiteral("cmd.exe"), ShellKind::WindowsCmd);
    if (ctx.lxssRecordsOverride.has_value()) {
        for (ShellProfile &wsl : parseLxssDistros(*ctx.lxssRecordsOverride)) out.append(std::move(wsl));
    }
#endif
    return out;
}

} // namespace

QList<ShellProfile> parseLxssDistros(const QList<LxssDistroRecord> &records,
                                     const QString &wslExecutable) {
    QList<LxssDistroRecord> filtered;
    QSet<QString> seenLower;
    for (const LxssDistroRecord &rec : records) {
        const QString trimmed = rec.name.trimmed();
        if (rec.state != 1 || !isValidWslDistroName(trimmed)) {
            continue;
        }
        const QString key = trimmed.toLower();
        if (seenLower.contains(key)) {
            continue;
        }
        seenLower.insert(key);
        LxssDistroRecord clean = rec;
        clean.name = trimmed;
        filtered.append(std::move(clean));
    }

    std::stable_sort(filtered.begin(), filtered.end(), [](const LxssDistroRecord &a, const LxssDistroRecord &b) {
        if (a.isDefault != b.isDefault) {
            return a.isDefault;
        }
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });

    QList<ShellProfile> profiles;
    profiles.reserve(filtered.size());
    for (const LxssDistroRecord &rec : filtered) {
        ShellProfile p;
        p.id = QStringLiteral("wsl:%1").arg(rec.name);
        p.displayName = QStringLiteral("%1 (WSL)").arg(rec.name);
        p.program = wslExecutable.isEmpty() ? QStringLiteral("wsl.exe") : wslExecutable;
        p.wslDistro = rec.name;
        p.kind = ShellKind::WindowsWsl;
        p.builtIn = true;
        profiles.append(std::move(p));
    }
    return profiles;
}

QList<ShellProfile> parseWslListQuietOutput(const QByteArray &rawBytes,
                                            const QString &wslExecutable) {
    if (rawBytes.isEmpty()) {
        return {};
    }

    QString decoded;
    const bool hasUtf16LeBom = rawBytes.size() >= 2 &&
                               static_cast<unsigned char>(rawBytes[0]) == 0xFF &&
                               static_cast<unsigned char>(rawBytes[1]) == 0xFE;
    bool looksUtf16Le = hasUtf16LeBom;
    if (!looksUtf16Le && rawBytes.size() >= 2 && (rawBytes.size() % 2 == 0)) {
        int oddZeroCount = 0;
        const qsizetype pairs = std::min<qsizetype>(rawBytes.size() / 2, 64);
        for (qsizetype i = 0; i < pairs; ++i) {
            if (rawBytes[i * 2 + 1] == '\0') {
                ++oddZeroCount;
            }
        }
        looksUtf16Le = (oddZeroCount * 2 >= pairs);
    }

    if (looksUtf16Le) {
        const qsizetype offset = hasUtf16LeBom ? 2 : 0;
        const qsizetype codeUnits = (rawBytes.size() - offset) / 2;
        decoded.reserve(codeUnits);
        for (qsizetype i = 0; i < codeUnits; ++i) {
            const auto lo = static_cast<unsigned char>(rawBytes[offset + i * 2]);
            const auto hi = static_cast<unsigned char>(rawBytes[offset + i * 2 + 1]);
            const char16_t cu = static_cast<char16_t>(lo | (hi << 8));
            if (cu != 0) {
                decoded.append(QChar(cu));
            }
        }
    } else {
        QByteArray utf8 = rawBytes;
        if (utf8.startsWith("\xEF\xBB\xBF")) {
            utf8.remove(0, 3);
        }
        utf8.replace('\0', "");
        decoded = QString::fromUtf8(utf8);
    }

    QList<LxssDistroRecord> records;
    const QStringList lines = decoded.split(QLatin1Char('\n'));
    for (QString line : lines) {
        line.remove(QLatin1Char('\r'));
        const QString trimmed = line.trimmed();
        if (isValidWslDistroName(trimmed)) {
            records.append(LxssDistroRecord{trimmed, false, 1});
        }
    }
    return parseLxssDistros(records, wslExecutable);
}

ShellCatalog discoverProfiles(const ShellDiscoveryContext &ctx) {
    ShellCatalog catalog;
    const QList<ShellProfile> builtIns = (ctx.targetOs == TargetOs::Windows)
                                             ? discoverWindowsBuiltIns(ctx)
                                             : discoverPosixBuiltIns(ctx);

    const QString profilesPath = ctx.profilesConfigPath.isEmpty()
                                     ? resolveProfilesFilePath(ctx.tomlProfilesConfigPath)
                                     : ctx.profilesConfigPath;
    ProfilesMergeResult merged = mergeUserProfilesFile(builtIns, profilesPath);
    catalog.allProfiles = std::move(merged.mergedProfiles);
    catalog.configDefaultProfileId = merged.configDefaultProfileId;
    catalog.diagnostics = std::move(merged.diagnostics);

    for (const ShellProfile &p : catalog.allProfiles) {
        if (!p.hidden && p.isValid()) {
            catalog.visibleProfiles.append(p);
        }
    }
    if (catalog.visibleProfiles.isEmpty() && !catalog.allProfiles.isEmpty()) {
        catalog.allProfiles.first().hidden = false;
        catalog.visibleProfiles.append(catalog.allProfiles.first());
    }

    const QString settingsDefault = ctx.defaultProfileSettingOverride.has_value()
                                        ? ctx.defaultProfileSettingOverride->trimmed()
                                        : (ctx.skipSettingsRead ? QString() : loadDefaultProfileId());

    auto pickIfPresent = [&](const QString &candidateId) -> bool {
        if (candidateId.isEmpty()) {
            return false;
        }
        for (const ShellProfile &p : catalog.allProfiles) {
            if (p.id.compare(candidateId, Qt::CaseInsensitive) == 0 && p.isValid()) {
                catalog.defaultProfileId = p.id;
                return true;
            }
        }
        return false;
    };

    const QString tomlDefault = ctx.tomlDefaultProfileOverride.has_value()
                                    ? ctx.tomlDefaultProfileOverride->trimmed()
                                    : QString();
    if (!pickIfPresent(tomlDefault) && !pickIfPresent(settingsDefault)
        && !pickIfPresent(catalog.configDefaultProfileId)) {
        catalog.defaultProfileId = catalog.visibleProfiles.isEmpty()
                                       ? QString()
                                       : catalog.visibleProfiles.first().id;
    }

    return catalog;
}

} // namespace GhosttyUnionShell
