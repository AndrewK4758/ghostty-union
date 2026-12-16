#include "ConfigBannerWidget.h"
#include "MainWindow.h"
#include "PaneCommandOverlay.h"
#include "SavedCommandsDialog.h"
#include "SessionState.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "WorkspaceModel.h"
#include "WorkspaceRegistry.h"
#include "WorkspaceSetupDialog.h"

#include <QAction>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QSet>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest/QtTest>

using namespace GhosttyUnionWorkspace;

namespace {

void feedBareOsc133(TerminalWidget &term, const QByteArray &cmd) {
    term.feedVtBytes("\x1b]133;A\x07$ \x1b]133;B\x07" + cmd + "\r\n\x1b]133;C\x07ok\r\n\x1b]133;D;0\x07");
}

WorkspacePreset makeFullstackPreset(const QString &dir1, const QString &dir2, const QString &shId) {
    WorkspacePreset p;
    p.id = QStringLiteral("fullstack");
    p.name = QStringLiteral("Fullstack");
    p.activeTabIndex = 1;

    WorkspaceTabSpec t1;
    t1.title = QStringLiteral("Backend");
    t1.root.type = WorkspaceSplitNode::Type::Split;
    t1.root.orientation = Qt::Horizontal;
    t1.root.ratios = {0.35, 0.65};
    WorkspaceSplitNode pApi;
    pApi.pane = {QStringLiteral("API"), dir1, shId, {}, {}, true};
    WorkspaceSplitNode pLogs;
    pLogs.pane = {QStringLiteral("Logs"), dir2, shId, {}, {}, false};
    t1.root.children = {pApi, pLogs};

    WorkspaceTabSpec t2;
    t2.title = QStringLiteral("Workers");
    t2.root.type = WorkspaceSplitNode::Type::Split;
    t2.root.orientation = Qt::Vertical;
    t2.root.ratios = {0.5, 0.5};
    WorkspaceSplitNode pW1;
    pW1.pane = {QStringLiteral("Queue"), dir1, shId, {}, {}, true};
    WorkspaceSplitNode pW2;
    pW2.pane = {QStringLiteral("Metrics"), dir2, shId, {}, {}, false};
    t2.root.children = {pW1, pW2};

    p.tabs = {t1, t2};
    return p;
}

} // namespace

class WorkspaceUiTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void testSetupButtonChromeEmptyPopulatedMenusAndModalShortcutYield();
    void testPresetLaunchSplitsFallbackCaptureAndHistoryNonRegression();
    void testSavedCommandsDialogValidationAndMultiWindowSync();
    void testOverlayGeometryDisjointnessAndNarrowThreshold();
    void testOverlayEasyCommandsMenuRowHoverSaveAndThreeRepeatToast();
    void testSuggestionToastSaveFailureAndFatalConfigBannerPreservation();
};

