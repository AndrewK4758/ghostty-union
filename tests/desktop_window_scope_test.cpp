#include "AppConfig.h"
#include "DaemonIpcClient.h"
#include "MainWindow.h"
#include "MobileHandoffController.h"
#include "MobilePairDialog.h"
#include "PairedDevicesWriter.h"
#include "SessionState.h"
#include "TerminalBackend.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "TestShellIsolation.h"
#include "WorkspaceLayoutSync.h"
#include "desktop_tabs_test_helpers.h"

#include <QAction>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMenu>
#include <QSet>
#include <QTabWidget>
#include <QUuid>
#include <QtTest/QtTest>

using namespace GhosttyUnionConfig;
using namespace GhosttyUnionHandoff;
using namespace GhosttyUnionSession;
using namespace GhosttyUnionTabsTest;
using namespace ghostty_union::proto;

namespace {

class FakeWindowBackend final : public TerminalBackend {
    Q_OBJECT
public:
    explicit FakeWindowBackend(QObject *parent = nullptr) : TerminalBackend(parent) {}

    Kind kind() const noexcept override { return Kind::DaemonBacked; }
    bool start(const ShellLaunchPlan &, const QString &pid, const QString &, uint16_t cols, uint16_t rows) override {
        m_paneId = pid;
        m_active = true;
        ++startCalls;
        lastStartDims = QSize(cols, rows);
        return true;
    }
    void stop(bool detachOnly) override {
        ++stopCalls;
        lastStopDetachOnly = detachOnly;
        m_active = false;
    }
    bool isActive() const noexcept override { return m_active; }
    void writeBytes(const uint8_t *, size_t) override {}
    void resize(uint16_t cols, uint16_t rows, uint32_t, uint32_t) override { ++resizeCalls; lastResizeDims = QSize(cols, rows); }
    QString foregroundCwd() const override { return QStringLiteral("/tmp"); }
    bool isEchoOffCanonical() const override { return false; }
    bool isMobileLeased() const noexcept override { return m_leased; }
    uint64_t leaseEpoch() const noexcept override { return m_epoch; }
    QSize leasedDimensions() const noexcept override { return m_leasedDims; }
    QString leaseHolderDeviceId() const override { return m_holderDev; }
    void requestAcquireLease(uint16_t, uint16_t, bool) override {}
    void retryAttachWithFormatter() override {}
    void emitLease(bool leased, uint16_t cols, uint16_t rows, const QString &dev = {}) {
        m_leased = leased; m_leasedDims = QSize(cols, rows); m_holderDev = dev; ++m_epoch;
        Q_EMIT leaseStateChanged(leased, m_epoch, cols, rows, dev);
    }
    QString m_paneId, m_holderDev;
    bool m_active = false, m_leased = false, lastStopDetachOnly = true;
    uint64_t m_epoch = 1;
    QSize m_leasedDims, lastStartDims, lastResizeDims;
    int startCalls = 0, resizeCalls = 0, stopCalls = 0;
};

SessionSplitNode makeLeaf(const QString &cwd, const QString &paneId) {
    SessionSplitNode n;
    n.type = SessionSplitNode::Type::Terminal; n.cwd = cwd; n.paneId = paneId; n.active = true;
    n.shellProfileId = QStringLiteral("sh"); n.shellProgram = QStringLiteral("/bin/sh");
    return n;
}

SessionWindowState makeTwoTabState(const QString &cwd, const QString &t0Name, const QString &p0,
                                   const QString &t1Name, const QString &p1) {
    SessionWindowState win;
    win.activeTabIndex = 1;
    win.tabs = {{t0Name, {}, makeLeaf(cwd, p0)}, {t1Name, {}, makeLeaf(cwd, p1)}};
    return win;
}

QString newUuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces).toLower(); }

void writePairedDevice(const QString &pdPath) {
    QFile::remove(pdPath);
    PairedDevicesWriter writer(pdPath, false);
    PairedDeviceEntry dev{QStringLiteral("phone-1"), QStringLiteral("Phone 1"),
                          randomB64Key(), randomB64Key(), QStringLiteral("wss://relay.example.com"), {}};
    QVERIFY(writer.commitPairedDevice(dev, nullptr).ok);
}

