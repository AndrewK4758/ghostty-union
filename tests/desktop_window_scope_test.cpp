#include "AppConfig.h"
#include "DaemonIpcClient.h"
#include "MainWindow.h"
#include "MobileHandoffController.h"
#include "PairedDevicesWriter.h"
#include "SessionState.h"
#include "TerminalBackend.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "TestShellIsolation.h"
#include "WorkspaceLayoutSync.h"
#include "desktop_tabs_test_helpers.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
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
    void resize(uint16_t cols, uint16_t rows, uint32_t, uint32_t) override {
        ++resizeCalls;
        lastResizeDims = QSize(cols, rows);
    }
    QString foregroundCwd() const override { return QStringLiteral("/tmp"); }
    bool isEchoOffCanonical() const override { return false; }
    bool isMobileLeased() const noexcept override { return m_leased; }
    uint64_t leaseEpoch() const noexcept override { return m_epoch; }
    QSize leasedDimensions() const noexcept override { return m_leasedDims; }
    QString leaseHolderDeviceId() const override { return m_holderDev; }
    void requestAcquireLease(uint16_t, uint16_t, bool) override {}
    void retryAttachWithFormatter() override {}

    void emitLease(bool leased, uint16_t cols, uint16_t rows, const QString &dev = {}) {
        m_leased = leased;
        m_leasedDims = QSize(cols, rows);
        m_holderDev = dev;
        ++m_epoch;
        Q_EMIT leaseStateChanged(leased, m_epoch, cols, rows, dev);
    }

    QString m_paneId;
    bool m_active = false;
    bool m_leased = false;
    uint64_t m_epoch = 1;
    QSize m_leasedDims;
    QString m_holderDev;
    int startCalls = 0;
    QSize lastStartDims;
    int resizeCalls = 0;
    QSize lastResizeDims;
    int stopCalls = 0;
    bool lastStopDetachOnly = true;
};

SessionSplitNode makeLeaf(const QString &cwd, const QString &paneId) {
    SessionSplitNode node;
    node.type = SessionSplitNode::Type::Terminal;
    node.cwd = cwd;
    node.paneId = paneId;
    node.active = true;
    node.shellProfileId = QStringLiteral("sh");
    node.shellProgram = QStringLiteral("/bin/sh");
    return node;
}

SessionWindowState makeTwoTabState(const QString &cwd,
                                   const QString &title0,
                                   const QString &p0,
                                   const QString &title1,
                                   const QString &p1) {
    SessionWindowState win;
    win.activeTabIndex = 1;
    SessionTabState t0;
    t0.customTitle = title0;
    t0.root = makeLeaf(cwd, p0);
    SessionTabState t1;
    t1.customTitle = title1;
    t1.root = makeLeaf(cwd, p1);
    win.tabs = {t0, t1};
    return win;
}

QString newUuid() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
}

void writePairedDevice(const QString &pdPath) {
    QFile::remove(pdPath);
    PairedDevicesWriter writer(pdPath, false);
    PairedDeviceEntry dev{QStringLiteral("phone-1"), QStringLiteral("Phone 1"),
                          randomB64Key(), randomB64Key(),
                          QStringLiteral("wss://relay.example.com"), {}};
    QVERIFY(writer.commitPairedDevice(dev, nullptr).ok);
}

QSet<QString> layoutPaneIds(const LocalWorkspaceLayoutFrame &frame) {
    QSet<QString> out;
    for (const auto &t : frame.tabs) {
        for (const auto &p : t.pane_ids) {
            out.insert(QString::fromStdString(p));
        }
    }
    return out;
}

