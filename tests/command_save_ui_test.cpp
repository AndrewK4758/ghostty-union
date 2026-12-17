#include "CommandFilter.h"
#include "CommandTracker.h"
#include "PaneCommandOverlay.h"
#include "TerminalWidget.h"
#include "TestShellIsolation.h"
#include "TestStderrCapture.h"
#include "WorkspaceModel.h"
#include "WorkspaceRegistry.h"

#include <QtCore>
#include <QtGui>
#include <QtTest/QtTest>
#include <QtWidgets>

using namespace GhosttyUnionWorkspace;
using GhosttyUnionTest::captureStderr;

namespace {

inline QString qs(const char *s) { return QString::fromUtf8(s); }
template <typename T> T *byName(const QObject *root, const char *name) {
    return root ? root->findChild<T *>(QLatin1String(name)) : nullptr;
}
bool exposeWidget(QWidget &w, int cw = 720, int ch = 420) {
    w.resize(cw, ch); w.show(); return QTest::qWaitForWindowExposed(&w);
}
QPointF cellCenter(const TerminalWidget &term, int col, int row) {
    const QPoint off = term.activeViewportOffset();
    const QSize cs = term.cellSize();
    return QPointF(off.x() + (col + 0.5) * cs.width(), off.y() + (row + 0.5) * cs.height());
}
void sendMouse(TerminalWidget &term, QEvent::Type type, QPointF pos, Qt::MouseButton btn,
               Qt::MouseButtons btns, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    QMouseEvent ev(type, pos, term.mapToGlobal(pos), btn, btns, mods);
    QCoreApplication::sendEvent(&term, &ev);
}
void dragSelect(TerminalWidget &term, QPointF from, QPointF to, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    sendMouse(term, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, mods);
    sendMouse(term, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, mods);
    sendMouse(term, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, mods);
    QCoreApplication::processEvents();
}
QMenu *openContextMenu(TerminalWidget &term, QPointF pos) {
    sendMouse(term, QEvent::MouseButtonPress, pos, Qt::RightButton, Qt::RightButton);
    QCoreApplication::processEvents();
    return byName<QMenu>(&term, "terminalContextMenu");
}
void closeMenu(QMenu *menu) {
    if (!menu) return;
    menu->close();
    QCoreApplication::processEvents();
}

} // namespace

class CommandSaveUiTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() { QVERIFY(m_iso.activate()); }
    void cleanupTestCase() { m_iso.restore(); }
    void testIsolationAndSelectionValidatorContract();
    void testEasyCommandsSaveLastCommandFocusFreeAndFailure();
    void testRightClickSelectionSaveAltScreenAndInvalidRejections();
    void testRightClickLargeScrollbackSpanAndReverseWrappedSelection();
    void testRightClickTrackedRowAltScreenAndIdleCompactMenuParity();
    void testConcurrentRegistryStaleLockAndCrossWindowReload();

private:
    GhosttyUnionTest::ShellTestIsolation m_iso;
};

