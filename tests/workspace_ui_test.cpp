#include "ConfigBannerWidget.h"
#include "MainWindow.h"
#include "PaneCommandOverlay.h"
#include "SavedCommandsDialog.h"
#include "SessionState.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "TestShellIsolation.h"
#include "TestStderrCapture.h"
#include "WorkspaceModel.h"
#include "WorkspaceRegistry.h"
#include "WorkspaceSetupDialog.h"

#include <QtCore>
#include <QtGui>
#include <QtTest/QtTest>
#include <QtWidgets>

using namespace GhosttyUnionWorkspace;
using GhosttyUnionTest::captureStderr;

namespace {

inline QString qs(const char *s) { return QString::fromUtf8(s); }
template <typename T> T *byName(const QObject *root, const char *name) { return root ? root->findChild<T *>(QLatin1String(name)) : nullptr; }
bool exposeWidget(QWidget &w, int cw = 960, int ch = 620) { w.resize(cw, ch); w.show(); return QTest::qWaitForWindowExposed(&w); }
void feedBareOsc133(TerminalWidget &term, const QByteArray &cmd) {
    term.feedVtBytes("\x1b]133;A\x07$ \x1b]133;B\x07" + cmd + "\r\n\x1b]133;C\x07ok\r\n\x1b]133;D;0\x07");
}
WorkspacePreset makeSimplePreset(const QString &id, const QString &name, const QString &tabTitle = qs("Main")) {
    return WorkspacePreset{id, name, 0, {WorkspaceTabSpec{tabTitle, false, {}}}};
}
WorkspaceSplitNode makePaneNode(const QString &lbl, const QString &cwd, const QString &shId, bool act) {
    WorkspaceSplitNode n; n.pane = {lbl, cwd, shId, {}, {}, act}; return n;
}
WorkspacePreset makeFullstackPreset(const QString &d1, const QString &d2, const QString &shId) {
    WorkspaceTabSpec t1{qs("Backend"), false, {}};
    t1.root.type = WorkspaceSplitNode::Type::Split; t1.root.orientation = Qt::Horizontal; t1.root.ratios = {0.35, 0.65};
    t1.root.children = {makePaneNode(qs("API"), d1, shId, true), makePaneNode(qs("Logs"), d2, shId, false)};
    WorkspaceTabSpec t2{qs("Workers"), false, {}};
    t2.root.type = WorkspaceSplitNode::Type::Split; t2.root.orientation = Qt::Vertical; t2.root.ratios = {0.5, 0.5};
    t2.root.children = {makePaneNode(qs("Queue"), d1, shId, true), makePaneNode(qs("Metrics"), d2, shId, false)};
    return WorkspacePreset{qs("fullstack"), qs("Fullstack"), 1, {t1, t2}};
}

} // namespace

class WorkspaceUiTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() { QVERIFY(m_iso.activate()); }
    void cleanupTestCase() { m_iso.restore(); }
    void testSetupButtonChromeEmptyPopulatedMenusAndModalShortcutYield();
    void testPresetLaunchSplitsFallbackCaptureAndHistoryNonRegression();
    void testSavedCommandsDialogValidationAndMultiWindowSync();
    void testDialogSelectionDraftPreservationAndProfileChanges();
    void testOverlayGeometryDisjointnessAndNarrowThreshold();
    void testOverlayEasyCommandsMenuRowHoverSaveAndThreeRepeatToast();
    void testSuggestionToastSaveFailureAndFatalConfigBannerPreservation();

private:
    GhosttyUnionTest::ShellTestIsolation m_iso;
};