void WorkspaceUiTest::testSetupButtonChromeEmptyPopulatedMenusAndModalShortcutYield() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(QStringLiteral("workspaces.json")));
    MainWindow win(dir.path(), nullptr, std::nullopt, std::nullopt, nullptr, {}, {}, nullptr, &reg);
    win.resize(960, 620);
    win.show();
    QVERIFY(QTest::qWaitForWindowExposed(&win));

    auto *plusBtn = win.findChild<QToolButton *>(QStringLiteral("newTabButton"));
    auto *dropBtn = win.findChild<QToolButton *>(QStringLiteral("shellProfileMenuButton"));
    auto *setupBtn = win.findChild<QToolButton *>(QStringLiteral("workspaceSetupButton"));
    QVERIFY(plusBtn && dropBtn && setupBtn);
    QCOMPARE(setupBtn->size(), plusBtn->size());
    QCOMPARE(setupBtn->size(), dropBtn->size());
    QCOMPARE(setupBtn->geometry().top(), plusBtn->geometry().top());
    QVERIFY(!setupBtn->icon().isNull() && setupBtn->focusPolicy() == Qt::NoFocus);

    win.showWorkspaceSetupMenu();
    auto *emptyMenu = win.findChild<QMenu *>(QStringLiteral("workspaceSetupMenu"));
    QVERIFY(emptyMenu != nullptr);
    auto *emptyAct = emptyMenu->findChild<QAction *>(QStringLiteral("workspaceSetupEmptyAction"));
    auto *capAct = emptyMenu->findChild<QAction *>(QStringLiteral("workspaceCaptureAction"));
    auto *manageAct = emptyMenu->findChild<QAction *>(QStringLiteral("workspaceManagePresetsAction"));
    QVERIFY(emptyAct && !emptyAct->isEnabled() && capAct && capAct->isEnabled() && manageAct && manageAct->isEnabled());
    emptyMenu->close();
    QCoreApplication::processEvents();

    WorkspacePreset b{QStringLiteral("backend"), QStringLiteral("Backend Dev"), 0, {WorkspaceTabSpec{QStringLiteral("Main"), false, {}}}};
    WorkspacePreset o{QStringLiteral("ops"), QStringLiteral("Ops Triage"), 0, {WorkspaceTabSpec{QStringLiteral("Ops"), false, {}}}};
    QVERIFY(reg.upsertPreset(b) && reg.upsertPreset(o));

    win.showWorkspaceSetupMenu();
    auto *popMenu = win.findChild<QMenu *>(QStringLiteral("workspaceSetupMenu"));
    QVERIFY(popMenu != nullptr);
    QStringList texts;
    for (QAction *a : popMenu->actions()) texts.append(a->text());
    QVERIFY(texts.contains(QStringLiteral("Backend Dev")) && texts.contains(QStringLiteral("Ops Triage")));
    QVERIFY(popMenu->findChild<QMenu *>(QStringLiteral("workspaceLaunchNewWindowMenu")) != nullptr);
    popMenu->close();
    QCoreApplication::processEvents();

    win.openWorkspaceSetupDialog(false);
    QVERIFY(win.isAnyModalVisible() && win.shouldYieldShortcutDispatch());
    win.showWorkspaceSetupMenu();
    QVERIFY(win.findChild<QMenu *>(QStringLiteral("workspaceSetupMenu")) == nullptr);
    auto *setupModal = win.findChild<WorkspaceSetupDialog *>(QStringLiteral("workspaceSetupModal"));
    QVERIFY(setupModal && setupModal->isVisible());
    setupModal->dismiss();
    QVERIFY(!win.isAnyModalVisible());
}