void CommandSaveUiTest::testIsolationAndSelectionValidatorContract() {
    QVERIFY(QStandardPaths::isTestModeEnabled());
    QVERIFY(qEnvironmentVariable("GHOSTTY_UNION_HISTORY_DIR").startsWith(m_iso.rootPath()));
    QVERIFY(qEnvironmentVariable("GHOSTTY_UNION_WORKSPACES_PATH").startsWith(m_iso.rootPath()));
    QVERIFY(!qEnvironmentVariableIsSet("GHOSTTY_UNION_NO_OSC133"));
#ifndef Q_OS_WIN
    QCOMPARE(QDir::cleanPath(qEnvironmentVariable("HOME")), QDir::cleanPath(m_iso.homePath()));
    QCOMPARE(QDir::cleanPath(qEnvironmentVariable("ZDOTDIR")), QDir::cleanPath(m_iso.homePath()));
#endif

    bool sensitive = false;
    const auto ok = validateSelectionForQuickSave(qs("  ssh prod-db 'pg_stat'  "), &sensitive);
    QVERIFY(ok.valid && !sensitive && ok.normalized == qs("ssh prod-db 'pg_stat'"));
    QVERIFY(!validateSelectionForQuickSave(qs("   "), &sensitive).valid && !sensitive);
    QVERIFY(!validateSelectionForQuickSave(qs("echo a\necho b"), &sensitive).valid && !sensitive);
    QVERIFY(!validateSelectionForQuickSave(qs("echo\tbad"), &sensitive).valid && !sensitive);
    QVERIFY(!validateSelectionForQuickSave(qs("echo \x1b[31m"), &sensitive).valid && !sensitive);
    QVERIFY(!validateSelectionForQuickSave(QString(kMaxCommandLength + 1, QLatin1Char('a')), &sensitive).valid && !sensitive);
    QVERIFY(!validateSelectionForQuickSave(qs("export API_KEY=supersecret123"), &sensitive).valid && sensitive);
    QVERIFY(!validateSelectionForQuickSave(qs("$env:API_KEY = 'supersecret123'"), &sensitive).valid && sensitive);
    QVERIFY(!validateSelectionForQuickSave(qs("$env:TOKEN=secret"), &sensitive).valid && sensitive);
    QVERIFY(!validateSelectionForQuickSave(qs("$password = 'supersecret123'"), &sensitive).valid && sensitive);
    QVERIFY(!validateSelectionForQuickSave(qs("curl -u user:pass https://x"), &sensitive).valid && sensitive);
    QVERIFY(!validateSelectionForQuickSave(qs("gh auth login ghp_1234567890abcdef"), &sensitive).valid && sensitive);
}

void CommandSaveUiTest::testEasyCommandsSaveLastCommandFocusFreeAndFailure() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString wsPath = dir.filePath(qs("workspaces.json"));
    WorkspaceRegistry reg(wsPath);
    TerminalWidget term(dir.path(), nullptr, /*startShell=*/false);
    term.setWorkspaceRegistry(&reg);
    QVERIFY(exposeWidget(term));
    term.setFocus();
    QCoreApplication::processEvents();
    QVERIFY(term.hasFocus());

    // Fresh pane with no tracked commands omits Save Last Command.
    term.commandOverlay()->openEasyCommandsMenu();
    auto *freshMenu = byName<QMenu>(&term, "paneEasyCommandsMenu");
    QVERIFY(freshMenu != nullptr);
    QVERIFY(byName<QAction>(freshMenu, "easyCommandsSaveLastAction") == nullptr);
    closeMenu(freshMenu);

    // Execute command with '&' mnemonic -> top Save Last Command action + separator.
    const QString cmd = qs("docker compose logs -f api & tail");
    term.feedVtBytes("\x1b]133;A\007$ \x1b]133;B\007docker compose logs -f api & tail\r\n"
                     "\x1b]133;C;cmdline_url=docker%20compose%20logs%20-f%20api%20%26%20tail\007ok\r\n\x1b]133;D;0\007");
    term.commandOverlay()->openEasyCommandsMenu();
    auto *menu1 = byName<QMenu>(&term, "paneEasyCommandsMenu");
    QVERIFY(menu1 != nullptr);
    const QList<QAction *> acts1 = menu1->actions();
    QVERIFY(acts1.size() >= 2 && acts1.at(1)->isSeparator());
    auto *saveLast = byName<QAction>(menu1, "easyCommandsSaveLastAction");
    QVERIFY(saveLast != nullptr && saveLast == acts1.at(0));
    QVERIFY(saveLast->text().startsWith(qs("Save Last Command — ")) && saveLast->text().contains(qs("&&")));
    QVERIFY(saveLast->data().toString() == cmd && saveLast->toolTip().contains(qs("docker")) && saveLast->toolTip().contains(qs("&amp;")));
    saveLast->trigger();
    closeMenu(menu1);

    QVERIFY(reg.isCommandSaved(cmd, term.presetId(), term.paneLabel()));
    QVERIFY(term.hasFocus());
#ifndef Q_OS_WIN
    const auto perms = QFileInfo(wsPath).permissions();
    QVERIFY(!(perms & (QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ReadOther | QFileDevice::WriteOther)));
