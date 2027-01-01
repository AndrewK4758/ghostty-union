#include "AppConfig.h"
#include "GhosttyThemeLoader.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTextStream>

namespace GhosttyUnionConfig {

namespace {

bool envDisablesUpdateCheck() {
    if (qEnvironmentVariableIntValue("GHOSTTY_UNION_NO_UPDATE_CHECK") != 0) {
        return true;
    }
    const QString lower = qEnvironmentVariable("GHOSTTY_UNION_NO_UPDATE_CHECK").trimmed().toLower();
    return lower == QLatin1String("true") || lower == QLatin1String("yes") || lower == QLatin1String("on");
}

DiagnosticSeverity mapKeybindSeverity(GhosttyUnionKeybinds::KeybindDiagnostic::Severity sev) {
    using K = GhosttyUnionKeybinds::KeybindDiagnostic::Severity;
    switch (sev) {
    case K::Info:    return DiagnosticSeverity::Info;
    case K::Warning: return DiagnosticSeverity::Warning;
    case K::Error:   return DiagnosticSeverity::Error;
    }
    return DiagnosticSeverity::Warning;
}

void applyEnvAndCliOverrides(AppConfig &cfg, const CliConfigOverrides &cliOverrides) {
    const QString envVpn = qEnvironmentVariable("GHOSTTY_UNION_VPN_INTERFACE").trimmed();
    if (!envVpn.isEmpty() && !GhosttyUnionShell::hasInvalidControlChars(envVpn)) {
        cfg.telemetry.vpnInterface = envVpn;
    }
    if (envDisablesUpdateCheck() || cliOverrides.noUpdateCheck) {
        cfg.updates.checkOnStartup = false;
    }
    if (cliOverrides.noRestore) {
        cfg.session.autoRestore = false;
    }
    if (cliOverrides.themeOverride.has_value()) {
        cfg.theme.name = *cliOverrides.themeOverride;
        cfg.theme.customThemeName.clear();
        cfg.theme.customPalette.reset();
    }
}

void applySavedCustomTheme(AppConfig &cfg) {
    if (cfg.themePinnedInToml) {
        return;
    }
    const QString saved = GhosttyUnionTheme::loadSavedCustomThemeName();
    if (saved.isEmpty()) {
        return;
    }
    if (const auto custom = GhosttyUnionTheme::loadCustomThemeByName(saved)) {
        cfg.theme.customThemeName = custom->name;
        cfg.theme.customPalette = custom->palette;
    }
}

std::shared_ptr<const AppConfig> makeFallbackConfig(const CliConfigOverrides &cliOverrides,
                                                    const std::shared_ptr<const AppConfig> &lastKnownGood,
                                                    GhosttyUnionShell::TargetOs targetOs,
                                                    const QString &xdgCurrentDesktop,
                                                    const QString &xdgSessionDesktop) {
    if (lastKnownGood) {
        return lastKnownGood;
    }
    auto cfg = std::make_shared<AppConfig>();
    cfg->theme.name = GhosttyUnionTheme::loadSavedTerminalTheme();
    applySavedCustomTheme(*cfg);
    const auto preset = GhosttyUnionKeybinds::detectDesktopPreset(
        targetOs, xdgCurrentDesktop, xdgSessionDesktop);
    cfg->keybinds = GhosttyUnionKeybinds::KeybindRegistry::forPreset(preset, targetOs);
    applyEnvAndCliOverrides(*cfg, cliOverrides);
    return cfg;
}

} // namespace

std::shared_ptr<const AppConfig> AppConfig::defaults(GhosttyUnionShell::TargetOs os,
                                                     GhosttyUnionKeybinds::DesktopPreset preset) {
    auto cfg = std::make_shared<AppConfig>();
    const auto resolved = (preset == GhosttyUnionKeybinds::DesktopPreset::Auto)
                              ? GhosttyUnionKeybinds::detectDesktopPreset(os)
                              : preset;
    cfg->keybinds = GhosttyUnionKeybinds::KeybindRegistry::forPreset(resolved, os);
    return cfg;
}

QString resolveConfigPath(const QString &cliConfigPath) {
    const QString cliTrimmed = cliConfigPath.trimmed();
    if (!cliTrimmed.isEmpty()) {
        return cliTrimmed;
    }
    const QString envPath = qEnvironmentVariable("GHOSTTY_UNION_CONFIG_PATH").trimmed();
    if (!envPath.isEmpty()) {
        return envPath;
    }
    QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (configDir.isEmpty()) {
        configDir = QDir::homePath() + QStringLiteral("/.config/ghostty-union");
    }
    return QDir(configDir).filePath(QStringLiteral("config.toml"));
}

GhosttyUnionTheme::TerminalPalette resolvePalette(GhosttyUnionTheme::TerminalThemeId baseId,
                                                  const ColorOverrides &overrides) {
    GhosttyUnionTheme::TerminalPalette pal = GhosttyUnionTheme::terminalPaletteFor(baseId);
    if (overrides.background.has_value()) pal.background = *overrides.background;
    if (overrides.foreground.has_value()) pal.foreground = *overrides.foreground;
    if (overrides.cursor.has_value()) pal.cursor = *overrides.cursor;
    if (overrides.cursorText.has_value()) pal.cursorText = *overrides.cursorText;
    if (overrides.selectionBg.has_value()) pal.selectionBg = *overrides.selectionBg;
    if (overrides.selectionFg.has_value()) pal.selectionFg = *overrides.selectionFg;
    for (size_t i = 0; i < pal.ansi16.size(); ++i) {
        if (overrides.palette[i].has_value()) {
            pal.ansi16[i] = *overrides.palette[i];
        }
    }
    return pal;
}

GhosttyUnionTheme::TerminalPalette resolvePalette(const ThemeConfig &themeConfig) {
    GhosttyUnionTheme::TerminalPalette pal = themeConfig.customPalette.has_value()
                                                 ? *themeConfig.customPalette
                                                 : GhosttyUnionTheme::terminalPaletteFor(themeConfig.name);
    const ColorOverrides &overrides = themeConfig.colors;
    if (overrides.background.has_value()) pal.background = *overrides.background;
    if (overrides.foreground.has_value()) pal.foreground = *overrides.foreground;
    if (overrides.cursor.has_value()) pal.cursor = *overrides.cursor;
    if (overrides.cursorText.has_value()) pal.cursorText = *overrides.cursorText;
    if (overrides.selectionBg.has_value()) pal.selectionBg = *overrides.selectionBg;
    if (overrides.selectionFg.has_value()) pal.selectionFg = *overrides.selectionFg;
    for (size_t i = 0; i < pal.ansi16.size(); ++i) {
        if (overrides.palette[i].has_value()) {
            pal.ansi16[i] = *overrides.palette[i];
        }
    }
    return pal;
}

GhosttyUnionShell::ShellDiscoveryContext buildShellDiscoveryContext(
    const AppConfig &config,
    const std::optional<QString> &sessionDefaultProfileOverride) {
    GhosttyUnionShell::ShellDiscoveryContext ctx;
    ctx.tomlProfilesConfigPath = config.shells.profilesPath;
    if (sessionDefaultProfileOverride.has_value() && !sessionDefaultProfileOverride->trimmed().isEmpty()) {
        ctx.tomlDefaultProfileOverride = sessionDefaultProfileOverride->trimmed();
    } else if (!config.shells.defaultProfile.isEmpty()) {
        ctx.tomlDefaultProfileOverride = config.shells.defaultProfile;
    }
    return ctx;
}

ConfigLoadResult loadAppConfig(const CliConfigOverrides &cliOverrides,
                               const std::shared_ptr<const AppConfig> &lastKnownGood,
                               GhosttyUnionShell::TargetOs targetOs,
                               const QString &xdgCurrentDesktop,
                               const QString &xdgSessionDesktop) {
    ConfigLoadResult result;
    result.resolvedPath = resolveConfigPath(cliOverrides.configPath);
    const bool explicitCliPath = !cliOverrides.configPath.trimmed().isEmpty();

    auto cfg = std::make_shared<AppConfig>();
    cfg->theme.name = GhosttyUnionTheme::loadSavedTerminalTheme();

    GhosttyUnionKeybinds::KeybindOverrides keybindOverrides;
    const QFileInfo fi(result.resolvedPath);

    if (!fi.exists()) {
        if (explicitCliPath) {
            const QString msg = QStringLiteral("Config file not found: %1").arg(result.resolvedPath);
            result.diagnostics.append(ConfigDiagnostic{
                DiagnosticSeverity::Warning, QStringLiteral("config.file.missing"), msg, 0, 0});
            QTextStream(stderr) << "ghostty-union: " << msg << "\n";
        }
        const auto preset = GhosttyUnionKeybinds::detectDesktopPreset(
            targetOs, xdgCurrentDesktop, xdgSessionDesktop);
        cfg->keybinds = GhosttyUnionKeybinds::KeybindRegistry::forPreset(preset, targetOs);
        applySavedCustomTheme(*cfg);
        applyEnvAndCliOverrides(*cfg, cliOverrides);
        result.config = std::move(cfg);
        return result;
    }

    result.fileExisted = true;

    if (fi.isDir()) {
        const QString msg = QStringLiteral("Config path is a directory: %1").arg(result.resolvedPath);
        result.diagnostics.append(ConfigDiagnostic{
            DiagnosticSeverity::Error, QStringLiteral("config.file.unreadable"), msg, 0, 0});
        QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION event_name=config.file.oversized"
                            << " reason=directory path=" << result.resolvedPath << "\n";
        result.fatalError = true;
        result.config = makeFallbackConfig(cliOverrides, lastKnownGood, targetOs, xdgCurrentDesktop, xdgSessionDesktop);
        return result;
    }

    if (fi.size() > kMaxConfigFileBytes) {
        const QString msg = QStringLiteral("Config file exceeds 1 MiB limit (%1 bytes): %2")
                                .arg(fi.size()).arg(result.resolvedPath);
        result.diagnostics.append(ConfigDiagnostic{
            DiagnosticSeverity::Error, QStringLiteral("config.file.oversized"), msg, 0, 0});
        QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION event_name=config.file.oversized"
                            << " path=" << result.resolvedPath << " size=" << fi.size()
                            << " limit=" << kMaxConfigFileBytes << "\n";
        result.fatalError = true;
        result.config = makeFallbackConfig(cliOverrides, lastKnownGood, targetOs, xdgCurrentDesktop, xdgSessionDesktop);
        return result;
    }

    QFile file(result.resolvedPath);
    if (!file.open(QIODevice::ReadOnly)) {
        const QString msg = QStringLiteral("Unable to read config file '%1': %2")
                                .arg(result.resolvedPath, file.errorString());
        result.diagnostics.append(ConfigDiagnostic{
            DiagnosticSeverity::Error, QStringLiteral("config.file.unreadable"), msg, 0, 0});
        QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION event_name=config.file.oversized"
                            << " reason=unreadable path=" << result.resolvedPath << "\n";
        result.fatalError = true;
        result.config = makeFallbackConfig(cliOverrides, lastKnownGood, targetOs, xdgCurrentDesktop, xdgSessionDesktop);
        return result;
    }

    const QByteArray rawBytes = file.read(kMaxConfigFileBytes + 1);
    if (rawBytes.size() > kMaxConfigFileBytes) {
        const QString msg = QStringLiteral("Config file exceeds 1 MiB limit: %1").arg(result.resolvedPath);
        result.diagnostics.append(ConfigDiagnostic{
            DiagnosticSeverity::Error, QStringLiteral("config.file.oversized"), msg, 0, 0});
        QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION event_name=config.file.oversized"
                            << " path=" << result.resolvedPath << " limit=" << kMaxConfigFileBytes << "\n";
        result.fatalError = true;
        result.config = makeFallbackConfig(cliOverrides, lastKnownGood, targetOs, xdgCurrentDesktop, xdgSessionDesktop);
        return result;
    }
    result.contentSha256 = QCryptographicHash::hash(rawBytes, QCryptographicHash::Sha256);

    bool themeInToml = false;
    bool defaultProfileInToml = false;
    if (!Detail::parseTomlConfigBytes(rawBytes, result.resolvedPath, *cfg, keybindOverrides,
                                      themeInToml, defaultProfileInToml, result.diagnostics)) {
        result.fatalError = true;
        result.config = makeFallbackConfig(cliOverrides, lastKnownGood, targetOs, xdgCurrentDesktop, xdgSessionDesktop);
        return result;
    }

    cfg->themePinnedInToml = themeInToml;
    cfg->defaultProfilePinnedInToml = defaultProfileInToml;

    QList<GhosttyUnionKeybinds::KeybindDiagnostic> kbDiags;
    cfg->keybinds = GhosttyUnionKeybinds::KeybindRegistry::resolve(
        keybindOverrides, targetOs, xdgCurrentDesktop, xdgSessionDesktop, &kbDiags);
    for (const auto &kd : kbDiags) {
        result.diagnostics.append(ConfigDiagnostic{
            mapKeybindSeverity(kd.severity), kd.code, kd.message, kd.line, kd.column});
    }

    applySavedCustomTheme(*cfg);
    applyEnvAndCliOverrides(*cfg, cliOverrides);
    result.config = std::move(cfg);
    return result;
}

namespace Detail {

void emitFieldWarning(QList<ConfigDiagnostic> &diags,
                      const QString &sourcePath,
                      const QString &code,
                      const QString &message,
                      int line,
                      int col) {
    diags.append(ConfigDiagnostic{DiagnosticSeverity::Warning, code, message, line, col});
    QTextStream(stderr) << "ghostty-union: seam_type=BOUNDARY_FAULT event_name=config.toml.parse_or_field_invalid"
                        << " path=" << sourcePath << " line=" << line << " col=" << col
                        << " code=" << code << " message=" << message << "\n";
}

std::optional<GhosttyColorRgb> parseStrictHexRgb(const QString &raw) {
    if (raw.size() != 7 || raw.at(0) != QLatin1Char('#')) {
        return std::nullopt;
    }
    auto hexNib = [](QChar c) -> int {
        const ushort u = c.unicode();
        if (u >= '0' && u <= '9') return u - '0';
        if (u >= 'a' && u <= 'f') return 10 + (u - 'a');
        if (u >= 'A' && u <= 'F') return 10 + (u - 'A');
        return -1;
    };
    int nib[6] = {};
    for (int i = 0; i < 6; ++i) {
        nib[i] = hexNib(raw.at(i + 1));
        if (nib[i] < 0) return std::nullopt;
    }
    return GhosttyColorRgb{
        static_cast<uint8_t>((nib[0] << 4) | nib[1]),
        static_cast<uint8_t>((nib[2] << 4) | nib[3]),
        static_cast<uint8_t>((nib[4] << 4) | nib[5]),
    };
}

std::optional<GhosttyUnionTheme::TerminalThemeId> parseStrictThemeName(const QString &raw) {
    const QString v = raw.trimmed().toLower();
    if (v == QLatin1String("solar-forge")) return GhosttyUnionTheme::TerminalThemeId::SolarForge;
    if (v == QLatin1String("ollie")) return GhosttyUnionTheme::TerminalThemeId::Ollie;
    return std::nullopt;
}

std::optional<CursorStyle> parseCursorStyle(const QString &raw) {
    const QString v = raw.trimmed().toLower();
    if (v == QLatin1String("block")) return CursorStyle::Block;
    if (v == QLatin1String("bar")) return CursorStyle::Bar;
    if (v == QLatin1String("underline")) return CursorStyle::Underline;
    if (v == QLatin1String("block_hollow")) return CursorStyle::BlockHollow;
    return std::nullopt;
}

std::optional<BellMode> parseBellMode(const QString &raw) {
    const QString v = raw.trimmed().toLower();
    if (v == QLatin1String("beep")) return BellMode::Beep;
    if (v == QLatin1String("none")) return BellMode::None;
    return std::nullopt;
}

std::optional<ClipboardPolicy> parseClipboardPolicy(const QString &raw) {
    const QString v = raw.trimmed().toLower();
    if (v == QLatin1String("allow")) return ClipboardPolicy::Allow;
    if (v == QLatin1String("deny")) return ClipboardPolicy::Deny;
    return std::nullopt;
}

std::optional<TrayIconStyle> parseTrayIconStyle(const QString &raw) {
    const QString v = raw.trimmed().toLower();
    if (v == QLatin1String("auto")) return TrayIconStyle::Auto;
    if (v == QLatin1String("color")) return TrayIconStyle::Color;
    if (v == QLatin1String("monochrome")) return TrayIconStyle::Monochrome;
    return std::nullopt;
}

bool isValidTerminfoName(const QString &raw) {
    const QByteArray utf8 = raw.trimmed().toUtf8();
    if (utf8.isEmpty() || utf8.size() > 128) {
        return false;
    }
    for (const char c : utf8) {
        const auto uc = static_cast<unsigned char>(c);
        if (uc < 0x20 || uc > 0x7E) {
            return false;
        }
    }
    return true;
}

bool parseKittyMediumToken(const QString &raw, bool &file, bool &temp, bool &shm) {
    const QString v = raw.trimmed().toLower();
    if (v == QLatin1String("file")) { file = true; return true; }
    if (v == QLatin1String("temp")) { temp = true; return true; }
    if (v == QLatin1String("shm"))  { shm = true;  return true; }
    return false;
}

} // namespace Detail

} // namespace GhosttyUnionConfig