void WorkspaceUiTest::testPresetLaunchSplitsFallbackCaptureAndHistoryNonRegression() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString d1 = dir.filePath(QStringLiteral("api"));
    const QString d2 = dir.filePath(QStringLiteral("logs"));
    QVERIFY(QDir().mkpath(d1) && QDir().mkpath(d2));
    const QString sessPath = dir.filePath(QStringLiteral("session.json"));
    qputenv("GHOSTTY_UNION_SESSION_PATH", sessPath.toUtf8());
    qputenv("GHOSTTY_UNION_HISTORY_DIR", dir.filePath(QStringLiteral("hist")).toUtf8());

    const auto catalog = GhosttyUnionShell::discoverProfiles(
        GhosttyUnionConfig::buildShellDiscoveryContext(*GhosttyUnionConfig::AppConfig::defaults()));
    WorkspaceRegistry reg(dir.filePath(QStringLiteral("workspaces.json")));
    QVERIFY(reg.upsertPreset(makeFullstackPreset(d1, d2, catalog.defaultProfileId)));

    MainWindow win(d1, nullptr, std::nullopt, std::nullopt, nullptr, {}, {}, nullptr, &reg);
    win.resize(960, 620);
    win.show();
    QVERIFY(QTest::qWaitForWindowExposed(&win));
    auto *tabs = win.findChild<QTabWidget *>();
    QVERIFY(tabs != nullptr);
    const int initialTabs = tabs->count();

    QVERIFY(!win.launchWorkspacePreset(QStringLiteral("does-not-exist")));
    QCOMPARE(tabs->count(), initialTabs);

    QVERIFY(win.saveSessionLayout(false, sessPath));
    QFile sf(sessPath);
    QVERIFY(sf.open(QIODevice::ReadOnly));
    const QByteArray sessBefore = sf.readAll();
    sf.close();

    QVERIFY(win.launchWorkspacePreset(QStringLiteral("fullstack")));
    QCOMPARE(tabs->count(), initialTabs + 2);
    auto *tab1 = qobject_cast<TerminalTabPane *>(tabs->widget(initialTabs));
    auto *tab2 = qobject_cast<TerminalTabPane *>(tabs->widget(initialTabs + 1));
    QVERIFY(tab1 && tab2 && tab1->terminalCount() == 2 && tab2->terminalCount() == 2);
    const QList<TerminalWidget *> t1Terms = tab1->terminals();
    QCOMPARE(t1Terms[0]->presetId(), QStringLiteral("fullstack"));
    QCOMPARE(t1Terms[0]->paneLabel(), QStringLiteral("API"));
    QCOMPARE(t1Terms[1]->paneLabel(), QStringLiteral("Logs"));
    QVERIFY(t1Terms[0]->paneId() != t1Terms[1]->paneId());

    QVERIFY(win.launchWorkspacePreset(QStringLiteral("fullstack")));
    auto *tab1Again = qobject_cast<TerminalTabPane *>(tabs->widget(initialTabs + 2));
    QVERIFY(tab1Again != nullptr);
    QSet<QString> ids;
    for (TerminalWidget *t : t1Terms) ids.insert(t->paneId());
    for (TerminalWidget *t : tab1Again->terminals()) {
        QVERIFY(!ids.contains(t->paneId()));
        ids.insert(t->paneId());
    }
    QVERIFY(sf.open(QIODevice::ReadOnly));
    QCOMPARE(sf.readAll(), sessBefore);
    sf.close();

    WorkspacePreset stale{QStringLiteral("stale"), QStringLiteral("Stale Project"), 0, {WorkspaceTabSpec{QStringLiteral("Broken"), false, {}}}};
    stale.tabs[0].root.pane.shellProfileId = QStringLiteral("missing-shell-id");
    stale.tabs[0].root.pane.cwd = dir.filePath(QStringLiteral("deleted-dir-xyz"));
    QVERIFY(reg.upsertPreset(stale));
    QVERIFY(win.launchWorkspacePreset(QStringLiteral("stale")));
    QVERIFY(win.configBanner()->isVisible());
    QVERIFY(win.configBanner()->summaryText().contains(QStringLiteral("fallbacks"), Qt::CaseInsensitive));

    // Secondary action: Launch in New Window preserves fallback notice and preset metadata.
    const int winsBefore = MainWindow::openWindows().size();
    QVERIFY(win.launchWorkspacePreset(QStringLiteral("stale"), /*openInNewWindow=*/true));
    QCOMPARE(MainWindow::openWindows().size(), winsBefore + 1);
    MainWindow *launchedWin = nullptr;
    for (MainWindow *w : MainWindow::openWindows()) {
        if (w && w != &win) {
            launchedWin = w;
            break;
        }
    }
    QVERIFY(launchedWin != nullptr);
    QVERIFY(QTest::qWaitForWindowExposed(launchedWin));
    QVERIFY(launchedWin->configBanner()->isVisible());
    launchedWin->close();
    QCoreApplication::processEvents();
}

void WorkspaceUiTest::testSavedCommandsDialogValidationAndMultiWindowSync() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString wsPath = dir.filePath(QStringLiteral("workspaces.json"));
    WorkspaceRegistry reg1(wsPath);
    WorkspaceRegistry reg2(wsPath);
    MainWindow win1(dir.path(), nullptr, std::nullopt, std::nullopt, nullptr, {}, {}, nullptr, &reg1);
    {
        MainWindow win2(dir.path(), nullptr, std::nullopt, std::nullopt, nullptr, {}, {}, nullptr, &reg2);
        win2.resize(960, 620);
        win2.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win2));
        win2.openSavedCommandsDialog();
        QVERIFY(win2.isAnyModalVisible() && win2.shouldYieldShortcutDispatch());
        auto *dlg = win2.findChild<SavedCommandsDialog *>(QStringLiteral("savedCommandsModal"));
        QVERIFY(dlg && dlg->isVisible());
        auto *cmdEdit = dlg->findChild<QLineEdit *>(QStringLiteral("savedCmdTextEdit"));
        auto *saveBtn = dlg->findChild<QPushButton *>(QStringLiteral("savedCmdSaveButton"));
        auto *errLbl = dlg->findChild<QLabel *>(QStringLiteral("savedCmdErrorLabel"));
        QVERIFY(cmdEdit && saveBtn && errLbl);

        cmdEdit->setText(QStringLiteral("bad\ncmd"));
        saveBtn->click();
        QVERIFY(dlg->isVisible() && errLbl->isVisible() && reg2.commands().isEmpty());

        cmdEdit->setText(QStringLiteral("  just deploy-check  "));
        saveBtn->click();
        QCOMPARE(reg2.commands().size(), 1);
        // Editing the newly created command's label in place updates it rather than failing as duplicate.
        auto *lblEdit = dlg->findChild<QLineEdit *>(QStringLiteral("savedCmdLabelEdit"));
        QVERIFY(lblEdit != nullptr);
        lblEdit->setText(QStringLiteral("Deploy Check"));
        saveBtn->click();
        QCOMPARE(reg2.commands().size(), 1);
        QCOMPARE(reg2.commands()[0].label, QStringLiteral("Deploy Check"));
        dlg->dismiss();
    }
    QTRY_VERIFY_WITH_TIMEOUT(reg1.isCommandSaved(QStringLiteral("just deploy-check")), 2000);
}

