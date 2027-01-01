#include "GhosttyThemeLoader.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>

namespace GhosttyUnionTheme {

namespace {

inline constexpr qint64 kMaxThemeFileBytes = 65536;
inline constexpr int kMaxDiscoveredThemes = 512;

bool isValidThemeName(const QString &name) {
    if (name.isEmpty() || name.size() > 128) {
        return false;
    }
    if (name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')) ||
        name == QLatin1String(".") || name == QLatin1String("..")) {
        return false;
    }
    for (const QChar ch : name) {
        if (ch.unicode() < 0x20 || ch.unicode() == 0x7F) {
            return false;
        }
    }
    return true;
}

std::optional<GhosttyColorRgb> parseGhosttyHex(const QString &raw) {
    QString s = raw.trimmed();
    if (s.startsWith(QLatin1Char('#'))) {
        s = s.mid(1);
    }
    if (s.size() != 6) {
        return std::nullopt;
    }
    auto nib = [](QChar c) -> int {
        const ushort u = c.unicode();
        if (u >= '0' && u <= '9') return u - '0';
        if (u >= 'a' && u <= 'f') return 10 + (u - 'a');
        if (u >= 'A' && u <= 'F') return 10 + (u - 'A');
        return -1;
    };
    int v[6]{};
    for (int i = 0; i < 6; ++i) {
        v[i] = nib(s.at(i));
        if (v[i] < 0) return std::nullopt;
    }
    return GhosttyColorRgb{
        static_cast<uint8_t>((v[0] << 4) | v[1]),
        static_cast<uint8_t>((v[2] << 4) | v[3]),
        static_cast<uint8_t>((v[4] << 4) | v[5]),
    };
}

QList<std::pair<QString, bool>> candidateThemeDirs(const QString &overrideDir) {
    QList<std::pair<QString, bool>> dirs;
    const QString ov = overrideDir.trimmed();
    if (!ov.isEmpty()) {
        dirs.append({ov, false});
        return dirs;
    }
    const QString envDir = qEnvironmentVariable("GHOSTTY_UNION_THEMES_DIR").trimmed();
    if (!envDir.isEmpty()) {
        dirs.append({envDir, false});
    }
    const QString appCfg = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (!appCfg.isEmpty()) {
        dirs.append({QDir(appCfg).filePath(QStringLiteral("themes")), false});
    }
    dirs.append({QDir::home().filePath(QStringLiteral(".config/ghostty-union/themes")), false});
    dirs.append({QDir::home().filePath(QStringLiteral(".config/ghostty/themes")), false});
#if defined(Q_OS_LINUX)
    dirs.append({QStringLiteral("/usr/share/ghostty/themes"), true});
#elif defined(Q_OS_MACOS)
    dirs.append({QStringLiteral("/Applications/Ghostty.app/Contents/Resources/ghostty/themes"), true});
#endif
    return dirs;
}

} // namespace

std::optional<TerminalPalette> parseGhosttyThemeBytes(
    const QByteArray &rawBytes,
    const QString & /*displayName*/) {
    if (rawBytes.isEmpty() || rawBytes.size() > kMaxThemeFileBytes) {
        return std::nullopt;
    }
    TerminalPalette pal = kSolarForgeTerminalPalette;
    int validDirectives = 0;

    const QList<QByteArray> lines = rawBytes.split('\n');
    for (const QByteArray &rawLine : lines) {
        QString line = QString::fromUtf8(rawLine).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
            continue;
        }
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq <= 0) {
            continue;
        }
        const QString key = line.left(eq).trimmed().toLower();
        const QString val = line.mid(eq + 1).trimmed();
        if (key == QLatin1String("palette")) {
            const int innerEq = val.indexOf(QLatin1Char('='));
            if (innerEq <= 0) {
                return std::nullopt;
            }
            bool ok = false;
            const int idx = val.left(innerEq).trimmed().toInt(&ok);
            if (!ok || idx < 0 || idx >= 16) {
                return std::nullopt;
            }
            const auto rgb = parseGhosttyHex(val.mid(innerEq + 1));
            if (!rgb.has_value()) {
                return std::nullopt;
            }
            pal.ansi16[static_cast<size_t>(idx)] = *rgb;
            ++validDirectives;
        } else if (key == QLatin1String("background")) {
            const auto rgb = parseGhosttyHex(val);
            if (!rgb.has_value()) return std::nullopt;
            pal.background = *rgb;
            ++validDirectives;
        } else if (key == QLatin1String("foreground")) {
            const auto rgb = parseGhosttyHex(val);
            if (!rgb.has_value()) return std::nullopt;
            pal.foreground = *rgb;
            ++validDirectives;
        } else if (key == QLatin1String("cursor-color")) {
            const auto rgb = parseGhosttyHex(val);
            if (!rgb.has_value()) return std::nullopt;
            pal.cursor = *rgb;
            ++validDirectives;
        } else if (key == QLatin1String("cursor-text")) {
            const auto rgb = parseGhosttyHex(val);
            if (!rgb.has_value()) return std::nullopt;
            pal.cursorText = *rgb;
            ++validDirectives;
        } else if (key == QLatin1String("selection-background")) {
            const auto rgb = parseGhosttyHex(val);
            if (!rgb.has_value()) return std::nullopt;
            pal.selectionBg = *rgb;
            ++validDirectives;
        } else if (key == QLatin1String("selection-foreground")) {
            const auto rgb = parseGhosttyHex(val);
            if (!rgb.has_value()) return std::nullopt;
            pal.selectionFg = *rgb;
            ++validDirectives;
        }
    }

    if (validDirectives == 0) {
        return std::nullopt;
    }
    return pal;
}

