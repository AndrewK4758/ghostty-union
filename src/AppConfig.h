#pragma once

#include "KeybindRegistry.h"
#include "ShellProfile.h"
#include "ThemePalette.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>

namespace GhosttyUnionConfig {

inline constexpr qint64 kMaxConfigFileBytes = 1048576;

enum class DiagnosticSeverity : uint8_t {
    Info,
    Warning,
    Error,
};

struct ConfigDiagnostic {
    DiagnosticSeverity severity = DiagnosticSeverity::Warning;
    QString code;
    QString message;
    int line = 0;
    int column = 0;
};

struct CliConfigOverrides {
    QString configPath;
    std::optional<GhosttyUnionTheme::TerminalThemeId> themeOverride;
    bool noRestore = false;
    bool noUpdateCheck = false;
};

struct ConfigBehavior {
    bool autoReload = false;
};

struct FontConfig {
    QString family = QStringLiteral("FiraCode Nerd Font SemBd");
    double size = 10.5;
    double zoomStep = 1.0;
    double zoomMin = 6.0;
    double zoomMax = 28.0;
    int cellHeightAdjust = 0;
};

struct ColorOverrides {
    std::optional<GhosttyColorRgb> background;
    std::optional<GhosttyColorRgb> foreground;
    std::optional<GhosttyColorRgb> cursor;
    std::optional<GhosttyColorRgb> cursorText;
    std::optional<GhosttyColorRgb> selectionBg;
    std::optional<GhosttyColorRgb> selectionFg;
    std::array<std::optional<GhosttyColorRgb>, 16> palette{};
};

struct ThemeConfig {
    GhosttyUnionTheme::TerminalThemeId name = GhosttyUnionTheme::TerminalThemeId::SolarForge;
    QString customThemeName;
    std::optional<GhosttyUnionTheme::TerminalPalette> customPalette;
    ColorOverrides colors;
};

enum class CursorStyle : uint8_t {
    Block,
    Bar,
    Underline,
    BlockHollow,
};

enum class BellMode : uint8_t {
    Beep,
    None,
};

enum class ClipboardPolicy : uint8_t {
    Allow,
    Deny,
};

struct TerminalConfig {
    qint64 scrollbackMaxBytes = 52428800;
    int scrollbackMaxLines = 50000;
    CursorStyle cursorStyle = CursorStyle::Block;
    bool cursorBlink = true;
    int cursorBlinkIntervalMs = 530;
    BellMode bell = BellMode::Beep;
    ClipboardPolicy clipboardWrite = ClipboardPolicy::Allow;
    ClipboardPolicy clipboardRead = ClipboardPolicy::Deny;
    qint64 clipboardWriteMaxBytes = 1048576;
    int kittyImageStorageLimitMb = 320;
    bool kittyImageMediumFile = true;
    bool kittyImageMediumTemp = true;
    bool kittyImageMediumShm = true;
    bool desktopNotifications = true;
    QString terminfo = QStringLiteral("auto");
    bool confirmUnsafePaste = true;
    double unfocusedSplitOpacity = 0.88;
    int paddingX = 6;
    int paddingY = 4;
};

struct LinksConfig {
    QString editor;
    QStringList args{QStringLiteral("{file}")};
    QStringList argsWithLine;
    QStringList argsWithLineColumn;
};

enum class TrayIconStyle : uint8_t {
    Auto,
    Color,
    Monochrome,
};

struct WindowConfig {
    int width = 1220;
    int height = 780;
    bool confirmTabClose = true;
    bool confirmWindowCloseSession = true;
    bool trayIcon = true;
    bool closeToTray = false;
    TrayIconStyle trayIconStyle = TrayIconStyle::Auto;
};

struct SessionConfig {
    bool autoRestore = true;
    int paneHistoryRetentionHours = 24;
    bool daemonEnabled = false;
};

struct MobileConfig {
    QString relayUrl;
    int idleTimeoutMinutes = 30;
    bool allowRemotePaneManage = true;
    QString directListen;
    QString directAdvertise;
    bool allowRemoteFileOpen = false;
};

struct TelemetryConfig {
    bool visible = true;
    bool publicIp = true;
    int publicIpIntervalSec = 300;
    QString vpnInterface;
};

struct ShellsConfig {
    QString defaultProfile;
    QString profilesPath;
};

struct UpdatesConfig {
    bool checkOnStartup = true;
    int minIntervalHours = 0;
};

struct AppConfig {
    ConfigBehavior config;
    FontConfig font;
    ThemeConfig theme;
    TerminalConfig terminal;
    LinksConfig links;
    WindowConfig window;
    SessionConfig session;
    MobileConfig mobile;
    TelemetryConfig telemetry;
    ShellsConfig shells;
    UpdatesConfig updates;
    GhosttyUnionKeybinds::KeybindRegistry keybinds;
    bool themePinnedInToml = false;
    bool defaultProfilePinnedInToml = false;