void WorkspaceUiTest::testOverlayGeometryDisjointnessAndNarrowThreshold() {
    TerminalWidget term(QDir::tempPath(), nullptr, /*startShell=*/false);
    term.setSplitRearrangeable(true);
    term.resize(320, 260);
    term.show();
    QVERIFY(QTest::qWaitForWindowExposed(&term));

    PaneCommandOverlay *overlay = term.commandOverlay();
    QToolButton *easyBtn = overlay ? overlay->easyCommandsButton() : nullptr;
    QVERIFY(easyBtn && easyBtn->isVisible());

    const QRect gripHit(term.width() / 2 - 28, 0, 56, 14);
    const QRect scrollZone(term.width() - PaneCommandOverlay::kScrollbarHitWidth, 0,
                           PaneCommandOverlay::kScrollbarHitWidth, term.height());
    QVERIFY(!easyBtn->geometry().intersects(gripHit) && !easyBtn->geometry().intersects(scrollZone));

    term.resize(PaneCommandOverlay::kMinPaneWidthForButton, 260);
    QCoreApplication::processEvents();
    QVERIFY(easyBtn->isVisible());
    QVERIFY(!easyBtn->geometry().intersects(QRect(term.width() / 2 - 28, 0, 56, 14)));

    term.resize(PaneCommandOverlay::kMinPaneWidthForButton - 1, 260);
    QCoreApplication::processEvents();
    QVERIFY(!easyBtn->isVisible());
}

void WorkspaceUiTest::testOverlayEasyCommandsMenuRowHoverSaveAndThreeRepeatToast() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(QStringLiteral("workspaces.json")));
    WorkspacePreset p{QStringLiteral("backend-dev"), QStringLiteral("Backend Dev"), 0, {WorkspaceTabSpec{QStringLiteral("T"), false, {}}}};
    QVERIFY(reg.upsertPreset(p));
    QVERIFY(reg.upsertCommand(SavedCommand{{}, {}, QStringLiteral("git log --oneline -n 10"), CommandScope::Global, {}, {}, 0}));
    QVERIFY(reg.upsertCommand(SavedCommand{{}, {}, QStringLiteral("kubectl get pods"), CommandScope::Preset, QStringLiteral("backend-dev"), {}, 0}));
    QVERIFY(reg.upsertCommand(SavedCommand{{}, {}, QStringLiteral("cargo run --bin api"), CommandScope::Pane, QStringLiteral("backend-dev"), QStringLiteral("API"), 0}));

    TerminalWidget termApi(dir.path(), nullptr, /*startShell=*/false);
    termApi.resize(640, 360);
    termApi.setWorkspaceRegistry(&reg);
    termApi.setPresetMetadata(QStringLiteral("backend-dev"), QStringLiteral("API"));
    termApi.show();
    QVERIFY(QTest::qWaitForWindowExposed(&termApi));
    termApi.setFocus();

    QByteArray ptyBytes;
    termApi.setPtyOutputSpyForTesting([&](const QByteArray &b) { ptyBytes.append(b); });
    termApi.commandOverlay()->openEasyCommandsMenu();
    auto *menuApi = termApi.findChild<QMenu *>(QStringLiteral("paneEasyCommandsMenu"));
    QVERIFY(menuApi != nullptr);
    QAction *apiAct = nullptr;
    for (QAction *a : menuApi->actions()) {
        if (a->data().toString() == QStringLiteral("cargo run --bin api")) apiAct = a;
    }
    QVERIFY(apiAct != nullptr);
    apiAct->trigger();
    QCOMPARE(ptyBytes, QByteArray("cargo run --bin api"));
    menuApi->close();

    TerminalWidget termLogs(dir.path(), nullptr, /*startShell=*/false);
    termLogs.resize(640, 360);
    termLogs.setWorkspaceRegistry(&reg);
    termLogs.setPresetMetadata(QStringLiteral("backend-dev"), QStringLiteral("Logs"));
    termLogs.commandOverlay()->openEasyCommandsMenu();
    auto *menuLogs = termLogs.findChild<QMenu *>(QStringLiteral("paneEasyCommandsMenu"));
    QVERIFY(menuLogs != nullptr);
    for (QAction *a : menuLogs->actions()) QVERIFY(a->data().toString() != QStringLiteral("cargo run --bin api"));
    menuLogs->close();

    feedBareOsc133(termApi, "cargo build --release");
    const QPointF row0Pt(20.0, termApi.activeViewportOffset().y() + 4.0);
    QMouseEvent moveEv(QEvent::MouseMove, row0Pt, termApi.mapToGlobal(row0Pt), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&termApi, &moveEv);
    QToolButton *rowBtn = termApi.commandOverlay()->rowSaveButton();
    QVERIFY(rowBtn && rowBtn->isVisible() && rowBtn->text() == QStringLiteral("+ Save"));
    rowBtn->click();
    QVERIFY(reg.isCommandSaved(QStringLiteral("cargo build --release")) && rowBtn->text() == QStringLiteral("Saved"));
    QCOMPARE(rowBtn->focusPolicy(), Qt::NoFocus);

    QMouseEvent pressEv(QEvent::MouseButtonPress, row0Pt, termApi.mapToGlobal(row0Pt), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&termApi, &pressEv);
    QVERIFY(!rowBtn->isVisible());

    for (int i = 0; i < 3; ++i) feedBareOsc133(termApi, "pytest -q");
    QWidget *toast = termApi.commandOverlay()->suggestionToast();
    QVERIFY(toast && toast->isVisible() && toast->focusPolicy() == Qt::NoFocus);
    toast->findChild<QPushButton *>(QStringLiteral("suggestionToastSaveButton"))->click();
    QVERIFY(!toast->isVisible() && reg.isCommandSaved(QStringLiteral("pytest -q")));

    for (int i = 0; i < 3; ++i) feedBareOsc133(termApi, "make lint");
    QVERIFY(toast->isVisible());
    toast->findChild<QPushButton *>(QStringLiteral("suggestionToastDismissButton"))->click();
    QVERIFY(!toast->isVisible() && !reg.isCommandSaved(QStringLiteral("make lint")));
    feedBareOsc133(termApi, "make lint");
    QVERIFY(!toast->isVisible());
}

