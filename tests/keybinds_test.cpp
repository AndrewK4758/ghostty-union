#include "KeyMap.h"
#include "KeybindRegistry.h"

#include <QDir>
#include <QKeyEvent>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <ghostty/vt.h>

using namespace GhosttyUnionKeybinds;
using GhosttyUnionShell::TargetOs;

namespace {

QByteArray encodeMacKeyEvent(const QKeyEvent &ev, bool macDontSwap = false) {
    GhosttyKeyEncoder encoder = nullptr;
    if (ghostty_key_encoder_new(nullptr, &encoder) != GHOSTTY_SUCCESS || !encoder) {
        return {};
    }
    GhosttyKeyEvent keyEv = nullptr;
    if (ghostty_key_event_new(nullptr, &keyEv) != GHOSTTY_SUCCESS || !keyEv) {
        ghostty_key_encoder_free(encoder);
        return {};
    }
    QByteArray utf8Storage;
    GhosttyUnionKeyMap::populateGhosttyKeyEvent(
        keyEv, &ev, GHOSTTY_KEY_ACTION_PRESS, utf8Storage, TargetOs::MacOS, macDontSwap);
    uint8_t buf[64] = {};
    size_t written = 0;
    const GhosttyResult rc = ghostty_key_encoder_encode(encoder, keyEv, buf, sizeof(buf), &written);
    ghostty_key_event_free(keyEv);
    ghostty_key_encoder_free(encoder);
    if (rc != GHOSTTY_SUCCESS) {
        return {};
    }
    return QByteArray(reinterpret_cast<const char *>(buf), static_cast<int>(written));
}

bool hasDiagCode(const QList<KeybindDiagnostic> &diags, const QString &code) {
    for (const auto &d : diags) {
        if (d.code == code) {
            return true;
        }
    }
    return false;
}

} // namespace

class KeybindsTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() {
        QVERIFY(m_tempDir.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_tempDir.path());
    }

    void testDesktopPresetDetectionAndCatalog() {
        QCOMPARE(detectDesktopPreset(TargetOs::Linux, QStringLiteral("ubuntu:GNOME"), {}),
                 DesktopPreset::Gnome);
        QCOMPARE(detectDesktopPreset(TargetOs::Linux, QStringLiteral("GNOME"), {}),
                 DesktopPreset::Gnome);
        QCOMPARE(detectDesktopPreset(TargetOs::Linux, QStringLiteral("KDE"), {}),
                 DesktopPreset::Kde);
        QCOMPARE(detectDesktopPreset(TargetOs::Linux, QStringLiteral("Hyprland"), {}),
                 DesktopPreset::Default);
        QCOMPARE(detectDesktopPreset(TargetOs::Linux, QStringLiteral("sway"), {}),
                 DesktopPreset::Default);
        QCOMPARE(detectDesktopPreset(TargetOs::Linux, QStringLiteral("i3"), {}),
                 DesktopPreset::Default);
        QCOMPARE(detectDesktopPreset(TargetOs::Linux, QString(), QString()),
                 DesktopPreset::Default);
        QCOMPARE(detectDesktopPreset(TargetOs::Linux, QString(), QStringLiteral("gnome")),
                 DesktopPreset::Gnome);
        QCOMPARE(detectDesktopPreset(TargetOs::Linux, QString(), QStringLiteral("plasma")),
                 DesktopPreset::Kde);
        QCOMPARE(detectDesktopPreset(TargetOs::Windows, QStringLiteral("GNOME"), {}),
                 DesktopPreset::Windows);
        QCOMPARE(detectDesktopPreset(TargetOs::MacOS, QStringLiteral("KDE"), {}),
                 DesktopPreset::MacOS);

        const auto &cat = KeybindRegistry::catalog();
        QCOMPARE(cat.size(), 47);
        QSet<QString> names;
        for (const ActionMetadata &meta : cat) {
            const QString name = QString::fromLatin1(meta.name);
            QVERIFY(!name.isEmpty());
            QVERIFY(!names.contains(name));
            names.insert(name);
            QCOMPARE(actionIdFromName(name), std::optional<ActionId>(meta.id));
        }

        const QList<QPair<DesktopPreset, TargetOs>> presets = {
            {DesktopPreset::Default, TargetOs::Linux},
            {DesktopPreset::Gnome, TargetOs::Linux},
            {DesktopPreset::Kde, TargetOs::Linux},
            {DesktopPreset::Windows, TargetOs::Windows},
            {DesktopPreset::MacOS, TargetOs::MacOS},
        };
        for (const auto &pair : presets) {
            KeybindOverrides ov;
            ov.presetName = desktopPresetName(pair.first);
            QList<KeybindDiagnostic> diags;
            const KeybindRegistry reg = KeybindRegistry::resolve(ov, pair.second, {}, {}, &diags);
            QCOMPARE(reg.activePreset(), pair.first);
            QVERIFY2(diags.isEmpty(), qPrintable(diags.isEmpty() ? QString() : diags.first().message));
            QCOMPARE(presetChordStrings(pair.first).size(), 47);
            for (const ActionMetadata &meta : cat) {
                const auto chords = reg.bindingsFor(meta.id);
                if (pair.first == DesktopPreset::MacOS && meta.id == ActionId::WordErase) {
                    QVERIFY(chords.isEmpty());
                } else {
                    QVERIFY2(!chords.isEmpty(), meta.name);
                }
            }
        }
    }

    void testGnomeAndWindowsConflictFreePresets() {
        const KeybindRegistry gnome = KeybindRegistry::forPreset(DesktopPreset::Gnome, TargetOs::Linux);
        QCOMPARE(gnome.matchChord(*parseKeyChord(QStringLiteral("Alt+Left"), TargetOs::Linux)),
                 std::optional<ActionId>(ActionId::NavigateSplitLeft));
        QCOMPARE(gnome.matchChord(*parseKeyChord(QStringLiteral("Alt+Right"), TargetOs::Linux)),
                 std::optional<ActionId>(ActionId::NavigateSplitRight));
        QCOMPARE(gnome.matchChord(*parseKeyChord(QStringLiteral("Alt+Up"), TargetOs::Linux)),
                 std::optional<ActionId>(ActionId::NavigateSplitUp));
        QCOMPARE(gnome.matchChord(*parseKeyChord(QStringLiteral("Alt+Down"), TargetOs::Linux)),
                 std::optional<ActionId>(ActionId::NavigateSplitDown));
        QCOMPARE(gnome.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Alt+Shift+H"), TargetOs::Linux)),
                 std::optional<ActionId>(ActionId::MoveSplitLeft));
        QCOMPARE(gnome.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Alt+Shift+J"), TargetOs::Linux)),
                 std::optional<ActionId>(ActionId::MoveSplitRight));
        QCOMPARE(gnome.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Alt+Shift+K"), TargetOs::Linux)),
                 std::optional<ActionId>(ActionId::MoveSplitUp));
        QCOMPARE(gnome.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Alt+Shift+L"), TargetOs::Linux)),
                 std::optional<ActionId>(ActionId::MoveSplitDown));
        QVERIFY(!gnome.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Alt+Left"), TargetOs::Linux)).has_value());
        QVERIFY(!gnome.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Alt+Right"), TargetOs::Linux)).has_value());
        QVERIFY(!gnome.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Alt+Shift+Left"), TargetOs::Linux)).has_value());
        QVERIFY(!gnome.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Alt+L"), TargetOs::Linux)).has_value());
        QVERIFY(!gnome.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Shift+E"), TargetOs::Linux)).has_value());

        const KeybindRegistry win = KeybindRegistry::forPreset(DesktopPreset::Windows, TargetOs::Windows);
        QCOMPARE(win.matchChord(*parseKeyChord(QStringLiteral("Alt+Left"), TargetOs::Windows)),
                 std::optional<ActionId>(ActionId::NavigateSplitLeft));
        QCOMPARE(win.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Shift+Left"), TargetOs::Windows)),
                 std::optional<ActionId>(ActionId::ResizeSplitLeft));
        QCOMPARE(win.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Shift+PageUp"), TargetOs::Windows)),
                 std::optional<ActionId>(ActionId::JumpPromptPrev));
        QCOMPARE(win.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Shift+PageDown"), TargetOs::Windows)),
                 std::optional<ActionId>(ActionId::JumpPromptNext));
        QVERIFY(!win.matchChord(*parseKeyChord(QStringLiteral("Alt+Shift+Left"), TargetOs::Windows)).has_value());
        QVERIFY(!win.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Alt+Left"), TargetOs::Windows)).has_value());
    }

    void testMacOsModifierInversionAndPtyCtrlEncoding() {
        const KeybindRegistry mac = KeybindRegistry::forPreset(DesktopPreset::MacOS, TargetOs::MacOS);

        // Qt on macOS delivers physical Cmd as Qt::ControlModifier and physical Ctrl as Qt::MetaModifier.
        const QKeyEvent cmdT(QEvent::KeyPress, Qt::Key_T, Qt::ControlModifier);
        QCOMPARE(mac.matchKeyEvent(&cmdT, TargetOs::MacOS, false),
                 std::optional<ActionId>(ActionId::NewTab));

        const QKeyEvent cmdC(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(mac.matchKeyEvent(&cmdC, TargetOs::MacOS, false),
                 std::optional<ActionId>(ActionId::Copy));

        const QKeyEvent cmdShiftPlus(QEvent::KeyPress, Qt::Key_Plus, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(mac.matchKeyEvent(&cmdShiftPlus, TargetOs::MacOS, false),
                 std::optional<ActionId>(ActionId::ZoomIn));

        const QKeyEvent cmdEqual(QEvent::KeyPress, Qt::Key_Equal, Qt::ControlModifier);
        QCOMPARE(mac.matchKeyEvent(&cmdEqual, TargetOs::MacOS, false),
                 std::optional<ActionId>(ActionId::ZoomIn));

        const QKeyEvent physCtrlTab(QEvent::KeyPress, Qt::Key_Tab, Qt::MetaModifier);
        QCOMPARE(mac.matchKeyEvent(&physCtrlTab, TargetOs::MacOS, false),
                 std::optional<ActionId>(ActionId::NextTab));

        // Physical Ctrl+C and Ctrl+D must NOT match app shortcuts and MUST encode Ctrl+C/D to PTY.
        const QKeyEvent physCtrlC(QEvent::KeyPress, Qt::Key_C, Qt::MetaModifier);
        QVERIFY(!mac.matchKeyEvent(&physCtrlC, TargetOs::MacOS, false).has_value());
        QCOMPARE(GhosttyUnionKeyMap::mapQtModifiers(Qt::MetaModifier, TargetOs::MacOS, false),
                 static_cast<GhosttyMods>(GHOSTTY_MODS_CTRL));
        QCOMPARE(GhosttyUnionKeyMap::mapQtModifiers(Qt::ControlModifier, TargetOs::MacOS, false),
                 static_cast<GhosttyMods>(GHOSTTY_MODS_SUPER));
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Control, 0, Qt::NoModifier, 0, TargetOs::MacOS, false),
                 GHOSTTY_KEY_META_LEFT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Meta, 0, Qt::NoModifier, 0, TargetOs::MacOS, false),
                 GHOSTTY_KEY_CONTROL_LEFT);
        QCOMPARE(encodeMacKeyEvent(physCtrlC, false), QByteArray("\x03", 1));

        const QKeyEvent physCtrlD(QEvent::KeyPress, Qt::Key_D, Qt::MetaModifier);
        QVERIFY(!mac.matchKeyEvent(&physCtrlD, TargetOs::MacOS, false).has_value());
        QCOMPARE(encodeMacKeyEvent(physCtrlD, false), QByteArray("\x04", 1));

        // Right-side modifier bit swap on macOS.
        const QKeyEvent rightMeta(QEvent::KeyPress, Qt::Key_Super_R, Qt::MetaModifier);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(&rightMeta, TargetOs::MacOS, false),
                 GHOSTTY_KEY_CONTROL_RIGHT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtModifiers(&rightMeta, TargetOs::MacOS, false),
                 static_cast<GhosttyMods>(GHOSTTY_MODS_CTRL | GHOSTTY_MODS_CTRL_SIDE));

        // Linux, Windows, and macDontSwap=true retain non-swapped Qt modifiers.
        QCOMPARE(GhosttyUnionKeyMap::mapQtModifiers(Qt::ControlModifier, TargetOs::Linux, false),
                 static_cast<GhosttyMods>(GHOSTTY_MODS_CTRL));
        QCOMPARE(GhosttyUnionKeyMap::mapQtModifiers(Qt::MetaModifier, TargetOs::Windows, false),
                 static_cast<GhosttyMods>(GHOSTTY_MODS_SUPER));
        QCOMPARE(GhosttyUnionKeyMap::mapQtModifiers(Qt::ControlModifier, TargetOs::MacOS, true),
                 static_cast<GhosttyMods>(GHOSTTY_MODS_CTRL));
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Control, 0, Qt::NoModifier, 0, TargetOs::Linux, false),
                 GHOSTTY_KEY_CONTROL_LEFT);
    }

    void testLayeredOverridesAdditiveDefaultAndUnbind() {
        KeybindOverrides ov;
        ov.presetName = QStringLiteral("auto");
        ov.base.append({QStringLiteral("new_tab"), {QStringLiteral("default"), QStringLiteral("Ctrl+Alt+T")}, false, 10, 1});
        ov.base.append({QStringLiteral("select_tab_1"), {}, true, 11, 1});
        ov.base.append({QStringLiteral("word_erase"), {QStringLiteral("unbind")}, false, 12, 1});
        ov.linuxOs.append({QStringLiteral("save_session"), {QStringLiteral("Ctrl+Alt+S")}, false, 20, 1});
        ov.gnomeDe.append({QStringLiteral("navigate_split_left"), {QStringLiteral("Alt+H")}, false, 30, 1});
        ov.macOs.append({QStringLiteral("new_tab"), {QStringLiteral("Cmd+Shift+T")}, false, 40, 1});

        QList<KeybindDiagnostic> diags;
        const KeybindRegistry reg = KeybindRegistry::resolve(
            ov, TargetOs::Linux, QStringLiteral("ubuntu:GNOME"), {}, &diags);
        QCOMPARE(reg.activePreset(), DesktopPreset::Gnome);
        QVERIFY2(diags.isEmpty(), qPrintable(diags.isEmpty() ? QString() : diags.first().message));

        QCOMPARE(reg.bindingsFor(ActionId::NewTab).size(), 2);
        QCOMPARE(reg.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Shift+T"), TargetOs::Linux)),
                 std::optional<ActionId>(ActionId::NewTab));
        QCOMPARE(reg.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Alt+T"), TargetOs::Linux)),
                 std::optional<ActionId>(ActionId::NewTab));
        QCOMPARE(reg.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Alt+S"), TargetOs::Linux)),
                 std::optional<ActionId>(ActionId::SaveSession));
        QCOMPARE(reg.matchChord(*parseKeyChord(QStringLiteral("Alt+H"), TargetOs::Linux)),
                 std::optional<ActionId>(ActionId::NavigateSplitLeft));
        QVERIFY(!reg.matchChord(*parseKeyChord(QStringLiteral("Cmd+Shift+T"), TargetOs::Linux)).has_value());

        QVERIFY(reg.bindingsFor(ActionId::SelectTab1).isEmpty());
        QVERIFY(reg.bindingsFor(ActionId::WordErase).isEmpty());
        const QKeyEvent alt1(QEvent::KeyPress, Qt::Key_1, Qt::AltModifier);
        const QKeyEvent ctrlBs(QEvent::KeyPress, Qt::Key_Backspace, Qt::ControlModifier);
        QVERIFY(!reg.matchKeyEvent(&alt1, TargetOs::Linux).has_value());
        QVERIFY(!reg.matchKeyEvent(&ctrlBs, TargetOs::Linux).has_value());

        // Primary and Option/Super modifier aliases.
        const auto primaryLinux = parseKeyChord(QStringLiteral("Primary+T"), TargetOs::Linux);
        const auto primaryMac = parseKeyChord(QStringLiteral("Primary+T"), TargetOs::MacOS);
        QVERIFY(primaryLinux.has_value() && primaryMac.has_value());
        QCOMPARE(primaryLinux->mods, LogicalMods(LogicalMod::Ctrl));
        QCOMPARE(primaryMac->mods, LogicalMods(LogicalMod::Cmd));
        QCOMPARE(parseKeyChord(QStringLiteral("Option+Left"), TargetOs::MacOS)->mods,
                 LogicalMods(LogicalMod::Alt));
    }

    void testShiftedKeysBacktabAndEnterEquivalence() {
        KeybindOverrides ov;
        ov.presetName = QStringLiteral("default");
        ov.base.append({QStringLiteral("split_down"), {QStringLiteral("Ctrl+Shift+[")}, false, 2, 1});
        ov.base.append({QStringLiteral("prev_tab"), {QStringLiteral("Ctrl+Shift+Tab")}, false, 3, 1});
        ov.base.append({QStringLiteral("toggle_split_zoom"), {QStringLiteral("Ctrl+Shift+Return")}, false, 4, 1});

        QList<KeybindDiagnostic> diags;
        const KeybindRegistry reg = KeybindRegistry::resolve(ov, TargetOs::Linux, {}, {}, &diags);
        QVERIFY(diags.isEmpty());

        const QKeyEvent braceLeft(QEvent::KeyPress, Qt::Key_BraceLeft, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(reg.matchKeyEvent(&braceLeft, TargetOs::Linux), std::optional<ActionId>(ActionId::SplitDown));

        const QKeyEvent backtabWithShift(QEvent::KeyPress, Qt::Key_Backtab, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(reg.matchKeyEvent(&backtabWithShift, TargetOs::Linux), std::optional<ActionId>(ActionId::PrevTab));

        const QKeyEvent backtabNoShift(QEvent::KeyPress, Qt::Key_Backtab, Qt::ControlModifier);
        QCOMPARE(reg.matchKeyEvent(&backtabNoShift, TargetOs::Linux), std::optional<ActionId>(ActionId::PrevTab));

        const QKeyEvent keypadEnter(QEvent::KeyPress, Qt::Key_Enter,
                                    Qt::ControlModifier | Qt::ShiftModifier | Qt::KeypadModifier);
        QCOMPARE(reg.matchKeyEvent(&keypadEnter, TargetOs::Linux), std::optional<ActionId>(ActionId::ToggleSplitZoom));

        const QKeyEvent shiftedComma(QEvent::KeyPress, Qt::Key_Less, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(reg.matchKeyEvent(&shiftedComma, TargetOs::Linux), std::optional<ActionId>(ActionId::ReloadConfig));
    }

    void testDiagnosticsConflictResolutionAndDisplayLabels() {
        KeybindOverrides ov;
        ov.presetName = QStringLiteral("unknown-de");
        ov.base.append({QStringLiteral("unknown_cmd"), {QStringLiteral("Ctrl+Shift+Z")}, false, 5, 1});
        ov.base.append({QStringLiteral("copy"), {QStringLiteral("NotAMod+C")}, false, 6, 1});
        ov.base.append({QStringLiteral("paste"), {QStringLiteral("x")}, false, 7, 1});
        ov.base.append({QStringLiteral("new_tab"), {QStringLiteral("Ctrl+Shift+X")}, false, 8, 1});
        ov.base.append({QStringLiteral("save_session"), {QStringLiteral("Ctrl+Shift+X")}, false, 9, 1});
        ov.base.append({QStringLiteral("open_config"), {QStringLiteral("F12")}, false, 10, 1});
        ov.macOs.append({QStringLiteral("copy"), {QStringLiteral("BadMod+C")}, false, 11, 1});

        QList<KeybindDiagnostic> diags;
        const KeybindRegistry reg = KeybindRegistry::resolve(
            ov, TargetOs::Linux, QStringLiteral("ubuntu:GNOME"), {}, &diags);
        QCOMPARE(reg.activePreset(), DesktopPreset::Gnome);
        QVERIFY(hasDiagCode(diags, QStringLiteral("keybind.preset.invalid")));
        QVERIFY(hasDiagCode(diags, QStringLiteral("keybind.action.unknown")));
        QVERIFY(hasDiagCode(diags, QStringLiteral("keybind.chord.invalid")));
        QVERIFY(hasDiagCode(diags, QStringLiteral("keybind.chord.bare_key")));
        QVERIFY(hasDiagCode(diags, QStringLiteral("keybind.chord.conflict")));

        // Bare F12 is allowed and unrelated defaults remain intact.
        const QKeyEvent f12(QEvent::KeyPress, Qt::Key_F12, Qt::NoModifier);
        QCOMPARE(reg.matchKeyEvent(&f12, TargetOs::Linux), std::optional<ActionId>(ActionId::OpenConfig));
        QCOMPARE(reg.primaryDisplayString(ActionId::SplitRight), QStringLiteral("Ctrl+Shift+}"));
        QCOMPARE(reg.formatMenuLabel(QStringLiteral("Split Right"), ActionId::SplitRight),
                 QStringLiteral("Split Right\tCtrl+Shift+}"));

        // Higher-layer override wins collision while displaced action keeps non-colliding alternates.
        KeybindOverrides prioOv;
        prioOv.presetName = QStringLiteral("default");
        prioOv.base.append({QStringLiteral("new_tab"), {QStringLiteral("Ctrl+Tab")}, false, 1, 1});
        QList<KeybindDiagnostic> prioDiags;
        const KeybindRegistry prioReg = KeybindRegistry::resolve(prioOv, TargetOs::Linux, {}, {}, &prioDiags);
        QVERIFY(hasDiagCode(prioDiags, QStringLiteral("keybind.chord.conflict")));
        QCOMPARE(prioReg.matchChord(*parseKeyChord(QStringLiteral("Ctrl+Tab"), TargetOs::Linux)),
                 std::optional<ActionId>(ActionId::NewTab));
        QCOMPARE(prioReg.matchChord(*parseKeyChord(QStringLiteral("Ctrl+PageDown"), TargetOs::Linux)),
                 std::optional<ActionId>(ActionId::NextTab));
        QCOMPARE(prioReg.bindingsFor(ActionId::NextTab).size(), 1);

        // Unbound actions omit menu tabs and tooltip parentheses.
        KeybindOverrides unbindOv;
        unbindOv.presetName = QStringLiteral("default");
        unbindOv.base.append({QStringLiteral("new_tab"), {QStringLiteral("Ctrl+Alt+N")}, false, 1, 1});
        unbindOv.base.append({QStringLiteral("soft_reset_terminal"), {}, true, 2, 1});
        const KeybindRegistry reg2 = KeybindRegistry::resolve(unbindOv, TargetOs::Linux, {}, {});
        QCOMPARE(reg2.formatMenuLabel(QStringLiteral("New Tab"), ActionId::NewTab),
                 QStringLiteral("New Tab\tCtrl+Alt+N"));
        QCOMPARE(reg2.formatTooltipChord(ActionId::NewTab), QStringLiteral(" (Ctrl+Alt+N)"));
        QCOMPARE(reg2.formatMenuLabel(QStringLiteral("Reset Input Modes"), ActionId::SoftResetTerminal),
                 QStringLiteral("Reset Input Modes"));
        QCOMPARE(reg2.formatTooltipChord(ActionId::SoftResetTerminal), QString());
    }

private:
    QTemporaryDir m_tempDir;
};

QTEST_MAIN(KeybindsTest)
#include "keybinds_test.moc"
