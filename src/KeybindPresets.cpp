#include "KeybindRegistry.h"

namespace GhosttyUnionKeybinds {

namespace {

DesktopPreset classifyLinuxDesktopToken(const QString &rawToken) {
    const QString token = rawToken.trimmed().toLower();
    if (token.isEmpty()) {
        return DesktopPreset::Auto;
    }
    if (token == QLatin1String("gnome")
        || token == QLatin1String("ubuntu")
        || token == QLatin1String("pantheon")
        || token == QLatin1String("budgie")
        || token == QLatin1String("cinnamon")
        || token == QLatin1String("x-cinnamon")
        || token == QLatin1String("unity")) {
        return DesktopPreset::Gnome;
    }
    if (token == QLatin1String("kde") || token == QLatin1String("plasma")) {
        return DesktopPreset::Kde;
    }
    if (token == QLatin1String("hyprland")
        || token == QLatin1String("sway")
        || token == QLatin1String("i3")
        || token == QLatin1String("river")
        || token == QLatin1String("niri")
        || token == QLatin1String("awesome")
        || token == QLatin1String("bspwm")
        || token == QLatin1String("dwm")
        || token == QLatin1String("qtile")
        || token == QLatin1String("xmonad")) {
        return DesktopPreset::Default;
    }
    return DesktopPreset::Auto;
}

QMap<ActionId, QStringList> buildDefaultLinuxPreset() {
    using A = ActionId;
    QMap<ActionId, QStringList> m;
    m[A::NewWindow] = {QStringLiteral("Ctrl+Shift+N")};
    m[A::SaveSession] = {QStringLiteral("Ctrl+Shift+S")};
    m[A::ReloadConfig] = {QStringLiteral("Ctrl+Shift+,")};
    m[A::OpenConfig] = {QStringLiteral("Ctrl+,")};
    m[A::ToggleTelemetryBar] = {QStringLiteral("Ctrl+Shift+B")};
    m[A::NewTab] = {QStringLiteral("Ctrl+Shift+T")};
    m[A::RenameTab] = {QStringLiteral("Ctrl+Shift+A")};
    m[A::ClosePaneOrTab] = {QStringLiteral("Ctrl+Shift+W")};
    m[A::NextTab] = {QStringLiteral("Ctrl+Tab"), QStringLiteral("Ctrl+PageDown")};
    m[A::PrevTab] = {QStringLiteral("Ctrl+Shift+Tab"), QStringLiteral("Ctrl+PageUp")};
    m[A::SelectTab1] = {QStringLiteral("Alt+1")};
    m[A::SelectTab2] = {QStringLiteral("Alt+2")};
    m[A::SelectTab3] = {QStringLiteral("Alt+3")};
    m[A::SelectTab4] = {QStringLiteral("Alt+4")};
    m[A::SelectTab5] = {QStringLiteral("Alt+5")};
    m[A::SelectTab6] = {QStringLiteral("Alt+6")};
    m[A::SelectTab7] = {QStringLiteral("Alt+7")};
    m[A::SelectTab8] = {QStringLiteral("Alt+8")};
    m[A::SelectTabLast] = {QStringLiteral("Alt+9")};
    m[A::SplitRight] = {QStringLiteral("Ctrl+Shift+}"), QStringLiteral("Ctrl+Shift+O")};
    m[A::SplitDown] = {QStringLiteral("Ctrl+Shift+{"), QStringLiteral("Ctrl+Shift+E")};
    m[A::ToggleSplitZoom] = {QStringLiteral("Ctrl+Shift+Return")};
    m[A::RotateSplit] = {QStringLiteral("Ctrl+Shift+R")};
    m[A::EqualizeSplits] = {QStringLiteral("Ctrl+Alt+Shift+E")};
    m[A::NavigateSplitLeft] = {QStringLiteral("Ctrl+Alt+Left")};
    m[A::NavigateSplitRight] = {QStringLiteral("Ctrl+Alt+Right")};
    m[A::NavigateSplitUp] = {QStringLiteral("Ctrl+Alt+Up")};
    m[A::NavigateSplitDown] = {QStringLiteral("Ctrl+Alt+Down")};
    m[A::ResizeSplitLeft] = {QStringLiteral("Alt+Shift+Left")};
    m[A::ResizeSplitRight] = {QStringLiteral("Alt+Shift+Right")};
    m[A::ResizeSplitUp] = {QStringLiteral("Alt+Shift+Up")};
    m[A::ResizeSplitDown] = {QStringLiteral("Alt+Shift+Down")};
    m[A::MoveSplitLeft] = {QStringLiteral("Ctrl+Alt+Shift+Left")};
    m[A::MoveSplitRight] = {QStringLiteral("Ctrl+Alt+Shift+Right")};
    m[A::MoveSplitUp] = {QStringLiteral("Ctrl+Alt+Shift+Up")};
    m[A::MoveSplitDown] = {QStringLiteral("Ctrl+Alt+Shift+Down")};
    m[A::Copy] = {QStringLiteral("Ctrl+Shift+C")};
    m[A::Paste] = {QStringLiteral("Ctrl+Shift+V")};
    m[A::SoftResetTerminal] = {QStringLiteral("Ctrl+Shift+K")};
    m[A::JumpPromptPrev] = {QStringLiteral("Ctrl+Shift+Up")};
    m[A::JumpPromptNext] = {QStringLiteral("Ctrl+Shift+Down")};
    m[A::ScrollPageUp] = {QStringLiteral("Shift+PageUp")};
    m[A::ScrollPageDown] = {QStringLiteral("Shift+PageDown")};
    m[A::ZoomIn] = {QStringLiteral("Ctrl+="), QStringLiteral("Ctrl++"), QStringLiteral("Ctrl+Shift++")};
    m[A::ZoomOut] = {QStringLiteral("Ctrl+-")};
    m[A::ZoomReset] = {QStringLiteral("Ctrl+0")};
    m[A::WordErase] = {QStringLiteral("Ctrl+Backspace")};
    m[A::Find] = {QStringLiteral("Ctrl+Shift+F")};
    m[A::CommandPalette] = {QStringLiteral("Ctrl+Shift+P")};
    m[A::ToggleBroadcastInput] = {QStringLiteral("Ctrl+Shift+I")};
    return m;
}

QMap<ActionId, QStringList> buildGnomePreset() {
    using A = ActionId;
    QMap<ActionId, QStringList> m = buildDefaultLinuxPreset();
    m[A::SplitDown] = {QStringLiteral("Ctrl+Shift+{")};
    m[A::NavigateSplitLeft] = {QStringLiteral("Alt+Left")};
    m[A::NavigateSplitRight] = {QStringLiteral("Alt+Right")};
    m[A::NavigateSplitUp] = {QStringLiteral("Alt+Up")};
    m[A::NavigateSplitDown] = {QStringLiteral("Alt+Down")};
    m[A::MoveSplitLeft] = {QStringLiteral("Ctrl+Alt+Shift+H")};
    m[A::MoveSplitRight] = {QStringLiteral("Ctrl+Alt+Shift+J")};
    m[A::MoveSplitUp] = {QStringLiteral("Ctrl+Alt+Shift+K")};
    m[A::MoveSplitDown] = {QStringLiteral("Ctrl+Alt+Shift+L")};
    return m;
}

QMap<ActionId, QStringList> buildWindowsPreset() {
    using A = ActionId;
    QMap<ActionId, QStringList> m = buildDefaultLinuxPreset();
    m[A::NavigateSplitLeft] = {QStringLiteral("Alt+Left")};
    m[A::NavigateSplitRight] = {QStringLiteral("Alt+Right")};
    m[A::NavigateSplitUp] = {QStringLiteral("Alt+Up")};
    m[A::NavigateSplitDown] = {QStringLiteral("Alt+Down")};
    m[A::ResizeSplitLeft] = {QStringLiteral("Ctrl+Shift+Left")};
    m[A::ResizeSplitRight] = {QStringLiteral("Ctrl+Shift+Right")};
    m[A::ResizeSplitUp] = {QStringLiteral("Ctrl+Shift+Up")};
    m[A::ResizeSplitDown] = {QStringLiteral("Ctrl+Shift+Down")};
    m[A::JumpPromptPrev] = {QStringLiteral("Ctrl+Shift+PageUp")};
    m[A::JumpPromptNext] = {QStringLiteral("Ctrl+Shift+PageDown")};
    return m;
}

QMap<ActionId, QStringList> buildMacOsPreset() {
    using A = ActionId;
    QMap<ActionId, QStringList> m;
    m[A::NewWindow] = {QStringLiteral("Cmd+N")};
    m[A::SaveSession] = {QStringLiteral("Cmd+S")};
    m[A::ReloadConfig] = {QStringLiteral("Cmd+Shift+,")};
    m[A::OpenConfig] = {QStringLiteral("Cmd+,")};
    m[A::ToggleTelemetryBar] = {QStringLiteral("Cmd+Shift+B")};
    m[A::NewTab] = {QStringLiteral("Cmd+T")};
    m[A::RenameTab] = {QStringLiteral("Cmd+Shift+A")};
    m[A::ClosePaneOrTab] = {QStringLiteral("Cmd+W")};
    m[A::NextTab] = {QStringLiteral("Ctrl+Tab"), QStringLiteral("Cmd+Shift+]")};
    m[A::PrevTab] = {QStringLiteral("Ctrl+Shift+Tab"), QStringLiteral("Cmd+Shift+[")};
    m[A::SelectTab1] = {QStringLiteral("Cmd+1")};
    m[A::SelectTab2] = {QStringLiteral("Cmd+2")};
    m[A::SelectTab3] = {QStringLiteral("Cmd+3")};
    m[A::SelectTab4] = {QStringLiteral("Cmd+4")};
    m[A::SelectTab5] = {QStringLiteral("Cmd+5")};
    m[A::SelectTab6] = {QStringLiteral("Cmd+6")};
    m[A::SelectTab7] = {QStringLiteral("Cmd+7")};
    m[A::SelectTab8] = {QStringLiteral("Cmd+8")};
    m[A::SelectTabLast] = {QStringLiteral("Cmd+9")};
    m[A::SplitRight] = {QStringLiteral("Cmd+D")};
    m[A::SplitDown] = {QStringLiteral("Cmd+Shift+D")};
    m[A::ToggleSplitZoom] = {QStringLiteral("Cmd+Shift+Return")};
    m[A::RotateSplit] = {QStringLiteral("Cmd+Shift+R")};
    m[A::EqualizeSplits] = {QStringLiteral("Cmd+Alt+Shift+E")};
    m[A::NavigateSplitLeft] = {QStringLiteral("Cmd+Alt+Left")};
    m[A::NavigateSplitRight] = {QStringLiteral("Cmd+Alt+Right")};
    m[A::NavigateSplitUp] = {QStringLiteral("Cmd+Alt+Up")};
    m[A::NavigateSplitDown] = {QStringLiteral("Cmd+Alt+Down")};
    m[A::ResizeSplitLeft] = {QStringLiteral("Cmd+Ctrl+Left")};
    m[A::ResizeSplitRight] = {QStringLiteral("Cmd+Ctrl+Right")};
    m[A::ResizeSplitUp] = {QStringLiteral("Cmd+Ctrl+Up")};
    m[A::ResizeSplitDown] = {QStringLiteral("Cmd+Ctrl+Down")};
    m[A::MoveSplitLeft] = {QStringLiteral("Cmd+Alt+Shift+Left")};
    m[A::MoveSplitRight] = {QStringLiteral("Cmd+Alt+Shift+Right")};
    m[A::MoveSplitUp] = {QStringLiteral("Cmd+Alt+Shift+Up")};
    m[A::MoveSplitDown] = {QStringLiteral("Cmd+Alt+Shift+Down")};
    m[A::Copy] = {QStringLiteral("Cmd+C")};
    m[A::Paste] = {QStringLiteral("Cmd+V")};
    m[A::SoftResetTerminal] = {QStringLiteral("Cmd+Shift+K")};
    m[A::JumpPromptPrev] = {QStringLiteral("Cmd+Up")};
    m[A::JumpPromptNext] = {QStringLiteral("Cmd+Down")};
    m[A::ScrollPageUp] = {QStringLiteral("Shift+PageUp")};
    m[A::ScrollPageDown] = {QStringLiteral("Shift+PageDown")};
    m[A::ZoomIn] = {QStringLiteral("Cmd+="), QStringLiteral("Cmd++"), QStringLiteral("Cmd+Shift++")};
    m[A::ZoomOut] = {QStringLiteral("Cmd+-")};
    m[A::ZoomReset] = {QStringLiteral("Cmd+0")};
    m[A::WordErase] = {};
    m[A::Find] = {QStringLiteral("Cmd+F")};
    m[A::CommandPalette] = {QStringLiteral("Cmd+Shift+P")};
    m[A::ToggleBroadcastInput] = {QStringLiteral("Cmd+Shift+I")};
    return m;
}

} // namespace

DesktopPreset detectDesktopPreset(GhosttyUnionShell::TargetOs os,
                                  const QString &xdgCurrentDesktop,
                                  const QString &xdgSessionDesktop) {
    if (os == GhosttyUnionShell::TargetOs::MacOS) {
        return DesktopPreset::MacOS;
    }
    if (os == GhosttyUnionShell::TargetOs::Windows) {
        return DesktopPreset::Windows;
    }
    const QStringList currentTokens = xdgCurrentDesktop.split(QLatin1Char(':'), Qt::SkipEmptyParts);
    for (const QString &tok : currentTokens) {
        const DesktopPreset classified = classifyLinuxDesktopToken(tok);
        if (classified != DesktopPreset::Auto) {
            return classified;
        }
    }
    const QStringList sessionTokens = xdgSessionDesktop.split(QLatin1Char(':'), Qt::SkipEmptyParts);
    for (const QString &tok : sessionTokens) {
        const DesktopPreset classified = classifyLinuxDesktopToken(tok);
        if (classified != DesktopPreset::Auto) {
            return classified;
        }
    }
    return DesktopPreset::Default;
}

std::optional<DesktopPreset> parseDesktopPreset(const QString &name) {
    const QString lower = name.trimmed().toLower();
    if (lower == QLatin1String("auto")) return DesktopPreset::Auto;
    if (lower == QLatin1String("default")) return DesktopPreset::Default;
    if (lower == QLatin1String("gnome")) return DesktopPreset::Gnome;
    if (lower == QLatin1String("kde")) return DesktopPreset::Kde;
    if (lower == QLatin1String("windows")) return DesktopPreset::Windows;
    if (lower == QLatin1String("macos")) return DesktopPreset::MacOS;
    return std::nullopt;
}

QString desktopPresetName(DesktopPreset preset) {
    switch (preset) {
    case DesktopPreset::Auto:    return QStringLiteral("auto");
    case DesktopPreset::Default: return QStringLiteral("default");
    case DesktopPreset::Gnome:   return QStringLiteral("gnome");
    case DesktopPreset::Kde:     return QStringLiteral("kde");
    case DesktopPreset::Windows: return QStringLiteral("windows");
    case DesktopPreset::MacOS:   return QStringLiteral("macos");
    }
    return QStringLiteral("default");
}

const QList<ActionMetadata> &actionCatalog() {
    using A = ActionId;
    using S = ActionScope;
    static const QList<ActionMetadata> kCatalog = {
        {A::NewWindow,          "new_window",           S::Window,   "Open a new window"},
        {A::SaveSession,        "save_session",         S::Window,   "Save current session layout"},
        {A::ReloadConfig,       "reload_config",        S::Window,   "Reload config.toml"},
        {A::OpenConfig,         "open_config",          S::Window,   "Open config.toml in editor"},
        {A::ToggleTelemetryBar, "toggle_telemetry_bar", S::Window,   "Toggle telemetry bar visibility"},
        {A::NewTab,             "new_tab",              S::Window,   "Open a new tab"},
        {A::RenameTab,          "rename_tab",           S::Window,   "Rename active tab"},
        {A::ClosePaneOrTab,     "close_pane_or_tab",    S::Window,   "Close active split pane or tab"},
        {A::NextTab,            "next_tab",             S::Window,   "Switch to next tab"},
        {A::PrevTab,            "prev_tab",             S::Window,   "Switch to previous tab"},
        {A::SelectTab1,         "select_tab_1",         S::Window,   "Select tab 1"},
        {A::SelectTab2,         "select_tab_2",         S::Window,   "Select tab 2"},
        {A::SelectTab3,         "select_tab_3",         S::Window,   "Select tab 3"},
        {A::SelectTab4,         "select_tab_4",         S::Window,   "Select tab 4"},
        {A::SelectTab5,         "select_tab_5",         S::Window,   "Select tab 5"},
        {A::SelectTab6,         "select_tab_6",         S::Window,   "Select tab 6"},
        {A::SelectTab7,         "select_tab_7",         S::Window,   "Select tab 7"},
        {A::SelectTab8,         "select_tab_8",         S::Window,   "Select tab 8"},
        {A::SelectTabLast,      "select_tab_last",      S::Window,   "Select last tab"},
        {A::SplitRight,         "split_right",          S::Window,   "Split active pane right"},
        {A::SplitDown,          "split_down",           S::Window,   "Split active pane down"},
        {A::ToggleSplitZoom,    "toggle_split_zoom",    S::Window,   "Toggle active split zoom"},
        {A::RotateSplit,        "rotate_split",         S::Window,   "Rotate split orientation"},
        {A::EqualizeSplits,     "equalize_splits",      S::Window,   "Equalize split sizes"},
        {A::NavigateSplitLeft,  "navigate_split_left",  S::Window,   "Focus split pane to the left"},
        {A::NavigateSplitRight, "navigate_split_right", S::Window,   "Focus split pane to the right"},
        {A::NavigateSplitUp,    "navigate_split_up",    S::Window,   "Focus split pane above"},
        {A::NavigateSplitDown,  "navigate_split_down",  S::Window,   "Focus split pane below"},
        {A::ResizeSplitLeft,    "resize_split_left",    S::Window,   "Resize split pane left"},
        {A::ResizeSplitRight,   "resize_split_right",   S::Window,   "Resize split pane right"},
        {A::ResizeSplitUp,      "resize_split_up",      S::Window,   "Resize split pane up"},
        {A::ResizeSplitDown,    "resize_split_down",    S::Window,   "Resize split pane down"},
        {A::MoveSplitLeft,      "move_split_left",      S::Window,   "Move split pane left"},
        {A::MoveSplitRight,     "move_split_right",     S::Window,   "Move split pane right"},
        {A::MoveSplitUp,        "move_split_up",        S::Window,   "Move split pane up"},
        {A::MoveSplitDown,      "move_split_down",      S::Window,   "Move split pane down"},
        {A::Copy,               "copy",                 S::Terminal, "Copy terminal selection"},
        {A::Paste,              "paste",                S::Terminal, "Paste clipboard text"},
        {A::SoftResetTerminal,  "soft_reset_terminal",  S::Terminal, "Soft-reset terminal input modes"},
        {A::JumpPromptPrev,     "jump_prompt_prev",     S::Terminal, "Jump to previous shell prompt"},
        {A::JumpPromptNext,     "jump_prompt_next",     S::Terminal, "Jump to next shell prompt"},
        {A::ScrollPageUp,       "scroll_page_up",       S::Terminal, "Scroll viewport one page up"},
        {A::ScrollPageDown,     "scroll_page_down",     S::Terminal, "Scroll viewport one page down"},
        {A::ZoomIn,             "zoom_in",              S::Terminal, "Increase terminal font size"},
        {A::ZoomOut,            "zoom_out",             S::Terminal, "Decrease terminal font size"},
        {A::ZoomReset,            "zoom_reset",             S::Terminal, "Reset terminal font zoom"},
        {A::WordErase,            "word_erase",             S::Terminal, "Erase previous word in line"},
        {A::Find,                 "find",                   S::Terminal, "Search terminal scrollback"},
        {A::CommandPalette,       "command_palette",        S::Window,   "Open quick command palette"},
        {A::ToggleBroadcastInput, "toggle_broadcast_input", S::Window,   "Toggle broadcast input across split panes"},
    };
    return kCatalog;
}

std::optional<ActionId> actionIdFromName(const QString &name) {
    const QString trimmed = name.trimmed().toLower();
    for (const ActionMetadata &meta : actionCatalog()) {
        if (trimmed == QLatin1String(meta.name)) {
            return meta.id;
        }
    }
    return std::nullopt;
}

const ActionMetadata &actionMetadata(ActionId id) {
    const auto idx = static_cast<int>(id);
    const auto &cat = actionCatalog();
    if (idx >= 0 && idx < cat.size()) {
        return cat.at(idx);
    }
    return cat.first();
}

QMap<ActionId, QStringList> presetChordStrings(DesktopPreset preset) {
    switch (preset) {
    case DesktopPreset::Gnome:   return buildGnomePreset();
    case DesktopPreset::Windows: return buildWindowsPreset();
    case DesktopPreset::MacOS:   return buildMacOsPreset();
    case DesktopPreset::Kde:
    case DesktopPreset::Default:
    case DesktopPreset::Auto:
        return buildDefaultLinuxPreset();
    }
    return buildDefaultLinuxPreset();
}

} // namespace GhosttyUnionKeybinds