QList<CustomThemeEntry> discoverCustomThemes(const QString &overrideDir) {
    QList<CustomThemeEntry> result;
    QSet<QString> seenNamesLower;

    for (const auto &[dirPath, isSystem] : candidateThemeDirs(overrideDir)) {
        if (result.size() >= kMaxDiscoveredThemes) {
            break;
        }
        QDir dir(dirPath);
        if (!dir.exists()) {
            continue;
        }
        const QFileInfoList entries = dir.entryInfoList(
            QDir::Files | QDir::Readable, QDir::Name | QDir::IgnoreCase);
        for (const QFileInfo &fi : entries) {
            if (result.size() >= kMaxDiscoveredThemes) {
                break;
            }
            if (fi.isSymLink() || fi.size() <= 0 || fi.size() > kMaxThemeFileBytes) {
                continue;
            }
            const QString name = fi.fileName();
            if (!isValidThemeName(name)) {
                continue;
            }
            const QString lower = name.toLower();
            if (lower == QLatin1String("solar-forge") || lower == QLatin1String("ollie") ||
                seenNamesLower.contains(lower)) {
                continue;
            }
            QFile f(fi.absoluteFilePath());
            if (!f.open(QIODevice::ReadOnly)) {
                continue;
            }
            const QByteArray bytes = f.read(kMaxThemeFileBytes + 1);
            if (bytes.size() > kMaxThemeFileBytes) {
                continue;
            }
            const auto parsed = parseGhosttyThemeBytes(bytes, name);
            if (!parsed.has_value()) {
                continue;
            }
            seenNamesLower.insert(lower);
            result.append(CustomThemeEntry{name, fi.absoluteFilePath(), *parsed, isSystem});
        }
    }

    std::sort(result.begin(), result.end(), [](const CustomThemeEntry &a, const CustomThemeEntry &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    return result;
}

std::optional<CustomThemeEntry> loadCustomThemeByName(
    const QString &name,
    const QString &overrideDir) {
    const QString trimmed = name.trimmed();
    if (!isValidThemeName(trimmed)) {
        return std::nullopt;
    }
    const QString targetLower = trimmed.toLower();
    for (const auto &[dirPath, isSystem] : candidateThemeDirs(overrideDir)) {
        QDir dir(dirPath);
        if (!dir.exists()) {
            continue;
        }
        const QFileInfo direct(dir.filePath(trimmed));
        auto tryFile = [&](const QFileInfo &fi) -> std::optional<CustomThemeEntry> {
            if (!fi.exists() || !fi.isFile() || fi.isSymLink() ||
                fi.size() <= 0 || fi.size() > kMaxThemeFileBytes) {
                return std::nullopt;
            }
            QFile f(fi.absoluteFilePath());
            if (!f.open(QIODevice::ReadOnly)) {
                return std::nullopt;
            }
            const QByteArray bytes = f.read(kMaxThemeFileBytes + 1);
            if (bytes.size() > kMaxThemeFileBytes) {
                return std::nullopt;
            }
            const auto parsed = parseGhosttyThemeBytes(bytes, fi.fileName());
            if (!parsed.has_value()) {
                return std::nullopt;
            }
            return CustomThemeEntry{fi.fileName(), fi.absoluteFilePath(), *parsed, isSystem};
        };
        if (auto hit = tryFile(direct)) {
            return hit;
        }
        const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::Readable, QDir::Name);
        for (const QFileInfo &fi : entries) {
            if (fi.fileName().toLower() == targetLower) {
                if (auto hit = tryFile(fi)) {
                    return hit;
                }
            }
        }
    }
    return std::nullopt;
}

QString loadSavedCustomThemeName() {
    const QSettings settings;
    const QString saved = settings.value(QStringLiteral("terminal/customTheme")).toString().trimmed();
    return isValidThemeName(saved) ? saved : QString();
}

void saveCustomThemeName(const QString &name) {
    QSettings settings;
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty() || !isValidThemeName(trimmed)) {
        settings.remove(QStringLiteral("terminal/customTheme"));
    } else {
        settings.setValue(QStringLiteral("terminal/customTheme"), trimmed);
    }
}

} // namespace GhosttyUnionTheme