void WorkspaceUiTest::testSetupButtonChromeEmptyPopulatedMenusAndModalShortcutYield() {
    QVERIFY(QStandardPaths::isTestModeEnabled() && qEnvironmentVariable("GHOSTTY_UNION_HISTORY_DIR").startsWith(m_iso.rootPath()));
#ifndef Q_OS_WIN
    QVERIFY(QDir::cleanPath(qEnvironmentVariable("HOME")) == QDir::cleanPath(m_iso.homePath()) && QDir::cleanPath(qEnvironmentVariable("ZDOTDIR")) == QDir::cleanPath(m_iso.homePath()));
#endif
    QTemporaryDir dir; QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(qs("workspaces.json")));
    MainWindow win(dir.path(), nullptr, std::nullopt, std::nullopt, nullptr, {}, {}, nullptr, &reg);
    QVERIFY(exposeWidget(win));

    auto *plusBtn = byName<QToolButton>(&win, "newTabButton"), *dropBtn = byName<QToolButton>(&win, "shellProfileMenuButton"), *setupBtn = byName<QToolButton>(&win, "workspaceSetupButton");
    QVERIFY(plusBtn && dropBtn && setupBtn && setupBtn->size() == plusBtn->size() && setupBtn->size() == dropBtn->size());
    QVERIFY(setupBtn->geometry().top() == plusBtn->geometry().top() && !setupBtn->icon().isNull() && setupBtn->focusPolicy() == Qt::NoFocus);

    win.showWorkspaceSetupMenu();
    auto *emptyMenu = byName<QMenu>(&win, "workspaceSetupMenu");
    QVERIFY(emptyMenu != nullptr);
    auto *emptyAct = byName<QAction>(emptyMenu, "workspaceSetupEmptyAction"), *capAct = byName<QAction>(emptyMenu, "workspaceCaptureAction"), *manageAct = byName<QAction>(emptyMenu, "workspaceManagePresetsAction");
    QVERIFY(emptyAct && !emptyAct->isEnabled() && capAct && capAct->isEnabled() && manageAct && manageAct->isEnabled());
    emptyMenu->close(); QCoreApplication::processEvents();

    QVERIFY(reg.upsertPreset(makeSimplePreset(qs("backend"), qs("Backend Dev"))) && reg.upsertPreset(makeSimplePreset(qs("ops"), qs("Ops Triage"), qs("Ops"))));
    win.showWorkspaceSetupMenu();
    auto *popMenu = byName<QMenu>(&win, "workspaceSetupMenu");
    QVERIFY(popMenu != nullptr);
    QStringList texts;
    for (QAction *a : popMenu->actions()) texts.append(a->text());
    QVERIFY(texts.contains(qs("Backend Dev")) && texts.contains(qs("Ops Triage")) && byName<QMenu>(popMenu, "workspaceLaunchNewWindowMenu"));
    popMenu->close(); QCoreApplication::processEvents();

    win.openWorkspaceSetupDialog(false);
    QVERIFY(win.isAnyModalVisible() && win.shouldYieldShortcutDispatch());
    win.showWorkspaceSetupMenu();
    QVERIFY(byName<QMenu>(&win, "workspaceSetupMenu") == nullptr);
    auto *setupModal = byName<WorkspaceSetupDialog>(&win, "workspaceSetupModal");
    QVERIFY(setupModal && setupModal->isVisible());
    setupModal->dismiss();
    QVERIFY(!win.isAnyModalVisible());
}

