#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>
#include <QtTest>
#include <algorithm>

#include "MainWindow.h"
#include "ShellProfile.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "TestShellIsolation.h"
#include "TestStderrCapture.h"
#include "WorkspaceLayoutCanvas.h"
#include "WorkspaceModel.h"
#include "WorkspaceRegistry.h"
#include "WorkspaceSetupDialog.h"
#include "WorkspaceStore.h"
#include "WorkspaceTabStrip.h"
#include "WorkspaceTreeOps.h"

using namespace GhosttyUnionWorkspace;
using GhosttyUnionTest::ShellTestIsolation;
using GhosttyUnionTest::captureStderr;

namespace {

template <typename T>
T *byName(QObject *root, const char *name) { return root->findChild<T *>(QString::fromLatin1(name)); }

QString qs(const char *s) { return QString::fromUtf8(s); }

bool hasJsonKey(const QJsonValue &v, const QString &k) {
    if (v.isObject()) {
        const auto o = v.toObject();
        if (o.contains(k)) return true;
        for (auto it = o.constBegin(); it != o.constEnd(); ++it) if (hasJsonKey(it.value(), k)) return true;
    } else if (v.isArray()) {
        for (const auto &e : v.toArray()) if (hasJsonKey(e, k)) return true;
    }
    return false;
}

WorkspacePreset makeTwoTabPreset(const QString &id, const QString &name) {
    WorkspacePreset p{id, name, 0, {}};
    WorkspaceTabSpec t1{qs("Backend"), false, {}};
    t1.root.type = WorkspaceSplitNode::Type::Split;
    t1.root.orientation = Qt::Horizontal;
    t1.root.ratios = {0.30, 0.70};
    t1.root.children = {
        {WorkspaceSplitNode::Type::Pane, {qs("API"), {}, {}, {}, {}, true}, Qt::Horizontal, {}, {}},
        {WorkspaceSplitNode::Type::Pane, {qs("Logs"), {}, {}, {}, {}, false}, Qt::Horizontal, {}, {}}};
    WorkspaceTabSpec t2{qs(""), false, {}};
    t2.root.pane.active = true;
    p.tabs = {t1, t2};
    return p;
}

GhosttyUnionShell::ShellCatalog testCatalog() {
    GhosttyUnionShell::ShellCatalog cat;
    GhosttyUnionShell::ShellProfile zsh;
    zsh.id = qs("builtin:zsh"); zsh.displayName = qs("Zsh"); zsh.program = qs("/bin/zsh"); zsh.builtIn = true;
    cat.visibleProfiles.append(zsh);
    return cat;
}

} // namespace

class WorkspaceOrganizerUiTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() {
        QVERIFY(m_iso.activate());
        QVERIFY(QStandardPaths::isTestModeEnabled());
        QVERIFY(qEnvironmentVariable("GHOSTTY_UNION_HISTORY_DIR").startsWith(m_iso.rootPath()));
#if !defined(Q_OS_WIN)
        QVERIFY(qEnvironmentVariable("HOME").startsWith(m_iso.rootPath()));
        QVERIFY(qEnvironmentVariable("ZDOTDIR").startsWith(m_iso.rootPath()));
#endif
    }

    void cleanupTestCase() { m_iso.restore(); }

    void testCaptureFidelityPreZoomAndNameSelection() {
        const QString wsPath = QDir(m_iso.rootPath()).filePath(qs("cap-ws.json"));
        qputenv("GHOSTTY_UNION_WORKSPACES_PATH", wsPath.toUtf8());
        MainWindow win;
        win.resize(960, 640);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        auto *reg = win.workspaceRegistry();
        QVERIFY(reg != nullptr);
        WorkspacePreset saved = makeTwoTabPreset(qs("p-cap"), qs("Seeded"));
        QVERIFY(reg->upsertPreset(saved));
        SavedCommand paneCmd{qs("c1"), qs("Run API"), qs("echo api-ready"), CommandScope::Pane, qs("p-cap"), qs("API"), 0};
        QVERIFY(reg->upsertCommand(paneCmd));

        // Open existing saved preset: m_nameEdit must NOT selectAll()
        win.openWorkspaceSetupDialog(false);
        auto *dlg = byName<WorkspaceSetupDialog>(&win, "workspaceSetupModal");
        auto *nameEdit = byName<QLineEdit>(dlg, "workspacePresetNameEdit");
        QVERIFY(dlg && nameEdit);
        QVERIFY(!nameEdit->hasSelectedText());
        dlg->dismiss();

        // Capture live zoomed unequal split tab + unrenamed dynamic tab
        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        const int baseIdx = tabs->count();
        win.launchWorkspacePreset(qs("p-cap"), false);
        QCOMPARE(tabs->count(), baseIdx + 2);
        auto *pane0 = qobject_cast<TerminalTabPane *>(tabs->widget(baseIdx));
        auto *pane1 = qobject_cast<TerminalTabPane *>(tabs->widget(baseIdx + 1));
        QVERIFY(pane0 && pane1);
        auto *sp = pane0->findChild<QSplitter *>();
        QVERIFY(sp && sp->count() == 2);
        sp->setSizes({300, 700});
        QCoreApplication::processEvents();
        pane0->toggleZoom();
        QVERIFY(pane0->isZoomed());
        const QString liveHint = pane1->title();

        win.openWorkspaceSetupDialog(true);
        QVERIFY(dlg->isVisible() && nameEdit->hasSelectedText());
        const auto &draft = dlg->currentDraftForTesting();
        QCOMPARE(draft.tabs.size(), baseIdx + 2);
        QCOMPARE(draft.tabs[baseIdx].title, qs("Backend"));
        QCOMPARE(draft.tabs[baseIdx].root.children[0].pane.label, qs("API"));
        QCOMPARE(draft.tabs[baseIdx].root.children[1].pane.label, qs("Logs"));
        QVERIFY(qAbs(draft.tabs[baseIdx].root.ratios[0] - 0.30) < 0.05);
        QVERIFY(draft.tabs[baseIdx + 1].title.isEmpty() && dlg->liveTabTitleHintsForTesting()[baseIdx] != qs("Backend"));
        auto *strip = byName<WorkspaceTabStrip>(dlg, "workspaceTabStrip");
        QVERIFY(strip != nullptr);
        QCOMPARE(strip->displayTitleAt(baseIdx + 1), liveHint.isEmpty() ? QStringLiteral("Tab %1").arg(baseIdx + 2) : liveHint);
        strip->setCurrentIndex(baseIdx);
        auto *tEdit = byName<QLineEdit>(dlg, "workspaceTabTitleEdit");
        tEdit->setText(QString()); Q_EMIT tEdit->textEdited(QString());
        QVERIFY(strip->displayTitleAt(baseIdx) != qs("Backend"));
        tEdit->setText(qs("Backend")); Q_EMIT tEdit->textEdited(qs("Backend"));

        // Save emits DELTA_AUDIT_GAP + store commit, v1, zero paneId, empty dynamic tab title
        const QString savedId = draft.id;
        const QString saveLog = captureStderr([&]() { QTest::mouseClick(byName<QPushButton>(dlg, "workspaceSavePresetButton"), Qt::LeftButton); });
        QVERIFY(saveLog.contains(qs("event_name=workspace.setup.save_outcome")) && saveLog.contains(qs("outcome=ok")) && saveLog.contains(qs("event_name=workspace.store.commit")));
        QFile f(wsPath); QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject rootObj = QJsonDocument::fromJson(f.readAll()).object();
        QCOMPARE(rootObj.value(qs("version")).toInt(), 1); QVERIFY(!hasJsonKey(rootObj, qs("paneId")));
        const int reBase = tabs->count();
        QVERIFY(win.launchWorkspacePreset(savedId, false));
        QCOMPARE(tabs->count(), reBase + baseIdx + 2);
        auto *rePane = qobject_cast<TerminalTabPane *>(tabs->widget(reBase + baseIdx));
        QVERIFY(rePane && rePane->terminals().size() == 2);
        QCOMPARE(rePane->terminals()[0]->paneLabel(), qs("API"));
        QVERIFY(reg->applicableCommands(qs("p-cap"), rePane->terminals()[0]->paneLabel()).size() == 1);
        pane0->toggleZoom(); pane0->equalizeSplits(); QCoreApplication::processEvents(); pane0->toggleZoom();
        QVERIFY(qAbs(pane0->captureWorkspaceTabSpec().spec.root.ratios[0] - 0.50) < 0.05);
        GhosttyUnionSession::SessionTabState zTab; zTab.zoomed = true;
        zTab.root.type = GhosttyUnionSession::SessionSplitNode::Type::Split; zTab.root.orientation = Qt::Horizontal; zTab.root.ratios = {0.35, 0.65};
        GhosttyUnionSession::SessionSplitNode lA, lB; lA.active = true; zTab.root.children = {lA, lB};
        TerminalTabPane unshown(zTab, GhosttyUnionTheme::TerminalThemeId::SolarForge, nullptr, win.activeConfig(), reg);
        QVERIFY(qAbs(unshown.captureWorkspaceTabSpec().spec.root.ratios[0] - 0.35) < 0.01);
        zTab.root.ratios.clear();
        TerminalTabPane missingRatios(zTab, GhosttyUnionTheme::TerminalThemeId::SolarForge, nullptr, win.activeConfig(), reg);
        QVERIFY(captureStderr([&]() { (void)missingRatios.captureWorkspaceTabSpec(); }).contains(qs("event_name=workspace.capture.prezoom_cache_invalid")));
        dlg->dismiss();
    }

    void testTabStripHintsReorderActiveIndexAndExternalReload() {
        WorkspaceRegistry reg(QDir(m_iso.rootPath()).filePath(qs("strip-ws.json")));
        WorkspaceSetupDialog dlg(&reg);
        dlg.resize(900, 640);
        WorkspacePreset p;
        p.id = qs("p1"); p.name = qs("Strip"); p.activeTabIndex = 0;
        WorkspaceTabSpec t1{qs("API"), false, {}}; t1.root.pane.active = true;
        t1.root = splitPane(t1.root, {}, Qt::Horizontal).root;
        WorkspaceTabSpec t2{qs(""), false, {}}; t2.root.pane.active = true;
        WorkspaceTabSpec t3{qs(""), false, {}}; t3.root.pane.active = true;
        t3.root = splitPane(splitPane(t3.root, {}, Qt::Horizontal).root, {1}, Qt::Vertical).root;
        p.tabs = {t1, t2, t3};

        // Hint desync repaired defensively
        const QString desyncLog = captureStderr([&]() { dlg.open(testCatalog(), p, {qs("h1")}); });
        QVERIFY(desyncLog.contains(qs("event_name=workspace.tab.hint_desync_repaired")));

        // Badges, hints, fallback, startup marker, and documentMode for QMacStyle
        dlg.open(testCatalog(), p, {qs(""), qs("worker-shell"), qs("")});
        auto *strip = byName<WorkspaceTabStrip>(&dlg, "workspaceTabStrip");
        auto *titleEdit = byName<QLineEdit>(&dlg, "workspaceTabTitleEdit");
        QVERIFY(strip->documentMode());
        QCOMPARE(strip->displayTitleAt(0), qs("API")); QCOMPARE(strip->paneCountAt(0), 2); QVERIFY(strip->isStartupActiveAt(0));
        QCOMPARE(strip->displayTitleAt(1), qs("worker-shell")); QCOMPARE(strip->displayTitleAt(2), qs("Tab 3")); QCOMPARE(strip->paneCountAt(2), 3);
        QFont bigPx; bigPx.setPixelSize(24); strip->setFont(bigPx);
        const int fmH = strip->fontMetrics().height();
        QVERIFY(strip->sizeHint().height() >= std::max(30, fmH + 12));
        if (fmH > 18) QVERIFY(strip->sizeHint().height() > 30);
        strip->setFont(QApplication::font());

        // Rename refreshes strip live
        strip->setCurrentIndex(1);
        titleEdit->setText(qs("Monitoring"));
        Q_EMIT titleEdit->textEdited(qs("Monitoring"));
        QCOMPARE(strip->displayTitleAt(1), qs("Monitoring"));

        // + Tab initializes active pane & hints stay aligned
        QTest::mouseClick(byName<QPushButton>(&dlg, "workspaceAddTabButton"), Qt::LeftButton);
        QCOMPARE(dlg.currentDraftForTesting().tabs.size(), 4);
        QCOMPARE(dlg.liveTabTitleHintsForTesting().size(), 4);
        QVERIFY(dlg.currentDraftForTesting().tabs[3].root.pane.active);

        // Set Startup Active + Move Left/Right + QTabBar drag-reorder identity
        strip->setCurrentIndex(1);
        QTest::mouseClick(byName<QPushButton>(&dlg, "workspaceSetStartupTabButton"), Qt::LeftButton);
        QCOMPARE(dlg.currentDraftForTesting().activeTabIndex, 1);
        QTest::mouseClick(byName<QPushButton>(&dlg, "workspaceMoveTabRightButton"), Qt::LeftButton);
        QCOMPARE(dlg.currentDraftForTesting().activeTabIndex, 2);
        QCOMPARE(dlg.currentDraftForTesting().tabs[2].title, qs("Monitoring"));
        strip->moveTab(3, 1);
        QCOMPARE(dlg.currentDraftForTesting().activeTabIndex, 3);
        QCOMPARE(dlg.currentDraftForTesting().tabs[3].title, qs("Monitoring"));

        // Remove Tab adjusts activeTabIndex & guards last tab
        strip->setCurrentIndex(0);
        QTest::mouseClick(byName<QPushButton>(&dlg, "workspaceRemoveTabButton"), Qt::LeftButton);
        QCOMPARE(dlg.currentDraftForTesting().activeTabIndex, 2);
        while (dlg.currentDraftForTesting().tabs.size() > 1) {
            QTest::mouseClick(byName<QPushButton>(&dlg, "workspaceRemoveTabButton"), Qt::LeftButton);
        }
        QVERIFY(!byName<QPushButton>(&dlg, "workspaceRemoveTabButton")->isEnabled());

        // External reload preserves unsaved captured draft & live hints
        dlg.setCaptureProvider([]() {
            WorkspaceCaptureSnapshot snap;
            snap.preset.id = qs("cap-ext"); snap.preset.name = qs("Captured");
            WorkspaceTabSpec t{qs(""), false, {}}; t.root.pane.active = true;
            snap.preset.tabs = {t}; snap.liveTabTitleHints = {qs("live-zsh")};
            return snap;
        });
        QTest::mouseClick(byName<QPushButton>(&dlg, "workspaceCaptureCurrentButton"), Qt::LeftButton);
        QVERIFY(byName<QLineEdit>(&dlg, "workspacePresetNameEdit")->hasSelectedText());
        WorkspacePreset ext{qs("ext"), qs("External"), 0, {t1}};
        QVERIFY(reg.upsertPreset(ext));
        QCOMPARE(dlg.currentDraftForTesting().name, qs("Captured"));
        QCOMPARE(dlg.liveTabTitleHintsForTesting().first(), qs("live-zsh"));
    }

    void testCanvasDragDropDividerEscapeAndAdhocInspector() {
        WorkspaceRegistry reg(QDir(m_iso.rootPath()).filePath(qs("canvas-ws.json")));
        WorkspaceSetupDialog dlg(&reg);
        dlg.resize(900, 640);
        // Scroll area, compact viewport fit, cross-OS basename, and macOS font render
        auto *scroll = byName<QScrollArea>(&dlg, "workspaceSetupScrollArea");
        QVERIFY(scroll && scroll->frameShape() == QFrame::NoFrame && scroll->focusPolicy() == Qt::NoFocus);
        dlg.resize(640, 480); QCoreApplication::processEvents();
        WorkspacePreset p = makeTwoTabPreset(qs("pc"), qs("Canvas"));
        p.tabs[0].root.ratios = {0.5, 0.5};
        p.tabs[0].root.children[1].pane.shellProgram = qs(R"(C:\Windows\System32\cmd.exe)");
        p.tabs[0].root.children[1].pane.shellArgs = {qs("/K")};
        dlg.open(testCatalog(), p);
        auto *canvas = byName<WorkspaceLayoutCanvas>(&dlg, "workspaceLayoutCanvas");
        QVERIFY(canvas && canvas->layoutRectsForTesting().size() == 2);
        QFont macFont; macFont.setPointSizeF(14.0); canvas->setFont(macFont);
        QVERIFY(!canvas->grab().toImage().isNull());
        canvas->setFont(QApplication::font());
        const QString staleLog = captureStderr([&]() { canvas->setTabTree(p.tabs[0].root, {9, 9}); });
        QVERIFY(staleLog.contains(qs("stale_selection_fallback")) && findPaneAt(p.tabs[0].root, canvas->selectedPath()) != nullptr);
        const auto r1 = canvas->layoutRectsForTesting()[1].rect;
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, r1.center().toPoint());
        auto *profCombo = byName<QComboBox>(&dlg, "workspacePaneProfileCombo");
        QVERIFY(profCombo && profCombo->currentText() == qs("Custom (cmd.exe)"));
        auto *lblEd = byName<QLineEdit>(&dlg, "workspacePaneLabelEdit"); auto *cwdEd = byName<QLineEdit>(&dlg, "workspacePaneCwdEdit");
        lblEd->setText(qs("Runner")); Q_EMIT lblEd->textEdited(qs("Runner"));
        const QString workDir = QDir(m_iso.rootPath()).filePath(qs("work"));
        cwdEd->setText(workDir); Q_EMIT cwdEd->textEdited(workDir);
        const auto &edited = dlg.currentDraftForTesting().tabs[0].root.children[1].pane;
        QCOMPARE(edited.label, qs("Runner")); QCOMPARE(edited.cwd, workDir);
        QCOMPARE(edited.shellProgram, qs(R"(C:\Windows\System32\cmd.exe)")); QCOMPARE(edited.shellArgs, (QStringList{qs("/K")}));

        // Preview label + CenterSwap drag
        const QPoint p0 = canvas->layoutRectsForTesting()[0].rect.center().toPoint();
        const QPoint p1 = canvas->layoutRectsForTesting()[1].rect.center().toPoint();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, p0);
        QTest::mouseMove(canvas, p1);
        QCOMPARE(canvas->activeDropPreviewLabelForTesting(), qs("Swap Panes"));
        // Escape cancels drag without dismissing dialog
        QTest::keyClick(&dlg, Qt::Key_Escape);
        QVERIFY(!canvas->isDragging() && dlg.isVisible());
        // Complete CenterSwap
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, p0);
        QTest::mouseMove(canvas, p1);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, p1);
        QCOMPARE(dlg.currentDraftForTesting().tabs[0].root.children[0].pane.label, qs("Runner"));

        // Outside drop leaves tree unchanged
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, p0);
        QTest::mouseMove(canvas, QPoint(-40, -40));
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, QPoint(-40, -40));
        QCOMPARE(dlg.currentDraftForTesting().tabs[0].root.children[0].pane.label, qs("Runner"));

        // Divider drag clamps positively
        const auto div = canvas->dividerHandlesForTesting().first();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, div.hitRect.center().toPoint());
        QTest::mouseMove(canvas, QPoint(2, div.hitRect.center().toPoint().y()));
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, QPoint(2, div.hitRect.center().toPoint().y()));
        QVERIFY(qAbs(dlg.currentDraftForTesting().tabs[0].root.ratios[0] - kMinSplitRatio) < 0.01);

        const double preRatio = dlg.currentDraftForTesting().tabs[0].root.ratios[0];
        const auto d2 = canvas->dividerHandlesForTesting().first();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, d2.hitRect.center().toPoint());
        QFocusEvent fout(QEvent::FocusOut); QCoreApplication::sendEvent(canvas, &fout);
        QMouseEvent bareMove(QEvent::MouseMove, QPointF(4, d2.hitRect.center().y()), canvas->mapToGlobal(QPointF(4, d2.hitRect.center().y())), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(canvas, &bareMove);
        QVERIFY(!canvas->isDragging() && canvas->activeDropPreviewLabelForTesting().isEmpty() && qAbs(dlg.currentDraftForTesting().tabs[0].root.ratios[0] - preRatio) < 1e-6);
        // Second Escape dismisses modal
        QTest::keyClick(&dlg, Qt::Key_Escape);
        QVERIFY(!dlg.isVisible());
    }

    void testToolbarKeyboardParityFocusYieldPlainTextAndShortcutYield() {
        const QString wsPath = QDir(m_iso.rootPath()).filePath(qs("par-ws.json"));
        qputenv("GHOSTTY_UNION_WORKSPACES_PATH", wsPath.toUtf8());
        MainWindow win;
        win.resize(960, 640);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.openWorkspaceSetupDialog(false);
        auto *dlg = byName<WorkspaceSetupDialog>(&win, "workspaceSetupModal");
        auto *canvas = byName<WorkspaceLayoutCanvas>(dlg, "workspaceLayoutCanvas");
        auto *lblEd = byName<QLineEdit>(dlg, "workspacePaneLabelEdit");
        QVERIFY(win.shouldYieldShortcutDispatch());

        // Parity: toolbar buttons vs focused canvas chords on valid 2-pane split
        const QList<std::pair<const char *, Qt::Key>> actions = {
            {"workspaceSplitRightButton", Qt::Key_H}, {"workspaceSplitDownButton", Qt::Key_V},
            {"workspaceFlipSplitButton", Qt::Key_F}, {"workspaceEqualizeButton", Qt::Key_E},
            {"workspaceSetActivePaneButton", Qt::Key_Return}, {"workspaceRemovePaneButton", Qt::Key_Delete}};
        const WorkspacePreset base = makeTwoTabPreset(qs("base"), qs("Base"));
        for (const auto &[btnName, key] : actions) {
            WorkspaceRegistry rA(QDir(m_iso.rootPath()).filePath(qs("a.json")));
            WorkspaceRegistry rB(QDir(m_iso.rootPath()).filePath(qs("b.json")));
            WorkspaceSetupDialog dA(&rA), dB(&rB);
            dA.resize(900, 640); dB.resize(900, 640); dA.open(testCatalog(), base); dB.open(testCatalog(), base);
            QTest::mouseClick(byName<QPushButton>(&dA, btnName), Qt::LeftButton);
            auto *cB = byName<WorkspaceLayoutCanvas>(&dB, "workspaceLayoutCanvas");
            cB->setFocus(); QTest::keyClick(cB, key);
            const auto &rtA = dA.currentDraftForTesting().tabs[0].root;
            const auto &rtB = dB.currentDraftForTesting().tabs[0].root;
            QCOMPARE(rtA.paneCount(), rtB.paneCount()); QCOMPARE(rtA.orientation, rtB.orientation);
            QCOMPARE(rtA.ratios, rtB.ratios); QCOMPARE(activeLeafPath(rtA), activeLeafPath(rtB));
        }

        // Arrow / bracket pane cycling + Tab keeps standard dialog traversal
        dlg->open(testCatalog(), makeTwoTabPreset(qs("cyc"), qs("<b>Ops</b> & Logs")));
        canvas->setFocus(); const TreePath initial = canvas->selectedPath();
        QTest::keyClick(canvas, Qt::Key_BracketRight); QVERIFY(canvas->selectedPath() != initial);
        QTest::keyClick(canvas, Qt::Key_Left); QCOMPARE(canvas->selectedPath(), initial);
        QTest::keyClick(canvas, Qt::Key_Tab); QVERIFY(!canvas->hasFocus());

        // Typing organizer letters in text input does not mutate tree
        const int before = dlg->currentDraftForTesting().tabs[0].root.paneCount();
        lblEd->setFocus();
        QTest::keyClicks(lblEd, qs("hvf e"));
        QTest::keyClick(lblEd, Qt::Key_Backspace);
        QCOMPARE(dlg->currentDraftForTesting().tabs[0].root.paneCount(), before);

        // Plain-text escaping in tab strip & tooltips
        WorkspacePreset xss = makeTwoTabPreset(qs("xss"), qs("XSS"));
        xss.tabs[0].title = qs("<b>Ops</b> & Logs");
        xss.tabs[0].root.children[0].pane.label = qs("<img src=x> API");
        dlg->open(testCatalog(), xss);
        auto *strip = byName<WorkspaceTabStrip>(dlg, "workspaceTabStrip");
        QCOMPARE(strip->displayTitleAt(0), qs("<b>Ops</b> & Logs"));
        QCOMPARE(strip->tabText(0), qs("<b>Ops</b> && Logs"));
        QVERIFY(strip->tabToolTip(0).contains(qs("&lt;b&gt;Ops&lt;/b&gt;")));
        dlg->dismiss();
    }

private:
    ShellTestIsolation m_iso;
};

QTEST_MAIN(WorkspaceOrganizerUiTest)
#include "workspace_organizer_ui_test.moc"
