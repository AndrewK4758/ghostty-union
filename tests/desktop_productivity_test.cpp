#include "AppConfig.h"
#include "CommandPaletteOverlay.h"
#include "GhosttyThemeLoader.h"
#include "KeybindRegistry.h"
#include "MainWindow.h"
#include "TerminalSearchBar.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "TestShellIsolation.h"
#include "WorkspaceRegistry.h"

#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QScopeGuard>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace GhosttyUnionConfig;
using namespace GhosttyUnionTheme;

class DesktopProductivityTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() {
        QVERIFY(m_iso.activate());
    }

    void testGhosttyThemeLoaderParsingDiscoveryAndConfigIntegration() {
        // 1. Valid Ghostty theme with #RRGGBB, bare RRGGBB, comments, unknown keys, and missing slots.
        const QByteArray sample =
            "# Sample Ghostty theme\n"
            "background = #282a36\n"
            "foreground = f8f8f2\n"
            "cursor-color = #ff79c6\n"
            "selection-background = 44475a\n"
            "palette = 0=#21222c\n"
            "palette = 1=ff5555\n"
            "palette = 15=#ffffff\n"
            "unknown-future-key = 123\n";
        const auto parsed = parseGhosttyThemeBytes(sample, QStringLiteral("TestDracula"));
        QVERIFY(parsed.has_value());
        QCOMPARE(parsed->background.r, uint8_t{0x28});
        QCOMPARE(parsed->background.g, uint8_t{0x2a});
        QCOMPARE(parsed->background.b, uint8_t{0x36});
        QCOMPARE(parsed->foreground.r, uint8_t{0xf8});
        QCOMPARE(parsed->cursor.g, uint8_t{0x79});
        QCOMPARE(parsed->selectionBg.b, uint8_t{0x5a});
        QCOMPARE(parsed->ansi16[0].r, uint8_t{0x21});
        QCOMPARE(parsed->ansi16[1].r, uint8_t{0xff});
        QCOMPARE(parsed->ansi16[15].b, uint8_t{0xff});
        // Missing slot 2 falls back to Solar Forge.
        QCOMPARE(parsed->ansi16[2].r, kSolarForgeAnsi16[2].r);

        // Invalid hex or empty theme returns nullopt.
        QVERIFY(!parseGhosttyThemeBytes("background = nothex\n").has_value());
        QVERIFY(!parseGhosttyThemeBytes("# comments only\n").has_value());
        QVERIFY(!parseGhosttyThemeBytes("palette = 99=#ffffff\n").has_value());

        // 2. Discovery via GHOSTTY_UNION_THEMES_DIR and config.toml loading + [colors] override.
        QTemporaryDir themesDir;
        QVERIFY(themesDir.isValid());
        const QString themePath = QDir(themesDir.path()).filePath(QStringLiteral("TestDracula"));
        QFile tf(themePath);
        QVERIFY(tf.open(QIODevice::WriteOnly | QIODevice::Truncate));
        tf.write(sample);
        tf.close();

        const QString prevThemesEnv = qEnvironmentVariable("GHOSTTY_UNION_THEMES_DIR");
        qputenv("GHOSTTY_UNION_THEMES_DIR", themesDir.path().toUtf8());
        const auto envGuard = qScopeGuard([&]() {
            if (prevThemesEnv.isEmpty()) qunsetenv("GHOSTTY_UNION_THEMES_DIR");
            else qputenv("GHOSTTY_UNION_THEMES_DIR", prevThemesEnv.toUtf8());
        });

        const auto found = discoverCustomThemes();
        bool sawDracula = false;
        for (const auto &e : found) {
            if (e.name == QLatin1String("TestDracula")) sawDracula = true;
        }
        QVERIFY(sawDracula);

        const QString cfgPath = QDir(themesDir.path()).filePath(QStringLiteral("config.toml"));
        QFile cf(cfgPath);
        QVERIFY(cf.open(QIODevice::WriteOnly | QIODevice::Truncate));
        cf.write("[theme]\nname = \"TestDracula\"\n[colors]\ncursor = \"#00ff00\"\n");
        cf.close();

        CliConfigOverrides ov;
        ov.configPath = cfgPath;
        const auto loaded = loadAppConfig(ov);
        QVERIFY(!loaded.fatalError);
        QVERIFY(loaded.diagnostics.isEmpty());
        QVERIFY(loaded.config->themePinnedInToml);
        QCOMPARE(loaded.config->theme.customThemeName, QStringLiteral("TestDracula"));
        QVERIFY(loaded.config->theme.customPalette.has_value());

        const auto resolved = resolvePalette(loaded.config->theme);
        QCOMPARE(resolved.background.r, uint8_t{0x28});
        QCOMPARE(resolved.cursor.r, uint8_t{0x00});
        QCOMPARE(resolved.cursor.g, uint8_t{0xff});
        QCOMPARE(resolved.cursor.b, uint8_t{0x00});

        // Unknown non-existent theme still emits config.field.invalid warning.
        const QString badCfgPath = QDir(themesDir.path()).filePath(QStringLiteral("bad.toml"));
        QFile bf(badCfgPath);
        QVERIFY(bf.open(QIODevice::WriteOnly | QIODevice::Truncate));
        bf.write("[theme]\nname = \"NoSuchThemeXYZ\"\n");
        bf.close();
        ov.configPath = badCfgPath;
        const auto badLoaded = loadAppConfig(ov);
        bool sawInvalid = false;
        for (const auto &d : badLoaded.diagnostics) {
            if (d.code == QLatin1String("config.field.invalid")) sawInvalid = true;
        }
        QVERIFY(sawInvalid);
    }

    void testScrollbackSearchNativeCaseSensitiveRegexAndUi() {
        auto cfg = AppConfig::defaults();
        TerminalWidget term(m_iso.rootPath(), nullptr, /*startShell=*/false, {}, std::nullopt, cfg);
        term.resize(760, 260);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));

        QByteArray lines;
        for (int i = 0; i < 60; ++i) {
            lines.append(QStringLiteral("line-%1 alpha NeedleValue beta\r\n").arg(i, 2, 10, QLatin1Char('0')).toUtf8());
        }
        lines.append("final line needlevalue omega\r\n");
        lines.append("code-123 code-456\r\n");
        term.feedVtBytes(lines);

        // Native libghostty-vt case-insensitive scrollback search.
        term.openSearchBar();
        QVERIFY(term.isSearchBarVisible());
        term.setSearchQuery(QStringLiteral("needlevalue"), false, false);
        QCOMPARE(term.searchMatchCount(), 61);
        QCOMPARE(term.searchSelectedIndex(), 0);
        QVERIFY(term.findNextMatch(true)); // older match
        QCOMPARE(term.searchSelectedIndex(), 1);
        QVERIFY(term.findNextMatch(false)); // back to newest
        QCOMPARE(term.searchSelectedIndex(), 0);

        // Case-sensitive path distinguishes "NeedleValue" (60) vs "needlevalue" (1).
        term.setSearchQuery(QStringLiteral("NeedleValue"), true, false);
        QCOMPARE(term.searchMatchCount(), 60);
        QCOMPARE(term.searchSelectedIndex(), 0);

        // Regex path matches digits and rejects invalid regex gracefully.
        term.setSearchQuery(QStringLiteral("code-\\d{3}"), false, true);
        QCOMPARE(term.searchMatchCount(), 2);
        term.setSearchQuery(QStringLiteral("[unclosed"), false, true);
        QCOMPARE(term.searchMatchCount(), 0);
        QCOMPARE(term.searchSelectedIndex(), -1);

        // Close clears search overlay and restores idle state.
        term.closeSearchBar();
        QVERIFY(!term.isSearchBarVisible());
        QCOMPARE(term.searchMatchCount(), 0);
    }

    void testBroadcastInputMirrorsUserInputOnlyAndRespectsToggle() {
        auto cfg = AppConfig::defaults();
        TerminalTabPane pane(m_iso.rootPath(), nullptr, std::nullopt, cfg);
        pane.resize(900, 480);
        pane.show();
        QVERIFY(QTest::qWaitForWindowExposed(&pane));
        pane.splitActive(Qt::Horizontal);
        QCOMPARE(pane.terminals().size(), 2);

        TerminalWidget *t0 = pane.terminals().at(0);
        TerminalWidget *t1 = pane.terminals().at(1);
        QVERIFY(t0 && t1);
        QByteArray out0, out1;
        t0->setPtyOutputSpyForTesting([&](const QByteArray &b) { out0.append(b); });
        t1->setPtyOutputSpyForTesting([&](const QByteArray &b) { out1.append(b); });

        // Active pane is t1 after splitActive. Broadcast OFF -> only t1 receives input.
        QVERIFY(!pane.isBroadcastInputEnabled());
        QVERIFY(!t0->isBroadcastActive() && !t1->isBroadcastActive());
        QVERIFY(t1->executeTerminalAction(GhosttyUnionKeybinds::ActionId::WordErase));
        QCOMPARE(out1.size(), 1);
        QCOMPARE(out0.size(), 0);

        // Toggle broadcast ON -> both panes show broadcast flag and receive WordErase + paste.
        pane.toggleBroadcastInput();
        QVERIFY(pane.isBroadcastInputEnabled());
        QVERIFY(t0->isBroadcastActive() && t1->isBroadcastActive());
        out0.clear();
        out1.clear();

        QVERIFY(t1->executeTerminalAction(GhosttyUnionKeybinds::ActionId::WordErase));
        QCOMPARE(out1, QByteArray(1, '\x17'));
        QCOMPARE(out0, QByteArray(1, '\x17'));

        // Turning broadcast OFF stops mirroring.
        pane.setBroadcastInputEnabled(false);
        QVERIFY(!t0->isBroadcastActive() && !t1->isBroadcastActive());
        out0.clear();
        out1.clear();
        QVERIFY(t1->executeTerminalAction(GhosttyUnionKeybinds::ActionId::WordErase));
        QCOMPARE(out1.size(), 1);
        QCOMPARE(out0.size(), 0);
    }

    void testCommandPaletteScoringFilteringAndExecution() {
        CommandPaletteItem exact{QStringLiteral("1"), QStringLiteral("Action"), QStringLiteral("New Tab"), {}, {}, {}, {}};
        CommandPaletteItem sub{QStringLiteral("2"), QStringLiteral("Action"), QStringLiteral("Open New Tab Group"), {}, {}, {}, {}};
        CommandPaletteItem fuzzy{QStringLiteral("3"), QStringLiteral("Action"), QStringLiteral("Navigate Split To Above"), {}, {}, {}, {}};
        CommandPaletteItem miss{QStringLiteral("4"), QStringLiteral("Theme"), QStringLiteral("Ollie"), {}, {}, {}, {}};

        QVERIFY(scoreCommandPaletteMatch(QStringLiteral("New Tab"), exact) >
                scoreCommandPaletteMatch(QStringLiteral("New Tab"), sub));
        QVERIFY(scoreCommandPaletteMatch(QStringLiteral("New Tab"), sub) >
                scoreCommandPaletteMatch(QStringLiteral("ntb"), fuzzy));
        QCOMPARE(scoreCommandPaletteMatch(QStringLiteral("zzzzzz"), miss), -1);

        auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults());
        GhosttyUnionWorkspace::WorkspaceRegistry reg;
        MainWindow mw(m_iso.rootPath(), nullptr, std::nullopt, std::nullopt, cfg, {}, {}, nullptr, &reg);
        mw.resize(960, 620);
        mw.show();
        QVERIFY(QTest::qWaitForWindowExposed(&mw));

        auto *tabs = mw.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QCOMPARE(tabs->count(), 1);

        mw.openCommandPalette();
        QVERIFY(mw.isCommandPaletteVisible());
        auto *overlay = mw.findChild<CommandPaletteOverlay *>();
        auto *input = mw.findChild<QLineEdit *>(QStringLiteral("commandPaletteInput"));
        auto *list = mw.findChild<QListWidget *>(QStringLiteral("commandPaletteList"));
        QVERIFY(overlay && input && list);
        QVERIFY(overlay->visibleItemCount() >= 10);

        // Filter to "Enable Broadcast Input" and press Return to execute it.
        input->setText(QStringLiteral("Enable Broadcast Input"));
        QVERIFY(overlay->visibleItemCount() >= 1);
        QTest::keyClick(input, Qt::Key_Return);
        QVERIFY(!mw.isCommandPaletteVisible());
        auto *pane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(pane && pane->isBroadcastInputEnabled());

        // Re-open and press Escape to dismiss cleanly.
        mw.openCommandPalette();
        QVERIFY(mw.isCommandPaletteVisible());
        QTest::keyClick(input, Qt::Key_Escape);
        QVERIFY(!mw.isCommandPaletteVisible());
    }

private:
    GhosttyUnionTest::ShellTestIsolation m_iso;
};

QTEST_MAIN(DesktopProductivityTest)
#include "desktop_productivity_test.moc"