QSet<QString> layoutPaneIds(const LocalWorkspaceLayoutFrame &frame) {
    QSet<QString> out;
    for (const auto &t : frame.tabs) for (const auto &p : t.pane_ids) out.insert(QString::fromStdString(p));
    return out;
}

int countOpFrames(const std::vector<FrameVariant> &frames, PairControlOp op) {
    int count = 0;
    for (const auto &f : frames) if (const auto *pc = std::get_if<LocalPairControlFrame>(&f); pc && pc->op == op) ++count;
    return count;
}

bool workspaceMenuHasAction(MainWindow &win, QLatin1String name) {
    win.showWorkspaceSetupMenu();
    QMenu *menu = nullptr;
    for (auto *m : win.findChildren<QMenu *>()) if (m->isVisible()) { menu = m; break; }
    bool found = false;
    if (menu) {
        for (const QAction *a : menu->actions()) if (a->objectName() == name) found = true;
        menu->close();
    }
    return found;
}

} // namespace

class DesktopWindowScopeTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() {
        QVERIFY(ensureCryptoInit().ok());
        QVERIFY(m_iso.activate());
        m_sockPath = resolveDaemonSocketPath();
        m_pdPath = resolvePairedDevicesPath();
        m_relayEnvPath = resolveRelayEnvPath();
    }

    void testDaemonSpawnSetsAppliedDimsAndSkipsInitialEchoResize() {
        TerminalWidget term(m_iso.rootPath(), nullptr, /*startShell=*/true);
        auto *fake = new FakeWindowBackend(&term);
        term.attachDaemonBackend(fake);
        term.resize(840, 520);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));
        QTRY_COMPARE_WITH_TIMEOUT(fake->startCalls, 1, 1000);
        QCOMPARE(fake->resizeCalls, 0);

        // Initial Desktop LeaseState echo must not trigger a redundant resize().
        fake->emitLease(false,
                        static_cast<uint16_t>(fake->lastStartDims.width()),
                        static_cast<uint16_t>(fake->lastStartDims.height()));
        QTest::qWait(60);
        QCOMPARE(fake->resizeCalls, 0);

        // Entering mobile lease updates VT only; exiting mobile lease restores desktop size
        // even without a desktop window resize.
        const QSize startDims = fake->lastStartDims;
        fake->emitLease(true, 48, 22, QStringLiteral("phone-1"));
        QTest::qWait(40);
        QCOMPARE(fake->resizeCalls, 0);

        fake->emitLease(false, 48, 22);
        QTRY_COMPARE_WITH_TIMEOUT(fake->resizeCalls, 1, 1000);
        QCOMPARE(fake->lastResizeDims, startDims);

        // Returning to desktop at matching dims (e.g. Pull Back) triggers 0 redundant resizes.
        fake->emitLease(true, 48, 22, QStringLiteral("phone-1"));
        fake->emitLease(false, static_cast<uint16_t>(startDims.width()),
                        static_cast<uint16_t>(startDims.height()));
        QTest::qWait(60);
        QCOMPARE(fake->resizeCalls, 1);
    }

    void testCloseEventTerminatesClosingWindowPanesAndStopsOwnedHandoffOnly() {
        const QString fakeSock = QDir(QFileInfo(m_sockPath).absolutePath()).filePath(QStringLiteral("close-scope.sock"));
        QLocalServer::removeServer(fakeSock);
        QLocalServer server;
        QVERIFY(server.listen(fakeSock));
        QLocalSocket *serverConn = nullptr;
        QByteArray serverRx;
        std::vector<FrameVariant> rxFrames;
        connect(&server, &QLocalServer::newConnection, this, [&]() {
            serverConn = server.nextPendingConnection();
            connect(serverConn, &QLocalSocket::readyRead, this, [&]() {
                serverRx.append(serverConn->readAll());
                auto decoded = drainDecodedFrames(serverRx);
                rxFrames.insert(rxFrames.end(), decoded.begin(), decoded.end());
            });
        });
        writePairedDevice(m_pdPath);
        auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults());
        cfg->window.confirmTabClose = false;
        cfg->window.confirmWindowCloseSession = false;

        MobileHandoffController ctrl(fakeSock, m_pdPath, m_relayEnvPath, false);
        ctrl.applyConfig(cfg);
        QVERIFY(ctrl.ipcClient()->connectToDaemon(false, 2000));
        QTRY_VERIFY_WITH_TIMEOUT(serverConn != nullptr, 2000);

        MainWindow winA(m_iso.rootPath(), nullptr, std::nullopt, std::nullopt, cfg, {}, {}, nullptr, nullptr, &ctrl);
        MainWindow winB(m_iso.rootPath(), nullptr, std::nullopt, std::nullopt, cfg, {}, {}, nullptr, nullptr, &ctrl);
        winA.resize(760, 480); winB.resize(760, 480); winA.show(); winB.show();
        QVERIFY(QTest::qWaitForWindowExposed(&winA) && QTest::qWaitForWindowExposed(&winB));

        TerminalWidget *termA = winA.findChild<TerminalTabPane *>()->activeTerminal();
        TerminalWidget *termB = winB.findChild<TerminalTabPane *>()->activeTerminal();
        QVERIFY(termA && termB);
        auto *fakeA = new FakeWindowBackend(termA);
        auto *fakeB = new FakeWindowBackend(termB);
        termA->attachDaemonBackend(fakeA); termB->attachDaemonBackend(fakeB);
        QVERIFY(fakeA->start({}, newUuid(), {}, 80, 24) && fakeB->start({}, newUuid(), {}, 80, 24));

        ctrl.setHandoffOwner(&winA);
        QVERIFY(ctrl.startHandoff());
        QTest::qWait(30);
        serverRx.clear();
        rxFrames.clear();

        // Closing non-owner winB terminates only winB panes and leaves winA handoff alive.
        winB.close();
        QCOMPARE(fakeB->stopCalls, 1);
        QVERIFY(!fakeB->lastStopDetachOnly);
        QCOMPARE(fakeA->stopCalls, 0);
        QCOMPARE(ctrl.handoffOwner(), static_cast<QObject *>(&winA));
        QVERIFY(ctrl.isHandoffActive());
        QTest::qWait(30);
        QCOMPARE(countOpFrames(rxFrames, PairControlOp::StopHandoff), 0);

        // Closing owner winA terminates winA panes, clears ownership, and emits StopHandoff.
        winA.close();
        QCOMPARE(fakeA->stopCalls, 1);
        QVERIFY(!fakeA->lastStopDetachOnly);
        QCOMPARE(ctrl.handoffOwner(), static_cast<QObject *>(nullptr));
        QVERIFY(!ctrl.isHandoffActive());
        QTRY_COMPARE_WITH_TIMEOUT(countOpFrames(rxFrames, PairControlOp::StopHandoff), 1, 2000);
        QLocalServer::removeServer(fakeSock);
    }

    void testMultiWindowIsolationPullBackAndRightClickParity() {
        const QString fakeSock = QDir(QFileInfo(m_sockPath).absolutePath()).filePath(QStringLiteral("multi-win.sock"));
        QLocalServer::removeServer(fakeSock);
        QLocalServer server;
        QVERIFY(server.listen(fakeSock));
        QLocalSocket *serverConn = nullptr;
        QByteArray serverRx;
        std::vector<FrameVariant> rxFrames;
        connect(&server, &QLocalServer::newConnection, this, [&]() {
            serverConn = server.nextPendingConnection();
            connect(serverConn, &QLocalSocket::readyRead, this, [&]() {
                serverRx.append(serverConn->readAll());
                auto decoded = drainDecodedFrames(serverRx);
                rxFrames.insert(rxFrames.end(), decoded.begin(), decoded.end());
            });
        });
        writePairedDevice(m_pdPath);
        auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults());
        cfg->session.daemonEnabled = true;
        cfg->window.confirmTabClose = false;
        cfg->window.confirmWindowCloseSession = false;

        MobileHandoffController ctrl(fakeSock, m_pdPath, m_relayEnvPath, false);
        ctrl.applyConfig(cfg);
        QVERIFY(ctrl.ipcClient()->connectToDaemon(false, 2000));
        QTRY_VERIFY_WITH_TIMEOUT(serverConn != nullptr, 2000);

        const QString pA0 = newUuid(), pA1 = newUuid(), pB0 = newUuid(), pB1 = newUuid();
        MainWindow winA(makeTwoTabState(m_iso.rootPath(), QStringLiteral("A0"), pA0, QStringLiteral("A1"), pA1),
                        nullptr, std::nullopt, cfg, {}, {}, nullptr, nullptr, &ctrl);
        MainWindow winB(makeTwoTabState(m_iso.rootPath(), QStringLiteral("B0"), pB0, QStringLiteral("B1"), pB1),
                        nullptr, std::nullopt, cfg, {}, {}, nullptr, nullptr, &ctrl);
        winA.resize(900, 560); winB.resize(900, 560); winA.show(); winB.show();
        QVERIFY(QTest::qWaitForWindowExposed(&winA) && QTest::qWaitForWindowExposed(&winB));
        QTest::qWait(80);

        auto *tabsA = winA.findChild<QTabWidget *>();
        QVERIFY(tabsA != nullptr);
        auto *paneA0 = qobject_cast<TerminalTabPane *>(tabsA->widget(0));
        auto *paneA1 = qobject_cast<TerminalTabPane *>(tabsA->widget(1));
        QVERIFY(paneA0 && paneA1);
        paneA0->terminals()[0]->resize(0, 0);

        // When handoffOwner is null and winB has the Pair dialog open, pairingCompleted runs winA's
        // slot first: winA must emit 0 spawns / 0 0x86 frames while winB claims ownership.
        serverRx.clear(); rxFrames.clear();
        winB.openMobilePairDialog();
        Q_EMIT ctrl.pairingCompleted(QStringLiteral("phone-1"), QStringLiteral("Phone 1"));
        QTest::qWait(60);
        QCOMPARE(ctrl.handoffOwner(), static_cast<QObject *>(&winB));
        for (const auto &f : rxFrames) {
            if (const auto *sp = std::get_if<LocalSpawnPaneFrame>(&f)) {
                QVERIFY(QString::fromStdString(sp->pane_id) != pA0);
            } else if (const auto *ly = std::get_if<LocalWorkspaceLayoutFrame>(&f)) {
                const QSet<QString> ids = layoutPaneIds(*ly);
                QVERIFY(!ids.contains(pA0) && !ids.contains(pA1));
            }
        }
        winB.mobilePairDialog()->dismiss();
        winB.pullBackAllFromMobile();
        QCOMPARE(ctrl.handoffOwner(), static_cast<QObject *>(nullptr));

        // winB claims ownership via sendWorkspaceToMobile().
        serverRx.clear(); rxFrames.clear();
        winB.sendWorkspaceToMobile();
        QTest::qWait(60);
        QCOMPARE(ctrl.handoffOwner(), static_cast<QObject *>(&winB));
        QVERIFY(ctrl.isHandoffActive());
        int startPosB = -1, layoutPosB = -1;
        for (int i = 0; i < static_cast<int>(rxFrames.size()); ++i) {
            if (const auto *ly = std::get_if<LocalWorkspaceLayoutFrame>(&rxFrames[static_cast<size_t>(i)])) {
                const QSet<QString> ids = layoutPaneIds(*ly);
                QVERIFY(ids.contains(pB0) && ids.contains(pB1) && !ids.contains(pA0) && !ids.contains(pA1));
                layoutPosB = i;
            } else if (const auto *pc = std::get_if<LocalPairControlFrame>(&rxFrames[static_cast<size_t>(i)]);
                       pc && pc->op == PairControlOp::StartHandoff) {
                startPosB = i;
            }
        }
        QVERIFY(layoutPosB >= 0 && startPosB > layoutPosB);

        // Workspace menu reflects per-window ownership: owner sees Pull Back, non-owner sees Send.
        QVERIFY(workspaceMenuHasAction(winB, QLatin1String("mobilePullBackAction")));
        QVERIFY(!workspaceMenuHasAction(winB, QLatin1String("mobileSendAction")));
        QVERIFY(workspaceMenuHasAction(winA, QLatin1String("mobileSendAction")));
        QVERIFY(!workspaceMenuHasAction(winA, QLatin1String("mobilePullBackAction")));

        // Non-owner winA layout sync, pairingCompleted (dialog closed), and pullBack cannot hijack winB.
        serverRx.clear(); rxFrames.clear();
        auto *syncA = winA.findChild<WorkspaceLayoutSync *>();
        QVERIFY(syncA && !syncA->syncNow(/*force=*/true));
        syncA->scheduleSync(/*resetDedupCache=*/true);
        Q_EMIT ctrl.pairingCompleted(QStringLiteral("phone-1"), QStringLiteral("Phone 1"));
        QTest::qWait(40);
        winA.pullBackAllFromMobile();
        QTest::qWait(40);
        QCOMPARE(ctrl.handoffOwner(), static_cast<QObject *>(&winB));
        QVERIFY(ctrl.isHandoffActive());
        for (const auto &f : rxFrames) {
            if (const auto *ly = std::get_if<LocalWorkspaceLayoutFrame>(&f)) {
                const QSet<QString> ids = layoutPaneIds(*ly);
                QVERIFY(!ids.contains(pA0) && !ids.contains(pA1));
            }
        }

        // Right-click Send to Mobile (requestSendToMobile) on winA claims owner, spawns hidden pA0,
        // and flushes 0x86 strictly before StartHandoff.
        serverRx.clear(); rxFrames.clear();
        paneA1->activeTerminal()->requestSendToMobile();
        QTest::qWait(80);
        QCOMPARE(ctrl.handoffOwner(), static_cast<QObject *>(&winA));
        QVERIFY(ctrl.isHandoffActive());
        int spawnA0Pos = -1, layoutAPos = -1, startAPos = -1;
        for (int i = 0; i < static_cast<int>(rxFrames.size()); ++i) {
            if (const auto *sp = std::get_if<LocalSpawnPaneFrame>(&rxFrames[static_cast<size_t>(i)]);
                sp && QString::fromStdString(sp->pane_id) == pA0) {
                spawnA0Pos = i;
                QVERIFY(sp->cols >= 80 && sp->rows >= 24);
            } else if (const auto *ly = std::get_if<LocalWorkspaceLayoutFrame>(&rxFrames[static_cast<size_t>(i)])) {
                const QSet<QString> ids = layoutPaneIds(*ly);
                QVERIFY(ids.contains(pA0) && ids.contains(pA1) && !ids.contains(pB0) && !ids.contains(pB1));
                layoutAPos = i;
            } else if (const auto *pc = std::get_if<LocalPairControlFrame>(&rxFrames[static_cast<size_t>(i)]);
                       pc && pc->op == PairControlOp::StartHandoff) {
                startAPos = i;
            }
        }
        QVERIFY(spawnA0Pos >= 0 && layoutAPos > spawnA0Pos && startAPos > layoutAPos);

        // winB is now non-owner; winA pullBack clears owner.
        QVERIFY(!winB.findChild<WorkspaceLayoutSync *>()->syncNow(/*force=*/true));
        winA.pullBackAllFromMobile();
        QCOMPARE(ctrl.handoffOwner(), static_cast<QObject *>(nullptr));
        QVERIFY(!ctrl.isHandoffActive());
        QLocalServer::removeServer(fakeSock);
    }

private:
    GhosttyUnionTest::ShellTestIsolation m_iso;
    QString m_sockPath;
    QString m_pdPath;
    QString m_relayEnvPath;
};

QTEST_MAIN(DesktopWindowScopeTest)
#include "desktop_window_scope_test.moc"
