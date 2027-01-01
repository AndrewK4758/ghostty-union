#include "ConfigHelpContent.h"

#include <QColor>
#include <QDir>
#include <QMetaType>
#include <QSettings>
#include <QStringList>
#include <QTextStream>

#include <algorithm>
#include <utility>

namespace GhosttyUnionHelp {

namespace {

QString rgbHex(const GhosttyColorRgb &c) {
    return QColor(c.r, c.g, c.b).name(QColor::HexRgb);
}

QColor blendRgb(const GhosttyColorRgb &a, const GhosttyColorRgb &b, double t) {
    const auto lerp = [t](uint8_t x, uint8_t y) {
        return static_cast<int>(std::clamp(static_cast<double>(x) * (1.0 - t) + static_cast<double>(y) * t, 0.0, 255.0));
    };
    return {lerp(a.r, b.r), lerp(a.g, b.g), lerp(a.b, b.b)};
}

QString formatActionChords(const GhosttyUnionKeybinds::KeybindRegistry &keybinds,
                           GhosttyUnionKeybinds::ActionId id,
                           bool *isUnboundOut = nullptr) {
    const QList<GhosttyUnionKeybinds::KeyChord> chords = keybinds.bindingsFor(id);
    if (isUnboundOut) {
        *isUnboundOut = chords.isEmpty();
    }
    if (chords.isEmpty()) {
        return QStringLiteral("(unbound)");
    }
    QStringList parts;
    parts.reserve(chords.size());
    for (const auto &ch : chords) {
        parts.append(GhosttyUnionKeybinds::formatChordForDisplay(ch, keybinds.targetOs()));
    }
    return parts.join(QStringLiteral(" / "));
}

QString sectionSummaryFor(const QString &header) {
    static constexpr std::pair<const char *, const char *> kSummaries[] = {
        {"[config]",    "Live reload behavior (opt-in 200ms debounced watcher)."},
        {"[font]",      "Terminal font family, size, zoom bounds, and cell height tuning."},
        {"[theme]",     "Terminal palette selection (solar-forge, ollie, or Ghostty theme file name)."},
        {"[colors]",    "Per-slot #RRGGBB color overrides layered over the active theme."},
        {"[terminal]",  "Scrollback, cursor, bell, clipboard policy, Kitty graphics, opacity, and padding."},
        {"[links]",     "External editor argv template for clickable links and Open Config."},
        {"[window]",    "Initial window size, close confirmation prompts, and system tray behavior."},
        {"[session]",   "Automatic session restore and per-pane shell history retention."},
        {"[telemetry]", "Top telemetry bar visibility, public IP polling, and VPN interface pin."},
        {"[shells]",    "Default shell profile override and custom profiles.json path."},
        {"[updates]",   "Startup GitHub release check and minimum check interval."},
        {"[keybinds]",  "OS/DE keybind preset, per-action chords, unbinds, and platform subtables."},
    };
    for (const auto &[key, desc] : kSummaries) {
        if (header == QLatin1String(key)) {
            return QString::fromLatin1(desc);
        }
    }
    return QStringLiteral("Configuration section.");
}

QString activePresetNote(GhosttyUnionKeybinds::DesktopPreset preset) {
    switch (preset) {
    case GhosttyUnionKeybinds::DesktopPreset::Gnome:
        return QStringLiteral("Ubuntu/Fedora GNOME preset uses Alt+Arrows for split focus to avoid Mutter Ctrl+Alt+Arrows workspace switching and avoids IBus Ctrl+Shift+E.");
    case GhosttyUnionKeybinds::DesktopPreset::Kde:
        return QStringLiteral("KDE Plasma preset uses Ctrl+Alt+Arrows for split focus and Alt+Shift+Arrows for split resize.");
    case GhosttyUnionKeybinds::DesktopPreset::Windows:
        return QStringLiteral("Windows 10/11 preset uses Alt+Arrows for split focus and Ctrl+Shift+Arrows for split resize, avoiding Windows IME and display-rotation hotkeys.");
    case GhosttyUnionKeybinds::DesktopPreset::MacOS:
        return QStringLiteral("macOS preset binds Cmd for app actions so physical Ctrl keys pass directly through to the PTY.");
    case GhosttyUnionKeybinds::DesktopPreset::Auto:
    case GhosttyUnionKeybinds::DesktopPreset::Default:
        break;
    }
    return QStringLiteral("Default Linux/WSLg preset uses Ctrl+Alt+Arrows for split focus and Alt+Shift+Arrows for split resize.");
}

QString tomlQuoted(const QString &s) {
    QString out = s;
    out.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    out.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + out + QLatin1Char('"');
}

void logPreferenceFallback(const char *key, const char *fallback) {
    QTextStream(stderr)
        << "ghostty-union: seam_type=UNSOUND_CONDITION event_name=help.preferences.invalid_fallback"
        << " key=" << key << " fallback=" << fallback << Qt::endl;
}

} // namespace

QString buildQuickGuideHtml(const QString &configPath,
                            const GhosttyUnionKeybinds::KeybindRegistry &keybinds,
                            const GhosttyUnionTheme::TerminalPalette &palette) {
    using A = GhosttyUnionKeybinds::ActionId;
    const QString accent = rgbHex(palette.cursor);
    const QString cyan = rgbHex(palette.ansi16[6]);
    const QString fg = rgbHex(palette.foreground);
    const QString muted = blendRgb(palette.foreground, palette.background, 0.35).name(QColor::HexRgb);
    const QString cardBg = blendRgb(palette.background, palette.foreground, 0.06).name(QColor::HexRgb);
    const QString codeBg = blendRgb(palette.background, palette.foreground, 0.11).name(QColor::HexRgb);
    const QString border = blendRgb(palette.background, palette.foreground, 0.18).name(QColor::HexRgb);

    const QString nativePath = QDir::toNativeSeparators(configPath).toHtmlEscaped();
    const QString presetName = GhosttyUnionKeybinds::desktopPresetName(keybinds.activePreset()).toHtmlEscaped();
    const QString presetNote = activePresetNote(keybinds.activePreset()).toHtmlEscaped();
    auto kbd = [&](A id) {
        return QStringLiteral("<code>%1</code>").arg(formatActionChords(keybinds, id).toHtmlEscaped());
    };

    QString html;
    html.reserve(3800);
    html += QStringLiteral(
                "<html><head><style>"
                "body{color:%1;font-size:12.5px;line-height:1.45;margin:4px;}"
                "h3{color:%2;margin:12px 0 5px 0;font-size:13.5px;}"
                "p{margin:3px 0;color:%1;} .muted{color:%3;}"
                ".card{background:%4;border:1px solid %5;border-radius:6px;padding:8px 10px;margin:6px 0;}"
                "code,pre{background:%6;color:%7;border-radius:4px;font-family:monospace;}"
                "code{padding:1px 4px;} pre{padding:7px 9px;margin:5px 0;white-space:pre-wrap;}"
                "table{width:100%;border-collapse:collapse;margin-top:4px;}"
                "td{padding:3px 6px;border-bottom:1px solid %5;}"
                "</style></head><body>")
                .arg(fg, accent, muted, cardBg, border, codeBg, cyan);

    html += QStringLiteral(
                "<h3>1. Config File &amp; Precedence</h3><div class='card'>"
                "<p><b>Active file:</b> <code>%1</code></p>"
                "<p class='muted'><b>Precedence (highest to lowest):</b> CLI flags &gt; "
                "<code>GHOSTTY_UNION_*</code> env vars &gt; <code>config.toml</code> &gt; "
                "saved UI settings &gt; <code>profiles.json</code> &gt; built-in defaults.</p>"
                "<p><b>Live reload:</b> Press %2 or click <b>Reload</b> to apply edits across all open windows "
                "without closing running shells. Set <code>[config] auto_reload = true</code> for automatic reload on save.</p>"
                "</div>")
                .arg(nativePath, kbd(A::ReloadConfig));

    html += QStringLiteral(
                "<h3>2. Splits &amp; Directional Pane Focus (Within a Tab)</h3><div class='card'><table>"
                "<tr><td>Split Right / Split Down</td><td>%1 &nbsp;|&nbsp; %2</td></tr>"
                "<tr><td>Focus Pane Left / Right</td><td>%3 &nbsp;|&nbsp; %4</td></tr>"
                "<tr><td>Focus Pane Up / Down</td><td>%5 &nbsp;|&nbsp; %6</td></tr>"
                "<tr><td>Resize Active Split</td><td>%7 / %8 / %9 / %10</td></tr>"
                "<tr><td>Zoom / Rotate / Equalize</td><td>%11 &nbsp;|&nbsp; %12 &nbsp;|&nbsp; %13</td></tr>"
                "<tr><td>Close Active Pane or Tab</td><td>%14</td></tr>"
                "</table></div>")
                .arg(kbd(A::SplitRight), kbd(A::SplitDown),
                     kbd(A::NavigateSplitLeft), kbd(A::NavigateSplitRight),
                     kbd(A::NavigateSplitUp), kbd(A::NavigateSplitDown),
                     kbd(A::ResizeSplitLeft), kbd(A::ResizeSplitRight),
                     kbd(A::ResizeSplitUp), kbd(A::ResizeSplitDown),
                     kbd(A::ToggleSplitZoom), kbd(A::RotateSplit),
                     kbd(A::EqualizeSplits), kbd(A::ClosePaneOrTab));

    html += QStringLiteral(
                "<h3>3. Customizing [keybinds]</h3><div class='card'>"
                "<p>Use <code>\"default\"</code> to add chords alongside preset bindings, or <code>[]</code> / "
                "<code>\"unbind\"</code> to pass keys straight to terminal apps (<code>vim</code>, <code>tmux</code>).</p>"
                "<pre>[keybinds]\n"
                "preset = \"auto\"                # auto | default | gnome | kde | windows | macos\n"
                "new_tab = [\"default\", \"Ctrl+Alt+T\"]\n"
                "select_tab_1 = []              # unbind to forward Alt+1 to shell/TUI\n"
                "word_erase = \"unbind\"\n"
                "find = \"Ctrl+Shift+F\"\n"
                "command_palette = \"Ctrl+Shift+P\"\n"
                "toggle_broadcast_input = \"Ctrl+Shift+I\"\n\n"
                "[keybinds.gnome]               # also: .linux, .kde, .windows, .macos\n"
                "navigate_split_left = \"Alt+Left\"</pre>"
                "<p class='muted'><b>Active preset (<code>%1</code>):</b> %2</p>"
                "</div></body></html>")
                .arg(presetName, presetNote);
    return html;
}

QList<KeymapRow> buildKeymapRows(const GhosttyUnionKeybinds::KeybindRegistry &keybinds) {
    const auto &catalog = GhosttyUnionKeybinds::actionCatalog();
    QList<KeymapRow> rows;
    rows.reserve(catalog.size());
    for (const auto &meta : catalog) {
        bool isUnbound = false;
        const QString chords = formatActionChords(keybinds, meta.id, &isUnbound);
        rows.append(KeymapRow{
            meta.id,
            QString::fromLatin1(meta.name),
            meta.scope == GhosttyUnionKeybinds::ActionScope::Window
                ? QStringLiteral("Window")
                : QStringLiteral("Terminal"),
            chords,
            QString::fromLatin1(meta.description),
            isUnbound,
        });
    }
    return rows;
}

QList<TomlSectionDoc> buildTomlReferenceSections() {
    const QString text = QString::fromUtf8(GhosttyUnionConfig::generateStarterConfigTemplate());
    const QStringList lines = text.split(QLatin1Char('\n'));

    QList<TomlSectionDoc> sections;
    QString currentHeader;
    QStringList currentLines;

    auto flush = [&]() {
        if (currentHeader.isEmpty()) {
            return;
        }
        while (!currentLines.isEmpty() && currentLines.last().trimmed().isEmpty()) {
            currentLines.removeLast();
        }
        sections.append(TomlSectionDoc{currentHeader, sectionSummaryFor(currentHeader), currentLines.join(QLatin1Char('\n'))});
        currentHeader.clear();
        currentLines.clear();
    };

    for (const QString &line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(QLatin1Char('[')) && trimmed.endsWith(QLatin1Char(']'))
            && !trimmed.contains(QLatin1Char('.'))) {
            flush();
            currentHeader = trimmed;
            currentLines.append(line);
        } else if (!currentHeader.isEmpty()) {
            currentLines.append(line);
        }
    }
    flush();
    return sections;
}

