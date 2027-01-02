#include "MainWindow.h"
#include "SmokeTestCommon.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"

#include <QAbstractButton>
#include <QApplication> // IWYU pragma: keep
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDir> // IWYU pragma: keep
#include <QFile>
#include <QKeyEvent> // IWYU pragma: keep
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir> // IWYU pragma: keep
#include <QTest>
#include <QToolButton>
#include <algorithm>
#include <memory>

namespace {

using GhosttyUnionTest::kLiveShellTimeoutMs;
using GhosttyUnionTest::kPhysicalCtrlMod;
using GhosttyUnionTest::kNewTabShortcutMods;
using GhosttyUnionTest::kCloseTabShortcutMods;

std::unique_ptr<GhosttyUnionTest::ShellTestIsolation> g_shellIsolation;

class GhosttyUnionSmokeTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    [[maybe_unused]] static void initTestCase() {
        QVERIFY(GhosttyUnionTest::initSmokeTestIsolation(g_shellIsolation));
    }

    [[maybe_unused]] static void cleanupTestCase() {
        GhosttyUnionTest::cleanupSmokeTestIsolation(g_shellIsolation);
    }

    [[maybe_unused]] static void testMainWindowTerminalSplitsAndIo() {
        MainWindow win;
        win.resize(900, 600);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        const auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QCOMPARE(tabs->count(), 1);
        QVERIFY(!tabs->tabBar()->autoHide());

        auto *pane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(pane != nullptr);
        TerminalWidget *term = pane->activeTerminal();
        QVERIFY(term != nullptr);

        // Verify live shell responds to typed input through libghostty-vt
        QTest::keyClicks(term, QStringLiteral("echo __GHOSTTY_UNION_OK__"));
        QTest::keyClick(term, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(
            term->plainTextSnapshot().contains(QLatin1String("__GHOSTTY_UNION_OK__")),
            kLiveShellTimeoutMs);

        // Verify horizontal split + zoom toggle
        pane->splitActive(Qt::Horizontal);
        QCOMPARE(pane->findChildren<TerminalWidget *>().size(), 2);
        QVERIFY(pane->activeTerminal() != term);

        pane->toggleZoom();
        QVERIFY(!pane->activeTerminal()->isHidden());
        QVERIFY(term->isHidden());

        pane->toggleZoom();
        QVERIFY(!term->isHidden());
    }

    [[maybe_unused]] static void testTabDoesNotStealTerminalFocus() {
        MainWindow win;
        win.resize(900, 600);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        const auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        auto *pane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(pane != nullptr);
        TerminalWidget *term = pane->activeTerminal();
        QVERIFY(term != nullptr);
        term->setFocus();
        QTRY_VERIFY_WITH_TIMEOUT(term->hasFocus(), 1000);

        QTest::keyClick(term, Qt::Key_Tab);
        QVERIFY(term->hasFocus());
        QTest::keyClick(term, Qt::Key_Backtab, Qt::ShiftModifier);
        QVERIFY(term->hasFocus());
    }

    [[maybe_unused]] static void testCtrlDFocusShiftAcrossNestedSplitsAndTabs() {
        MainWindow win;
        win.resize(1000, 640);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.activateWindow();

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QCOMPARE(tabs->focusPolicy(), Qt::NoFocus);
        QCOMPARE(tabs->tabBar()->focusPolicy(), Qt::NoFocus);

        auto waitShellReady = [](TerminalWidget *t, const QString &id) {
            const QString expected = QStringLiteral("__RDY_%1__").arg(id);
#ifdef Q_OS_WIN
            QTest::keyClicks(t, QStringLiteral("echo __RDY_^%1__").arg(id));
#else
            QTest::keyClicks(t, QStringLiteral("printf '%s%s\\n' __RDY_ %1__").arg(id));
#endif
            QTest::keyClick(t, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(t->plainTextSnapshot().contains(expected), kLiveShellTimeoutMs);
            QTest::qWait(80);
        };

        auto closeShellPane = [](TerminalWidget *t) {
#ifdef Q_OS_WIN
            QTest::keyClicks(t, QStringLiteral("exit"));
            QTest::keyClick(t, Qt::Key_Return);
#else
            QTest::keyClick(t, Qt::Key_D, kPhysicalCtrlMod);
#endif
        };

        auto *pane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(pane != nullptr);
        TerminalWidget *tA = pane->activeTerminal();
        QVERIFY(tA != nullptr);
        waitShellReady(tA, QStringLiteral("A"));

        pane->splitActive(Qt::Horizontal);
        TerminalWidget *tB = pane->activeTerminal();
        QVERIFY(tB != nullptr && tB != tA);
        waitShellReady(tB, QStringLiteral("B"));

        pane->splitActive(Qt::Vertical);
        TerminalWidget *tC = pane->activeTerminal();
        QVERIFY(tC != nullptr && tC != tB && tC != tA);
        QTRY_VERIFY_WITH_TIMEOUT(tC->hasFocus(), 2000);
        waitShellReady(tC, QStringLiteral("C"));

        // Ctrl+D (or `exit` on Windows) on C (layout A | (B / C)) must collapse nested splitter and return focus to MRU B
        const QPointer<TerminalWidget> guardA(tA);
        const QPointer<TerminalWidget> guardB(tB);
        closeShellPane(tC);
        QTRY_COMPARE_WITH_TIMEOUT(pane->findChildren<TerminalWidget *>().size(), 2, kLiveShellTimeoutMs);
        QVERIFY(guardB);
        QCOMPARE(pane->activeTerminal(), guardB.data());
        QTRY_VERIFY_WITH_TIMEOUT(guardB && guardB->hasFocus(), 2000);
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(guardB.data()));

        // Typing into QApplication::focusWidget() reaches B directly
        QTest::keyClicks(QApplication::focusWidget(), QStringLiteral("echo __AFTER_CTRL_D_B__"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(guardB && guardB->plainTextSnapshot().contains(QLatin1String("__AFTER_CTRL_D_B__")), kLiveShellTimeoutMs);
        QVERIFY(guardB);

        // MRU focus order: split -> click A -> click C2 -> close C2 must return focus to A
        pane->splitActive(Qt::Vertical);
        TerminalWidget *tC2 = pane->activeTerminal();
        QVERIFY(tC2 != nullptr && tC2 != tB && tC2 != tA);
        waitShellReady(tC2, QStringLiteral("C2"));

        QVERIFY(guardA);
        QTest::mouseClick(guardA, Qt::LeftButton, Qt::NoModifier, QPoint(24, 24));
        QTRY_VERIFY_WITH_TIMEOUT(guardA && guardA->hasFocus(), 2000);
        QTest::mouseClick(tC2, Qt::LeftButton, Qt::NoModifier, QPoint(24, 24));
        QTRY_VERIFY_WITH_TIMEOUT(tC2->hasFocus(), 2000);

        closeShellPane(tC2);
        QTRY_COMPARE_WITH_TIMEOUT(pane->findChildren<TerminalWidget *>().size(), 2, kLiveShellTimeoutMs);
        QVERIFY(guardA);
        QCOMPARE(pane->activeTerminal(), guardA.data());
        QTRY_VERIFY_WITH_TIMEOUT(guardA && guardA->hasFocus(), 2000);
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(guardA.data()));

        // MRU tab focus restoration: open 3 tabs, visit Tab 0 -> Tab 2, close Tab 2 -> restores Tab 0
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_T, kNewTabShortcutMods);
        QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 3000);
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_T, kNewTabShortcutMods);
        QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 3, 3000);

        tabs->setCurrentIndex(0);
        QApplication::processEvents();
        tabs->setCurrentIndex(2);
        QApplication::processEvents();

        auto *pane2 = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(pane2 != nullptr);
        TerminalWidget *tab2Term = pane2->activeTerminal();
        QVERIFY(tab2Term != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(tab2Term->hasFocus(), 2000);
        waitShellReady(tab2Term, QStringLiteral("TAB2"));

        closeShellPane(tab2Term);
        QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, kLiveShellTimeoutMs);
        QCOMPARE(tabs->currentIndex(), 0);
        QCOMPARE(tabs->currentWidget(), static_cast<QWidget *>(pane));
        QTRY_VERIFY_WITH_TIMEOUT(tA->hasFocus(), 2000);
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(tA));
    }

    [[maybe_unused]] static void testSplitRearrangementDragSwapDockAndDetach() {
        MainWindow win;
        win.resize(1000, 640);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.activateWindow();

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        auto *pane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(pane != nullptr);

        TerminalWidget *tA = pane->activeTerminal();
        QVERIFY(tA != nullptr);
        QVERIFY(!tA->isSplitRearrangeable());

        pane->splitActive(Qt::Horizontal);
        TerminalWidget *tB = pane->activeTerminal();
        QVERIFY(tB != nullptr && tB != tA);
        QVERIFY(tA->isSplitRearrangeable());
        QVERIFY(tB->isSplitRearrangeable());
        QApplication::processEvents();
        QVERIFY(tA->mapTo(pane, QPoint(0, 0)).x() < tB->mapTo(pane, QPoint(0, 0)).x());

        auto dragBetweenWidgets = [](TerminalWidget *src,
                                     const QPoint &srcLocalStart,
                                     TerminalWidget *dst,
                                     const QPoint &dstLocalEnd,
                                     Qt::KeyboardModifiers mods) {
            const QPoint gStart = src->mapToGlobal(srcLocalStart);
            const QPoint gEnd = dst->mapToGlobal(dstLocalEnd);
            const QPoint dstInSrc = src->mapFromGlobal(gEnd);
            QMouseEvent press(QEvent::MouseButtonPress, QPointF(srcLocalStart), QPointF(gStart),
                              Qt::LeftButton, Qt::LeftButton, mods);
            QCoreApplication::sendEvent(src, &press);
            QMouseEvent step(QEvent::MouseMove, QPointF(srcLocalStart + QPoint(10, 10)),
                             QPointF(gStart + QPoint(10, 10)),
                             Qt::NoButton, Qt::LeftButton, mods);
            QCoreApplication::sendEvent(src, &step);
            QMouseEvent move(QEvent::MouseMove, QPointF(dstInSrc), QPointF(gEnd),
                             Qt::NoButton, Qt::LeftButton, mods);
            QCoreApplication::sendEvent(src, &move);
            QMouseEvent release(QEvent::MouseButtonRelease, QPointF(dstInSrc), QPointF(gEnd),
                                Qt::LeftButton, Qt::NoButton, mods);
            QCoreApplication::sendEvent(src, &release);
            QApplication::processEvents();
        };

        // 1. Hover-grip drag CenterSwap: drag tB onto center of tA -> tB moves left, tA moves right
        const QPoint gripB = tB->splitGripRect().center().toPoint();
        QCOMPARE(pane->previewDropZoneForTesting(tB, tA->mapToGlobal(tA->rect().center())),
                 TerminalTabPane::DropZone::CenterSwap);
        dragBetweenWidgets(tB, gripB, tA, tA->rect().center(), Qt::NoModifier);
        QVERIFY(tB->mapTo(pane, QPoint(0, 0)).x() < tA->mapTo(pane, QPoint(0, 0)).x());
        QCOMPARE(pane->activeTerminal(), tB);
        QTRY_VERIFY_WITH_TIMEOUT(tB->hasFocus(), 2000);

        // 2. Ctrl+Alt+LeftDrag Bottom edge re-dock: drag tB onto bottom band of tA -> tA above, tB below
        const QPoint botA(tA->width() / 2, tA->height() - 30);
        QCOMPARE(pane->previewDropZoneForTesting(tB, tA->mapToGlobal(botA)),
                 TerminalTabPane::DropZone::Bottom);
        dragBetweenWidgets(tB, tB->rect().center(), tA, botA, Qt::ControlModifier | Qt::AltModifier);
        QVERIFY(tB->mapTo(pane, QPoint(0, 0)).y() > tA->mapTo(pane, QPoint(0, 0)).y());
        QTRY_VERIFY_WITH_TIMEOUT(tB->hasFocus(), 2000);

        // 3. 3-pane RootRight full-height dock + keyboard moveSplit / rotate / equalize
        pane->splitActive(Qt::Horizontal);
        TerminalWidget *tC = pane->activeTerminal();
        QVERIFY(tC != nullptr && tC != tB && tC != tA);
        QApplication::processEvents();

        const QPoint rootRightGlobal = pane->mapToGlobal(QPoint(pane->width() - 6, pane->height() / 2));
        QCOMPARE(pane->previewDropZoneForTesting(tC, rootRightGlobal),
                 TerminalTabPane::DropZone::RootRight);
        QVERIFY(pane->dockTerminal(tC, nullptr, TerminalTabPane::DropZone::RootRight));
        QApplication::processEvents();
        QVERIFY(tC->mapTo(pane, QPoint(0, 0)).x() > tA->mapTo(pane, QPoint(0, 0)).x());
        QVERIFY(tC->height() >= pane->height() - 10);

        const int xBeforeMove = tC->mapTo(pane, QPoint(0, 0)).x();
        QVERIFY(pane->moveSplit(-1, 0));
        QApplication::processEvents();
        QVERIFY(tC->mapTo(pane, QPoint(0, 0)).x() < xBeforeMove);

        pane->rotateSplitOrientation();
        pane->equalizeSplits();
        QApplication::processEvents();
        QTRY_VERIFY_WITH_TIMEOUT(tC->hasFocus(), 2000);

        // 4. Dragging split onto tab bar detaches live terminal into a new tab without losing PTY
        QTest::keyClicks(tC, QStringLiteral("echo __BEFORE_DETACH__"));
        QTest::keyClick(tC, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(tC->plainTextSnapshot().contains(QLatin1String("__BEFORE_DETACH__")), kLiveShellTimeoutMs);

        const QPoint tabBarGlobal = pane->mapToGlobal(QPoint(pane->width() / 2, -16));
        QCOMPARE(pane->previewDropZoneForTesting(tC, tabBarGlobal),
                 TerminalTabPane::DropZone::DetachTab);
        const QPoint dstInC = tC->mapFromGlobal(tabBarGlobal);
        const QPoint gripC = tC->splitGripRect().center().toPoint();
        QMouseEvent pressC(QEvent::MouseButtonPress, QPointF(gripC), QPointF(tC->mapToGlobal(gripC)),
                           Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(tC, &pressC);
        QMouseEvent stepC(QEvent::MouseMove, QPointF(gripC + QPoint(8, 8)),
                          QPointF(tC->mapToGlobal(gripC + QPoint(8, 8))),
                          Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(tC, &stepC);
        QMouseEvent moveC(QEvent::MouseMove, QPointF(dstInC), QPointF(tabBarGlobal),
                          Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(tC, &moveC);
        QMouseEvent relC(QEvent::MouseButtonRelease, QPointF(dstInC), QPointF(tabBarGlobal),
                         Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(tC, &relC);

        QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 3000);
        auto *newPane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(newPane != nullptr && newPane != pane);
        QCOMPARE(newPane->activeTerminal(), tC);
        QVERIFY(!tC->isSplitRearrangeable());
        QTRY_VERIFY_WITH_TIMEOUT(tC->hasFocus(), 2000);
        QVERIFY(tC->plainTextSnapshot().contains(QLatin1String("__BEFORE_DETACH__")));
        QCOMPARE(pane->findChildren<TerminalWidget *>().size(), 2);

        // Verify live PTY still responds in detached tab
        QTest::keyClicks(tC, QStringLiteral("echo __AFTER_DETACH__"));
        QTest::keyClick(tC, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(tC->plainTextSnapshot().contains(QLatin1String("__AFTER_DETACH__")), kLiveShellTimeoutMs);
    }

    [[maybe_unused]] static void testTabCloseCustomModalAndMultiTabIsolation() {
        MainWindow win;
        win.resize(960, 620);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.activateWindow();

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QTabBar *bar = tabs->tabBar();
        QVERIFY(bar != nullptr);

        auto *modal = win.findChild<QWidget *>(QStringLiteral("tabCloseConfirmModal"));
        auto *card = win.findChild<QWidget *>(QStringLiteral("tabCloseConfirmCard"));
        auto *titleLbl = win.findChild<QLabel *>(QStringLiteral("tabCloseModalTitle"));
        auto *targetLbl = win.findChild<QLabel *>(QStringLiteral("tabCloseModalTarget"));
        auto *paneBadge = win.findChild<QLabel *>(QStringLiteral("tabClosePaneBadge"));
        auto *bodyLbl = win.findChild<QLabel *>(QStringLiteral("tabCloseModalBody"));
        auto *cancelBtn = win.findChild<QPushButton *>(QStringLiteral("tabCloseCancelButton"));
        auto *confirmBtn = win.findChild<QPushButton *>(QStringLiteral("tabCloseConfirmButton"));
        QVERIFY(modal != nullptr);
        QVERIFY(card != nullptr);
        QVERIFY(titleLbl != nullptr);
        QVERIFY(targetLbl != nullptr);
        QVERIFY(paneBadge != nullptr);
        QVERIFY(bodyLbl != nullptr);
        QVERIFY(cancelBtn != nullptr);
        QVERIFY(confirmBtn != nullptr);
        QVERIFY(!modal->isVisible());

        auto findCloseButtonForTab = [bar](int idx) -> QAbstractButton * {
            if (auto *btn = qobject_cast<QAbstractButton *>(bar->tabButton(idx, QTabBar::RightSide))) {
                return btn;
            }
            return qobject_cast<QAbstractButton *>(bar->tabButton(idx, QTabBar::LeftSide));
        };

        auto *pane0 = qobject_cast<TerminalTabPane *>(tabs->widget(0));
        QVERIFY(pane0 != nullptr);
        TerminalWidget *term0 = pane0->activeTerminal();
        QVERIFY(term0 != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(term0->hasFocus(), 2000);

        // Open a second tab
        QTest::keyClick(term0, Qt::Key_T, kNewTabShortcutMods);
        QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 3000);
        auto *pane1 = qobject_cast<TerminalTabPane *>(tabs->widget(1));
        QVERIFY(pane1 != nullptr);
        QCOMPARE(pane1->terminalCount(), 1);
        TerminalWidget *term1 = pane1->activeTerminal();
        QVERIFY(term1 != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(term1->hasFocus(), 2000);
        tabs->setTabText(1, QStringLiteral("work-tab"));
        QApplication::processEvents();

        // 1. Clicking real QTabBar close button opens in-window custom modal (no OS QMessageBox)
        QAbstractButton *closeTab1Btn = findCloseButtonForTab(1);
        QVERIFY(closeTab1Btn != nullptr);
        QTest::mouseClick(closeTab1Btn, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
        QCOMPARE(QApplication::activeModalWidget(), static_cast<QWidget *>(nullptr));
        QCOMPARE(modal->geometry(), win.rect());
        QCOMPARE(titleLbl->text(), QStringLiteral("Close Tab?"));
        QCOMPARE(confirmBtn->text(), QStringLiteral("Close Tab"));
        QVERIFY(targetLbl->text().contains(QLatin1String("work-tab")));
        QVERIFY(!paneBadge->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(cancelBtn->hasFocus(), 2000);

        // Window shortcuts must be blocked while modal is open
        QTest::keyClick(cancelBtn, Qt::Key_T, kNewTabShortcutMods);
        QApplication::processEvents();
        QCOMPARE(tabs->count(), 2);
        QVERIFY(modal->isVisible());

        // Modal tracks window resize and paints cleanly; clicking inside card does NOT dismiss it
        win.resize(1040, 660);
        QTRY_COMPARE_WITH_TIMEOUT(modal->geometry(), win.rect(), 2000);
        QVERIFY(!win.grab().toImage().isNull());
        QTest::mouseClick(titleLbl, Qt::LeftButton);
        QApplication::processEvents();
        QVERIFY(modal->isVisible());

        // Accidental Enter/Return cancels safely (Cancel is focused by default)
        QTest::keyClick(cancelBtn, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(!modal->isVisible(), 2000);
        QVERIFY(win.isVisible());
        QCOMPARE(tabs->count(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(term1->hasFocus(), 2000);

        // 2. Escape and clicking backdrop scrim outside the card both cancel safely
        QTest::mouseClick(closeTab1Btn, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
        QTest::keyClick(cancelBtn, Qt::Key_Escape);
        QTRY_VERIFY_WITH_TIMEOUT(!modal->isVisible(), 2000);
        QCOMPARE(tabs->count(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(term1->hasFocus(), 2000);

        QTest::mouseClick(closeTab1Btn, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
        QTest::mouseClick(modal, Qt::LeftButton, Qt::NoModifier, QPoint(8, 8));
        QTRY_VERIFY_WITH_TIMEOUT(!modal->isVisible(), 2000);
        QCOMPARE(tabs->count(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(term1->hasFocus(), 2000);

        // 3. Multi-split tab: tab close shows pane count; Ctrl+Shift+W closes active split without modal
        pane1->splitActive(Qt::Horizontal);
        QCOMPARE(pane1->terminalCount(), 2);
        QTest::mouseClick(findCloseButtonForTab(1), Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
        QCOMPARE(titleLbl->text(), QStringLiteral("Close Tab with 2 Panes?"));
        QVERIFY(paneBadge->isVisible());
        QCOMPARE(paneBadge->text(), QStringLiteral("2 panes"));
        QVERIFY(bodyLbl->text().contains(QLatin1String("2 split panes")));
        QTest::mouseClick(cancelBtn, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!modal->isVisible(), 2000);
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(pane1->terminalCount(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(pane1->activeTerminal() && pane1->activeTerminal()->hasFocus(), 2000);

        QTest::keyClick(pane1->activeTerminal(), Qt::Key_W, kCloseTabShortcutMods);
        QTRY_COMPARE_WITH_TIMEOUT(pane1->terminalCount(), 1, 2000);
        QVERIFY(!modal->isVisible());
        QCOMPARE(tabs->count(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(pane1->activeTerminal() && pane1->activeTerminal()->hasFocus(), 2000);

        // 4. Closing a non-active tab via its close button closes ONLY that tab, keeping active tab & app open
        tabs->setTabText(0, QStringLiteral("main-tab"));
        tabs->setTabText(1, QStringLiteral("build-tab"));
        tabs->setCurrentIndex(0);
        QTRY_VERIFY_WITH_TIMEOUT(term0->hasFocus(), 2000);
        const QPointer<TerminalTabPane> guardPane1(pane1);
        QTest::mouseClick(findCloseButtonForTab(1), Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
        QCOMPARE(confirmBtn->text(), QStringLiteral("Close Tab"));
        QVERIFY(targetLbl->text().contains(QLatin1String("build-tab")));
        QVERIFY(!targetLbl->text().contains(QLatin1String("main-tab")));

        // Arrow-key navigation inside modal: Right focuses Close, Left focuses Cancel, Tab toggles
        QTest::keyClick(cancelBtn, Qt::Key_Right);
        QTRY_VERIFY_WITH_TIMEOUT(confirmBtn->hasFocus(), 2000);
        QTest::keyClick(confirmBtn, Qt::Key_Left);
        QTRY_VERIFY_WITH_TIMEOUT(cancelBtn->hasFocus(), 2000);
        QTest::keyClick(cancelBtn, Qt::Key_Tab);
        QTRY_VERIFY_WITH_TIMEOUT(confirmBtn->hasFocus(), 2000);

        // Return while Close is focused confirms closing ONLY Tab 1
        QTest::keyClick(confirmBtn, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(!modal->isVisible(), 2000);
        QVERIFY(win.isVisible());
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(tabs->currentWidget(), static_cast<QWidget *>(pane0));
        QTRY_VERIFY_WITH_TIMEOUT(guardPane1.isNull(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(term0->hasFocus(), 2000);
    }

    [[maybe_unused]] static void testClosingLastTabClosesWindowAndHandlesConcurrentExits() {
        auto findCloseButtonForTab = [](QTabBar *bar, int idx) -> QAbstractButton * {
            if (auto *btn = qobject_cast<QAbstractButton *>(bar->tabButton(idx, QTabBar::RightSide))) {
                return btn;
            }
            return qobject_cast<QAbstractButton *>(bar->tabButton(idx, QTabBar::LeftSide));
        };

        // 1. Single-tab window: Cancel keeps window & tab open; Close Window exits window
        {
            MainWindow win;
            win.resize(960, 620);
            win.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win));
            win.activateWindow();

            auto *tabs = win.findChild<QTabWidget *>();
            QVERIFY(tabs != nullptr);
            auto *modal = win.findChild<QWidget *>(QStringLiteral("tabCloseConfirmModal"));
            auto *titleLbl = win.findChild<QLabel *>(QStringLiteral("tabCloseModalTitle"));
            auto *cancelBtn = win.findChild<QPushButton *>(QStringLiteral("tabCloseCancelButton"));
            auto *confirmBtn = win.findChild<QPushButton *>(QStringLiteral("tabCloseConfirmButton"));
            QVERIFY(modal && titleLbl && cancelBtn && confirmBtn);

            QCOMPARE(tabs->count(), 1);
            const QPointer<TerminalTabPane> origPane(qobject_cast<TerminalTabPane *>(tabs->widget(0)));
            QVERIFY(origPane);
            QTRY_VERIFY_WITH_TIMEOUT(origPane->activeTerminal() && origPane->activeTerminal()->hasFocus(), 2000);

            QAbstractButton *closeBtn0 = findCloseButtonForTab(tabs->tabBar(), 0);
            QVERIFY(closeBtn0 != nullptr);
            QTest::mouseClick(closeBtn0, Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
            QCOMPARE(titleLbl->text(), QStringLiteral("Close Window?"));
            QCOMPARE(confirmBtn->text(), QStringLiteral("Close Window"));
            QVERIFY(!win.grab().toImage().isNull());

            QTest::mouseClick(cancelBtn, Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(!modal->isVisible(), 2000);
            QVERIFY(win.isVisible());
            QCOMPARE(tabs->count(), 1);
            QCOMPARE(tabs->widget(0), static_cast<QWidget *>(origPane.data()));

            QTest::mouseClick(findCloseButtonForTab(tabs->tabBar(), 0), Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
            QTest::mouseClick(confirmBtn, Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(!win.isVisible(), 2000);
            QCOMPARE(tabs->count(), 0);
            QTRY_VERIFY_WITH_TIMEOUT(origPane.isNull(), 2000);
        }

        // 2. Single-tab window via Ctrl+Shift+W: confirms and closes the window
        {
            MainWindow win;
            win.resize(960, 620);
            win.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win));
            win.activateWindow();

            auto *tabs = win.findChild<QTabWidget *>();
            QVERIFY(tabs != nullptr);
            auto *modal = win.findChild<QWidget *>(QStringLiteral("tabCloseConfirmModal"));
            auto *confirmBtn = win.findChild<QPushButton *>(QStringLiteral("tabCloseConfirmButton"));
            auto *pane0 = qobject_cast<TerminalTabPane *>(tabs->widget(0));
            QVERIFY(modal && confirmBtn && pane0 && pane0->activeTerminal());
            QTRY_VERIFY_WITH_TIMEOUT(pane0->activeTerminal()->hasFocus(), 2000);

            QTest::keyClick(pane0->activeTerminal(), Qt::Key_W, kCloseTabShortcutMods);
            QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
            QCOMPARE(confirmBtn->text(), QStringLiteral("Close Window"));
            QTest::mouseClick(confirmBtn, Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(!win.isVisible(), 2000);
        }

        // 3. Dynamic last-tab upgrade & auto-dismiss when tabs exit concurrently while modal is open
        {
            MainWindow win;
            win.resize(960, 620);
            win.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win));
            win.activateWindow();

            auto *tabs = win.findChild<QTabWidget *>();
            QVERIFY(tabs != nullptr);
            auto *modal = win.findChild<QWidget *>(QStringLiteral("tabCloseConfirmModal"));
            auto *titleLbl = win.findChild<QLabel *>(QStringLiteral("tabCloseModalTitle"));
            auto *confirmBtn = win.findChild<QPushButton *>(QStringLiteral("tabCloseConfirmButton"));
            QVERIFY(modal && titleLbl && confirmBtn);

            auto *paneA = qobject_cast<TerminalTabPane *>(tabs->widget(0));
            QVERIFY(paneA && paneA->activeTerminal());
            QTRY_VERIFY_WITH_TIMEOUT(paneA->activeTerminal()->hasFocus(), 2000);

            // Auto-dismiss when pending tab itself empties while modal is open
            QTest::keyClick(paneA->activeTerminal(), Qt::Key_T, kNewTabShortcutMods);
            QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 3000);
            auto *paneD = qobject_cast<TerminalTabPane *>(tabs->widget(1));
            QVERIFY(paneD != nullptr);

            QTest::mouseClick(findCloseButtonForTab(tabs->tabBar(), 1), Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
            Q_EMIT paneD->emptied(paneD);
            QTRY_VERIFY_WITH_TIMEOUT(!modal->isVisible(), 2000);
            QVERIFY(win.isVisible());
            QCOMPARE(tabs->count(), 1);
            QCOMPARE(tabs->widget(0), static_cast<QWidget *>(paneA));
            QTRY_VERIFY_WITH_TIMEOUT(paneA->activeTerminal()->hasFocus(), 2000);

            // Open Tab 1 again, show close modal ("Close Tab"), then let Tab 0 exit -> dynamically switches to "Close Window"
            QTest::keyClick(paneA->activeTerminal(), Qt::Key_T, kNewTabShortcutMods);
            QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 3000);
            const QPointer<TerminalTabPane> paneB(qobject_cast<TerminalTabPane *>(tabs->widget(1)));
            QVERIFY(paneB);

            QTest::mouseClick(findCloseButtonForTab(tabs->tabBar(), 1), Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
            QCOMPARE(titleLbl->text(), QStringLiteral("Close Tab?"));
            QCOMPARE(confirmBtn->text(), QStringLiteral("Close Tab"));

            Q_EMIT paneA->emptied(paneA);
            QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 1, 2000);
            QVERIFY(modal->isVisible());
            QCOMPARE(tabs->widget(0), static_cast<QWidget *>(paneB.data()));
            QCOMPARE(titleLbl->text(), QStringLiteral("Close Window?"));
            QCOMPARE(confirmBtn->text(), QStringLiteral("Close Window"));

            QTest::mouseClick(confirmBtn, Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(!win.isVisible(), 2000);
            QTRY_VERIFY_WITH_TIMEOUT(paneB.isNull(), 2000);
        }
    }

    [[maybe_unused]] static void testAdaptiveTabBarSizing() {
        MainWindow win;
        win.resize(1000, 600);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.activateWindow();

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QTabBar *bar = tabs->tabBar();
        QVERIFY(bar != nullptr);
        QCOMPARE(bar->elideMode(), Qt::ElideMiddle);

        auto verifyCloseButtonsInsideTabs = [&](int expectedCount) {
            for (int i = 0; i < expectedCount; ++i) {
                auto *btn = qobject_cast<QAbstractButton *>(bar->tabButton(i, QTabBar::RightSide));
                QVERIFY2(btn != nullptr, qPrintable(QStringLiteral("Missing close button on tab %1").arg(i)));
                QCOMPARE(btn->objectName(), QStringLiteral("tabCloseButton"));
                const QRect tr = bar->tabRect(i);
                const QRect br = btn->geometry();
                if (bar->rect().contains(tr)) {
                    QVERIFY(btn->isVisible());
                }
                QVERIFY2(tr.contains(br),
                         qPrintable(QStringLiteral("Close button %1,%2 %3x%4 outside tab %5,%6 %7x%8")
                                        .arg(br.x()).arg(br.y()).arg(br.width()).arg(br.height())
                                        .arg(tr.x()).arg(tr.y()).arg(tr.width()).arg(tr.height())));
                QVERIFY2(tr.right() - br.right() >= 6,
                         qPrintable(QStringLiteral("Close button too close to right edge: tr.right=%1 br.right=%2")
                                        .arg(tr.right()).arg(br.right())));
            }
        };

        // Short path title must NOT shrink tab below preferred width (200px)
        tabs->setTabText(0, QStringLiteral("~"));
        QApplication::processEvents();
        QCOMPARE(bar->tabRect(0).width(), 200);
        verifyCloseButtonsInsideTabs(1);

        // Verify unhovered close button renders visible bright "×" pixels
        {
            auto *btn0 = qobject_cast<QAbstractButton *>(bar->tabButton(0, QTabBar::RightSide));
            QVERIFY(btn0 != nullptr);
            const QImage btnImg = btn0->grab().toImage().convertToFormat(QImage::Format_ARGB32);
            QVERIFY(!btnImg.isNull());
            int brightGlyphPx = 0;
            for (int y = 0; y < btnImg.height(); ++y) {
                for (int x = 0; x < btnImg.width(); ++x) {
                    const QColor c = btnImg.pixelColor(x, y);
                    if (c.alpha() >= 180 && (c.red() + c.green() + c.blue()) >= 480) {
                        ++brightGlyphPx;
                    }
                }
            }
            QVERIFY2(brightGlyphPx >= 8,
                     qPrintable(QStringLiteral("Unhovered close button lacks visible × glyph pixels (got %1)")
                                    .arg(brightGlyphPx)));
        }

        // Very long path title must stay capped at preferred width (200px)
        tabs->setTabText(0, QStringLiteral("/home/ak/projects/very/deeply/nested/workspace/directory/path"));
        QApplication::processEvents();
        QCOMPARE(bar->tabRect(0).width(), 200);
        verifyCloseButtonsInsideTabs(1);

        // 3 tabs on 1000px window still have plenty of space -> all remain 200px
        for (int i = 0; i < 2; ++i) {
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_T, kNewTabShortcutMods);
            QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), i + 2, 3000);
        }
        tabs->setTabText(1, QStringLiteral("/"));
        tabs->setTabText(2, QStringLiteral("zsh"));
        QApplication::processEvents();
        for (int i = 0; i < 3; ++i) {
            QCOMPARE(bar->tabRect(i).width(), 200);
        }
        verifyCloseButtonsInsideTabs(3);

        // Add 3 more tabs (total 6 -> 1200px > ~970px container): tabs shrink evenly to fit
        for (int i = 0; i < 3; ++i) {
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_T, kNewTabShortcutMods);
            QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), i + 4, 3000);
        }
        QApplication::processEvents();
        const int shrunkWidth = bar->tabRect(0).width();
        QVERIFY2(shrunkWidth < 200 && shrunkWidth >= 90,
                 qPrintable(QStringLiteral("Expected shrunk width in [90, 200), got %1").arg(shrunkWidth)));
        for (int i = 1; i < 6; ++i) {
            QCOMPARE(bar->tabRect(i).width(), shrunkWidth);
        }
        QVERIFY(shrunkWidth * 6 <= tabs->width());
        verifyCloseButtonsInsideTabs(6);

        // Widening window so 6 * 200 fits restores tabs back to 200px
        win.resize(1400, 600);
        QTRY_COMPARE_WITH_TIMEOUT(bar->tabRect(0).width(), 200, 2000);
        for (int i = 1; i < 6; ++i) {
            QCOMPARE(bar->tabRect(i).width(), 200);
        }
        verifyCloseButtonsInsideTabs(6);

        // Narrowing window below 6 * 90 clamps tabs to minimum floor (90px)
        win.resize(450, 600);
        QTRY_COMPARE_WITH_TIMEOUT(bar->tabRect(0).width(), 90, 2000);
        verifyCloseButtonsInsideTabs(6);
    }

    [[maybe_unused]] static void testTabRenamingModalContextMenusAndSolarForgeChrome() {
        MainWindow win;
        win.resize(1100, 640);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.activateWindow();

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QTabBar *bar = tabs->tabBar();
        QVERIFY(bar != nullptr);
        auto *pane0 = qobject_cast<TerminalTabPane *>(tabs->widget(0));
        QVERIFY(pane0 && pane0->activeTerminal());
        TerminalWidget *term0 = pane0->activeTerminal();
        QTRY_VERIFY_WITH_TIMEOUT(term0->hasFocus(), 2000);
#ifdef Q_OS_WIN
        // Wait for ConPTY's initial shell OSC 0 title + prompt to settle so async shell
        // startup cannot overwrite the synthetic OSC 2 title injected below.
        QTRY_VERIFY_WITH_TIMEOUT(
            !term0->title().isEmpty() && term0->plainTextSnapshot().contains(QLatin1Char('>')),
            kLiveShellTimeoutMs);
        QTest::qWait(80);
#else
        // Wait for the POSIX shell's initial rc/prompt (e.g. Debian/Ubuntu default .bashrc
        // PS1 OSC 0 title) to settle before injecting synthetic OSC 2 title changes below.
        QTest::keyClicks(term0, QStringLiteral("printf '%s%s\\n' __RENAME_ READY__"));
        QTest::keyClick(term0, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(
            term0->plainTextSnapshot().contains(QLatin1String("__RENAME_READY__")),
            kLiveShellTimeoutMs);
        QTest::qWait(100);
#endif

        auto *renameModal = win.findChild<QWidget *>(QStringLiteral("tabRenameModal"));
        auto *renameInput = win.findChild<QLineEdit *>(QStringLiteral("tabRenameInput"));
        auto *renameResetBtn = win.findChild<QPushButton *>(QStringLiteral("tabRenameResetButton"));
        auto *renameSaveBtn = win.findChild<QPushButton *>(QStringLiteral("tabRenameSaveButton"));
        QVERIFY(renameModal && renameInput && renameResetBtn && renameSaveBtn);
        QVERIFY(!renameModal->isVisible());

        // 1. Ctrl+Shift+A opens rename modal; Escape cancels and restores terminal focus
        QTest::keyClick(term0, Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY_WITH_TIMEOUT(renameModal->isVisible(), 2000);
        QVERIFY(!renameResetBtn->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(renameInput->hasFocus(), 2000);
        QVERIFY(!win.grab().toImage().isNull());

        QTest::keyClick(renameInput, Qt::Key_Escape);
        QTRY_VERIFY_WITH_TIMEOUT(!renameModal->isVisible(), 2000);
        QVERIFY(!pane0->hasCustomTitle());
        QTRY_VERIFY_WITH_TIMEOUT(term0->hasFocus(), 2000);

        // 2. Double-clicking tab opens rename modal; saving sets persistent custom title
        const QPoint tab0Center = bar->tabRect(0).center();
        QTest::mouseDClick(bar, Qt::LeftButton, Qt::NoModifier, tab0Center);
        QTRY_VERIFY_WITH_TIMEOUT(renameModal->isVisible(), 2000);
        renameInput->setText(QStringLiteral("API Server"));
        QTest::keyClick(renameInput, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(!renameModal->isVisible(), 2000);
        QVERIFY(pane0->hasCustomTitle());
        QCOMPARE(pane0->customTitle(), QStringLiteral("API Server"));
        QCOMPARE(tabs->tabText(0), QStringLiteral("API Server"));
        QVERIFY(win.windowTitle().startsWith(QLatin1String("API Server")));
        QTRY_VERIFY_WITH_TIMEOUT(term0->hasFocus(), 2000);

        // Dynamic shell OSC 2 title changes must NOT overwrite a custom tab name
        term0->feedVtBytes(QByteArrayLiteral("\x1b]2;/tmp/dynamic-shell-title\x07"));
        QApplication::processEvents();
        QCOMPARE(tabs->tabText(0), QStringLiteral("API Server"));

        // 3. Re-opening rename modal exposes Reset button; clicking Reset restores live shell title
        QTest::keyClick(term0, Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY_WITH_TIMEOUT(renameModal->isVisible(), 2000);
        QVERIFY(renameResetBtn->isVisible());
        QTest::mouseClick(renameResetBtn, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!renameModal->isVisible(), 2000);
        QVERIFY(!pane0->hasCustomTitle());
        QCOMPARE(tabs->tabText(0), QStringLiteral("/tmp/dynamic-shell-title"));
        QTRY_VERIFY_WITH_TIMEOUT(term0->hasFocus(), 2000);

        // 4. Tab bar right-click opens Solar Forge context menu with Rename / Duplicate / Close
        QContextMenuEvent tabCtxEv(QContextMenuEvent::Mouse, tab0Center, bar->mapToGlobal(tab0Center));
        QCoreApplication::sendEvent(bar, &tabCtxEv);
        auto *tabMenu = win.findChild<QMenu *>(QStringLiteral("tabBarContextMenu"));
        QTRY_VERIFY_WITH_TIMEOUT((tabMenu = win.findChild<QMenu *>(QStringLiteral("tabBarContextMenu"))) != nullptr &&
                                     tabMenu->isVisible(),
                                 2000);
        QVERIFY(tabMenu->styleSheet().contains(QLatin1String("#FFD300")));
        bool hasRenameInTabMenu = false;
        bool hasDuplicateInTabMenu = false;
        QAction *dupAction = nullptr;
        for (QAction *act : tabMenu->actions()) {
            if (act->text().contains(QLatin1String("Rename Tab"))) {
                hasRenameInTabMenu = true;
            }
            if (act->text().contains(QLatin1String("Duplicate Tab"))) {
                hasDuplicateInTabMenu = true;
                dupAction = act;
            }
        }
        QVERIFY(hasRenameInTabMenu);
        QVERIFY(hasDuplicateInTabMenu);
        QVERIFY(dupAction != nullptr);
        dupAction->trigger();
        tabMenu->close();
        QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 3000);

        // Switching tabs drives sliding Solar Forge active indicator & paints cleanly
        tabs->setCurrentIndex(0);
        QApplication::processEvents();
        tabs->setCurrentIndex(1);
        QApplication::processEvents();
        QVERIFY(!win.grab().toImage().isNull());

        // 5. Terminal right-click opens Solar Forge menu with Rename Tab… wired to rename modal
        auto *pane1 = qobject_cast<TerminalTabPane *>(tabs->widget(1));
        QVERIFY(pane1 && pane1->activeTerminal());
        TerminalWidget *term1 = pane1->activeTerminal();
        QTest::mouseClick(term1, Qt::RightButton, Qt::NoModifier, QPoint(40, 40));
        QMenu *termMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((termMenu = term1->findChild<QMenu *>(QStringLiteral("terminalContextMenu"))) != nullptr &&
                                     termMenu->isVisible(),
                                 2000);
        QVERIFY(termMenu->styleSheet().contains(QLatin1String("#FFD300")));
        auto *paneSplitsMenu = termMenu->findChild<QMenu *>(QStringLiteral("paneSplitsSubMenu"));
        QVERIFY(paneSplitsMenu != nullptr);
        QAction *termRenameAct = nullptr;
        for (QAction *act : paneSplitsMenu->actions()) {
            if (act->text().contains(QLatin1String("Rename Tab"))) {
                termRenameAct = act;
                break;
            }
        }
        QVERIFY(termRenameAct != nullptr);
        termMenu->close();
        termRenameAct->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(renameModal->isVisible(), 2000);
        renameInput->setText(QStringLiteral("Logs"));
        QTest::mouseClick(renameSaveBtn, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!renameModal->isVisible(), 2000);
        QCOMPARE(tabs->tabText(1), QStringLiteral("Logs"));

        // 6. Reordering tabs keeps custom close buttons inside tabs and dynamically targets moved tab
        bar->moveTab(1, 0);
        QApplication::processEvents();
        QCOMPARE(tabs->tabText(0), QStringLiteral("Logs"));
        auto *movedCloseBtn = qobject_cast<QAbstractButton *>(bar->tabButton(0, QTabBar::RightSide));
        QVERIFY(movedCloseBtn != nullptr);
        QVERIFY(bar->tabRect(0).contains(movedCloseBtn->geometry()));
        QTest::mouseClick(movedCloseBtn, Qt::LeftButton);
        auto *closeModal = win.findChild<QWidget *>(QStringLiteral("tabCloseConfirmModal"));
        auto *closeTargetLbl = win.findChild<QLabel *>(QStringLiteral("tabCloseModalTarget"));
        auto *closeCancelBtn = win.findChild<QPushButton *>(QStringLiteral("tabCloseCancelButton"));
        QVERIFY(closeModal && closeTargetLbl && closeCancelBtn);
        QTRY_VERIFY_WITH_TIMEOUT(closeModal->isVisible(), 2000);
        QVERIFY(closeTargetLbl->text().contains(QLatin1String("Logs")));
        QTest::mouseClick(closeCancelBtn, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!closeModal->isVisible(), 2000);
    }

    [[maybe_unused]] static void testConfiguredDesktopLauncherAndWaylandIdentity() {
#if !defined(Q_OS_LINUX)
        QSKIP("FreeDesktop .desktop launcher check is Linux-only");
#endif
        QString desktopPath = QString::fromLocal8Bit(qgetenv("GHOSTTY_UNION_BUILD_DESKTOP"));
        if (desktopPath.isEmpty()) {
            desktopPath = QDir(QCoreApplication::applicationDirPath())
                              .filePath(QStringLiteral("ghostty-union.desktop"));
        }
        QVERIFY(!desktopPath.isEmpty());
        QFile f(desktopPath);
        QVERIFY2(f.open(QIODevice::ReadOnly | QIODevice::Text), "Configured ghostty-union.desktop missing");
        const QString content = QString::fromUtf8(f.readAll());
        QVERIFY(!content.contains(QLatin1String("@GHOSTTY_UNION_")));
        QVERIFY(content.contains(QLatin1String("TryExec=/")));
        QVERIFY(content.contains(QLatin1String("Exec=/")));
        QVERIFY(content.contains(QLatin1String("StartupWMClass=ghostty-union")));
        QVERIFY(content.contains(QLatin1String("X-TerminalArgDir=--working-directory=")));
    }

};

#include "smoke_test.moc"

} // namespace

QTEST_MAIN(GhosttyUnionSmokeTest)
