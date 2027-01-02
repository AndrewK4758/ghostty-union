#pragma once

#include <QColor>
#include <QSettings>
#include <QString>
#include <array>
#include <ghostty/vt.h>

namespace GhosttyUnionTheme {

enum class TerminalThemeId {
    SolarForge,
    Ollie,
};

struct TerminalPalette {
    TerminalThemeId id;
    const char *key;
    const char *displayName;
    GhosttyColorRgb background;
    GhosttyColorRgb foreground;
    GhosttyColorRgb cursor;
    GhosttyColorRgb cursorText;
    GhosttyColorRgb selectionBg;
    GhosttyColorRgb selectionFg;
    std::array<GhosttyColorRgb, 16> ansi16;
};

// Solar Forge semantic accent colors (aligned with kdeglobals & P10k prompt)
inline constexpr const char *kGoldHex = "#FFD300";
inline constexpr const char *kAmberHex = "#FF9800";
inline constexpr const char *kRedOrangeHex = "#FF3D00";
inline constexpr const char *kGreenHex = "#98C379";
inline constexpr const char *kTealHex = "#80CBC4";
inline constexpr const char *kCyanHex = "#89DDF7";
inline constexpr const char *kDividerHex = "#383530";
inline constexpr const char *kDimTextHex = "#9EA3B0";

// Solar Forge non-text window/chrome obsidian surfaces
inline constexpr const char *kChromeDeepHex = "#151419";
inline constexpr const char *kChromeBarHex = "#1B1A20";
inline constexpr const char *kChromeCardTopHex = "#292731";
inline constexpr const char *kChromeCardBotHex = "#1E1D24";
inline constexpr const char *kChromeBorderHex = "#3E3B36";
inline constexpr const char *kChromeTextHex = "#F1F0F6";

// Solar Forge embedded terminal palette (aligned with jetbrains-solar-forge-theme)
inline constexpr GhosttyColorRgb kSolarForgeBackground{0x18, 0x17, 0x16};
inline constexpr GhosttyColorRgb kSolarForgeForeground{0xe8, 0xe2, 0xd5};
inline constexpr GhosttyColorRgb kSolarForgeCursor{0xff, 0xd3, 0x00};
inline constexpr GhosttyColorRgb kSolarForgeCursorText{0x12, 0x11, 0x10};
inline constexpr GhosttyColorRgb kSolarForgeSelectionBg{0x33, 0x2d, 0x22};
inline constexpr GhosttyColorRgb kSolarForgeSelectionFg{0xff, 0xff, 0xff};

inline constexpr std::array<GhosttyColorRgb, 16> kSolarForgeAnsi16{{
    {0x12, 0x11, 0x10}, // 0 black (Warm Tungsten Ash frame)
    {0xff, 0x53, 0x70}, // 1 red (ERR_RED / CONSOLE_RED_OUTPUT)
    {0x98, 0xc3, 0x79}, // 2 green (GIT_GREEN / CONSOLE_GREEN_OUTPUT)
    {0xc9, 0x96, 0x3b}, // 3 yellow (FG_TYPE burnished gold)
    {0x7a, 0xa2, 0xf7}, // 4 blue (CONSOLE_BLUE_OUTPUT)
    {0xd4, 0x6b, 0x66}, // 5 magenta (FG_NUM / CONSOLE_MAGENTA_OUTPUT)
    {0x80, 0xcb, 0xc4}, // 6 cyan (Solar Forge teal)
    {0xcf, 0xc6, 0xb8}, // 7 white (FG_PROP muted bone)
    {0x75, 0x70, 0x67}, // 8 bright black (FG_CMT / CONSOLE_GRAY_OUTPUT)
    {0xff, 0x3d, 0x00}, // 9 bright red (Vermilion Blaze)
    {0xc3, 0xe8, 0x8d}, // 10 bright green (FILESTATUS_COPIED)
    {0xff, 0xd3, 0x00}, // 11 bright yellow (Cyber Gold)
    {0x9a, 0xb8, 0xff}, // 12 bright blue (lifted Solar Forge blue)
    {0xe0, 0x89, 0x84}, // 13 bright magenta (lifted FG_NUM)
    {0x7d, 0xcf, 0xff}, // 14 bright cyan (CONSOLE_CYAN_OUTPUT)
    {0xe8, 0xe2, 0xd5}, // 15 bright white (FG_BONE)
}};

// Ghostty "Ollie" color palette (verified via `ghostty +list-colors --theme=Ollie`)
inline constexpr GhosttyColorRgb kOllieBackground{0x22, 0x21, 0x25};
inline constexpr GhosttyColorRgb kOllieForeground{0x8a, 0x8d, 0xae};
inline constexpr GhosttyColorRgb kOllieCursor{0x5b, 0x6e, 0xa7};
inline constexpr GhosttyColorRgb kOllieCursorText{0x2a, 0x29, 0x2d};
inline constexpr GhosttyColorRgb kOllieSelectionBg{0x1e, 0x3a, 0x66};
inline constexpr GhosttyColorRgb kOllieSelectionFg{0x8a, 0x8e, 0xac};

inline constexpr std::array<GhosttyColorRgb, 16> kOllieAnsi16{{
    {0x00, 0x00, 0x00}, // 0 black
    {0xac, 0x2e, 0x31}, // 1 red
    {0x31, 0xac, 0x61}, // 2 green
    {0xac, 0x43, 0x00}, // 3 yellow
    {0x2d, 0x57, 0xac}, // 4 blue
    {0xb0, 0x85, 0x28}, // 5 magenta
    {0x1f, 0xa6, 0xac}, // 6 cyan
    {0x8a, 0x8e, 0xac}, // 7 white
    {0x68, 0x44, 0x32}, // 8 bright black
    {0xff, 0x3d, 0x48}, // 9 bright red
    {0x3b, 0xff, 0x99}, // 10 bright green
    {0xff, 0x5e, 0x1e}, // 11 bright yellow
    {0x44, 0x88, 0xff}, // 12 bright blue
    {0xff, 0xc2, 0x1d}, // 13 bright magenta
    {0x1f, 0xfa, 0xff}, // 14 bright cyan
    {0x5b, 0x6e, 0xa7}, // 15 bright white
}};

inline constexpr TerminalPalette kSolarForgeTerminalPalette{
    TerminalThemeId::SolarForge,
    "solar-forge",
    "Solar Forge",
    kSolarForgeBackground,
    kSolarForgeForeground,
    kSolarForgeCursor,
    kSolarForgeCursorText,
    kSolarForgeSelectionBg,
    kSolarForgeSelectionFg,
    kSolarForgeAnsi16,
};

inline constexpr TerminalPalette kOllieTerminalPalette{
    TerminalThemeId::Ollie,
    "ollie",
    "Ollie",
    kOllieBackground,
    kOllieForeground,
    kOllieCursor,
    kOllieCursorText,
    kOllieSelectionBg,
    kOllieSelectionFg,
    kOllieAnsi16,
};

inline constexpr std::array<const TerminalPalette *, 2> kAllTerminalPalettes{{
    &kSolarForgeTerminalPalette,
    &kOllieTerminalPalette,
}};

inline const TerminalPalette &terminalPaletteFor(TerminalThemeId id) {
    switch (id) {
    case TerminalThemeId::SolarForge:
        return kSolarForgeTerminalPalette;
    case TerminalThemeId::Ollie:
        return kOllieTerminalPalette;
    }
    return kSolarForgeTerminalPalette;
}

inline TerminalThemeId parseTerminalThemeId(const QString &name, bool *ok = nullptr) {
    QString normalized;
    normalized.reserve(name.size());
    for (const QChar ch : name.trimmed().toLower()) {
        if (ch.isLetterOrNumber()) {
            normalized.append(ch);
        }
    }
    if (normalized == QLatin1String("solarforge")) {
        if (ok) *ok = true;
        return TerminalThemeId::SolarForge;
    }
    if (normalized == QLatin1String("ollie")) {
        if (ok) *ok = true;
        return TerminalThemeId::Ollie;
    }
    if (ok) *ok = false;
    return TerminalThemeId::SolarForge;
}

inline TerminalThemeId loadSavedTerminalTheme() {
    const QSettings settings;
    const QString saved = settings.value(QStringLiteral("terminal/theme")).toString();
    if (saved.isEmpty()) {
        return TerminalThemeId::SolarForge;
    }
    return parseTerminalThemeId(saved);
}

inline void saveTerminalTheme(TerminalThemeId id) {
    QSettings settings;
    settings.setValue(QStringLiteral("terminal/theme"), QString::fromLatin1(terminalPaletteFor(id).key));
}

inline QColor toQColor(const GhosttyColorRgb &c) {
    return {c.r, c.g, c.b};
}

inline QColor withAlpha(const GhosttyColorRgb &c, int alpha) {
    return {c.r, c.g, c.b, alpha};
}

} // namespace GhosttyUnionTheme