QString buildPaneFocusSnippet(const GhosttyUnionKeybinds::KeybindRegistry &keybinds) {
    using A = GhosttyUnionKeybinds::ActionId;
    auto entry = [&](const char *name, A id) {
        const auto chords = keybinds.bindingsFor(id);
        if (chords.isEmpty()) {
            return QStringLiteral("%1 = []").arg(QLatin1String(name));
        }
        const QString primary = GhosttyUnionKeybinds::formatChordForDisplay(chords.first(), keybinds.targetOs());
        return QStringLiteral("%1 = %2").arg(QLatin1String(name), tomlQuoted(primary));
    };

    const QStringList out = {
        QStringLiteral("[keybinds]"),
        QStringLiteral("preset = %1").arg(tomlQuoted(GhosttyUnionKeybinds::desktopPresetName(keybinds.activePreset()))),
        entry("navigate_split_left", A::NavigateSplitLeft),
        entry("navigate_split_right", A::NavigateSplitRight),
        entry("navigate_split_up", A::NavigateSplitUp),
        entry("navigate_split_down", A::NavigateSplitDown),
        entry("split_right", A::SplitRight),
        entry("split_down", A::SplitDown),
    };
    return out.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

QString buildActionSnippet(const KeymapRow &row) {
    if (row.actionName.isEmpty()) {
        return {};
    }
    if (row.isUnbound || row.chordsDisplay == QLatin1String("(unbound)")) {
        return QStringLiteral("[keybinds]\n%1 = []\n").arg(row.actionName);
    }
    const QStringList parts = row.chordsDisplay.split(QStringLiteral(" / "), Qt::SkipEmptyParts);
    if (parts.size() <= 1) {
        return QStringLiteral("[keybinds]\n%1 = %2\n").arg(row.actionName, tomlQuoted(row.chordsDisplay));
    }
    QStringList quoted;
    quoted.reserve(parts.size());
    for (const QString &p : parts) {
        quoted.append(tomlQuoted(p));
    }
    return QStringLiteral("[keybinds]\n%1 = [%2]\n").arg(row.actionName, quoted.join(QStringLiteral(", ")));
}

QString buildHelpStyleSheet(const GhosttyUnionTheme::TerminalPalette &palette) {
    const QString bg = rgbHex(palette.background);
    const QString fg = rgbHex(palette.foreground);
    const QString accent = rgbHex(palette.cursor);
    const QString cyan = rgbHex(palette.ansi16[6]);
    const QString selBg = rgbHex(palette.selectionBg);
    const QString surface = blendRgb(palette.background, palette.foreground, 0.06).name(QColor::HexRgb);
    const QString surfaceHi = blendRgb(palette.background, palette.foreground, 0.12).name(QColor::HexRgb);
    const QString border = blendRgb(palette.background, palette.foreground, 0.20).name(QColor::HexRgb);
    const QString muted = blendRgb(palette.foreground, palette.background, 0.35).name(QColor::HexRgb);

    return QStringLiteral(
               "ConfigHelpWidget, QWidget#configHelpWidget { background:%1; color:%2; }"
               "QFrame#helpHeaderFrame { background:%3; border-bottom:1px solid %4; }"
               "QLabel#helpTitleLabel { color:%5; font-weight:700; font-size:13px; background:transparent; }"
               "QLabel#helpPresetBadge { background:%6; color:%5; border:1px solid %5; border-radius:9px; padding:1px 7px; font-size:11px; font-weight:600; }"
               "QLabel#helpConfigPathLabel { color:%7; font-family:monospace; font-size:11px; background:transparent; }"
               "QPushButton { background:%6; color:%2; border:1px solid %4; border-radius:6px; padding:3px 8px; font-size:11.5px; }"
               "QPushButton:hover { border-color:%5; color:%5; }"
               "QPushButton#helpCloseButton { padding:2px 6px; font-weight:700; }"
               "QTabWidget#helpTabWidget::pane { border:none; border-top:1px solid %4; background:%1; }"
               "QTabWidget#helpTabWidget QTabBar::tab { background:%3; color:%7; border:1px solid %4; border-bottom:none; border-top-left-radius:6px; border-top-right-radius:6px; padding:5px 10px; margin-right:2px; font-size:12px; }"
               "QTabWidget#helpTabWidget QTabBar::tab:selected { background:%1; color:%5; border-color:%5; font-weight:600; }"
               "QTextBrowser#helpQuickGuideBrowser { background:%1; color:%2; border:none; padding:4px; }"
               "QLineEdit#helpKeymapSearchInput { background:%3; color:%2; border:1px solid %4; border-radius:6px; padding:5px 8px; font-size:12px; }"
               "QLineEdit#helpKeymapSearchInput:focus { border-color:%5; }"
               "QTableWidget#helpKeymapTable { background:%1; color:%2; gridline-color:%4; border:none; font-size:12px; }"
               "QTableWidget#helpKeymapTable::item:selected { background:%8; color:%5; }"
               "QHeaderView::section { background:%3; color:%9; border:none; border-bottom:1px solid %4; padding:4px 6px; font-size:11.5px; font-weight:600; }"
               "QScrollArea#helpTomlScrollArea, QWidget#helpTomlContainer { background:%1; border:none; }"
               "QFrame.tomlCard { background:%3; border:1px solid %4; border-radius:7px; }"
               "QLabel.tomlHeader { color:%5; font-family:monospace; font-weight:700; font-size:12.5px; background:transparent; }"
               "QLabel.tomlSummary { color:%7; font-size:11.5px; background:transparent; }"
               "QLabel.tomlCode { background:%1; color:%9; border:1px solid %4; border-radius:5px; padding:6px; font-family:monospace; font-size:11px; }")
        .arg(bg, fg, surface, border, accent, surfaceHi, muted, selBg, cyan);
}

int clampHelpDockWidth(int requestedWidth, int totalWindowWidth) {
    const int clampedPref = std::clamp(requestedWidth, kMinHelpDockWidth, kMaxHelpDockWidth);
    if (totalWindowWidth <= 0) {
        return clampedPref;
    }
    if (totalWindowWidth < kMinWorkspaceWidth + kMinHelpDockWidth) {
        return std::max(1, totalWindowWidth / 2);
    }
    const int maxForWorkspace = std::min(kMaxHelpDockWidth, totalWindowWidth - kMinWorkspaceWidth);
    return std::clamp(clampedPref, kMinHelpDockWidth, std::max(kMinHelpDockWidth, maxForWorkspace));
}

HelpDockPreferences loadHelpDockPreferences() {
    HelpDockPreferences prefs;
    const QSettings settings;

    if (const QString dockedKey = QStringLiteral("help/docked"); settings.contains(dockedKey)) {
        const QVariant raw = settings.value(dockedKey);
        if (raw.metaType().id() == QMetaType::Bool) {
            prefs.docked = raw.toBool();
        } else {
            const QString s = raw.toString().trimmed().toLower();
            if (s == QLatin1String("true")) {
                prefs.docked = true;
            } else if (s == QLatin1String("false")) {
                prefs.docked = false;
            } else {
                prefs.docked = false;
                logPreferenceFallback("help/docked", "false");
            }
        }
    }

    if (const QString widthKey = QStringLiteral("help/dockWidth"); settings.contains(widthKey)) {
        const QVariant raw = settings.value(widthKey);
        bool ok = false;
        int parsed = 0;
        const int typeId = raw.metaType().id();
        if (typeId == QMetaType::Int || typeId == QMetaType::UInt || typeId == QMetaType::LongLong) {
            parsed = raw.toInt(&ok);
        } else if (typeId != QMetaType::Bool) {
            parsed = raw.toString().trimmed().toInt(&ok, 10);
        }
        if (ok && parsed >= kMinHelpDockWidth && parsed <= kMaxHelpDockWidth) {
            prefs.dockWidth = parsed;
        } else {
            prefs.dockWidth = kDefaultHelpDockWidth;
            logPreferenceFallback("help/dockWidth", "420");
        }
    }

    return prefs;
}

void saveHelpDockPreferences(const HelpDockPreferences &prefs) {
    QSettings settings;
    settings.setValue(QStringLiteral("help/docked"), prefs.docked);
    settings.setValue(QStringLiteral("help/dockWidth"), std::clamp(prefs.dockWidth, kMinHelpDockWidth, kMaxHelpDockWidth));
    settings.sync();
}

} // namespace GhosttyUnionHelp