#endif

    // Re-opening Easy Commands menu omits Save Last Command because already saved.
    term.commandOverlay()->openEasyCommandsMenu();
    auto *menu2 = byName<QMenu>(&term, "paneEasyCommandsMenu");
    QVERIFY(menu2 && byName<QAction>(menu2, "easyCommandsSaveLastAction") == nullptr);
    closeMenu(menu2);

    // After session reset, Save Last Command is omitted.
    term.commandTracker()->resetSessionTracking();
    term.commandOverlay()->openEasyCommandsMenu();
    auto *menu3 = byName<QMenu>(&term, "paneEasyCommandsMenu");
    QVERIFY(menu3 && byName<QAction>(menu3, "easyCommandsSaveLastAction") == nullptr);
    closeMenu(menu3);

    // Unwritable destination emits commandInsertionBlocked and DELTA_AUDIT_GAP without marking saved.
    const QString badDir = dir.filePath(qs("blocked-dir"));
    QVERIFY(QDir().mkpath(badDir));
    WorkspaceRegistry badReg(badDir); // path is a directory -> QSaveFile commit fails
    term.setWorkspaceRegistry(&badReg);
    term.feedVtBytes("\x1b]133;C;cmdline_url=just%20deploy-staging\007\x1b]133;D;0\007");
    QSignalSpy blockedSpy(&term, &TerminalWidget::commandInsertionBlocked);
    term.commandOverlay()->openEasyCommandsMenu();
    auto *failMenu = byName<QMenu>(&term, "paneEasyCommandsMenu");
    auto *failAct = byName<QAction>(failMenu, "easyCommandsSaveLastAction");
    QVERIFY(failAct != nullptr);
    const QString failLog = captureStderr([&]() { failAct->trigger(); });
    closeMenu(failMenu);
    QCOMPARE(blockedSpy.count(), 1);
    QVERIFY(failLog.contains(qs("seam_type=DELTA_AUDIT_GAP")) &&
            failLog.contains(qs("event_name=workspace.suggestion.save_failed")) &&
            failLog.contains(qs("reason=store_write_failed")) && !failLog.contains(qs("deploy-staging")));
    QVERIFY(!badReg.isCommandSaved(qs("just deploy-staging"), term.presetId(), term.paneLabel()));
}