void WorkspaceUiTest::testPresetLaunchSplitsFallbackCaptureAndHistoryNonRegression() {
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString d1 = dir.filePath(qs("api")), d2 = dir.filePath(qs("logs"));
    QVERIFY(QDir().mkpath(d1) && QDir().mkpath(d2));
    const QString sessPath = dir.filePath(qs("session.json"));
    const QByteArray prevSess = qgetenv("GHOSTTY_UNION_SESSION_PATH"), prevHist = qgetenv("GHOSTTY_UNION_HISTORY_DIR");
    const bool hadSess = qEnvironmentVariableIsSet("GHOSTTY_UNION_SESSION_PATH"), hadHist = qEnvironmentVariableIsSet("GHOSTTY_UNION_HISTORY_DIR");
    const auto restoreEnv = qScopeGuard([&]() { if (hadSess) qputenv("GHOSTTY_UNION_SESSION_PATH", prevSess); else qunsetenv("GHOSTTY_UNION_SESSION_PATH"); if (hadHist) qputenv("GHOSTTY_UNION_HISTORY_DIR", prevHist); else qunsetenv("GHOSTTY_UNION_HISTORY_DIR"); });
    qputenv("GHOSTTY_UNION_SESSION_PATH", sessPath.toUtf8());
    qputenv("GHOSTTY_UNION_HISTORY_DIR", dir.filePath(qs("hist")).toUtf8());

    const auto catalog = GhosttyUnionShell::discoverProfiles(
        GhosttyUnionConfig::buildShellDiscoveryContext(*GhosttyUnionConfig::AppConfig::defaults()));
    WorkspaceRegistry reg(dir.filePath(qs("workspaces.json")));
    QVERIFY(reg.upsertPreset(makeFullstackPreset(d1, d2, catalog.defaultProfileId)));

    MainWindow win(d1, nullptr, std::nullopt, std::nullopt, nullptr, {}, {}, nullptr, &reg);
    QVERIFY(exposeWidget(win));
    auto *tabs = win.findChild<QTabWidget *>();
    QVERIFY(tabs != nullptr);
    const int initialTabs = tabs->count();

    bool missingOk = true;
    const QString rejectLog = captureStderr([&]() { missingOk = win.launchWorkspacePreset(qs("does-not-exist")); });
    QVERIFY(!missingOk && rejectLog.contains(qs("event_name=workspace.preset.launch_rejected")));
    QCOMPARE(tabs->count(), initialTabs);

    QVERIFY(win.saveSessionLayout(false, sessPath));
    QFile sf(sessPath);
    QVERIFY(sf.open(QIODevice::ReadOnly));
    const QByteArray sessBefore = sf.readAll();
    sf.close();

    QVERIFY(win.launchWorkspacePreset(qs("fullstack")));
    QCOMPARE(tabs->count(), initialTabs + 2);
    auto *tab1 = qobject_cast<TerminalTabPane *>(tabs->widget(initialTabs));
    auto *tab2 = qobject_cast<TerminalTabPane *>(tabs->widget(initialTabs + 1));
    QVERIFY(tab1 && tab2 && tab1->terminalCount() == 2 && tab2->terminalCount() == 2);
    const QList<TerminalWidget *> t1Terms = tab1->terminals();
    QCOMPARE(t1Terms[0]->presetId(), qs("fullstack"));
    QCOMPARE(t1Terms[0]->paneLabel(), qs("API"));
    QCOMPARE(t1Terms[1]->paneLabel(), qs("Logs"));
    QVERIFY(t1Terms[0]->paneId() != t1Terms[1]->paneId());

    QVERIFY(win.launchWorkspacePreset(qs("fullstack")));
    auto *tab1Again = qobject_cast<TerminalTabPane *>(tabs->widget(initialTabs + 2));
    QVERIFY(tab1Again != nullptr);
    QSet<QString> ids;
    for (TerminalWidget *t : t1Terms) ids.insert(t->paneId());
    for (TerminalWidget *t : tab1Again->terminals()) { QVERIFY(!ids.contains(t->paneId())); ids.insert(t->paneId()); }
    QVERIFY(sf.open(QIODevice::ReadOnly));
    QCOMPARE(sf.readAll(), sessBefore);
    sf.close();

    WorkspacePreset stale = makeSimplePreset(qs("stale"), qs("Stale Project"), qs("Broken"));
    stale.tabs[0].root.pane.shellProfileId = qs("missing-shell-id");
    stale.tabs[0].root.pane.cwd = dir.filePath(qs("deleted-dir-xyz"));
    QVERIFY(reg.upsertPreset(stale));
    bool staleOk = false;
    const QString fbLog = captureStderr([&]() { staleOk = win.launchWorkspacePreset(qs("stale")); });
    QVERIFY(staleOk && fbLog.contains(qs("event_name=workspace.preset.launch_fallback")));
    QVERIFY(win.configBanner()->isVisible() && win.configBanner()->summaryText().contains(qs("fallbacks"), Qt::CaseInsensitive));

    const int winsBefore = MainWindow::openWindows().size();
    QVERIFY(win.launchWorkspacePreset(qs("stale"), /*openInNewWindow=*/true));
    QCOMPARE(MainWindow::openWindows().size(), winsBefore + 1);
    MainWindow *launchedWin = nullptr;
    for (MainWindow *w : MainWindow::openWindows()) if (w && w != &win) { launchedWin = w; break; }
    QVERIFY(launchedWin && QTest::qWaitForWindowExposed(launchedWin) && launchedWin->configBanner()->isVisible());
    launchedWin->close();
    QCoreApplication::processEvents();
}

