#pragma once

#include "ThemePalette.h"

#include <QList>
#include <QString>
#include <optional>

namespace GhosttyUnionTheme {

struct CustomThemeEntry {
    QString name;
    QString filePath;
    TerminalPalette palette{};
    bool isSystemTheme = false;
};

/// Parse a standard Ghostty theme file (`key = value`, `#` comments, `#RRGGBB` or `RRGGBB`).
/// Missing slots fall back to Solar Forge. Returns std::nullopt if content exceeds cap or
/// contains no valid theme directives / has malformed color values on recognized keys.
[[nodiscard]] std::optional<TerminalPalette> parseGhosttyThemeBytes(
    const QByteArray &rawBytes,
    const QString &displayName = {});

/// Discover standard Ghostty theme files from:
/// 1) `overrideDir` (or `GHOSTTY_UNION_THEMES_DIR` env var if set)
/// 2) `<AppConfigLocation>/themes` and `~/.config/ghostty-union/themes`
/// 3) System Ghostty themes (`/usr/share/ghostty/themes` on Linux, app bundle on macOS)
[[nodiscard]] QList<CustomThemeEntry> discoverCustomThemes(const QString &overrideDir = {});

/// Look up a single custom theme by case-insensitive filename.
[[nodiscard]] std::optional<CustomThemeEntry> loadCustomThemeByName(
    const QString &name,
    const QString &overrideDir = {});

/// QSettings helpers for persisting custom theme selection (empty string = built-in theme).
[[nodiscard]] QString loadSavedCustomThemeName();
void saveCustomThemeName(const QString &name);

} // namespace GhosttyUnionTheme
