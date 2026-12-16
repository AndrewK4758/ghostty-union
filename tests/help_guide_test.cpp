#include "AppConfig.h"
#include "ConfigHelpContent.h"
#include "ConfigHelpWidget.h"
#include "ContextMenuBuilder.h"
#include "KeybindRegistry.h"
#include "MainWindow.h"
#include "ShellProfile.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTextBrowser>
#include <QtTest/QtTest>

#include <cstdio>
#ifdef Q_OS_WIN
#include <io.h>
#else
#include <unistd.h>
#endif

using namespace GhosttyUnionConfig;
using namespace GhosttyUnionHelp;
using namespace GhosttyUnionKeybinds;
using GhosttyUnionShell::TargetOs;
using GhosttyUnionTheme::TerminalThemeId;

namespace {

struct StderrCapture {
    int savedFd = -1;
    QTemporaryFile file;
    StderrCapture() {
        if (file.open()) {
            std::fflush(stderr);
#ifdef Q_OS_WIN
            savedFd = _dup(_fileno(stderr));
            _dup2(file.handle(), _fileno(stderr));
#else
            savedFd = ::dup(::fileno(stderr));
            ::dup2(file.handle(), ::fileno(stderr));
#endif
        }
    }
    ~StderrCapture() { restore(); }
    QString readAndRestore() {
        restore();
        file.seek(0);
        return QString::fromUtf8(file.readAll());
    }
    void restore() {
        if (savedFd >= 0) {
            std::fflush(stderr);
#ifdef Q_OS_WIN
            _dup2(savedFd, _fileno(stderr));
            _close(savedFd);
#else
            ::dup2(savedFd, ::fileno(stderr));
            ::close(savedFd);
#endif
            savedFd = -1;
        }
    }
};

GhosttyUnionShell::ShellProfile makeTestProfile() {
    GhosttyUnionShell::ShellProfile p;
    p.id = QStringLiteral("sh");
    p.displayName = QStringLiteral("sh");
    p.program = QStringLiteral("/bin/sh");
    p.kind = GhosttyUnionShell::ShellKind::PosixSh;
    return p;
}

QStringList nonSepTexts(const QMenu *menu) {
    QStringList out;
    if (!menu) return out;
    for (const QAction *act : menu->actions()) {
        if (!act->isSeparator()) out.append(act->text());
    }
    return out;
}

int indexOfPrefix(const QStringList &items, const QString &prefix) {
    for (int i = 0; i < items.size(); ++i) {
        if (items[i].startsWith(prefix)) return i;
    }
    return -1;
}

QAction *findActionStartingWith(const QMenu *menu, const QString &prefix) {
    if (!menu) return nullptr;
    for (QAction *act : menu->actions()) {
        if (!act->isSeparator() && act->text().startsWith(prefix)) return act;
    }
    return nullptr;
}

bool hasDanglingSeparator(const QMenu *menu) {
    if (!menu) return false;
    const auto acts = menu->actions();
    if (acts.isEmpty()) return false;
    if (acts.first()->isSeparator() || acts.last()->isSeparator()) return true;
    for (int i = 1; i < acts.size(); ++i) {
        if (acts[i - 1]->isSeparator() && acts[i]->isSeparator()) return true;
    }
    return false;
}

} // namespace

class HelpGuideTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() {
        QVERIFY(m_tempDir.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_tempDir.path());
        qputenv("GHOSTTY_UNION_HISTORY_DIR", m_tempDir.filePath(QStringLiteral("hist")).toUtf8());
        qputenv("GHOSTTY_UNION_NO_UPDATE_CHECK", "1");
    }

    void testHelpContentBuildersEscapingAndWidgetFiltering() {
        const auto cfg = AppConfig::defaults(TargetOs::Linux, DesktopPreset::Gnome);
        const QString xssPath = m_tempDir.filePath(QStringLiteral("<b>cfg&1</b>.toml"));
        const auto pal = resolvePalette(TerminalThemeId::SolarForge, cfg->theme.colors);

        const QString html = buildQuickGuideHtml(xssPath, cfg->keybinds, pal);
        QVERIFY(html.contains(QLatin1String("&lt;b&gt;cfg&amp;1&lt;/b&gt;.toml")));
        QVERIFY(!html.contains(QLatin1String("<b>cfg&1</b>")));
        QVERIFY(html.contains(QLatin1String("Precedence")));
        QVERIFY(html.contains(QLatin1String("default")));
        QVERIFY(html.contains(QLatin1String("unbind")));
        QVERIFY(html.contains(QLatin1String("Alt+Left")));

        const QList<KeymapRow> rows = buildKeymapRows(cfg->keybinds);
        QCOMPARE(rows.size(), kActionCount);
        QCOMPARE(rows.size(), 47);

        const QList<TomlSectionDoc> sections = buildTomlReferenceSections();
        QCOMPARE(sections.size(), 12);
        QCOMPARE(sections.first().sectionHeader, QStringLiteral("[config]"));
        QCOMPARE(sections.last().sectionHeader, QStringLiteral("[keybinds]"));

        const QString snippet = buildPaneFocusSnippet(cfg->keybinds);
        QVERIFY(snippet.contains(QLatin1String("[keybinds]")));
        QVERIFY(snippet.contains(QLatin1String("navigate_split_left")));

        ConfigHelpWidget widget;
        widget.updateContent(xssPath, cfg, TerminalThemeId::SolarForge);
        QCOMPARE(widget.totalKeymapRowCount(), 47);
        QCOMPARE(widget.visibleKeymapRowCount(), 47);
        QCOMPARE(widget.tomlSectionCount(), 12);
        QCOMPARE(widget.displayedPresetBadge(), QStringLiteral("gnome"));
        QCOMPARE(widget.displayedConfigPath(), QDir::toNativeSeparators(xssPath));
        QVERIFY(widget.minimumSizeHint().width() <= 240);

        auto *pathLabel = widget.findChild<QLabel *>(QStringLiteral("helpConfigPathLabel"));
        auto *browser = widget.findChild<QTextBrowser *>(QStringLiteral("helpQuickGuideBrowser"));
        QVERIFY(pathLabel != nullptr && browser != nullptr);
        QCOMPARE(pathLabel->textFormat(), Qt::PlainText);
        QCOMPARE(browser->openExternalLinks(), false);

        widget.setSearchFilterText(QStringLiteral("navigate_split"));
        QCOMPARE(widget.visibleKeymapRowCount(), 4);
        widget.setSearchFilterText(QStringLiteral("no_such_action_xyz"));
        QCOMPARE(widget.visibleKeymapRowCount(), 0);
        QCOMPARE(widget.totalKeymapRowCount(), 47);
        widget.setSearchFilterText(QString());
        QCOMPARE(widget.visibleKeymapRowCount(), 47);
    }

    void testDockPreferencesValidationClampingAndQSettingsCompat() {
        QSettings settings;
        settings.clear();
        settings.setValue(QStringLiteral("terminal/theme"), QStringLiteral("ollie"));
        settings.setValue(QStringLiteral("shell/defaultProfile"), QStringLiteral("zsh"));
        settings.sync();

        // Absent keys return defaults silently.
        {
            StderrCapture cap;
            const HelpDockPreferences prefs = loadHelpDockPreferences();
            const QString err = cap.readAndRestore();
            QCOMPARE(prefs.docked, false);
            QCOMPARE(prefs.dockWidth, kDefaultHelpDockWidth);
            QVERIFY(!err.contains(QLatin1String("UNSOUND_CONDITION")));
        }

        // Valid round-trip preserves unrelated QSettings keys.
        saveHelpDockPreferences(HelpDockPreferences{true, 460});
        const HelpDockPreferences loaded = loadHelpDockPreferences();
        QCOMPARE(loaded.docked, true);
        QCOMPARE(loaded.dockWidth, 460);
        QCOMPARE(settings.value(QStringLiteral("terminal/theme")).toString(), QStringLiteral("ollie"));
        QCOMPARE(settings.value(QStringLiteral("shell/defaultProfile")).toString(), QStringLiteral("zsh"));

        // Per-field fallback: valid help/docked preserved when help/dockWidth is out-of-range.
        settings.setValue(QStringLiteral("help/docked"), true);
        settings.setValue(QStringLiteral("help/dockWidth"), 99999);
        settings.sync();
        {
            StderrCapture cap;
            const HelpDockPreferences p = loadHelpDockPreferences();
            const QString err = cap.readAndRestore();
            QCOMPARE(p.docked, true);
            QCOMPARE(p.dockWidth, 420);
            QVERIFY(err.contains(QLatin1String("seam_type=UNSOUND_CONDITION")));
            QVERIFY(err.contains(QLatin1String("event_name=help.preferences.invalid_fallback")));
            QVERIFY(err.contains(QLatin1String("help/dockWidth")));
        }

        // Per-field fallback: valid help/dockWidth preserved when help/docked is corrupt.
        settings.setValue(QStringLiteral("help/docked"), QStringLiteral("corrupt"));
        settings.setValue(QStringLiteral("help/dockWidth"), 480);
        settings.sync();
        {
            StderrCapture cap;
            const HelpDockPreferences p = loadHelpDockPreferences();
            const QString err = cap.readAndRestore();
            QCOMPARE(p.docked, false);
            QCOMPARE(p.dockWidth, 480);
            QVERIFY(err.contains(QLatin1String("seam_type=UNSOUND_CONDITION")));
            QVERIFY(err.contains(QLatin1String("help/docked")));
        }

        // Clamping checks: narrow (< 580) half-split vs normal (>= 580) [300, 720] + 280px workspace floor.
        QCOMPARE(clampHelpDockWidth(9999, 1200), 720);
        QCOMPARE(clampHelpDockWidth(100, 1200), 300);
        QCOMPARE(clampHelpDockWidth(500, 620), 340);
        const int narrow = clampHelpDockWidth(9999, 520);
        QVERIFY(narrow > 0 && narrow <= 260);
    }

    void testNestedContextMenusStandaloneAndBoundaries() {
        // Shared ContextMenuBuilder unit check
        QMenu rootMenu;
        int copied = 0, opened = 0, docked = 0;
        GhosttyUnionMenus::SharedMenuCallbacks cbs;
        cbs.onCopyConfigPath = [&]() { ++copied; };
        cbs.onOpenHelpGuide = [&]() { ++opened; };
        cbs.onDockHelpGuide = [&]() { ++docked; };
        const auto kb = KeybindRegistry::forPreset(DesktopPreset::Gnome, TargetOs::Linux);
        QMenu *cfgSub = GhosttyUnionMenus::addConfigSubmenu(&rootMenu, &kb, cbs);
        QMenu *helpSub = GhosttyUnionMenus::addHelpSubmenu(&rootMenu, cbs);
        QVERIFY(cfgSub && helpSub);
        QCOMPARE(cfgSub->objectName(), QStringLiteral("configSubMenu"));
        QCOMPARE(helpSub->objectName(), QStringLiteral("helpSubMenu"));
        QVERIFY(findActionStartingWith(cfgSub, QStringLiteral("Copy Config Path")) != nullptr);
        QVERIFY(findActionStartingWith(helpSub, QStringLiteral("Config & Keymap Guide")) != nullptr);
        findActionStartingWith(cfgSub, QStringLiteral("Copy Config Path"))->trigger();
        findActionStartingWith(helpSub, QStringLiteral("Config & Keymap Guide"))->trigger();
        findActionStartingWith(helpSub, QStringLiteral("Dock Guide as Side Pane"))->trigger();
        QCOMPARE(copied, 1);
        QCOMPARE(opened, 1);
        QCOMPARE(docked, 1);

        // Standalone TerminalWidget with null config, !splitRearrangeable, and hovered link
        {
            TerminalWidget standalone(m_tempDir.path(), nullptr, /*startShell=*/false);
            standalone.resize(500, 260);
            standalone.show();
            QVERIFY(QTest::qWaitForWindowExposed(&standalone));
            standalone.feedVtBytes("https://example.com\r\n");
            QSignalSpy copySpy(&standalone, &TerminalWidget::copyConfigPathRequested);
            QSignalSpy helpSpy(&standalone, &TerminalWidget::openHelpGuideRequested);
            QSignalSpy dockSpy(&standalone, &TerminalWidget::dockHelpGuideRequested);
            const QPoint linkPt(standalone.activeViewportOffset().x() + standalone.cellSize().width() * 2,
                                standalone.activeViewportOffset().y() + standalone.cellSize().height() / 2);
            QTest::mouseClick(&standalone, Qt::RightButton, Qt::NoModifier, linkPt);
            QMenu *sm = nullptr;
            QTRY_VERIFY_WITH_TIMEOUT((sm = standalone.findChild<QMenu *>(QStringLiteral("terminalContextMenu"))) != nullptr && sm->isVisible(), 2000);
            const QStringList top = nonSepTexts(sm);
            const int openIdx = indexOfPrefix(top, QStringLiteral("Open Link"));
            const int copyIdx = indexOfPrefix(top, QStringLiteral("Copy\t"));
            QVERIFY(openIdx >= 0 && copyIdx > openIdx);
            auto *paneSplits = sm->findChild<QMenu *>(QStringLiteral("paneSplitsSubMenu"));
            QVERIFY(paneSplits != nullptr);
            QVERIFY(paneSplits->findChild<QMenu *>(QStringLiteral("rearrangeSplitMenu")) == nullptr);
            QVERIFY(!hasDanglingSeparator(paneSplits) && !hasDanglingSeparator(sm));
            findActionStartingWith(sm->findChild<QMenu *>(QStringLiteral("configSubMenu")), QStringLiteral("Copy Config Path"))->trigger();
            findActionStartingWith(sm->findChild<QMenu *>(QStringLiteral("helpSubMenu")), QStringLiteral("Config & Keymap Guide"))->trigger();
            findActionStartingWith(sm->findChild<QMenu *>(QStringLiteral("helpSubMenu")), QStringLiteral("Dock Guide as Side Pane"))->trigger();
            sm->close();
            QCOMPARE(copySpy.count(), 1);
            QCOMPARE(helpSpy.count(), 1);
            QCOMPARE(dockSpy.count(), 1);
        }

        // Full MainWindow terminalContextMenu & tabBarContextMenu parity + boundaries
        const auto cfg = AppConfig::defaults(TargetOs::Linux, DesktopPreset::Gnome);
        CliConfigOverrides cli;
        cli.configPath = m_tempDir.filePath(QStringLiteral("menus.toml"));
        MainWindow win(m_tempDir.path(), nullptr, std::nullopt, makeTestProfile(), cfg, cli);
        win.resize(960, 620);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        auto *pane = qobject_cast<TerminalTabPane *>(tabs->widget(0));
        QVERIFY(pane && pane->activeTerminal());
        pane->splitActive(Qt::Horizontal);
        TerminalWidget *term = pane->activeTerminal();
        QTest::mouseClick(term, Qt::RightButton, Qt::NoModifier, QPoint(40, 40));
        QMenu *tm = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((tm = term->findChild<QMenu *>(QStringLiteral("terminalContextMenu"))) != nullptr && tm->isVisible(), 2000);
        const QStringList tmTop = nonSepTexts(tm);
        QCOMPARE(tmTop.size(), 8);
        QVERIFY(findActionStartingWith(tm, QStringLiteral("Copy")) != nullptr);
        QVERIFY(findActionStartingWith(tm, QStringLiteral("Paste")) != nullptr);
        QVERIFY(findActionStartingWith(tm, QStringLiteral("Split Right")) != nullptr);
        QVERIFY(findActionStartingWith(tm, QStringLiteral("Split Down")) != nullptr);
        QVERIFY(tm->findChild<QMenu *>(QStringLiteral("paneSplitsSubMenu")) != nullptr);
        QVERIFY(tm->findChild<QMenu *>(QStringLiteral("terminalSubMenu")) != nullptr);
        QVERIFY(tm->findChild<QMenu *>(QStringLiteral("switchShellMenu")) != nullptr);
        QVERIFY(tm->findChild<QMenu *>(QStringLiteral("splitRightWithShellMenu")) != nullptr);
        QVERIFY(tm->findChild<QMenu *>(QStringLiteral("splitDownWithShellMenu")) != nullptr);
        QVERIFY(tm->findChild<QMenu *>(QStringLiteral("terminalThemeMenu")) != nullptr);
        const QStringList termCfgActs = nonSepTexts(tm->findChild<QMenu *>(QStringLiteral("configSubMenu")));
        const QStringList termHelpActs = nonSepTexts(tm->findChild<QMenu *>(QStringLiteral("helpSubMenu")));
        tm->close();

        QTabBar *tabBar = tabs->tabBar();
        const QPoint tabPt = tabBar->tabRect(0).center();
        QContextMenuEvent tabCtx(QContextMenuEvent::Mouse, tabPt, tabBar->mapToGlobal(tabPt));
        QCoreApplication::sendEvent(tabBar, &tabCtx);
        QMenu *tabMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((tabMenu = win.findChild<QMenu *>(QStringLiteral("tabBarContextMenu"))) != nullptr && tabMenu->isVisible(), 2000);
        QVERIFY(findActionStartingWith(tabMenu, QStringLiteral("New Tab")) != nullptr);
        QVERIFY(findActionStartingWith(tabMenu, QStringLiteral("Duplicate Tab")) != nullptr);
        QVERIFY(findActionStartingWith(tabMenu, QStringLiteral("Rename Tab")) != nullptr);
        QAction *resetNameAct = findActionStartingWith(tabMenu, QStringLiteral("Reset Tab Name"));
        QVERIFY(resetNameAct != nullptr && !resetNameAct->isEnabled());
        QVERIFY(findActionStartingWith(tabMenu, QStringLiteral("Close Tab")) != nullptr);
        QVERIFY(tabMenu->findChild<QMenu *>(QStringLiteral("tabShellSubMenu")) != nullptr);
        QVERIFY(tabMenu->findChild<QMenu *>(QStringLiteral("newTabWithShellMenu")) != nullptr);
        QVERIFY(tabMenu->findChild<QMenu *>(QStringLiteral("switchTabShellMenu")) != nullptr);
        QVERIFY(tabMenu->findChild<QMenu *>(QStringLiteral("layoutSessionSubMenu")) != nullptr);
        QCOMPARE(nonSepTexts(tabMenu->findChild<QMenu *>(QStringLiteral("configSubMenu"))), termCfgActs);
        QCOMPARE(nonSepTexts(tabMenu->findChild<QMenu *>(QStringLiteral("helpSubMenu"))), termHelpActs);
        tabMenu->close();
        QApplication::processEvents();

        // Modal open suppresses tabBarContextMenu
        win.requestCloseWithSessionPrompt();
        QCoreApplication::sendEvent(tabBar, &tabCtx);
        QApplication::processEvents();
        QVERIFY(win.findChild<QMenu *>(QStringLiteral("tabBarContextMenu")) == nullptr);
    }

private:
    QTemporaryDir m_tempDir;
};

QTEST_MAIN(HelpGuideTest)
#include "help_guide_test.moc"