void CommandSaveUiTest::testRightClickSelectionSaveAltScreenAndInvalidRejections() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(qs("workspaces.json")));
    TerminalWidget term(dir.path(), nullptr, /*startShell=*/false);
    term.setWorkspaceRegistry(&reg);
    QVERIFY(exposeWidget(term));
    term.setFocus();
    QCoreApplication::processEvents();

    // Plain output without OSC 133 AND alternate screen (tmux-style).
    term.feedVtBytes("\x1b[?1049h  ssh prod-db 'pg_stat'  \r\n");
    dragSelect(term, cellCenter(term, 0, 0), cellCenter(term, 26, 0));
    QMenu *m1 = nullptr;
    const QString log1 = captureStderr([&]() { m1 = openContextMenu(term, cellCenter(term, 5, 0)); });
    QVERIFY(m1 != nullptr);
    auto *selAct = byName<QAction>(m1, "terminalSaveSelectionAction");
    QVERIFY(selAct && selAct->isEnabled() && selAct->text() == qs("Save Selection to Common Commands"));
    QVERIFY(byName<QAction>(m1, "terminalSaveTrackedCommandAction") == nullptr);
    QVERIFY(log1.contains(qs("seam_type=RULE_DIVERGENCE")) && log1.contains(qs("event_name=workspace.selection.save_decision")) &&
            log1.contains(qs("branch_taken=eligible_unsaved")) && !log1.contains(qs("pg_stat")));
    selAct->trigger();
    closeMenu(m1);
    QVERIFY(reg.isCommandSaved(qs("ssh prod-db 'pg_stat'"), term.presetId(), term.paneLabel()));
    QVERIFY(term.hasFocus());

    // Re-open with same selection active -> disabled "Selection Already Saved".
    QMenu *m2 = nullptr;
    const QString log2 = captureStderr([&]() { m2 = openContextMenu(term, cellCenter(term, 5, 0)); });
    auto *savedAct = byName<QAction>(m2, "terminalSaveSelectionAction");
    QVERIFY(savedAct && !savedAct->isEnabled() && savedAct->text() == qs("Selection Already Saved"));
    QVERIFY(log2.contains(qs("branch_taken=eligible_already_saved")));
    closeMenu(m2);

    // Return to primary screen with a tracked row on row 0; invalid selections must NOT fall through to tracked row.
    term.feedVtBytes("\x1b[?1049l\x1b[2J\x1b[H"
                     "\x1b]133;A\007$ \x1b]133;B\007echo ok\r\n\x1b]133;C;cmdline_url=echo%20ok\007"
                     "export API_KEY=supersecret123\r\nsecond line here\r\n\x1b]133;D;0\007");
    // 1. Secret selection -> zero save action, zero secret in menu/stderr.
    dragSelect(term, cellCenter(term, 0, 1), cellCenter(term, 29, 1));
    QMenu *ms = nullptr;
    const QString secLog = captureStderr([&]() { ms = openContextMenu(term, cellCenter(term, 3, 0)); });
    QVERIFY(ms && !byName<QAction>(ms, "terminalSaveSelectionAction") && !byName<QAction>(ms, "terminalSaveTrackedCommandAction"));
    for (QAction *a : ms->actions()) QVERIFY(!a->text().contains(qs("supersecret123")));
    QVERIFY(secLog.contains(qs("branch_taken=rejected_sensitive")) && !secLog.contains(qs("supersecret123")));
    closeMenu(ms);

    // 2. Multiline selection (distinct start col >6px from prior click) -> zero save action.
    dragSelect(term, cellCenter(term, 2, 1), cellCenter(term, 10, 2));
    QMenu *mm = nullptr;
    const QString multiLog = captureStderr([&]() { mm = openContextMenu(term, cellCenter(term, 3, 0)); });
    QVERIFY(mm && !byName<QAction>(mm, "terminalSaveSelectionAction") && !byName<QAction>(mm, "terminalSaveTrackedCommandAction"));
    QVERIFY(multiLog.contains(qs("branch_taken=rejected_invalid_or_multiline")));
    closeMenu(mm);

    // 3. Multi-row rectangular (Alt-drag, distinct start col >6px) -> rejected by O(1) pre-check.
    dragSelect(term, cellCenter(term, 5, 1), cellCenter(term, 10, 2), Qt::AltModifier);
    QMenu *mr = nullptr;
    const QString rectLog = captureStderr([&]() { mr = openContextMenu(term, cellCenter(term, 3, 0)); });
    QVERIFY(mr && !byName<QAction>(mr, "terminalSaveSelectionAction") && !byName<QAction>(mr, "terminalSaveTrackedCommandAction"));
    QVERIFY(rectLog.contains(qs("branch_taken=rejected_span_limit")));
    closeMenu(mr);

    // 4. Right-click selection save failure emits DELTA_AUDIT_GAP + commandInsertionBlocked.
    const QString badDir = dir.filePath(qs("unwritable-sel"));
    QVERIFY(QDir().mkpath(badDir));
    WorkspaceRegistry badReg(badDir);
    term.setWorkspaceRegistry(&badReg);
    dragSelect(term, cellCenter(term, 0, 2), cellCenter(term, 15, 2));
    QSignalSpy blockSpy(&term, &TerminalWidget::commandInsertionBlocked);
    QMenu *mf = openContextMenu(term, cellCenter(term, 2, 2));
    auto *failSelAct = byName<QAction>(mf, "terminalSaveSelectionAction");
    QVERIFY(failSelAct && failSelAct->isEnabled());
    const QString failSelLog = captureStderr([&]() { failSelAct->trigger(); });
    closeMenu(mf);
    QCOMPARE(blockSpy.count(), 1);
    QVERIFY(failSelLog.contains(qs("seam_type=DELTA_AUDIT_GAP")) && failSelLog.contains(qs("event_name=workspace.suggestion.save_failed")));
}