int countOpFrames(const std::vector<FrameVariant> &frames, PairControlOp op) {
    int count = 0;
    for (const auto &f : frames) {
        if (const auto *pc = std::get_if<LocalPairControlFrame>(&f); pc && pc->op == op) {
            ++count;
        }
    }
    return count;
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

        // Entering mobile lease updates VT only; exiting mobile lease restores desktop size.
        fake->emitLease(true, 48, 22, QStringLiteral("phone-1"));
        QTest::qWait(40);
        QCOMPARE(fake->resizeCalls, 0);

        term.resize(980, 600);
        QTest::qWait(40);
        QCOMPARE(fake->resizeCalls, 0);

        fake->emitLease(false, 48, 22);
        QTRY_VERIFY_WITH_TIMEOUT(fake->resizeCalls == 1, 1000);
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

        auto *tabsB = winB.findChild<QTabWidget *>();
        QVERIFY(tabsB != nullptr);
        auto *paneB0 = qobject_cast<TerminalTabPane *>(tabsB->widget(0));
        auto *paneB1 = qobject_cast<TerminalTabPane *>(tabsB->widget(1));
        QVERIFY(paneB0 && paneB1);
        paneB0->terminals()[0]->resize(0, 0);

        // winA claims ownership via sendWorkspaceToMobile().
        serverRx.clear();
        rxFrames.clear();
        winA.sendWorkspaceToMobile();
        QTest::qWait(60);
        QCOMPARE(ctrl.handoffOwner(), static_cast<QObject *>(&winA));
        QVERIFY(ctrl.isHandoffActive());
        const auto framesA = rxFrames;
        int startPosA = -1, layoutPosA = -1;
        for (int i = 0; i < static_cast<int>(framesA.size()); ++i) {
            if (const auto *ly = std::get_if<LocalWorkspaceLayoutFrame>(&framesA[static_cast<size_t>(i)])) {
                const QSet<QString> ids = layoutPaneIds(*ly);
                QVERIFY(ids.contains(pA0) && ids.contains(pA1) && !ids.contains(pB0) && !ids.contains(pB1));
                layoutPosA = i;
            } else if (const auto *pc = std::get_if<LocalPairControlFrame>(&framesA[static_cast<size_t>(i)]);
                       pc && pc->op == PairControlOp::StartHandoff) {
                startPosA = i;
            }
        }
        QVERIFY(layoutPosA >= 0 && startPosA > layoutPosA);

        // Non-owner winB layout sync, pairingCompleted (dialog closed), and pullBack cannot hijack winA.
        serverRx.clear();
        rxFrames.clear();
        auto *syncB = winB.findChild<WorkspaceLayoutSync *>();
        QVERIFY(syncB && !syncB->syncNow(/*force=*/true));
        syncB->scheduleSync(/*resetDedupCache=*/true);
        Q_EMIT ctrl.pairingCompleted(QStringLiteral("phone-1"), QStringLiteral("Phone 1"));
        QTest::qWait(40);
        winB.pullBackAllFromMobile();
        QTest::qWait(40);
        QCOMPARE(ctrl.handoffOwner(), static_cast<QObject *>(&winA));
        QVERIFY(ctrl.isHandoffActive());
        for (const auto &f : rxFrames) {
            if (const auto *ly = std::get_if<LocalWorkspaceLayoutFrame>(&f)) {
                const QSet<QString> ids = layoutPaneIds(*ly);
                QVERIFY(!ids.contains(pB0) && !ids.contains(pB1));
            }
        }

        // Right-click Send to Mobile (requestSendToMobile) on winB claims owner, spawns hidden pB0,
        // and flushes 0x86 strictly before StartHandoff.
        serverRx.clear();
        rxFrames.clear();
        paneB1->activeTerminal()->requestSendToMobile();
        QTest::qWait(80);
        QCOMPARE(ctrl.handoffOwner(), static_cast<QObject *>(&winB));
        QVERIFY(ctrl.isHandoffActive());
        const auto framesB = rxFrames;
        int spawnB0Pos = -1, layoutBPos = -1, startBPos = -1;
        for (int i = 0; i < static_cast<int>(framesB.size()); ++i) {
            if (const auto *sp = std::get_if<LocalSpawnPaneFrame>(&framesB[static_cast<size_t>(i)]);
                sp && QString::fromStdString(sp->pane_id) == pB0) {
                spawnB0Pos = i;
                QVERIFY(sp->cols >= 80 && sp->rows >= 24);
            } else if (const auto *ly = std::get_if<LocalWorkspaceLayoutFrame>(&framesB[static_cast<size_t>(i)])) {
                const QSet<QString> ids = layoutPaneIds(*ly);
                QVERIFY(ids.contains(pB0) && ids.contains(pB1) && !ids.contains(pA0) && !ids.contains(pA1));
                layoutBPos = i;
            } else if (const auto *pc = std::get_if<LocalPairControlFrame>(&framesB[static_cast<size_t>(i)]);
                       pc && pc->op == PairControlOp::StartHandoff) {
                startBPos = i;
            }
        }
        QVERIFY(spawnB0Pos >= 0 && layoutBPos > spawnB0Pos && startBPos > layoutBPos);

        // winA is now non-owner; winB pullBack clears owner.
        QVERIFY(!winA.findChild<WorkspaceLayoutSync *>()->syncNow(/*force=*/true));
        winB.pullBackAllFromMobile();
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