void WorkspaceUiTest::testSuggestionToastSaveFailureAndFatalConfigBannerPreservation() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString blockerFile = dir.filePath(QStringLiteral("not-a-dir"));
    {
        QFile f(blockerFile);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write("block"), qint64(5));
    }
    WorkspaceRegistry unwritableReg(blockerFile + QStringLiteral("/workspaces.json"));
    TerminalWidget term(dir.path(), nullptr, /*startShell=*/false);
    term.resize(640, 360);
    term.setWorkspaceRegistry(&unwritableReg);
    term.show();
    QVERIFY(QTest::qWaitForWindowExposed(&term));
    for (int i = 0; i < 3; ++i) feedBareOsc133(term, "npm run build");
    QWidget *toast = term.commandOverlay()->suggestionToast();
    QVERIFY(toast && toast->isVisible());
    auto *saveBtn = toast->findChild<QPushButton *>(QStringLiteral("suggestionToastSaveButton"));
    auto *errLbl = toast->findChild<QLabel *>(QStringLiteral("suggestionToastError"));
    QVERIFY(saveBtn && errLbl);
    saveBtn->click();
    QVERIFY(toast->isVisible() && errLbl->isVisible() && !unwritableReg.isCommandSaved(QStringLiteral("npm run build")));

    ConfigBannerWidget banner;
    GhosttyUnionConfig::ConfigDiagnostic fatal;
    fatal.severity = GhosttyUnionConfig::DiagnosticSeverity::Error;
    fatal.code = QStringLiteral("syntax_error");
    fatal.message = QStringLiteral("Fatal TOML syntax error");
    banner.setDiagnostics(QStringLiteral("/tmp/config.toml"), {fatal});
    QVERIFY(banner.isVisible());
    banner.showInfoNotice(QStringLiteral("Workspace fallback notice"));
    QCOMPARE(banner.highestSeverity(), GhosttyUnionConfig::DiagnosticSeverity::Error);
    QVERIFY(banner.summaryText().contains(QStringLiteral("Fatal TOML")));
}

QTEST_MAIN(WorkspaceUiTest)
#include "workspace_ui_test.moc"