void CommandSaveUiTest::testRightClickLargeScrollbackSpanAndReverseWrappedSelection() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(qs("workspaces.json")));
    TerminalWidget term(dir.path(), nullptr, /*startShell=*/false);
    term.setWorkspaceRegistry(&reg);
    QVERIFY(exposeWidget(term, 520, 320));

    // 1. 200 lines of scrollback -> press at top, scroll down to bottom, drag, release -> O(1) span limit rejects.
    QByteArray lines;
    for (int i = 0; i < 200; ++i) lines.append("scrollback-row-" + QByteArray::number(i) + "\r\n");
    term.feedVtBytes(lines);
    for (int i = 0; i < 40 && term.scrollbarState().offset > 0; ++i) {
        term.executeTerminalAction(GhosttyUnionKeybinds::ActionId::ScrollPageUp);
    }
    QCOMPARE(term.scrollbarState().offset, static_cast<uint64_t>(0));
    sendMouse(term, QEvent::MouseButtonPress, cellCenter(term, 0, 0), Qt::LeftButton, Qt::LeftButton);
    for (int i = 0; i < 40; ++i) term.executeTerminalAction(GhosttyUnionKeybinds::ActionId::ScrollPageDown);
    sendMouse(term, QEvent::MouseMove, cellCenter(term, 10, 10), Qt::NoButton, Qt::LeftButton);
    sendMouse(term, QEvent::MouseButtonRelease, cellCenter(term, 10, 10), Qt::LeftButton, Qt::NoButton);
    QCoreApplication::processEvents();
    QMenu *mSpan = nullptr;
    const QString spanLog = captureStderr([&]() { mSpan = openContextMenu(term, cellCenter(term, 5, 5)); });
    QVERIFY(mSpan && !byName<QAction>(mSpan, "terminalSaveSelectionAction"));
    QVERIFY(spanLog.contains(qs("branch_taken=rejected_span_limit")));
    closeMenu(mSpan);

    // 2. Reverse-dragged soft-wrapped single logical line across 2 rows normalizes cleanly.
    term.resetTerminal();
    const QByteArray wrapped = "echo " + QByteArray(70, 'w');
    term.feedVtBytes(wrapped);
    dragSelect(term, cellCenter(term, 12, 1), cellCenter(term, 0, 0));
    QMenu *mWrap = openContextMenu(term, cellCenter(term, 2, 0));
    auto *wrapAct = byName<QAction>(mWrap, "terminalSaveSelectionAction");
    QVERIFY(wrapAct && wrapAct->isEnabled() && wrapAct->text() == qs("Save Selection to Common Commands"));
    wrapAct->trigger();
    closeMenu(mWrap);
    const auto savedWrap = reg.commands();
    QVERIFY(!savedWrap.isEmpty() && savedWrap.first().command.startsWith(qs("echo wwww")));
    QVERIFY(reg.isCommandSaved(savedWrap.first().command, term.presetId(), term.paneLabel()));
}