    static std::shared_ptr<const AppConfig> defaults(
        GhosttyUnionShell::TargetOs os = GhosttyUnionShell::currentTargetOs(),
        GhosttyUnionKeybinds::DesktopPreset preset = GhosttyUnionKeybinds::DesktopPreset::Auto);
};

struct ConfigLoadResult {
    std::shared_ptr<const AppConfig> config;
    QList<ConfigDiagnostic> diagnostics;
    QString resolvedPath;
    QByteArray contentSha256;
    bool fileExisted = false;
    bool fatalError = false;
};

enum class StarterCreateResult : uint8_t {
    Created,
    AlreadyExists,
    Failed,
};

[[nodiscard]] QString resolveConfigPath(const QString &cliConfigPath = {});

[[nodiscard]] ConfigLoadResult loadAppConfig(
    const CliConfigOverrides &cliOverrides,
    const std::shared_ptr<const AppConfig> &lastKnownGood = nullptr,
    GhosttyUnionShell::TargetOs targetOs = GhosttyUnionShell::currentTargetOs(),
    const QString &xdgCurrentDesktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP"),
    const QString &xdgSessionDesktop = qEnvironmentVariable("XDG_SESSION_DESKTOP"));

[[nodiscard]] GhosttyUnionTheme::TerminalPalette resolvePalette(
    GhosttyUnionTheme::TerminalThemeId baseId,
    const ColorOverrides &overrides);

[[nodiscard]] GhosttyUnionTheme::TerminalPalette resolvePalette(
    const ThemeConfig &themeConfig);

[[nodiscard]] GhosttyUnionShell::ShellDiscoveryContext buildShellDiscoveryContext(
    const AppConfig &config,
    const std::optional<QString> &sessionDefaultProfileOverride = std::nullopt);

[[nodiscard]] QByteArray generateStarterConfigTemplate();

[[nodiscard]] StarterCreateResult ensureStarterConfigExists(
    const QString &configPath,
    QString *errorOut = nullptr);

namespace Detail {

void emitFieldWarning(QList<ConfigDiagnostic> &diags,
                      const QString &sourcePath,
                      const QString &code,
                      const QString &message,
                      int line,
                      int col);

[[nodiscard]] std::optional<GhosttyColorRgb> parseStrictHexRgb(const QString &raw);
[[nodiscard]] std::optional<GhosttyUnionTheme::TerminalThemeId> parseStrictThemeName(const QString &raw);
[[nodiscard]] std::optional<CursorStyle> parseCursorStyle(const QString &raw);
[[nodiscard]] std::optional<BellMode> parseBellMode(const QString &raw);
[[nodiscard]] std::optional<ClipboardPolicy> parseClipboardPolicy(const QString &raw);
[[nodiscard]] std::optional<TrayIconStyle> parseTrayIconStyle(const QString &raw);
[[nodiscard]] bool isValidTerminfoName(const QString &raw);
[[nodiscard]] bool parseKittyMediumToken(const QString &raw, bool &file, bool &temp, bool &shm);

bool parseTomlConfigBytes(const QByteArray &rawBytes,
                          const QString &sourcePath,
                          AppConfig &ioConfig,
                          GhosttyUnionKeybinds::KeybindOverrides &outKeybindOverrides,
                          bool &outThemeInToml,
                          bool &outDefaultProfileInToml,
                          QList<ConfigDiagnostic> &ioDiagnostics);

} // namespace Detail

} // namespace GhosttyUnionConfig
