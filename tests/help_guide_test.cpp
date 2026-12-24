#include "ConfigBannerWidget.h"
#include "ConfigHelpContent.h"
#include "ConfigHelpWidget.h"
#include "MainWindow.h"
#include "StatsBarWidget.h"
#include "TerminalTabPane.h"
#include "TestShellIsolation.h"

#include <QtCore>
#include <QtGui>
#include <QtTest/QtTest>
#include <QtTest/qtestspontaneevent.h>
#include <QtWidgets>
#include <cstdio>
#include <memory>
#ifdef Q_OS_WIN
#include <io.h>
#define GU_DUP _dup
#define GU_DUP2 _dup2
#define GU_CLOSE _close
#define GU_FILENO _fileno
#else
#include <unistd.h>
#define GU_DUP ::dup
#define GU_DUP2 ::dup2
#define GU_CLOSE ::close
#define GU_FILENO ::fileno
#endif

using namespace GhosttyUnionConfig;
using namespace GhosttyUnionHelp;
using namespace GhosttyUnionKeybinds;
using GhosttyUnionShell::TargetOs;
using GhosttyUnionTheme::TerminalThemeId;

namespace {

struct StderrCapture {
    int saved = -1;
    QTemporaryFile file;
    StderrCapture() { if (file.open()) { std::fflush(stderr); saved = GU_DUP(GU_FILENO(stderr)); GU_DUP2(file.handle(), GU_FILENO(stderr)); } }
    ~StderrCapture() { restore(); }
    QString take() { restore(); file.seek(0); return QString::fromUtf8(file.readAll()); }
    void restore() { if (saved >= 0) { std::fflush(stderr); GU_DUP2(saved, GU_FILENO(stderr)); GU_CLOSE(saved); saved = -1; } }
};

bool writeFile(const QString &p, const QByteArray &d) { QFile f(p); return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(d) == d.size() && f.flush(); }
#if defined(Q_OS_MACOS)
constexpr Qt::KeyboardModifier kLogicalCtrlMod = Qt::MetaModifier;
#else
constexpr Qt::KeyboardModifier kLogicalCtrlMod = Qt::ControlModifier;
#endif

void sendKey(QWidget *t, int key, Qt::KeyboardModifiers mods, const QString &text = {}) {
    QKeyEvent ov(QEvent::ShortcutOverride, key, mods, text); QCoreApplication::sendEvent(t, &ov);
    QKeyEvent press(QEvent::KeyPress, key, mods, text); QCoreApplication::sendEvent(t, &press);
}
GhosttyUnionShell::ShellProfile testProf() {
    GhosttyUnionShell::ShellProfile p;
#ifdef Q_OS_WIN
    p.id = QStringLiteral("cmd"); p.displayName = QStringLiteral("Command Prompt"); p.program = QStringLiteral("cmd.exe"); p.kind = GhosttyUnionShell::ShellKind::WindowsCmd;
#else
    p.id = p.displayName = QStringLiteral("sh"); p.program = QStringLiteral("/bin/sh"); p.kind = GhosttyUnionShell::ShellKind::PosixSh;
#endif
    return p;
}
template <typename T> T *byName(const QObject *root, const char *name) { return root ? root->findChild<T *>(QLatin1String(name)) : nullptr; }
QStringList nonSepTexts(const QMenu *m) { QStringList o; if (m) for (const QAction *a : m->actions()) if (!a->isSeparator()) o.append(a->text()); return o; }
QAction *findAct(const QMenu *m, const char *prefix) { if (m) for (QAction *a : m->actions()) if (!a->isSeparator() && a->text().startsWith(QLatin1String(prefix))) return a; return nullptr; }
bool hasDanglingSep(const QMenu *m) {
    if (!m || m->actions().isEmpty()) return false;
    const auto a = m->actions();
    if (a.first()->isSeparator() || a.last()->isSeparator()) return true;
    for (int i = 1; i < a.size(); ++i) if (a[i - 1]->isSeparator() && a[i]->isSeparator()) return true;
    return false;
}
int helpDialogCount() { int n = 0; for (QWidget *w : QApplication::topLevelWidgets()) if (w && w->objectName() == QLatin1String("configHelpDialog")) ++n; return n; }
void checkPrefFallback(QSettings &s, const QVariant &docked, const QVariant &width, bool expD, int expW, const char *badKey) {
    s.setValue(QStringLiteral("help/docked"), docked); s.setValue(QStringLiteral("help/dockWidth"), width); s.sync();
    StderrCapture cap; const auto p = loadHelpDockPreferences(); const QString err = cap.take();
    QVERIFY(p.docked == expD && p.dockWidth == expW && err.contains(QLatin1String("UNSOUND_CONDITION")) && err.contains(QLatin1String(badKey)));
}

} // namespace