void CommandSaveUiTest::testRightClickTrackedRowAltScreenAndIdleCompactMenuParity() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString cfgPath = dir.filePath(qs("config.toml"));
    const QString sessPath = dir.filePath(qs("session.json"));
    QFile fCfg(cfgPath); QVERIFY(fCfg.open(QIODevice::WriteOnly)); fCfg.write("# untouched\n"); fCfg.close();
    QFile fSess(sessPath); QVERIFY(fSess.open(QIODevice::WriteOnly)); fSess.write("{}\n"); fSess.close();
    QFile fCfgRead(cfgPath); QVERIFY(fCfgRead.open(QIODevice::ReadOnly));
    const QByteArray cfgHash = QCryptographicHash::hash(fCfgRead.readAll(), QCryptographicHash::Sha256);
    fCfgRead.close();

    WorkspaceRegistry reg(dir.filePath(qs("workspaces.json")));
    TerminalWidget term(dir.path(), nullptr, /*startShell=*/false);
    term.setWorkspaceRegistry(&reg);
    QVERIFY(exposeWidget(term));

    // Idle right-click on empty whitespace preserves compact menu (zero save actions, zero extra separators).
    QMenu *idle = openContextMenu(term, cellCenter(term, 5, 5));
    QVERIFY(idle != nullptr);
    QVERIFY(!byName<QAction>(idle, "terminalSaveSelectionAction") && !byName<QAction>(idle, "terminalSaveTrackedCommandAction"));
    const QList<QAction *> idleActs = idle->actions();
    QVERIFY(idleActs.size() >= 4 && idleActs.at(0)->text().startsWith(qs("Copy")) &&
            idleActs.at(1)->text().startsWith(qs("Paste")) && idleActs.at(2)->isSeparator() &&
            idleActs.at(3)->text().startsWith(qs("Split Right")));
    closeMenu(idle);

    // Tracked OSC 133 command on row 0 without selection -> Save Command -> Already in Common Commands.
    term.feedVtBytes("\x1b]133;A\007$ \x1b]133;B\007just lint\r\n\x1b]133;C;cmdline_url=just%20lint\007ok\r\n\x1b]133;D;0\007");
    QMenu *mRow1 = openContextMenu(term, cellCenter(term, 4, 0));
    auto *rowAct1 = byName<QAction>(mRow1, "terminalSaveTrackedCommandAction");
    QVERIFY(rowAct1 && rowAct1->isEnabled() && rowAct1->text() == qs("Save Command to Common Commands"));
    rowAct1->trigger();
    closeMenu(mRow1);
    QVERIFY(reg.isCommandSaved(qs("just lint"), term.presetId(), term.paneLabel()));

    QMenu *mRow2 = openContextMenu(term, cellCenter(term, 4, 0));
    auto *rowAct2 = byName<QAction>(mRow2, "terminalSaveTrackedCommandAction");
    QVERIFY(rowAct2 && !rowAct2->isEnabled() && rowAct2->text() == qs("Already in Common Commands"));
    closeMenu(mRow2);

    // Alternate screen suppresses tracked-row save when no selection is active.
    term.feedVtBytes("\x1b[?1049h");
    QMenu *mAlt = openContextMenu(term, cellCenter(term, 4, 0));
    QVERIFY(mAlt && !byName<QAction>(mAlt, "terminalSaveTrackedCommandAction"));
    closeMenu(mAlt);

    QFile fCfgAfter(cfgPath); QVERIFY(fCfgAfter.open(QIODevice::ReadOnly));
    QCOMPARE(QCryptographicHash::hash(fCfgAfter.readAll(), QCryptographicHash::Sha256), cfgHash);
}

void CommandSaveUiTest::testConcurrentRegistryStaleLockAndCrossWindowReload() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString wsPath = dir.filePath(qs("workspaces.json"));
    WorkspaceRegistry regA(wsPath);
    WorkspaceRegistry regB(wsPath);
    TerminalWidget termA(dir.path(), nullptr, /*startShell=*/false);
    TerminalWidget termB(dir.path(), nullptr, /*startShell=*/false);
    termA.setWorkspaceRegistry(&regA);
    termB.setWorkspaceRegistry(&regB);
    QVERIFY(exposeWidget(termA) && exposeWidget(termB));

    // Pane A saves "just release" first; before regB's debounced watcher reloads, Pane B tries to save
    // the same command -> post-lock re-validation rejects cleanly without clobbering regA's entry.
    termA.feedVtBytes("\x1b]133;C;cmdline_url=just%20release\007\x1b]133;D;0\007");
    termB.feedVtBytes("\x1b]133;C;cmdline_url=just%20release\007\x1b]133;D;0\007");
    QVERIFY(termA.commandOverlay()->saveCommandToGlobal(qs("just release")));
    QSignalSpy blockSpyB(&termB, &TerminalWidget::commandInsertionBlocked);
    QString errB;
    QVERIFY(!termB.commandOverlay()->saveCommandToGlobal(qs("just release"), &errB));
    QVERIFY(!errB.isEmpty() && blockSpyB.count() == 1);

    // Cross-window watcher propagates saved state to regB -> Save Last Command disappears on termB.
    QTRY_VERIFY_WITH_TIMEOUT(regB.isCommandSaved(qs("just release"), termB.presetId(), termB.paneLabel()), 2000);
    termB.commandOverlay()->openEasyCommandsMenu();
    auto *menuB = byName<QMenu>(&termB, "paneEasyCommandsMenu");
    QVERIFY(menuB && byName<QAction>(menuB, "easyCommandsSaveLastAction") == nullptr);
    closeMenu(menuB);
}

QTEST_MAIN(CommandSaveUiTest)
#include "command_save_ui_test.moc"