void WorkspaceUiTest::testSavedCommandsDialogValidationAndMultiWindowSync() {
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString wsPath = dir.filePath(qs("workspaces.json"));
    WorkspaceRegistry reg1(wsPath), reg2(wsPath);
    MainWindow win1(dir.path(), nullptr, std::nullopt, std::nullopt, nullptr, {}, {}, nullptr, &reg1);
    {
        MainWindow win2(dir.path(), nullptr, std::nullopt, std::nullopt, nullptr, {}, {}, nullptr, &reg2);
        QVERIFY(exposeWidget(win2));
        win2.openSavedCommandsDialog();
        QVERIFY(win2.isAnyModalVisible() && win2.shouldYieldShortcutDispatch());
        auto *dlg = byName<SavedCommandsDialog>(&win2, "savedCommandsModal");
        auto *cmdEdit = byName<QLineEdit>(dlg, "savedCmdTextEdit");
        auto *lblEdit = byName<QLineEdit>(dlg, "savedCmdLabelEdit");
        auto *saveBtn = byName<QPushButton>(dlg, "savedCmdSaveButton");
        auto *errLbl = byName<QLabel>(dlg, "savedCmdErrorLabel");
        QVERIFY(dlg && dlg->isVisible() && cmdEdit && lblEdit && saveBtn && errLbl);

        cmdEdit->setText(qs("bad\ncmd"));
        saveBtn->click();
        QVERIFY(dlg->isVisible() && errLbl->isVisible() && reg2.commands().isEmpty());

        cmdEdit->setText(qs("  just deploy-check  "));
        saveBtn->click();
        QCOMPARE(reg2.commands().size(), 1);
        lblEdit->setText(qs("Deploy Check"));
        saveBtn->click();
        QCOMPARE(reg2.commands().size(), 1);
        QCOMPARE(reg2.commands()[0].label, qs("Deploy Check"));
        dlg->dismiss();
    }
    QTRY_VERIFY_WITH_TIMEOUT(reg1.isCommandSaved(qs("just deploy-check")), 2000);
}

