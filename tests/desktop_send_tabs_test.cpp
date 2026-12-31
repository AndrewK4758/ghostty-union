#include "AppConfig.h"
#include "DaemonIpcClient.h"
#include "MainWindow.h"
#include "MobileHandoffController.h"
#include "PairedDevicesWriter.h"
#include "SessionState.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "TestShellIsolation.h"
#include "desktop_tabs_test_helpers.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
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

SessionSplitNode makeLeaf(const QString &cwd, const QString &paneId, bool active = true) {
    SessionSplitNode node;
    node.type = SessionSplitNode::Type::Terminal;
    node.cwd = cwd;
    node.paneId = paneId;
    node.active = active;
    node.shellProfileId = QStringLiteral("sh");
    node.shellProgram = QStringLiteral("/bin/sh");
    return node;
}

SessionWindowState makeThreeTabState(const QString &cwd,
                                     const QString &p0a,
                                     const QString &p0b,
                                     const QString &p1,
                                     const QString &p2) {
    SessionWindowState win;
    win.activeTabIndex = 2;

    SessionTabState tab0;
    tab0.customTitle = QStringLiteral("C&J");
    tab0.root.type = SessionSplitNode::Type::Split;
    tab0.root.orientation = Qt::Horizontal;
    tab0.root.ratios = {0.5, 0.5};
    tab0.root.children = {makeLeaf(cwd, p0a, true), makeLeaf(cwd, p0b, false)};

    SessionTabState tab1;
    tab1.customTitle = QStringLiteral("IDEUS");
    tab1.root = makeLeaf(cwd, p1, true);

    SessionTabState tab2;
    tab2.customTitle = QStringLiteral("GHOSTTY-UNION");
    tab2.root = makeLeaf(cwd, p2, true);

    win.tabs = {tab0, tab1, tab2};
    return win;
}

QString newUuid() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
}

void writeMockRelayEnv(const QString &path) {
    const QString hexKey =
        QStringLiteral("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    QFile envF(path);
    QVERIFY(envF.open(QIODevice::WriteOnly | QIODevice::Truncate));
#ifndef Q_OS_WIN
    envF.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    envF.write(QStringLiteral("RELAY_URL=wss://relay.example.com\nRELAY_ADMISSION_KEY=%1\n")
                   .arg(hexKey)
                   .toUtf8());
    envF.close();
}

} // namespace

class DesktopSendTabsTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() {
        QVERIFY(ensureCryptoInit().ok());
        QVERIFY(m_iso.activate());
        m_sockPath = resolveDaemonSocketPath();
        m_pdPath = resolvePairedDevicesPath();
        m_relayEnvPath = resolveRelayEnvPath();
    }

    void testSendWorkspaceSpawnsHiddenTabsWithSaneDimsAndOrder() {
        QVERIFY(QFileInfo::exists(QStringLiteral(GHOSTTY_UNIOND_BINARY)));
        QProcess daemon;
        daemon.setProcessEnvironment(QProcessEnvironment::systemEnvironment());
        daemon.start(QStringLiteral(GHOSTTY_UNIOND_BINARY), {});
        QVERIFY(daemon.waitForStarted(3000));
        auto daemonGuard = qScopeGuard([&]() {
            daemon.terminate();
            if (!daemon.waitForFinished(2000)) {
                daemon.kill();
                daemon.waitForFinished(1000);
            }
        });

        QFile::remove(m_pdPath);
        PairedDevicesWriter writer(m_pdPath, false);
        PairedDeviceEntry dev{QStringLiteral("phone-1"), QStringLiteral("Phone 1"),
                              randomB64Key(), randomB64Key(),
                              QStringLiteral("wss://relay.example.com"), {}};
        QVERIFY(writer.commitPairedDevice(dev, nullptr).ok);

        auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults());
        cfg->session.daemonEnabled = true;

        MobileHandoffController ctrl(m_sockPath, m_pdPath, m_relayEnvPath, false);
        ctrl.applyConfig(cfg);
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.ipcClient()->connectToDaemon(false, 500), 3000);

        WorkspaceStateFrame lastWs;
        connect(ctrl.ipcClient(), &DaemonIpcClient::workspaceStateReceived, this,
                [&](const WorkspaceStateFrame &ws) { lastWs = ws; });

        const QString p0a = newUuid();
        const QString p0b = newUuid();
        const QString p1 = newUuid();
        const QString p2 = newUuid();
        const SessionWindowState state = makeThreeTabState(m_iso.rootPath(), p0a, p0b, p1, p2);

        MainWindow mw(state, nullptr, std::nullopt, cfg, {}, {}, nullptr, nullptr, &ctrl);
        mw.resize(1280, 720);
        mw.show();
        QVERIFY(QTest::qWaitForWindowExposed(&mw));

        auto *tabs = mw.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QCOMPARE(tabs->count(), 3);
        QCOMPARE(tabs->currentIndex(), 2);

        auto *tab0 = qobject_cast<TerminalTabPane *>(tabs->widget(0));
        auto *tab1 = qobject_cast<TerminalTabPane *>(tabs->widget(1));
        auto *tab2 = qobject_cast<TerminalTabPane *>(tabs->widget(2));
        QVERIFY(tab0 && tab1 && tab2);
        QCOMPARE(tab0->terminals().size(), 2);
        QCOMPARE(tab1->terminals().size(), 1);
        QCOMPARE(tab2->terminals().size(), 1);

        // Background tabs remain unshown and lazy before handoff; force 0x0 on unshown
        // panes to exercise the hidden-tab resize guard directly (never spawns 2x1).
        QVERIFY(!tab0->terminals()[0]->isVisible());
        QVERIFY(!tab0->terminals()[1]->isVisible());
        QVERIFY(!tab1->terminals()[0]->isVisible());
        tab0->terminals()[0]->resize(0, 0);
        tab0->terminals()[1]->resize(0, 0);
        tab1->terminals()[0]->resize(0, 0);
        QCOMPARE(tab0->terminals()[0]->size(), QSize(0, 0));
        QTRY_VERIFY_WITH_TIMEOUT(lastWs.panes.size() == 1, 3000);
        QCOMPARE(QString::fromStdString(lastWs.panes[0].pane_id), p2);
        QVERIFY2(lastWs.panes[0].cols > 100,
                 qPrintable(QStringLiteral("expected wide active tab >100 cols, got %1x%2")
                                .arg(lastWs.panes[0].cols)
                                .arg(lastWs.panes[0].rows)));

        // Send Workspace to Mobile eagerly spawns all hidden daemon panes at fixed
        // 80x24 portrait baseline and pushes exact desktop tab order before StartHandoff.
        mw.sendWorkspaceToMobile();
        QVERIFY(ctrl.isHandoffActive());
        QTRY_VERIFY_WITH_TIMEOUT(
            lastWs.panes.size() == 4 &&
                lastWs.panes[0].tab_title == "C&J" &&
                lastWs.panes[1].tab_title == "C&J" &&
                lastWs.panes[2].tab_title == "IDEUS" &&
                lastWs.panes[3].tab_title == "GHOSTTY-UNION",
            4000);

        QCOMPARE(QString::fromStdString(lastWs.panes[0].pane_id), p0a);
        QCOMPARE(lastWs.panes[0].tab_index, uint32_t{0});
        QCOMPARE(QString::fromStdString(lastWs.panes[1].pane_id), p0b);
        QCOMPARE(lastWs.panes[1].tab_index, uint32_t{0});
        QCOMPARE(QString::fromStdString(lastWs.panes[2].pane_id), p1);
        QCOMPARE(lastWs.panes[2].tab_index, uint32_t{1});
        QCOMPARE(QString::fromStdString(lastWs.panes[3].pane_id), p2);
        QCOMPARE(lastWs.panes[3].tab_index, uint32_t{2});

        for (const auto &ps : lastWs.panes) {
            const QString pid = QString::fromStdString(ps.pane_id);
            if (pid == p2) {
                QVERIFY2(ps.cols > 100 && ps.rows >= 24,
                         qPrintable(QStringLiteral("active pane %1 lost desktop dims %2x%3")
                                        .arg(pid)
                                        .arg(ps.cols)
                                        .arg(ps.rows)));
            } else {
                QCOMPARE(ps.cols, uint16_t{80});
                QCOMPARE(ps.rows, uint16_t{24});
            }
        }

        // Switching to previously hidden tabs does not double-spawn and resizes to desktop.
        tabs->setCurrentIndex(0);
        QTest::qWait(80);
        QCOMPARE(lastWs.panes.size(), size_t{4});
        tabs->setCurrentIndex(1);
        QTRY_VERIFY_WITH_TIMEOUT(lastWs.panes.size() == 4 && lastWs.panes[2].cols > 100, 3000);

        for (const QString &pid : {p0a, p0b, p1, p2}) {
            QVERIFY(ctrl.ipcClient()->sendTerminatePane(pid, 15));
        }
    }

    void testPairingCompletedSpawnsHiddenTabsBeforeLayoutAndNoDuplicateSpawn() {
        const QString fakeSock =
            QDir(QFileInfo(m_sockPath).absolutePath()).filePath(QStringLiteral("send-tabs-mock.sock"));
        QLocalServer::removeServer(fakeSock);
        QLocalServer server;
        QVERIFY(server.listen(fakeSock));

        QLocalSocket *serverConn = nullptr;
        QByteArray serverRx;
        connect(&server, &QLocalServer::newConnection, this, [&]() {
            serverConn = server.nextPendingConnection();
            connect(serverConn, &QLocalSocket::readyRead, this, [&]() {
                serverRx.append(serverConn->readAll());
            });
        });

        QFile::remove(m_pdPath);
        writeMockRelayEnv(m_relayEnvPath);

        auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults());
        cfg->session.daemonEnabled = true;

        MobileHandoffController ctrl(fakeSock, m_pdPath, m_relayEnvPath, false);
        ctrl.applyConfig(cfg);
        QVERIFY(ctrl.ipcClient()->connectToDaemon(false, 2000));
        QTRY_VERIFY_WITH_TIMEOUT(serverConn != nullptr, 2000);

        const QString p0a = newUuid();
        const QString p0b = newUuid();
        const QString p1 = newUuid();
        const QString p2 = newUuid();
        const SessionWindowState state = makeThreeTabState(m_iso.rootPath(), p0a, p0b, p1, p2);

        MainWindow mw(state, nullptr, std::nullopt, cfg, {}, {}, nullptr, nullptr, &ctrl);
        mw.resize(1280, 720);
        mw.show();
        QVERIFY(QTest::qWaitForWindowExposed(&mw));
        QTest::qWait(80);

        // Only active tab 2 should have spawned prior to pairing completion, at desktop width.
        const auto preFrames = drainDecodedFrames(serverRx);
        QSet<QString> preSpawns;
        uint16_t activeCols = 0;
        for (const auto &f : preFrames) {
            if (const auto *sp = std::get_if<LocalSpawnPaneFrame>(&f)) {
                const QString pid = QString::fromStdString(sp->pane_id);
                preSpawns.insert(pid);
                if (pid == p2) {
                    activeCols = sp->cols;
                }
            }
        }
        QVERIFY(preSpawns.contains(p2));
        QVERIFY2(activeCols > 100,
                 qPrintable(QStringLiteral("expected wide active spawn >100 cols, got %1")
                                .arg(activeCols)));
        QVERIFY(!preSpawns.contains(p0a));
        QVERIFY(!preSpawns.contains(p0b));
        QVERIFY(!preSpawns.contains(p1));

        serverRx.clear();
        QVERIFY(ctrl.startPairing(QStringLiteral("Phone Pair")).ok);
        const auto sendToClient = [&](const FrameVariant &f) {
            auto e = encodeFrame(f);
            QVERIFY(e.ok());
            serverConn->write(reinterpret_cast<const char *>(e.value().data()),
                              static_cast<qint64>(e.value().size()));
            serverConn->flush();
        };
        const std::string pub = randomB64Key().toStdString();
        const std::string sec = randomB64Key().toStdString();
        sendToClient(LocalPairControlFrame{PairControlOp::StartPair, "phone-2", "Phone Pair",
                                           "wss://relay.example.com", pub, sec});
        QTest::qWait(20);
        sendToClient(LocalPairControlFrame{PairControlOp::CommitPairedDevice, "phone-2", "Phone Pair",
                                           "wss://relay.example.com", pub, sec});

        QTRY_VERIFY_WITH_TIMEOUT(ctrl.isHandoffActive(), 2000);
        std::vector<FrameVariant> frames;
        QMap<QString, int> spawnPos;
        QList<LocalSpawnPaneFrame> spawns;
        int layoutPos = -1;
        LocalWorkspaceLayoutFrame layoutFrame;
        auto ingestFrames = [&]() -> bool {
            for (auto &f : drainDecodedFrames(serverRx)) {
                const int idx = static_cast<int>(frames.size());
                if (const auto *sp = std::get_if<LocalSpawnPaneFrame>(&f)) {
                    const QString pid = QString::fromStdString(sp->pane_id);
                    if (spawnPos.contains(pid)) {
                        QTest::qFail("duplicate LocalSpawnPane for same pane", __FILE__, __LINE__);
                        return false;
                    }
                    spawnPos.insert(pid, idx);
                    spawns.append(*sp);
                } else if (const auto *ly = std::get_if<LocalWorkspaceLayoutFrame>(&f)) {
                    if (layoutPos < 0 && ly->tabs.size() == 3) {
                        layoutPos = idx;
                        layoutFrame = *ly;
                    }
                }
                frames.push_back(std::move(f));
            }
            return true;
        };
        QTRY_VERIFY_WITH_TIMEOUT(ingestFrames() && layoutPos >= 0, 3000);
        QVERIFY(ingestFrames());

        QCOMPARE(spawns.size(), 3);
        QVERIFY(spawnPos.contains(p0a) && spawnPos.contains(p0b) && spawnPos.contains(p1));
        QVERIFY(!spawnPos.contains(p2));
        for (const auto &sp : spawns) {
            QCOMPARE(sp.cols, uint16_t{80});
            QCOMPARE(sp.rows, uint16_t{24});
        }
        QVERIFY(layoutPos > spawnPos[p0a]);
        QVERIFY(layoutPos > spawnPos[p0b]);
        QVERIFY(layoutPos > spawnPos[p1]);
        QCOMPARE(layoutFrame.tabs.size(), size_t{3});
        QCOMPARE(QString::fromStdString(layoutFrame.tabs[0].tab_title), QStringLiteral("C&J"));
        QCOMPARE(layoutFrame.tabs[0].tab_index, uint32_t{0});
        QCOMPARE(layoutFrame.tabs[0].pane_ids.size(), size_t{2});
        QCOMPARE(QString::fromStdString(layoutFrame.tabs[1].tab_title), QStringLiteral("IDEUS"));
        QCOMPARE(layoutFrame.tabs[1].tab_index, uint32_t{1});
        QCOMPARE(QString::fromStdString(layoutFrame.tabs[2].tab_title), QStringLiteral("GHOSTTY-UNION"));
        QCOMPARE(layoutFrame.tabs[2].tab_index, uint32_t{2});

        // Showing tabs 0 and 1 afterward does not spawn a second shell and resizes tab 1.
        serverRx.clear();
        auto *tabs = mw.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        tabs->setCurrentIndex(0);
        QTest::qWait(80);
        tabs->setCurrentIndex(1);
        bool sawTab1Resize = false;
        bool sawDupSpawn = false;
        auto pollTabSwitchFrames = [&]() {
            for (const auto &f : drainDecodedFrames(serverRx)) {
                if (std::holds_alternative<LocalSpawnPaneFrame>(f)) {
                    sawDupSpawn = true;
                }
                if (const auto *acq = std::get_if<LeaseAcquireFrame>(&f)) {
                    if (QString::fromStdString(acq->pane_id) == p1 && acq->cols > 100) {
                        sawTab1Resize = true;
                    }
                }
            }
        };
        QTRY_VERIFY_WITH_TIMEOUT((pollTabSwitchFrames(), sawDupSpawn || sawTab1Resize), 3000);
        QVERIFY(!sawDupSpawn);
        QVERIFY(sawTab1Resize);

        QLocalServer::removeServer(fakeSock);
    }

private:
    GhosttyUnionTest::ShellTestIsolation m_iso;
    QString m_sockPath;
    QString m_pdPath;
    QString m_relayEnvPath;
};

QTEST_MAIN(DesktopSendTabsTest)
#include "desktop_send_tabs_test.moc"
