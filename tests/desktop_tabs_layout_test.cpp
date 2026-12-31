#include "AppConfig.h"
#include "CommandTracker.h"
#include "DaemonBackedSession.h"
#include "DaemonIpcClient.h"
#include "MainWindow.h"
#include "MobileHandoffController.h"
#include "PairedDevicesWriter.h"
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
#include <QProcess>
#include <QSignalSpy>
#include <QTabBar>
#include <QTabWidget>
#include <QUuid>
#include <QtTest/QtTest>

using namespace GhosttyUnionConfig;
using namespace GhosttyUnionHandoff;
using namespace GhosttyUnionTabsTest;
using namespace ghostty_union::proto;

class DesktopTabsLayoutTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() {
        QVERIFY(ensureCryptoInit().ok());
        QVERIFY(m_iso.activate());
        m_sockPath = resolveDaemonSocketPath();
        m_pdPath = resolvePairedDevicesPath();
        m_relayEnvPath = resolveRelayEnvPath();
    }

    void testBuildClampUtf8BoundaryAndDedup() {
        const QString p1 = QStringLiteral("11111111-1111-4111-8111-111111111111");
        const QString p2 = QStringLiteral("22222222-2222-4222-8222-222222222222");
        const QString longCjk = QString(200, QChar(0x4E2D)); // 200 * 3B = 600B UTF-8
        const QString longEmoji = QStringLiteral("\U0001F680").repeated(140); // 140 * 4B = 560B UTF-8
        const QString longId = QString(90, QLatin1Char('a'));

        QList<TabLayoutInput> inputs;
        inputs.append({longId, longCjk, 0, {p1.toUpper(), p1, QStringLiteral("not-a-uuid")}});
        inputs.append({QStringLiteral("empty-tab"), QStringLiteral("Empty"), 1, {}});
        inputs.append({QStringLiteral("emoji-tab"), longEmoji, 2, {p2}});

        const LocalWorkspaceLayoutFrame frame = buildWorkspaceLayoutFrame(inputs);
        QCOMPARE(frame.tabs.size(), size_t{2});
        QVERIFY(frame.tabs[0].tab_id.size() <= kMaxTabIdBytes);
        QVERIFY(isValidUtf8(frame.tabs[0].tab_id));
        QCOMPARE(frame.tabs[0].tab_title.size(), size_t{510}); // 170 * 3B, no split codepoint
        QVERIFY(isValidUtf8(frame.tabs[0].tab_title));
        QCOMPARE(frame.tabs[0].pane_ids.size(), size_t{1});
        QCOMPARE(QString::fromStdString(frame.tabs[0].pane_ids[0]), p1);
        QCOMPARE(frame.tabs[1].tab_index, uint32_t{2});
        QCOMPARE(frame.tabs[1].tab_title.size(), size_t{512}); // 128 * 4B, exact boundary
        QVERIFY(isValidUtf8(frame.tabs[1].tab_title));
        QVERIFY(encodeFrame(frame).ok());

        const LocalWorkspaceLayoutFrame fb = buildWorkspaceLayoutFrame(
            {{QStringLiteral("\x01\x02"), QStringLiteral("\x07"), 3, {p1}}});
        QCOMPARE(QString::fromStdString(fb.tabs[0].tab_id), QStringLiteral("default"));
        QCOMPARE(QString::fromStdString(fb.tabs[0].tab_title), QStringLiteral("Terminal"));

        QList<TabLayoutInput> huge;
        for (int i = 0; i < 1030; ++i) {
            const QString id = QStringLiteral("%1-0000-4000-8000-000000000000")
                                   .arg(i, 8, 16, QLatin1Char('0'));
            huge.append({QStringLiteral("t-%1").arg(i), QStringLiteral("T"), static_cast<uint32_t>(i), {id}});
        }
        const LocalWorkspaceLayoutFrame clamped = buildWorkspaceLayoutFrame(huge);
        QCOMPARE(clamped.tabs.size(), kMaxTabCount);
        QVERIFY(encodeFrame(clamped).ok());

        QVERIFY(layoutFramesEqual(frame, frame));
        LocalWorkspaceLayoutFrame modified = frame;
        modified.tabs[0].tab_index = 9;
        QVERIFY(!layoutFramesEqual(frame, modified));
    }

    void testDisconnectedSendWorkspaceLayoutReturnsFalse() {
        DaemonIpcClient ipc(m_sockPath);
        QVERIFY(!ipc.isConnected());
        LocalWorkspaceLayoutFrame frame;
        frame.tabs.push_back({"tab-1", "Main", 0, {"11111111-1111-4111-8111-111111111111"}});
        QVERIFY(!ipc.sendWorkspaceLayout(frame));
    }

    void testLiveDaemonLayoutRoundTripAndInitialAttachMeta() {
        QVERIFY(QFileInfo::exists(QStringLiteral(GHOSTTY_UNIOND_BINARY)));
        QProcess daemon;
        daemon.setProcessEnvironment(QProcessEnvironment::systemEnvironment());
        daemon.start(QStringLiteral(GHOSTTY_UNIOND_BINARY), {});
        QVERIFY(daemon.waitForStarted(3000));
        auto cleanup = qScopeGuard([&]() {
            daemon.terminate();
            if (!daemon.waitForFinished(2000)) {
                daemon.kill();
                daemon.waitForFinished(1000);
            }
        });

        DaemonIpcClient ipc(m_sockPath);
        QTRY_VERIFY_WITH_TIMEOUT(ipc.connectToDaemon(false, 500), 3000);

        const QString p1 = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
        const QString p2 = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
        ShellLaunchPlan plan;
        plan.program = QStringLiteral("/bin/sh");
        plan.cwd = m_iso.rootPath();

        DaemonBackedSession s1(&ipc, p1);
        DaemonBackedSession s2(&ipc, p2);
        QSignalSpy leaseSpy1(&s1, &TerminalBackend::leaseStateChanged);
        QSignalSpy leaseSpy2(&s2, &TerminalBackend::leaseStateChanged);
        QVERIFY(s1.start(plan, p1, QDir(m_iso.historyPath()).filePath(p1 + QStringLiteral(".history")), 80, 24));
        QVERIFY(s2.start(plan, p2, QDir(m_iso.historyPath()).filePath(p2 + QStringLiteral(".history")), 80, 24));
        QTRY_VERIFY_WITH_TIMEOUT(leaseSpy1.count() >= 1 && leaseSpy2.count() >= 1, 3000);

        WorkspaceStateFrame lastWs;
        bool sawLayout = false;
        connect(&ipc, &DaemonIpcClient::workspaceStateReceived, this,
                [&](const WorkspaceStateFrame &ws) {
                    lastWs = ws;
                    for (const auto &ps : ws.panes) {
                        if (ps.pane_id == p2.toStdString() && ps.tab_id == "tab-alpha" &&
                            ps.tab_title == "Alpha Work" && ps.tab_index == 2) {
                            sawLayout = true;
                        }
                    }
                });

        LocalWorkspaceLayoutFrame layout;
        layout.tabs.push_back({"tab-alpha", "Alpha Work", 2, {p2.toStdString()}});
        layout.tabs.push_back({"tab-beta", "Beta Shell", 5, {p1.toStdString()}});
        QVERIFY(ipc.sendWorkspaceLayout(layout));
        QTRY_VERIFY_WITH_TIMEOUT(sawLayout, 3000);
        QCOMPARE(lastWs.panes.size(), size_t{2});
        QCOMPARE(QString::fromStdString(lastWs.panes[0].pane_id), p2);
        QCOMPARE(QString::fromStdString(lastWs.panes[0].tab_id), QStringLiteral("tab-alpha"));
        QCOMPARE(QString::fromStdString(lastWs.panes[0].tab_title), QStringLiteral("Alpha Work"));
        QCOMPARE(lastWs.panes[0].tab_index, uint32_t{2});
        QCOMPARE(QString::fromStdString(lastWs.panes[1].pane_id), p1);
        QCOMPARE(QString::fromStdString(lastWs.panes[1].tab_id), QStringLiteral("tab-beta"));
        QCOMPARE(QString::fromStdString(lastWs.panes[1].tab_title), QStringLiteral("Beta Shell"));
        QCOMPARE(lastWs.panes[1].tab_index, uint32_t{5});

        // Reattach fresh DaemonBackedSession (starts fail-closed echoOff=true) and verify
        // initial LocalPaneMeta (0x81) clears echoOff and populates cwd & foreground_process.
        s1.stop(true);
        DaemonBackedSession reattached(&ipc, p1);
        QVERIFY(reattached.isEchoOffCanonical());
        QSignalSpy metaSpy(&reattached, &TerminalBackend::metadataUpdated);
        QVERIFY(reattached.attachExisting(p1, false));
        QTRY_VERIFY_WITH_TIMEOUT(metaSpy.count() >= 1, 3000);
        QVERIFY(!reattached.isEchoOffCanonical());
        QVERIFY(!reattached.foregroundCwd().isEmpty());
        QVERIFY(!reattached.foregroundProcess().isEmpty());

        GhosttyUnionWorkspace::CommandTracker tracker;
        GhosttyTerminal term = nullptr;
        QCOMPARE(ghostty_terminal_new(nullptr, &term, 80, 24), GHOSTTY_SUCCESS);
        auto termGuard = qScopeGuard([&]() { ghostty_terminal_free(term); });
        GhosttyTerminalSemanticPrompt startEv{};
        startEv.kind = GHOSTTY_SEMANTIC_PROMPT_PROMPT_START;
        startEv.prompt_kind = GHOSTTY_SEMANTIC_PROMPT_PROMPT_PRIMARY;
        tracker.onSemanticPrompt(term, &startEv, true, reattached.isEchoOffCanonical(),
                                 [](const QString &) { return false; }, {});
        GhosttyTerminalSemanticPrompt inEv{};
        inEv.kind = GHOSTTY_SEMANTIC_PROMPT_INPUT_START;
        tracker.onSemanticPrompt(term, &inEv, true, reattached.isEchoOffCanonical(),
                                 [](const QString &) { return false; }, {});
        const QByteArray typed = QByteArrayLiteral("echo ok");
        ghostty_terminal_vt_write(term, reinterpret_cast<const uint8_t *>(typed.constData()),
                                  static_cast<size_t>(typed.size()));
        GhosttyTerminalSemanticPrompt outEv{};
        outEv.kind = GHOSTTY_SEMANTIC_PROMPT_OUTPUT_START;
        outEv.command.ptr = reinterpret_cast<const uint8_t *>(typed.constData());
        outEv.command.len = static_cast<size_t>(typed.size());
        tracker.onSemanticPrompt(term, &outEv, true, reattached.isEchoOffCanonical(),
                                 [](const QString &) { return false; }, {});
        QCOMPARE(tracker.lastTrackedCommand(), QStringLiteral("echo ok"));

        QVERIFY(ipc.sendTerminatePane(p1, 15));
        QVERIFY(ipc.sendTerminatePane(p2, 15));
    }

    void testInitialMetaExitedAndTopRightPullBackAllAndLayoutSync() {
        const QString fakeSock = QDir(QFileInfo(m_sockPath).absolutePath()).filePath(QStringLiteral("tabs-mock.sock"));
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

        DaemonIpcClient metaIpc(fakeSock);
        QVERIFY(metaIpc.connectToDaemon(false, 2000));
        QTRY_VERIFY_WITH_TIMEOUT(serverConn != nullptr, 2000);
        const QString exitPid = QStringLiteral("44444444-4444-4444-8444-444444444444");
        DaemonBackedSession exitSess(&metaIpc, exitPid);
        QSignalSpy exitSpy(&exitSess, &TerminalBackend::exited);
        QVERIFY(exitSess.attachExisting(exitPid, false));
        auto encMeta = encodeFrame(LocalPaneMetaFrame{
            exitPid.toStdString(), "/tmp", false, PromptState::Unknown, 42, true, "vim"});
        QVERIFY(encMeta.ok());
        serverConn->write(reinterpret_cast<const char *>(encMeta.value().data()),
                          static_cast<qint64>(encMeta.value().size()));
        serverConn->flush();
        QTRY_COMPARE_WITH_TIMEOUT(exitSpy.count(), 1, 2000);
        QCOMPARE(exitSpy.first().at(0).toInt(), 42);
        QCOMPARE(exitSess.foregroundProcess(), QStringLiteral("vim"));
        metaIpc.disconnectFromDaemon();
        QTest::qWait(30);
        serverConn = nullptr;
        serverRx.clear();

        PairedDevicesWriter writer(m_pdPath, false);
        PairedDeviceEntry dev{QStringLiteral("phone-1"), QStringLiteral("Phone 1"),
                              randomB64Key(), randomB64Key(), QStringLiteral("wss://relay.example.com"), {}};
        QVERIFY(writer.commitPairedDevice(dev, nullptr).ok);

        auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults());
        MobileHandoffController ctrl(fakeSock, m_pdPath, m_relayEnvPath, false);
        ctrl.applyConfig(cfg);
        QVERIFY(ctrl.ipcClient()->connectToDaemon(false, 2000));
        QTRY_VERIFY_WITH_TIMEOUT(serverConn != nullptr, 2000);

        MainWindow mw(m_iso.rootPath(), nullptr, std::nullopt, std::nullopt, cfg, {}, {}, nullptr, nullptr, &ctrl);
        mw.resize(900, 600);
        mw.show();
        QVERIFY(QTest::qWaitForWindowExposed(&mw));
        mw.addNewTab(m_iso.rootPath());

        auto *tabs = mw.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QCOMPARE(tabs->count(), 2);
        auto *tab0 = qobject_cast<TerminalTabPane *>(tabs->widget(0));
        auto *tab1 = qobject_cast<TerminalTabPane *>(tabs->widget(1));
        QVERIFY(tab0 && tab1);
        tab0->splitActive(Qt::Horizontal);
        QCOMPARE(tab0->terminalCount(), 2);

        const QString stableTab0Id = tab0->tabId();
        auto *b0 = new FakeLeaseBackend(tab0->terminals()[0]->paneId(), tab0->terminals()[0]);
        auto *b1 = new FakeLeaseBackend(tab0->terminals()[1]->paneId(), tab0->terminals()[1]);
        auto *b2 = new FakeLeaseBackend(tab1->terminals()[0]->paneId(), tab1->terminals()[0]);
        tab0->terminals()[0]->attachDaemonBackend(b0);
        tab0->terminals()[1]->attachDaemonBackend(b1);
        tab1->terminals()[0]->attachDaemonBackend(b2);

        serverRx.clear();
        tab0->setCustomTitle(QStringLiteral("Primary"));
        QCOMPARE(tab0->tabId(), stableTab0Id);
        tabs->tabBar()->moveTab(0, 1);
        QCOMPARE(tab0->tabId(), stableTab0Id);
        QTest::qWait(40);
        const auto reorderFrames = drainDecodedFrames(serverRx);
        QVERIFY(!reorderFrames.empty());
        const auto *reorderedLayout = std::get_if<LocalWorkspaceLayoutFrame>(&reorderFrames.back());
        QVERIFY(reorderedLayout != nullptr);
        QCOMPARE(reorderedLayout->tabs.size(), size_t{2});
        QCOMPARE(QString::fromStdString(reorderedLayout->tabs[1].tab_id), stableTab0Id);
        QCOMPARE(QString::fromStdString(reorderedLayout->tabs[1].tab_title), QStringLiteral("Primary"));
        QCOMPARE(reorderedLayout->tabs[1].tab_index, uint32_t{1});
        QCOMPARE(reorderedLayout->tabs[1].pane_ids.size(), size_t{2});

        tab0->setCustomTitle(QStringLiteral("Primary Ready"));
        mw.showWorkspaceSetupMenu();
        auto *menu = mw.findChild<QMenu *>(QStringLiteral("workspaceSetupMenu"));
        QVERIFY(menu != nullptr);
        auto *sendAct = menu->findChild<QAction *>(QStringLiteral("mobileSendAction"));
        QVERIFY(sendAct != nullptr);
        QCOMPARE(sendAct->text(), QStringLiteral("Send Workspace to Mobile"));
        serverRx.clear();
        sendAct->trigger();
        menu->close();
        QTest::qWait(50);
        QVERIFY(ctrl.isHandoffActive());
        const auto sendFrames = drainDecodedFrames(serverRx);
        QVERIFY(sendFrames.size() >= 2);
        const auto *sentLayout = std::get_if<LocalWorkspaceLayoutFrame>(&sendFrames.front());
        QVERIFY(sentLayout != nullptr);
        QCOMPARE(QString::fromStdString(sentLayout->tabs[1].tab_title), QStringLiteral("Primary Ready"));
        bool sawStart = false;
        for (const auto &f : sendFrames) {
            if (const auto *pc = std::get_if<LocalPairControlFrame>(&f);
                pc && pc->op == PairControlOp::StartHandoff) {
                sawStart = true;
            }
        }
        QVERIFY(sawStart);

        serverRx.clear();
        tab0->setCustomTitle(QStringLiteral("Primary Ready"));
        QTest::qWait(40);
        QVERIFY(serverRx.isEmpty());

        mw.showWorkspaceSetupMenu();
        menu = mw.findChild<QMenu *>(QStringLiteral("workspaceSetupMenu"));
        QVERIFY(menu != nullptr);
        auto *pullWhileActive = menu->findChild<QAction *>(QStringLiteral("mobilePullBackAction"));
        QVERIFY(pullWhileActive != nullptr);
        QCOMPARE(pullWhileActive->text(), QStringLiteral("Pull Back All from Mobile"));
        menu->close();

        b0->setMobileLeased(false);
        b1->setMobileLeased(true);
        b2->setMobileLeased(true);
        serverRx.clear();
        mw.showWorkspaceSetupMenu();
        menu = mw.findChild<QMenu *>(QStringLiteral("workspaceSetupMenu"));
        auto *pullAct = menu->findChild<QAction *>(QStringLiteral("mobilePullBackAction"));
        QVERIFY(pullAct != nullptr);
        QCOMPARE(pullAct->text(), QStringLiteral("Pull Back All from Mobile"));
        pullAct->trigger();
        menu->close();
        QTest::qWait(50);

        QCOMPARE(b0->acquireCalls, 0);
        QCOMPARE(b1->acquireCalls, 1);
        QVERIFY(b1->lastForce);
        QCOMPARE(b2->acquireCalls, 1);
        QVERIFY(b2->lastForce);
        QVERIFY(!ctrl.isHandoffActive());
        const auto pullFrames = drainDecodedFrames(serverRx);
        bool sawStop = false;
        for (const auto &f : pullFrames) {
            if (const auto *pc = std::get_if<LocalPairControlFrame>(&f);
                pc && pc->op == PairControlOp::StopHandoff) {
                sawStop = true;
            }
        }
        QVERIFY(sawStop);

        // CommitPairedDevice promotes handoffActive=true; revoking last device clears it.
        const QString hexKey = QStringLiteral("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
        QFile envF(m_relayEnvPath);
        QVERIFY(envF.open(QIODevice::WriteOnly | QIODevice::Truncate));
#ifndef Q_OS_WIN
        envF.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
        envF.write(QStringLiteral("RELAY_URL=wss://relay.example.com\nRELAY_ADMISSION_KEY=%1\n").arg(hexKey).toUtf8());
        envF.close();
        QVERIFY(ctrl.startPairing(QStringLiteral("Phone 2")).ok);
        const auto sendToClient = [&](const FrameVariant &f) {
            auto e = encodeFrame(f);
            QVERIFY(e.ok());
            serverConn->write(reinterpret_cast<const char *>(e.value().data()), static_cast<qint64>(e.value().size()));
            serverConn->flush();
        };
        const std::string pub = randomB64Key().toStdString(), sec = randomB64Key().toStdString();
        sendToClient(LocalPairControlFrame{PairControlOp::StartPair, "phone-2", "Phone 2", "wss://relay.example.com", pub, sec});
        QTest::qWait(20);
        sendToClient(LocalPairControlFrame{PairControlOp::CommitPairedDevice, "phone-2", "Phone 2", "wss://relay.example.com", pub, sec});
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.isHandoffActive(), 2000);
        QVERIFY(ctrl.revokeDevice(QStringLiteral("phone-1")));
        QVERIFY(ctrl.isHandoffActive());
        QVERIFY(ctrl.revokeDevice(QStringLiteral("phone-2")));
        QVERIFY(!ctrl.isHandoffActive());

        QLocalServer::removeServer(fakeSock);
    }

    void testConfigUpdateOnConnectAndMobileSessionWokenSyncsHiddenTabs() {
        const QString fakeSock =
            QDir(QFileInfo(m_sockPath).absolutePath()).filePath(QStringLiteral("wake-sync-mock.sock"));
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

        auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults());
        cfg->session.daemonEnabled = true;
        cfg->mobile.relayUrl = QStringLiteral("wss://relay.example.com");
        cfg->mobile.idleTimeoutMinutes = 45;

        // applyConfig before connect -> connectedChanged(true) pushes LocalConfigUpdateFrame.
        MobileHandoffController ctrl(fakeSock, m_pdPath, m_relayEnvPath, false);
        ctrl.applyConfig(cfg);
        QVERIFY(ctrl.ipcClient()->connectToDaemon(false, 2000));
        QTRY_VERIFY_WITH_TIMEOUT(serverConn != nullptr, 2000);
        bool sawConfigOnConnect = false;
        auto pollCfg = [&]() {
            for (const auto &f : drainDecodedFrames(serverRx)) {
                if (const auto *cu = std::get_if<LocalConfigUpdateFrame>(&f)) {
                    if (cu->daemon_enabled && cu->idle_timeout_minutes == 45 &&
                        cu->relay_url == "wss://relay.example.com") {
                        sawConfigOnConnect = true;
                    }
                }
            }
        };
        QTRY_VERIFY_WITH_TIMEOUT((pollCfg(), sawConfigOnConnect), 2000);

        MainWindow mw(m_iso.rootPath(), nullptr, std::nullopt, std::nullopt, cfg, {}, {},
                      nullptr, nullptr, &ctrl);
        mw.resize(900, 600);
        mw.show();
        QVERIFY(QTest::qWaitForWindowExposed(&mw));
        mw.addNewTab(m_iso.rootPath());

        auto *tabs = mw.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QCOMPARE(tabs->count(), 2);
        auto *tab0 = qobject_cast<TerminalTabPane *>(tabs->widget(0));
        auto *tab1 = qobject_cast<TerminalTabPane *>(tabs->widget(1));
        QVERIFY(tab0 && tab1);
        const QString p0 = tab0->terminals()[0]->paneId();
        const QString p1 = tab1->terminals()[0]->paneId();
        QVERIFY(!p0.isEmpty() && !p1.isEmpty());

        QSignalSpy wokenSpy(&ctrl, &MobileHandoffController::mobileSessionWoken);
        QVERIFY(!ctrl.isHandoffActive());
        serverRx.clear();

        // Simulate mobile acquiring lease on tab0 -> flips handoff active, emits mobileSessionWoken,
        // claims owner, spawns hidden panes, and pushes LocalWorkspaceLayoutFrame.
        Q_EMIT ctrl.ipcClient()->paneLeaseStateReceived(
            p0, 1, static_cast<uint8_t>(LeaseHolder::Mobile), QStringLiteral("phone-1"), 60, 24);
        QVERIFY(ctrl.isHandoffActive());
        QCOMPARE(wokenSpy.count(), 1);
        QCOMPARE(wokenSpy.first().at(0).toString(), p0);
        QCOMPARE(ctrl.handoffOwner(), static_cast<QObject *>(&mw));

        bool sawLayoutWithBoth = false;
        auto pollLayout = [&]() {
            for (const auto &f : drainDecodedFrames(serverRx)) {
                if (const auto *ly = std::get_if<LocalWorkspaceLayoutFrame>(&f)) {
                    QSet<QString> ids;
                    for (const auto &t : ly->tabs) {
                        for (const auto &pid : t.pane_ids) {
                            ids.insert(QString::fromStdString(pid));
                        }
                    }
                    if (ids.contains(p0) && ids.contains(p1)) {
                        sawLayoutWithBoth = true;
                    }
                }
            }
        };
        QTRY_VERIFY_WITH_TIMEOUT((pollLayout(), sawLayoutWithBoth), 3000);

        QLocalServer::removeServer(fakeSock);
    }

private:
    GhosttyUnionTest::ShellTestIsolation m_iso;
    QString m_sockPath;
    QString m_pdPath;
    QString m_relayEnvPath;
};

QTEST_MAIN(DesktopTabsLayoutTest)
#include "desktop_tabs_layout_test.moc"