void WorkspaceUiTest::testDialogSelectionDraftPreservationAndProfileChanges() {
    QTemporaryDir dir; QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(qs("workspaces.json")));
    QVERIFY(reg.upsertCommand({{}, qs("First"), qs("git status"), CommandScope::Global, {}, {}, 0}));
    WorkspacePreset unknownP = makeSimplePreset(qs("unk-id"), qs("Unknown Shell"));
    unknownP.tabs[0].root.pane.shellProfileId = qs("custom:missing-shell");
    QVERIFY(reg.upsertPreset(unknownP));

    MainWindow win(dir.path(), nullptr, std::nullopt, std::nullopt, nullptr, {}, {}, nullptr, &reg);
    QVERIFY(exposeWidget(win));

    win.openSavedCommandsDialog();
    auto *cmdDlg = byName<SavedCommandsDialog>(&win, "savedCommandsModal");
    auto *cmdList = byName<QListWidget>(cmdDlg, "savedCommandsList");
    auto *cmdNew = byName<QPushButton>(cmdDlg, "savedCmdNewButton"), *cmdDel = byName<QPushButton>(cmdDlg, "savedCmdDeleteButton");
    auto *cmdEdit = byName<QLineEdit>(cmdDlg, "savedCmdTextEdit");
    QVERIFY(cmdDlg && cmdList && cmdNew && cmdDel && cmdEdit);
    cmdNew->click();
    QVERIFY(cmdList->currentRow() == -1 && !cmdDel->isEnabled() && cmdEdit->text().isEmpty());
    QTest::mouseClick(cmdList->viewport(), Qt::LeftButton, Qt::NoModifier, cmdList->visualItemRect(cmdList->item(0)).center());
    QVERIFY(cmdEdit->text() == qs("git status") && cmdDel->isEnabled());
    cmdNew->click(); QVERIFY(!cmdDel->isEnabled()); cmdDel->click();
    QCOMPARE(reg.commands().size(), 1);
    cmdDlg->dismiss();

    win.openWorkspaceSetupDialog(false);
    auto *wsDlg = byName<WorkspaceSetupDialog>(&win, "workspaceSetupModal");
    auto *pList = byName<QListWidget>(wsDlg, "workspacePresetList");
    auto *pNew = byName<QPushButton>(wsDlg, "workspaceNewPresetButton"), *pDel = byName<QPushButton>(wsDlg, "workspaceDeletePresetButton");
    auto *pLaunch = byName<QPushButton>(wsDlg, "workspaceLaunchPresetButton"), *pSave = byName<QPushButton>(wsDlg, "workspaceSavePresetButton");
    auto *pName = byName<QLineEdit>(wsDlg, "workspacePresetNameEdit"); auto *pProf = byName<QComboBox>(wsDlg, "workspacePaneProfileCombo");
    QVERIFY(wsDlg && pList && pNew && pDel && pLaunch && pName && pSave && pProf);

    pNew->click();
    QVERIFY(pList->currentRow() == -1 && !pLaunch->isEnabled() && !pDel->isEnabled());
    QTest::mouseClick(pList->viewport(), Qt::LeftButton, Qt::NoModifier, pList->visualItemRect(pList->item(0)).center());
    QVERIFY(pName->text() == qs("Unknown Shell") && pDel->isEnabled());

    pName->selectAll(); QTest::keyClicks(pName, qs("Renamed Unknown")); pSave->click();
    const auto savedUnk = reg.presetById(qs("unk-id"));
    QVERIFY(savedUnk && savedUnk->name == qs("Renamed Unknown") &&
            savedUnk->tabs[0].root.pane.shellProfileId == qs("custom:missing-shell"));

    pNew->click(); pDel->click(); QCOMPARE(reg.presets().size(), 1);
    pName->clear(); QTest::keyClicks(pName, qs("Unsaved Draft"));
    QVERIFY(reg.upsertCommand({{}, {}, qs("echo ping"), CommandScope::Global, {}, {}, 0}));
    QCOMPARE(pName->text(), qs("Unsaved Draft"));
    wsDlg->dismiss();

    WorkspacePreset adhoc = makeSimplePreset(qs("adhoc-id"), qs("Adhoc"), qs("T1"));
    adhoc.tabs[0].root.pane.shellProgram = qs("/usr/local/bin/custom-shell");
    adhoc.tabs[0].root.pane.shellArgs = {qs("-l")};
    const auto catalog = GhosttyUnionShell::discoverProfiles(
        GhosttyUnionConfig::buildShellDiscoveryContext(*GhosttyUnionConfig::AppConfig::defaults()));
    wsDlg->open(catalog, adhoc);
    pProf->setCurrentIndex(0);
    pSave->click();
    const auto savedAdhoc = reg.presetById(qs("adhoc-id"));
    QVERIFY(savedAdhoc && savedAdhoc->tabs[0].root.pane.shellProfileId.isEmpty() &&
            savedAdhoc->tabs[0].root.pane.shellProgram.isEmpty() && savedAdhoc->tabs[0].root.pane.shellArgs.isEmpty());
    wsDlg->dismiss();
}

