#pragma once

#include "AppConfig.h"
#include "KeybindRegistry.h"
#include "ThemePalette.h"

#include <QList>
#include <QString>

namespace GhosttyUnionHelp {

struct KeymapRow {
    GhosttyUnionKeybinds::ActionId id = GhosttyUnionKeybinds::ActionId::NewWindow;
    QString actionName;
    QString scopeLabel;
    QString chordsDisplay;
    QString description;
    bool isUnbound = false;
};

struct TomlSectionDoc {
    QString sectionHeader;
    QString summary;
    QString snippet;
};

struct HelpDockPreferences {
    bool docked = false;
    int dockWidth = 420;
};

inline constexpr int kMinHelpDockWidth = 300;
inline constexpr int kMaxHelpDockWidth = 720;
inline constexpr int kDefaultHelpDockWidth = 420;
inline constexpr int kMinWorkspaceWidth = 280;

[[nodiscard]] QString buildQuickGuideHtml(
    const QString &configPath,
    const GhosttyUnionKeybinds::KeybindRegistry &keybinds,
    const GhosttyUnionTheme::TerminalPalette &palette);

[[nodiscard]] QList<KeymapRow> buildKeymapRows(
    const GhosttyUnionKeybinds::KeybindRegistry &keybinds);

[[nodiscard]] QList<TomlSectionDoc> buildTomlReferenceSections();

[[nodiscard]] QString buildPaneFocusSnippet(
    const GhosttyUnionKeybinds::KeybindRegistry &keybinds);

[[nodiscard]] QString buildActionSnippet(const KeymapRow &row);

[[nodiscard]] QString buildHelpStyleSheet(
    const GhosttyUnionTheme::TerminalPalette &palette);

[[nodiscard]] int clampHelpDockWidth(int requestedWidth, int totalWindowWidth);

[[nodiscard]] HelpDockPreferences loadHelpDockPreferences();

void saveHelpDockPreferences(const HelpDockPreferences &prefs);

} // namespace GhosttyUnionHelp
