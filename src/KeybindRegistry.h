#pragma once

#include "ShellProfile.h"

#include <QFlags>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>
#include <Qt>

#include <cstdint>
#include <optional>

class QKeyEvent;

namespace GhosttyUnionKeybinds {

enum class ActionId : uint8_t {
    NewWindow,
    SaveSession,
    ReloadConfig,
    OpenConfig,
    ToggleTelemetryBar,
    NewTab,
    RenameTab,
    ClosePaneOrTab,
    NextTab,
    PrevTab,
    SelectTab1,
    SelectTab2,
    SelectTab3,
    SelectTab4,
    SelectTab5,
    SelectTab6,
    SelectTab7,
    SelectTab8,
    SelectTabLast,
    SplitRight,
    SplitDown,
    ToggleSplitZoom,
    RotateSplit,
    EqualizeSplits,
    NavigateSplitLeft,
    NavigateSplitRight,
    NavigateSplitUp,
    NavigateSplitDown,
    ResizeSplitLeft,
    ResizeSplitRight,
    ResizeSplitUp,
    ResizeSplitDown,
    MoveSplitLeft,
    MoveSplitRight,
    MoveSplitUp,
    MoveSplitDown,
    Copy,
    Paste,
    SoftResetTerminal,
    JumpPromptPrev,
    JumpPromptNext,
    ScrollPageUp,
    ScrollPageDown,
    ZoomIn,
    ZoomOut,
    ZoomReset,
    WordErase,
    Find,
    CommandPalette,
    ToggleBroadcastInput,
    Count
};

inline constexpr int kActionCount = static_cast<int>(ActionId::Count);

enum class ActionScope : uint8_t {
    Window,
    Terminal,
};

enum class DesktopPreset : uint8_t {
    Auto,
    Default,
    Gnome,
    Kde,
    Windows,
    MacOS,
};

enum class LogicalMod : uint8_t {
    None  = 0x00,
    Ctrl  = 0x01,
    Shift = 0x02,
    Alt   = 0x04,
    Cmd   = 0x08,
};
Q_DECLARE_FLAGS(LogicalMods, LogicalMod)
Q_DECLARE_OPERATORS_FOR_FLAGS(LogicalMods)

struct KeyChord {
    LogicalMods mods = LogicalMod::None;
    int key = 0;
    int displayKey = 0;

    [[nodiscard]] bool isValid() const { return key != 0; }
    [[nodiscard]] bool operator==(const KeyChord &other) const {
        return mods == other.mods && key == other.key;
    }
    [[nodiscard]] bool operator<(const KeyChord &other) const {
        if (mods.toInt() != other.mods.toInt()) {
            return mods.toInt() < other.mods.toInt();
        }
        return key < other.key;
    }
};

struct ActionMetadata {
    ActionId id;
    const char *name;
    ActionScope scope;
    const char *description;
};

struct KeybindDiagnostic {
    enum class Severity : uint8_t { Info, Warning, Error };
    Severity severity = Severity::Warning;
    QString code;
    QString message;
    int line = 0;
    int column = 0;
};

struct KeybindOverrideEntry {
    QString actionName;
    QStringList rawChords;
    bool explicitUnbind = false;
    int line = 0;
    int column = 0;
};

struct KeybindOverrides {
    QString presetName = QStringLiteral("auto");
    int presetLine = 0;
    int presetColumn = 0;
    QList<KeybindOverrideEntry> base;
    QList<KeybindOverrideEntry> linuxOs;
    QList<KeybindOverrideEntry> windowsOs;
    QList<KeybindOverrideEntry> macOs;
    QList<KeybindOverrideEntry> gnomeDe;
    QList<KeybindOverrideEntry> kdeDe;
};

[[nodiscard]] DesktopPreset detectDesktopPreset(
    GhosttyUnionShell::TargetOs os = GhosttyUnionShell::currentTargetOs(),
    const QString &xdgCurrentDesktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP"),
    const QString &xdgSessionDesktop = qEnvironmentVariable("XDG_SESSION_DESKTOP"));

[[nodiscard]] std::optional<DesktopPreset> parseDesktopPreset(const QString &name);
[[nodiscard]] QString desktopPresetName(DesktopPreset preset);

[[nodiscard]] std::optional<ActionId> actionIdFromName(const QString &name);
[[nodiscard]] const ActionMetadata &actionMetadata(ActionId id);
[[nodiscard]] const QList<ActionMetadata> &actionCatalog();

[[nodiscard]] QMap<ActionId, QStringList> presetChordStrings(DesktopPreset preset);

[[nodiscard]] std::optional<KeyChord> parseKeyChord(
    const QString &raw,
    GhosttyUnionShell::TargetOs targetOs = GhosttyUnionShell::currentTargetOs(),
    QString *errorCodeOut = nullptr,
    QString *errorMessageOut = nullptr);

[[nodiscard]] KeyChord normalizeKeyChord(LogicalMods mods, int qtKey);

[[nodiscard]] QString formatChordForDisplay(
    const KeyChord &chord,
    GhosttyUnionShell::TargetOs targetOs = GhosttyUnionShell::currentTargetOs());

class KeybindRegistry {
public:
    static DesktopPreset detectDesktopPreset(
        GhosttyUnionShell::TargetOs os = GhosttyUnionShell::currentTargetOs(),
        const QString &xdgCurrentDesktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP"),
        const QString &xdgSessionDesktop = qEnvironmentVariable("XDG_SESSION_DESKTOP"));

    static const QList<ActionMetadata> &catalog();

    static KeybindRegistry forPreset(
        DesktopPreset preset,
        GhosttyUnionShell::TargetOs targetOs = GhosttyUnionShell::currentTargetOs());

    static KeybindRegistry resolve(
        const KeybindOverrides &overrides,
        GhosttyUnionShell::TargetOs targetOs = GhosttyUnionShell::currentTargetOs(),
        const QString &xdgCurrentDesktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP"),
        const QString &xdgSessionDesktop = qEnvironmentVariable("XDG_SESSION_DESKTOP"),
        QList<KeybindDiagnostic> *diagnosticsOut = nullptr);

    [[nodiscard]] DesktopPreset activePreset() const { return m_activePreset; }
    [[nodiscard]] GhosttyUnionShell::TargetOs targetOs() const { return m_targetOs; }

    [[nodiscard]] std::optional<ActionId> matchKeyEvent(const QKeyEvent *event) const;
    [[nodiscard]] std::optional<ActionId> matchKeyEvent(
        const QKeyEvent *event,
        GhosttyUnionShell::TargetOs os,
        bool macDontSwap = false) const;

    [[nodiscard]] std::optional<ActionId> matchChord(const KeyChord &chord) const;

    [[nodiscard]] QList<KeyChord> bindingsFor(ActionId id) const;
    [[nodiscard]] QString primaryDisplayString(ActionId id) const;
    [[nodiscard]] QString formatMenuLabel(const QString &baseLabel, ActionId id) const;
    [[nodiscard]] QString formatTooltipChord(ActionId id) const;

private:
    DesktopPreset m_activePreset = DesktopPreset::Default;
    GhosttyUnionShell::TargetOs m_targetOs = GhosttyUnionShell::currentTargetOs();
    QMap<ActionId, QList<KeyChord>> m_actionChords;
    QMap<KeyChord, ActionId> m_chordToAction;
};

} // namespace GhosttyUnionKeybinds