void WorkspaceUiTest::testOverlayGeometryDisjointnessAndNarrowThreshold() {
    TerminalWidget term(QDir::tempPath(), nullptr, /*startShell=*/false);
    term.setSplitRearrangeable(true);
    QVERIFY(exposeWidget(term, 320, 260));

    QToolButton *easyBtn = term.commandOverlay() ? term.commandOverlay()->easyCommandsButton() : nullptr;
    QVERIFY(easyBtn && easyBtn->isVisible());
    const QRect gripHit(term.width() / 2 - 28, 0, 56, 14);
    const QRect scrollZone(term.width() - PaneCommandOverlay::kScrollbarHitWidth, 0, PaneCommandOverlay::kScrollbarHitWidth, term.height());
    QVERIFY(!easyBtn->geometry().intersects(gripHit) && !easyBtn->geometry().intersects(scrollZone));

    term.resize(PaneCommandOverlay::kMinPaneWidthForButton, 260);
    QCoreApplication::processEvents();
    QVERIFY(easyBtn->isVisible() && !easyBtn->geometry().intersects(QRect(term.width() / 2 - 28, 0, 56, 14)));
    term.resize(PaneCommandOverlay::kMinPaneWidthForButton - 1, 260);
    QCoreApplication::processEvents();
    QVERIFY(!easyBtn->isVisible());
}

void WorkspaceUiTest::testOverlayEasyCommandsMenuRowHoverSaveAndThreeRepeatToast() {
    QTemporaryDir dir; QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(qs("workspaces.json")));
    QVERIFY(reg.upsertPreset(makeSimplePreset(qs("backend-dev"), qs("Backend Dev"), qs("T"))));
    QVERIFY(reg.upsertCommand({{}, {}, qs("git log --oneline -n 10"), CommandScope::Global, {}, {}, 0}));
    QVERIFY(reg.upsertCommand({{}, {}, qs("kubectl get pods"), CommandScope::Preset, qs("backend-dev"), {}, 0}));
    QVERIFY(reg.upsertCommand({{}, {}, qs("cargo run --bin api"), CommandScope::Pane, qs("backend-dev"), qs("API"), 0}));

    TerminalWidget termApi(dir.path(), nullptr, /*startShell=*/false);
    termApi.setWorkspaceRegistry(&reg);
    termApi.setPresetMetadata(qs("backend-dev"), qs("API"));
    QVERIFY(exposeWidget(termApi, 640, 360));
    termApi.setFocus();

    QByteArray ptyBytes;
    termApi.setPtyOutputSpyForTesting([&](const QByteArray &b) { ptyBytes.append(b); });
    termApi.commandOverlay()->openEasyCommandsMenu();
    auto *menuApi = byName<QMenu>(&termApi, "paneEasyCommandsMenu");
    QVERIFY(menuApi != nullptr);
    QAction *apiAct = nullptr;
    for (QAction *a : menuApi->actions()) if (a->data().toString() == qs("cargo run --bin api")) apiAct = a;
    QVERIFY(apiAct != nullptr);
    apiAct->trigger();
    QCOMPARE(ptyBytes, QByteArray("cargo run --bin api"));
    menuApi->close();

    TerminalWidget termLogs(dir.path(), nullptr, /*startShell=*/false);
    termLogs.resize(640, 360);
    termLogs.setWorkspaceRegistry(&reg);
    termLogs.setPresetMetadata(qs("backend-dev"), qs("Logs"));
    termLogs.commandOverlay()->openEasyCommandsMenu();
    auto *menuLogs = byName<QMenu>(&termLogs, "paneEasyCommandsMenu");
    QVERIFY(menuLogs != nullptr);
    for (QAction *a : menuLogs->actions()) QVERIFY(a->data().toString() != qs("cargo run --bin api"));
    menuLogs->close();

    feedBareOsc133(termApi, "cargo build --release");
    const QPointF row0Pt(20.0, termApi.activeViewportOffset().y() + 4.0);
    auto hoverRow0 = [&]() {
        QMouseEvent ev(QEvent::MouseMove, row0Pt, termApi.mapToGlobal(row0Pt), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&termApi, &ev);
    };
    hoverRow0();
    QToolButton *rowBtn = termApi.commandOverlay()->rowSaveButton();
    QVERIFY(rowBtn && rowBtn->isVisible() && rowBtn->text() == qs("+ Save"));
    QVERIFY(!rowBtn->geometry().intersects(termApi.commandOverlay()->easyCommandsButton()->geometry()));
    termApi.feedVtBytes("\x1b[?1049h"); QVERIFY(!rowBtn->isVisible());
    termApi.feedVtBytes("\x1b[?1049l"); hoverRow0(); QVERIFY(rowBtn->isVisible());
    termApi.feedVtBytes("\x1b[?1000h"); QVERIFY(!rowBtn->isVisible());
    termApi.feedVtBytes("\x1b[?1000l"); hoverRow0(); QVERIFY(rowBtn->isVisible());

    rowBtn->click();
    QVERIFY(reg.isCommandSaved(qs("cargo build --release")) && rowBtn->text() == qs("Saved"));
    QCOMPARE(rowBtn->focusPolicy(), Qt::NoFocus);
    QMouseEvent pressEv(QEvent::MouseButtonPress, row0Pt, termApi.mapToGlobal(row0Pt), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&termApi, &pressEv);
    QVERIFY(!rowBtn->isVisible());

    for (int i = 0; i < 3; ++i) feedBareOsc133(termApi, "pytest -q");
    QWidget *toast = termApi.commandOverlay()->suggestionToast();
    QVERIFY(toast && toast->isVisible() && toast->focusPolicy() == Qt::NoFocus && toast->y() > termApi.height() / 2);
    QByteArray newlines;
    for (int i = 0; i < 30; ++i) newlines.append("\r\n");
    termApi.feedVtBytes(newlines);
    QVERIFY(toast->isVisible() && toast->y() < termApi.height() / 2);
    byName<QPushButton>(toast, "suggestionToastSaveButton")->click();
    QVERIFY(!toast->isVisible() && reg.isCommandSaved(qs("pytest -q")));

    for (int i = 0; i < 3; ++i) feedBareOsc133(termApi, "make lint");
    QVERIFY(toast->isVisible());
    byName<QPushButton>(toast, "suggestionToastDismissButton")->click();
    QVERIFY(!toast->isVisible() && !reg.isCommandSaved(qs("make lint")));
    feedBareOsc133(termApi, "make lint");
    QVERIFY(!toast->isVisible());
}