class HelpGuideTest final : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<MainWindow> makeWin(const QString &cfgPath, const QByteArray &toml, int w = 1000, int h = 640, const QString &editorOverride = {}) {
        if (!toml.isEmpty() && !writeFile(cfgPath, toml)) qFatal("Failed to write test config: %s", qPrintable(cfgPath));
        CliConfigOverrides cli;
        cli.configPath = cfgPath;
        auto cfg = loadAppConfig(cli, nullptr, GhosttyUnionShell::currentTargetOs(), {}, {}).config;
        if (!editorOverride.isEmpty()) {
            auto mut = std::make_shared<AppConfig>(*cfg);
            mut->links.editor = editorOverride;
            cfg = std::move(mut);
        }
        auto win = std::make_unique<MainWindow>(m_dir.path(), nullptr, std::nullopt, testProf(), cfg, cli);
        win->resize(w, h);
        win->show();
        (void)QTest::qWaitForWindowExposed(win.get());
        return win;
    }

private Q_SLOTS:
    void initTestCase() { QVERIFY(m_dir.isValid()); QVERIFY(m_iso.activate()); }
    void cleanupTestCase() { m_iso.restore(); }

    void testContentEscapingFilteringAndQSettings() {
        const auto cfg = AppConfig::defaults(TargetOs::Linux, DesktopPreset::Gnome);
        const QString xssName = QStringLiteral("<b>cfg&1</b>.toml"), xssPath = m_dir.filePath(xssName);
        const QString xssEsc = QStringLiteral("&lt;b&gt;cfg&amp;1&lt;%1b&gt;.toml").arg(QDir::separator()), xssRaw = QDir::toNativeSeparators(QStringLiteral("<b>cfg&1</b>"));
        const QString html = buildQuickGuideHtml(xssPath, cfg->keybinds, resolvePalette(TerminalThemeId::SolarForge, cfg->theme.colors));
        QVERIFY(html.contains(xssEsc) && !html.contains(xssRaw));
        QVERIFY(html.contains(QLatin1String("width:100%;")) && !html.contains(QLatin1String("width:100%%;")));
        QVERIFY(html.contains(QLatin1String("Precedence")) && html.contains(QLatin1String("default"))
                && html.contains(QLatin1String("unbind")) && html.contains(QLatin1String("Alt+Left")));
        QCOMPARE(buildKeymapRows(cfg->keybinds).size(), 47);
        const auto secs = buildTomlReferenceSections();
        QVERIFY(secs.size() == 12 && secs.first().sectionHeader == QLatin1String("[config]") && secs.last().sectionHeader == QLatin1String("[keybinds]"));
        QVERIFY(buildPaneFocusSnippet(cfg->keybinds).contains(QLatin1String("navigate_split_left")));

        ConfigHelpWidget w;
        w.updateContent(xssPath, cfg, TerminalThemeId::SolarForge);
        QVERIFY(w.totalKeymapRowCount() == 47 && w.visibleKeymapRowCount() == 47 && w.tomlSectionCount() == 12);
        QVERIFY(w.displayedPresetBadge() == QLatin1String("gnome") && w.displayedConfigPath() == QDir::toNativeSeparators(xssPath));
        QVERIFY(w.minimumSizeHint().width() <= 240 && byName<QWidget>(&w, "helpTomlContainer") != nullptr);
        QVERIFY(w.styleSheet().contains(QLatin1String("QWidget#helpTomlContainer")));
        auto *pathLbl = byName<QLabel>(&w, "helpConfigPathLabel");
        auto *browser = byName<QTextBrowser>(&w, "helpQuickGuideBrowser");
        QVERIFY(pathLbl && pathLbl->textFormat() == Qt::PlainText
                && pathLbl->toolTip().contains(xssEsc) && !pathLbl->toolTip().contains(xssRaw));
        QVERIFY(browser && !browser->openExternalLinks() && !browser->openLinks());
        auto *tbl = byName<QTableWidget>(&w, "helpKeymapTable");
        auto *copyActBtn = byName<QPushButton>(&w, "helpCopyActionSnippetButton");
        tbl->selectRow(0);
        w.setSearchFilterText(QStringLiteral("split_right"));
        copyActBtn->click();
        QVERIFY(QApplication::clipboard()->text().contains(QLatin1String("split_right"))
                && !QApplication::clipboard()->text().contains(QLatin1String("new_window")));
        w.setSearchFilterText(QStringLiteral("zzz_no_such_action"));
        QVERIFY(w.visibleKeymapRowCount() == 0 && w.totalKeymapRowCount() == 47);
        QApplication::clipboard()->setText(QStringLiteral("__SENTINEL__"), QClipboard::Clipboard);
        copyActBtn->setText(QStringLiteral("Copy Selected Action TOML"));
        copyActBtn->click();
        QVERIFY(QApplication::clipboard()->text() == QLatin1String("__SENTINEL__") && copyActBtn->text() != QLatin1String("Copied!"));
        w.setSearchFilterText(QStringLiteral("navigate_split"));
        QCOMPARE(w.visibleKeymapRowCount(), 4);
        w.setSearchFilterText(QString());
        QCOMPARE(w.visibleKeymapRowCount(), 47);

        QSettings s;
        s.clear();
        s.setValue(QStringLiteral("terminal/theme"), QStringLiteral("ollie"));
        s.setValue(QStringLiteral("shell/defaultProfile"), QStringLiteral("zsh"));
        s.sync();
        { StderrCapture cap; const auto p = loadHelpDockPreferences(); QVERIFY(!p.docked && p.dockWidth == 420 && !cap.take().contains(QLatin1String("UNSOUND_CONDITION"))); }
        saveHelpDockPreferences({true, 460});
        QVERIFY(loadHelpDockPreferences().docked && loadHelpDockPreferences().dockWidth == 460);
        QVERIFY(s.value(QStringLiteral("terminal/theme")).toString() == QLatin1String("ollie")
                && s.value(QStringLiteral("shell/defaultProfile")).toString() == QLatin1String("zsh"));
        checkPrefFallback(s, true, 99999, true, 420, "help/dockWidth");
        checkPrefFallback(s, QStringLiteral("corrupt"), 480, false, 480, "help/docked");
        QVERIFY(clampHelpDockWidth(9999, 1200) == 720 && clampHelpDockWidth(100, 1200) == 300
                && clampHelpDockWidth(500, 620) == 340 && clampHelpDockWidth(9999, 520) > 0 && clampHelpDockWidth(9999, 520) <= 260);
    }

    void testNestedContextMenusAndWiring() {
        QSettings().clear();
        {
            TerminalWidget tw(m_dir.path(), nullptr, /*startShell=*/false);
            tw.resize(500, 260);
            tw.show();
            QVERIFY(QTest::qWaitForWindowExposed(&tw));
            tw.feedVtBytes("https://example.com\r\n");
            QSignalSpy cSpy(&tw, &TerminalWidget::copyConfigPathRequested), hSpy(&tw, &TerminalWidget::openHelpGuideRequested), dSpy(&tw, &TerminalWidget::dockHelpGuideRequested);
            QTest::mouseClick(&tw, Qt::RightButton, Qt::NoModifier,
                              QPoint(tw.activeViewportOffset().x() + tw.cellSize().width() * 2, tw.activeViewportOffset().y() + tw.cellSize().height() / 2));
            QMenu *sm = nullptr;
            QTRY_VERIFY_WITH_TIMEOUT((sm = byName<QMenu>(&tw, "terminalContextMenu")) && sm->isVisible(), 2000);
            QCOMPARE(nonSepTexts(sm).indexOf(QStringLiteral("Open Link")), 0);
            auto *ps = byName<QMenu>(sm, "paneSplitsSubMenu");
            QVERIFY(ps && !byName<QMenu>(ps, "rearrangeSplitMenu") && !hasDanglingSep(ps) && !hasDanglingSep(sm));
            findAct(byName<QMenu>(sm, "configSubMenu"), "Copy Config Path")->trigger();
            findAct(byName<QMenu>(sm, "helpSubMenu"), "Config & Keymap Guide")->trigger();
            findAct(byName<QMenu>(sm, "helpSubMenu"), "Dock Guide as Side Pane")->trigger();
            sm->close();
            QVERIFY(cSpy.count() == 1 && hSpy.count() == 1 && dSpy.count() == 1);
        }

        auto win = makeWin(m_dir.filePath(QStringLiteral("menus.toml")), "[keybinds]\npreset=\"gnome\"\n", 960, 620);
        auto *tabs = win->findChild<QTabWidget *>();
        auto *pane = qobject_cast<TerminalTabPane *>(tabs->widget(0));
        pane->splitActive(Qt::Horizontal);
        TerminalWidget *term = pane->activeTerminal();
        QTest::mouseClick(term, Qt::RightButton, Qt::NoModifier, QPoint(40, 40));
        QMenu *tm = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((tm = byName<QMenu>(term, "terminalContextMenu")) && tm->isVisible(), 2000);
        QCOMPARE(nonSepTexts(tm).size(), 8);
        QVERIFY(findAct(tm, "Copy") && findAct(tm, "Paste") && findAct(tm, "Split Right") && findAct(tm, "Split Down"));
        for (const char *s : {"paneSplitsSubMenu", "terminalSubMenu", "switchShellMenu",
                              "splitRightWithShellMenu", "splitDownWithShellMenu", "terminalThemeMenu"}) {
            QVERIFY2(byName<QMenu>(tm, s) != nullptr, s);
        }
        const QStringList cfgActs = nonSepTexts(byName<QMenu>(tm, "configSubMenu"));
        const QStringList helpActs = nonSepTexts(byName<QMenu>(tm, "helpSubMenu"));
        findAct(byName<QMenu>(tm, "helpSubMenu"), "Config & Keymap Guide")->trigger();
        tm->close();
        QVERIFY(win->isHelpVisible() && !win->isHelpDocked());
        win->closeHelpGuide();

        QTabBar *bar = tabs->tabBar();
        const QPoint tabPt = bar->tabRect(0).center();
        QContextMenuEvent tabCtx(QContextMenuEvent::Mouse, tabPt, bar->mapToGlobal(tabPt));
        QCoreApplication::sendEvent(bar, &tabCtx);
        QMenu *tabMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((tabMenu = byName<QMenu>(win.get(), "tabBarContextMenu")) && tabMenu->isVisible(), 2000);
        QVERIFY(findAct(tabMenu, "New Tab") && findAct(tabMenu, "Duplicate Tab") && findAct(tabMenu, "Rename Tab")
                && findAct(tabMenu, "Close Tab") && findAct(tabMenu, "Reset Tab Name") && !findAct(tabMenu, "Reset Tab Name")->isEnabled());
        for (const char *s : {"tabShellSubMenu", "newTabWithShellMenu", "switchTabShellMenu", "layoutSessionSubMenu"}) {
            QVERIFY2(byName<QMenu>(tabMenu, s) != nullptr, s);
        }
        QVERIFY(nonSepTexts(byName<QMenu>(tabMenu, "configSubMenu")) == cfgActs && nonSepTexts(byName<QMenu>(tabMenu, "helpSubMenu")) == helpActs);
        tabMenu->close();
        QApplication::processEvents();
        win->requestCloseWithSessionPrompt();
        QCoreApplication::sendEvent(bar, &tabCtx);
        QApplication::processEvents();
        QVERIFY(!byName<QMenu>(win.get(), "tabBarContextMenu"));
        win->dockHelpGuide();
        QVERIFY(!win->isHelpDocked());
    }

    void testReparentingClampingPersistenceAndLiveSync() {
        QSettings().clear();
        const QString cfgPath = m_dir.filePath(QStringLiteral("sync.toml"));
        auto win = makeWin(cfgPath, "[window]\nconfirm_tab_close=false\nconfirm_window_close_session=false\n[keybinds]\npreset=\"gnome\"\n", 1100, 700);
        win->addNewTab();
        win->openHelpGuide();
        ConfigHelpWidget *hw = win->helpWidget();
        QVERIFY(hw && win->isHelpVisible() && !win->isHelpDocked());
        hw->setCurrentTabIndex(1);
        hw->setSearchFilterText(QStringLiteral("split"));
        auto *searchBox = byName<QLineEdit>(hw, "helpKeymapSearchInput");
        searchBox->setFocus();
        QTest::keyClick(searchBox, Qt::Key_Return);
        QVERIFY(!win->isHelpDocked() && win->isHelpVisible() && !loadHelpDockPreferences().docked);
        auto *tbl = byName<QTableWidget>(hw, "helpKeymapTable");
        QApplication::processEvents();
        tbl->verticalScrollBar()->setValue(4);
        const int savedScroll = tbl->verticalScrollBar()->value();
        QVERIFY(savedScroll > 0);
        { StderrCapture cap; win->dockHelpGuide(); const QString e = cap.take(); QVERIFY(e.contains(QLatin1String("RULE_DIVERGENCE")) && e.contains(QLatin1String("help.host.mode_transition"))); }
        auto *dockBtn = byName<QPushButton>(hw, "helpDockToggleButton");
        auto *tabs = win->findChild<QTabWidget *>();
        QVERIFY(win->helpWidget() == hw && win->isHelpDocked() && win->statsBar()->width() == win->width()
                && hw->currentTabIndex() == 1 && hw->searchFilterText() == QLatin1String("split")
                && tbl->verticalScrollBar()->value() == savedScroll && dockBtn->text() == QLatin1String("Pop Out"));
        tabs->setCurrentIndex(1);
        QVERIFY(win->isHelpDocked() && win->isHelpVisible());
        win->popOutHelpGuide();
        QVERIFY(win->helpWidget() == hw && !win->isHelpDocked() && win->isHelpVisible()
                && hw->searchFilterText() == QLatin1String("split") && tbl->verticalScrollBar()->value() == savedScroll);

        QSettings().setValue(QStringLiteral("help/dockWidth"), 9999);
        QSettings().sync();
        win->closeHelpGuide();
        win->resize(520, 480);
        QApplication::processEvents();
        win->dockHelpGuide();
        QApplication::processEvents();
        auto *ws = byName<QSplitter>(win.get(), "workspaceSplitter");
        auto *dockHost = byName<QWidget>(win.get(), "helpDockContainer");
        auto *closeBtn = byName<QPushButton>(hw, "helpCloseButton");
        QVERIFY(win->width() == 520 && ws && !ws->childrenCollapsible() && dockHost->width() > 0 && tabs->width() > 0
                && dockBtn->geometry().right() <= hw->width() && closeBtn->geometry().right() <= hw->width());
        win->resize(1200, 720);
        QApplication::processEvents();
        QVERIFY(dockHost->width() >= 300 && dockHost->width() <= 720 && tabs->width() >= 280);

        saveHelpDockPreferences({true, 460});
        win->closeHelpGuide();
        win->openHelpGuide();
        QVERIFY(win->isHelpDocked() && dockHost->width() == 460);

        auto win2 = makeWin(cfgPath, {}, 1100, 700);
        win2->openHelpGuide();
        QVERIFY(win2->isHelpDocked());
        win2->popOutHelpGuide();
        hw->setSearchFilterText(QStringLiteral("new_tab"));
        QVERIFY(writeFile(cfgPath, "[window]\nconfirm_tab_close=false\nconfirm_window_close_session=false\n"
                                   "[keybinds]\npreset=\"windows\"\nnew_tab=\"Ctrl+Alt+N\"\n[colors]\ncursor=\"#00FFAA\"\n"));
        win->reloadConfig();
        QVERIFY(hw->displayedPresetBadge() == QLatin1String("windows") && hw->searchFilterText() == QLatin1String("new_tab")
                && hw->styleSheet().contains(QLatin1String("#00ffaa"))
                && win2->helpWidget()->displayedPresetBadge() == QLatin1String("windows")
                && win2->helpWidget()->styleSheet().contains(QLatin1String("#00ffaa")));

        QDialog *dlg = nullptr;
        for (QWidget *w : QApplication::topLevelWidgets()) if (w->objectName() == QLatin1String("configHelpDialog") && w->isVisible()) dlg = qobject_cast<QDialog *>(w);
        QVERIFY(dlg != nullptr);
        const int tBefore = win2->findChild<QTabWidget *>()->count();
        sendKey(dlg, Qt::Key_N, kLogicalCtrlMod | Qt::AltModifier);
        QCOMPARE(win2->findChild<QTabWidget *>()->count(), tBefore);
        QVERIFY(writeFile(cfgPath, "[window]\nconfirm_tab_close=false\nconfirm_window_close_session=false\n[keybinds]\npreset=\"kde\"\n"));
        sendKey(dlg, Qt::Key_Comma, kLogicalCtrlMod | Qt::ShiftModifier);
        QCOMPARE(win2->helpWidget()->displayedPresetBadge(), QStringLiteral("kde"));
        win2->setTerminalTheme(TerminalThemeId::Ollie, false);
        QVERIFY(win2->helpWidget()->styleSheet().contains(QLatin1String("#222125")));
        QVERIFY(writeFile(cfgPath, "[[[broken toml"));
        win2->reloadConfig();
        QCOMPARE(win2->helpWidget()->displayedPresetBadge(), QStringLiteral("kde"));
    }

    void testActionsShortcutIsolationTeardownSplitsAndSession() {
        QSettings().clear();
        const QString badCfg = m_dir.filePath(QStringLiteral("bad-editor.toml"));
        {
            auto win = makeWin(badCfg, "[window]\nconfirm_tab_close=false\nconfirm_window_close_session=false\n"
                                       "[keybinds]\npreset=\"default\"\n", 1000, 640, QStringLiteral("bad\neditor"));
            win->addNewTab();
            win->dockHelpGuide();
            ConfigHelpWidget *hw = win->helpWidget();
            QVERIFY(hw != nullptr);
            byName<QPushButton>(hw, "helpCopyPathButton")->click();
            QCOMPARE(QApplication::clipboard()->text(), QDir::toNativeSeparators(badCfg));
            byName<QPushButton>(hw, "helpCopyPaneFocusButton")->click();
            QVERIFY(QApplication::clipboard()->text().contains(QLatin1String("navigate_split_left")));
            byName<QPushButton>(hw, "helpCopyStarterTemplateButton")->click();
            QCOMPARE(QApplication::clipboard()->text(), QString::fromUtf8(generateStarterConfigTemplate()));
            byName<QPushButton>(hw, "helpOpenConfigButton")->click();
            QVERIFY(win->configBanner() && win->configBanner()->isVisible());

            const QString starterCfg = m_dir.filePath(QStringLiteral("starter-auto.toml"));
            CliConfigOverrides sCli;
            sCli.configPath = starterCfg;
            auto sCfg = std::make_shared<AppConfig>(*AppConfig::defaults());
            sCfg->links.editor = QStringLiteral("bad\neditor");
            MainWindow(m_dir.path(), nullptr, std::nullopt, testProf(), sCfg, sCli).openConfigFile();
            QVERIFY(QFile::exists(starterCfg));

            auto *tabs = win->findChild<QTabWidget *>();
            auto *search = byName<QLineEdit>(hw, "helpKeymapSearchInput");
            auto *popBtn = byName<QPushButton>(hw, "helpDockToggleButton");
            search->setFocus();
            sendKey(search, Qt::Key_T, kLogicalCtrlMod | Qt::ShiftModifier);
            sendKey(search, Qt::Key_W, kLogicalCtrlMod | Qt::ShiftModifier);
            QCOMPARE(tabs->count(), 2);
            popBtn->setFocus();
            { StderrCapture cap; sendKey(popBtn, Qt::Key_A, Qt::NoModifier, QStringLiteral("a")); QVERIFY(!cap.take().contains(QLatin1String("BOUNDARY_FAULT"))); }
            { StderrCapture cap; sendKey(popBtn, Qt::Key_T, kLogicalCtrlMod | Qt::ShiftModifier); QCOMPARE(cap.take().count(QLatin1String("help.shortcut.yielded_while_docked")), 1); }
            QCOMPARE(tabs->count(), 2);

            auto *pane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
            TerminalWidget *term = pane->activeTerminal();
            QByteArray ptyOut;
            term->setPtyOutputSpyForTesting([&](const QByteArray &b) { ptyOut.append(b); });
            term->setFocus();
            sendKey(term, Qt::Key_X, Qt::NoModifier, QStringLiteral("x"));
            term->setPtyOutputSpyForTesting(nullptr);
            sendKey(term, Qt::Key_T, kLogicalCtrlMod | Qt::ShiftModifier);
            QVERIFY(ptyOut.contains('x') && tabs->count() == 3);

            pane->splitActive(Qt::Horizontal);
            QCOMPARE(pane->terminalCount(), 2);
            pane->navigateSplit(-1, 0);
            pane->toggleZoom();
            pane->toggleZoom();
            pane->equalizeSplits();
            const auto sess = win->captureSessionState();
            QVERIFY(!pane->findChild<ConfigHelpWidget *>() && sess.tabs.size() == 3 && pane->closeActive() && pane->terminalCount() == 1);
            QCOMPARE(MainWindow(sess, nullptr, std::nullopt, win->activeConfig()).findChild<QTabWidget *>()->count(), 3);
        }
        QCOMPARE(helpDialogCount(), 0);

        QSettings().clear();
        {
            auto cw = makeWin(m_dir.filePath(QStringLiteral("close.toml")), "[window]\nconfirm_window_close_session=true\n", 900, 600);
            cw->openHelpGuide();
            QVERIFY(cw->isHelpVisible() && !cw->isHelpDocked());
            QCloseEvent closeEv;
            QSpontaneKeyEvent::setSpontaneous(&closeEv);
            qApp->notify(cw.get(), &closeEv);
            auto *modal = byName<QWidget>(cw.get(), "sessionSaveModal");
            QVERIFY(!closeEv.isAccepted() && modal && modal->isVisible() && cw->isHelpVisible());
            byName<QPushButton>(modal, "sessionSaveCancelButton")->click();
            QCoreApplication::processEvents();
            QVERIFY(!modal->isVisible() && cw->isVisible() && cw->isHelpVisible());
        }
        {
            StderrCapture cap;
            { auto cw2 = makeWin(badCfg, {}, 900, 600); cw2->openHelpGuide(); QVERIFY(cw2->isHelpVisible()); cw2->close(); }
            QVERIFY(cap.take().count(QLatin1String("help.host.teardown_completed")) == 1 && helpDialogCount() == 0);
        }
    }

private:
    QTemporaryDir m_dir;
    GhosttyUnionTest::ShellTestIsolation m_iso;
};

QTEST_MAIN(HelpGuideTest)
#include "help_guide_test.moc"