void WorkspaceUiTest::testSuggestionToastSaveFailureAndFatalConfigBannerPreservation() {
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString blockerFile = dir.filePath(qs("not-a-dir"));
    { QFile f(blockerFile); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write("block"), qint64(5)); }
    WorkspaceRegistry unwritableReg(blockerFile + qs("/workspaces.json"));
    TerminalWidget term(dir.path(), nullptr, /*startShell=*/false);
    term.setWorkspaceRegistry(&unwritableReg);
    QVERIFY(exposeWidget(term, 640, 360));
    for (int i = 0; i < 3; ++i) feedBareOsc133(term, "npm run build");
    QWidget *toast = term.commandOverlay()->suggestionToast();
    auto *saveBtn = byName<QPushButton>(toast, "suggestionToastSaveButton");
    auto *errLbl = byName<QLabel>(toast, "suggestionToastError");
    QVERIFY(toast && toast->isVisible() && saveBtn && errLbl);
    const QString failLog = captureStderr([&]() { saveBtn->click(); });
    QVERIFY(failLog.contains(qs("event_name=workspace.suggestion.save_failed")));
    QVERIFY(toast->isVisible() && errLbl->isVisible() && !unwritableReg.isCommandSaved(qs("npm run build")));

    ConfigBannerWidget banner;
    GhosttyUnionConfig::ConfigDiagnostic fatal{
        GhosttyUnionConfig::DiagnosticSeverity::Error, qs("syntax_error"), qs("Fatal TOML syntax error"), 1, {}};
    banner.setDiagnostics(dir.filePath(qs("config.toml")), {fatal});
    QVERIFY(banner.isVisible());
    banner.showInfoNotice(qs("Workspace fallback notice"));
    QCOMPARE(banner.highestSeverity(), GhosttyUnionConfig::DiagnosticSeverity::Error);
    QVERIFY(banner.summaryText().contains(qs("Fatal TOML")));
}

QTEST_MAIN(WorkspaceUiTest)
#include "workspace_ui_test.moc"
