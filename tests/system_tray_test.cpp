#include "AppConfig.h"
#include "MainWindow.h"
#include "MobileHandoffController.h"
#include "StatsBarWidget.h"
#include "SystemTrayController.h"
#include "TestShellIsolation.h"
#include "VpnBackend.h"
#include "VpnManager.h"
#include "WorkspaceRegistry.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QImage>
#include <QMenu>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QtTest/QtTest>

using namespace GhosttyUnionConfig;
using namespace GhosttyUnionShell;

namespace {

class FakeTrayVpnBackend final : public IVpnBackend {
    Q_OBJECT

public:
    explicit FakeTrayVpnBackend(QObject *parent = nullptr) : IVpnBackend(parent) {}

    QList<VpnProfileEntry> profilesToReturn;
    int discoverCount = 0;
    QList<QPair<QString, bool>> toggleCalls;

    void discoverProfilesAsync() override {
        ++discoverCount;
        Q_EMIT profilesDiscovered(profilesToReturn, QString());
    }

    void setProfileActiveAsync(const QString &id, bool active) override {
        toggleCalls.append({id, active});
    }

    QHash<QString, VpnTrafficSample> sampleInterfaceCounters(
        const QStringList & /*interfaceNames*/) override {
        return {};
    }
};

} // namespace

class SystemTrayTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() {
        QVERIFY(m_iso.activate());
    }

    void testDesktopEnvironmentDetectionAndPolicies() {
        QCOMPARE(detectTrayDesktopEnv(TargetOs::Windows, {}, {}), TrayDesktopEnv::Windows);
        QCOMPARE(detectTrayDesktopEnv(TargetOs::MacOS, {}, {}), TrayDesktopEnv::MacOS);
        QCOMPARE(detectTrayDesktopEnv(TargetOs::Linux, QStringLiteral("KDE"), {}), TrayDesktopEnv::LinuxKde);
        QCOMPARE(detectTrayDesktopEnv(TargetOs::Linux, QStringLiteral("ubuntu:GNOME"), {}), TrayDesktopEnv::LinuxGnome);
        QCOMPARE(detectTrayDesktopEnv(TargetOs::Linux, QStringLiteral("Hyprland"), {}), TrayDesktopEnv::LinuxWlroots);
        QCOMPARE(detectTrayDesktopEnv(TargetOs::Linux, {}, QStringLiteral("sway")), TrayDesktopEnv::LinuxWlroots);
        QCOMPARE(detectTrayDesktopEnv(TargetOs::Linux, QStringLiteral("XFCE"), {}), TrayDesktopEnv::LinuxXfce);
        QCOMPARE(detectTrayDesktopEnv(TargetOs::Linux, QStringLiteral("X-Cinnamon"), {}), TrayDesktopEnv::LinuxXfce);
        QCOMPARE(detectTrayDesktopEnv(TargetOs::Linux, QStringLiteral("UnknownDE"), {}), TrayDesktopEnv::LinuxOther);

        const TrayPlatformPolicy winAuto = resolveTrayPlatformPolicy(TrayDesktopEnv::Windows, TrayIconStyle::Auto);
        QCOMPARE(winAuto.iconStyle, ResolvedTrayIconStyle::Color);
        QVERIFY(!winAuto.isMaskIcon);
        QVERIFY(winAuto.leftClickTogglesWindow);

        const TrayPlatformPolicy macAuto = resolveTrayPlatformPolicy(TrayDesktopEnv::MacOS, TrayIconStyle::Auto);
        QCOMPARE(macAuto.iconStyle, ResolvedTrayIconStyle::MonochromeTemplate);
        QVERIFY(macAuto.isMaskIcon);
        QVERIFY(!macAuto.leftClickTogglesWindow);

        const TrayPlatformPolicy macColor = resolveTrayPlatformPolicy(TrayDesktopEnv::MacOS, TrayIconStyle::Color);
        QCOMPARE(macColor.iconStyle, ResolvedTrayIconStyle::Color);
        QVERIFY(!macColor.isMaskIcon);
        QVERIFY(!macColor.leftClickTogglesWindow);

        const TrayPlatformPolicy gnomeAuto = resolveTrayPlatformPolicy(TrayDesktopEnv::LinuxGnome, TrayIconStyle::Auto);
        QCOMPARE(gnomeAuto.iconStyle, ResolvedTrayIconStyle::Color);
        QVERIFY(!gnomeAuto.leftClickTogglesWindow);
        QVERIFY(gnomeAuto.proactiveMenuSync);

        const TrayPlatformPolicy kdeMono = resolveTrayPlatformPolicy(TrayDesktopEnv::LinuxKde, TrayIconStyle::Monochrome);
        QCOMPARE(kdeMono.iconStyle, ResolvedTrayIconStyle::MonochromeTemplate);
        QVERIFY(!kdeMono.isMaskIcon);
        QVERIFY(kdeMono.leftClickTogglesWindow);
        QVERIFY(kdeMono.proactiveMenuSync);
    }

    void testProceduralIconRenderingAllDpisAndStates() {
        const QIcon colorIdle = renderSystemTrayIcon(ResolvedTrayIconStyle::Color, false, false, false);
        const QIcon colorActive = renderSystemTrayIcon(ResolvedTrayIconStyle::Color, false, true, false);
        const QIcon colorLeased = renderSystemTrayIcon(ResolvedTrayIconStyle::Color, false, true, true);
        const QIcon monoMask = renderSystemTrayIcon(ResolvedTrayIconStyle::MonochromeTemplate, true, false, false);

        QVERIFY(!colorIdle.isMask());
        QVERIFY(monoMask.isMask());
        for (const int px : {16, 22, 24, 32, 48, 64}) {
            QVERIFY(!colorIdle.pixmap(px, px).isNull());
            QVERIFY(!monoMask.pixmap(px, px).isNull());
        }

        const QImage imgIdle = colorIdle.pixmap(64, 64).toImage();
        const QImage imgActive = colorActive.pixmap(64, 64).toImage();
        const QImage imgLeased = colorLeased.pixmap(64, 64).toImage();
        QVERIFY(imgIdle != imgActive);
        QVERIFY(imgActive != imgLeased);
        QVERIFY(imgIdle != imgLeased);
    }

    void testTrayMenuStructureVisibilityAndCloseToTraySafety() {
        auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults());
        cfg->window.trayIcon = true;
        cfg->window.closeToTray = true;
        cfg->window.trayIconStyle = TrayIconStyle::Auto;

        // When no system tray exists, close-to-tray must fail safe to false.
        SystemTrayController noTray(cfg, nullptr, nullptr, nullptr, {}, false, TrayDesktopEnv::LinuxKde);
        QVERIFY(!noTray.isTrayActive());
        QVERIFY(QApplication::quitOnLastWindowClosed());

        MainWindow mw(m_iso.rootPath(), nullptr, std::nullopt, std::nullopt, cfg);
        QVERIFY(!noTray.shouldHideWindowOnClose(&mw));

        // Simulate an available tray (e.g., KDE Plasma / Windows / macOS).
        GhosttyUnionWorkspace::WorkspaceRegistry reg;
        GhosttyUnionHandoff::MobileHandoffController handoff;
        SystemTrayController tray(cfg, nullptr, &reg, &handoff, {}, true, TrayDesktopEnv::LinuxKde);
        MainWindow::setGlobalTrayController(&tray);
        const auto resetGuard = qScopeGuard([]() { MainWindow::setGlobalTrayController(nullptr); });

        QVERIFY(tray.isTrayActive());
        QVERIFY(!QApplication::quitOnLastWindowClosed());
        QVERIFY(tray.shouldHideWindowOnClose(&mw));

        QMenu *menu = tray.contextMenu();
        QVERIFY(menu != nullptr);
        QVERIFY(menu->findChild<QAction *>(QStringLiteral("trayToggleVisibilityAction")) != nullptr);
        QVERIFY(menu->findChild<QAction *>(QStringLiteral("trayNewWindowAction")) != nullptr);
        QVERIFY(menu->findChild<QAction *>(QStringLiteral("trayNewTabAction")) != nullptr);
        QVERIFY(menu->findChild<QMenu *>(QStringLiteral("trayWorkspacesMenu")) != nullptr);
        QVERIFY(menu->findChild<QAction *>(QStringLiteral("trayOpenConfigAction")) != nullptr);
        QVERIFY(menu->findChild<QAction *>(QStringLiteral("trayReloadConfigAction")) != nullptr);
        QVERIFY(menu->findChild<QAction *>(QStringLiteral("trayCheckUpdatesAction")) != nullptr);
        QVERIFY(menu->findChild<QAction *>(QStringLiteral("trayQuitAction")) != nullptr);
        if (GhosttyUnionHandoff::MobileHandoffController::isCompiledWithHandoff()) {
            QVERIFY(menu->findChild<QAction *>(QStringLiteral("trayMobileStatusAction")) != nullptr);
            QVERIFY(menu->findChild<QAction *>(QStringLiteral("trayPairMobileAction")) != nullptr);
        }

        mw.show();
        QVERIFY(QTest::qWaitForWindowExposed(&mw));
        tray.notifyWindowsChanged();
        QCOMPARE(menu->findChild<QAction *>(QStringLiteral("trayToggleVisibilityAction"))->text(),
                 QStringLiteral("Hide Ghostty Union"));

        mw.hide();
        tray.notifyWindowsChanged();
        QCOMPARE(menu->findChild<QAction *>(QStringLiteral("trayToggleVisibilityAction"))->text(),
                 QStringLiteral("Show Ghostty Union"));

        // Toggling tray_icon = false via config disables close-to-tray immediately.
        auto disabledCfg = std::make_shared<AppConfig>(*cfg);
        disabledCfg->window.trayIcon = false;
        tray.applyConfig(disabledCfg);
        QVERIFY(!tray.isTrayActive());
        QVERIFY(!tray.shouldHideWindowOnClose(&mw));
        QVERIFY(QApplication::quitOnLastWindowClosed());
    }

    void testLastWindowCloseExitsWhenCloseToTrayDisabledAndRequestQuitWorks() {
        const auto resetGuard = qScopeGuard([]() { MainWindow::setGlobalTrayController(nullptr); });

        // 1. close_to_tray = false + confirm_window_close_session = true:
        //    spontaneous close prompts without quitting; clicking Don't Save exits cleanly once.
        {
            auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults());
            cfg->window.trayIcon = true;
            cfg->window.closeToTray = false;
            cfg->window.confirmWindowCloseSession = true;

            int quitCount = 0;
            SystemTrayController tray(cfg, nullptr, nullptr, nullptr, {}, true, TrayDesktopEnv::LinuxKde);
            tray.setQuitFunctionForTest([&]() { ++quitCount; });
            MainWindow::setGlobalTrayController(&tray);

            QPointer<MainWindow> mw = new MainWindow(m_iso.rootPath(), nullptr, std::nullopt, std::nullopt, cfg);
            mw->setAttribute(Qt::WA_DeleteOnClose);
            mw->show();
            QVERIFY(QTest::qWaitForWindowExposed(mw));

            QCloseEvent spontClose;
            QSpontaneKeyEvent::setSpontaneous(&spontClose);
            qApp->notify(mw, &spontClose);
            QVERIFY(mw != nullptr);
            QVERIFY(!mw->isClosing());
            QCOMPARE(MainWindow::openWindows().size(), 1);
            QCOMPARE(quitCount, 0);

            auto *skipBtn = mw->findChild<QPushButton *>(QStringLiteral("sessionSaveSkipButton"));
            QVERIFY(skipBtn != nullptr);
            skipBtn->click();
            QTRY_COMPARE_WITH_TIMEOUT(quitCount, 1, 2000);
            QVERIFY(MainWindow::openWindows().isEmpty());
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            MainWindow::setGlobalTrayController(nullptr);
        }

        // 2. Two windows open with close_to_tray = false:
        //    closing the first keeps the app alive; closing the second triggers a single quit.
        {
            auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults());
            cfg->window.trayIcon = true;
            cfg->window.closeToTray = false;
            cfg->window.confirmWindowCloseSession = false;

            int quitCount = 0;
            SystemTrayController tray(cfg, nullptr, nullptr, nullptr, {}, true, TrayDesktopEnv::LinuxKde);
            tray.setQuitFunctionForTest([&]() { ++quitCount; });
            MainWindow::setGlobalTrayController(&tray);

            QPointer<MainWindow> mw1 = new MainWindow(m_iso.rootPath(), nullptr, std::nullopt, std::nullopt, cfg);
            QPointer<MainWindow> mw2 = new MainWindow(m_iso.rootPath(), nullptr, std::nullopt, std::nullopt, cfg);
            mw1->setAttribute(Qt::WA_DeleteOnClose);
            mw2->setAttribute(Qt::WA_DeleteOnClose);
            mw1->show();
            mw2->show();
            QVERIFY(QTest::qWaitForWindowExposed(mw1) && QTest::qWaitForWindowExposed(mw2));

            mw1->close();
            QVERIFY(mw1->isClosing());
            QCOMPARE(MainWindow::openWindows().size(), 1);
            QTest::qWait(40);
            QCOMPARE(quitCount, 0);

            mw2->close();
            QVERIFY(MainWindow::openWindows().isEmpty());
            QTRY_COMPARE_WITH_TIMEOUT(quitCount, 1, 2000);
            QTest::qWait(40);
            QCOMPARE(quitCount, 1);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            MainWindow::setGlobalTrayController(nullptr);
        }

        // 3. close_to_tray = true: spontaneous close hides without quitting;
        //    requestQuit() closes the hidden WA_DeleteOnClose window and fires quit exactly once.
        {
            auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults());
            cfg->window.trayIcon = true;
            cfg->window.closeToTray = true;
            cfg->window.confirmWindowCloseSession = false;

            int quitCount = 0;
            SystemTrayController tray(cfg, nullptr, nullptr, nullptr, {}, true, TrayDesktopEnv::LinuxKde);
            tray.setQuitFunctionForTest([&]() { ++quitCount; });
            MainWindow::setGlobalTrayController(&tray);

            QPointer<MainWindow> mw = new MainWindow(m_iso.rootPath(), nullptr, std::nullopt, std::nullopt, cfg);
            mw->setAttribute(Qt::WA_DeleteOnClose);
            mw->show();
            QVERIFY(QTest::qWaitForWindowExposed(mw));

            QCloseEvent spontClose;
            QSpontaneKeyEvent::setSpontaneous(&spontClose);
            qApp->notify(mw, &spontClose);
            QVERIFY(mw != nullptr);
            QVERIFY(!mw->isClosing());
            QVERIFY(!mw->isVisible());
            QCOMPARE(MainWindow::openWindows().size(), 1);
            QCOMPARE(quitCount, 0);

            tray.requestQuit();
            QVERIFY(MainWindow::openWindows().isEmpty());
            QTRY_COMPARE_WITH_TIMEOUT(quitCount, 1, 2000);
            QTest::qWait(40);
            QCOMPARE(quitCount, 1);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            MainWindow::setGlobalTrayController(nullptr);
        }

        // 4. close_to_tray = true with zero windows open: requestQuit() fires quit once.
        {
            auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults());
            cfg->window.trayIcon = true;
            cfg->window.closeToTray = true;

            int quitCount = 0;
            SystemTrayController tray(cfg, nullptr, nullptr, nullptr, {}, true, TrayDesktopEnv::LinuxKde);
            tray.setQuitFunctionForTest([&]() { ++quitCount; });
            MainWindow::setGlobalTrayController(&tray);

            QVERIFY(MainWindow::openWindows().isEmpty());
            tray.requestQuit();
            QCOMPARE(quitCount, 1);
            MainWindow::setGlobalTrayController(nullptr);
        }
    }

    void testTrayTelemetryVpnSubmenuAndAutostartAction() {
        auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults());
        cfg->window.trayIcon = true;
        cfg->window.closeToTray = false;

        FakeTrayVpnBackend fakeBackend;
        VpnManager vpnMgr(&fakeBackend);
        GhosttyUnionHandoff::MobileHandoffController handoff;
        SystemTrayController tray(cfg, nullptr, nullptr, &handoff, {}, true, TrayDesktopEnv::LinuxKde);
        tray.setVpnManager(&vpnMgr);
        MainWindow::setGlobalTrayController(&tray);
        const auto resetGuard = qScopeGuard([]() { MainWindow::setGlobalTrayController(nullptr); });

        QMenu *menu = tray.contextMenu();
        QVERIFY(menu != nullptr);
        auto *cpuRamZero = menu->findChild<QAction *>(QStringLiteral("trayTelemetryCpuRamAction"));
        auto *ipZero = menu->findChild<QAction *>(QStringLiteral("trayTelemetryIpAction"));
        QVERIFY(cpuRamZero != nullptr && !cpuRamZero->isEnabled());
        QVERIFY(ipZero != nullptr && !ipZero->isEnabled());
        QVERIFY(cpuRamZero->text().contains(QLatin1String("CPU --")));

        auto *vpnMenu = menu->findChild<QMenu *>(QStringLiteral("trayVpnMenu"));
        QVERIFY(vpnMenu != nullptr);
        QVERIFY(vpnMenu->findChild<QAction *>(QStringLiteral("trayVpnEmptyAction")) != nullptr);
        auto *refreshAct = vpnMenu->findChild<QAction *>(QStringLiteral("trayVpnRefreshAction"));
        QVERIFY(refreshAct != nullptr && refreshAct->isEnabled());

        auto *autostartAct = menu->findChild<QAction *>(QStringLiteral("trayDaemonAutostartAction"));
        if (GhosttyUnionHandoff::MobileHandoffController::isCompiledWithHandoff()) {
            QVERIFY(autostartAct != nullptr && autostartAct->isCheckable());
        } else {
            QVERIFY(autostartAct == nullptr);
        }

        // Open a window and confirm telemetry actions pull from StatsBarWidget snapshot.
        MainWindow mw(m_iso.rootPath(), nullptr, std::nullopt, std::nullopt, cfg);
        mw.show();
        QVERIFY(QTest::qWaitForWindowExposed(&mw));
        tray.notifyWindowsChanged();

        const auto snap = mw.statsBar()->telemetrySnapshot();
        auto *cpuRamLive = menu->findChild<QAction *>(QStringLiteral("trayTelemetryCpuRamAction"));
        QVERIFY(cpuRamLive != nullptr);
        if (!snap.cpuText.isEmpty()) {
            QVERIFY(cpuRamLive->text().contains(snap.cpuText));
        }

        // Populate VPN profiles via refresh action and verify toggle calls.
        VpnProfileEntry connected;
        connected.id = QStringLiteral("wg-home");
        connected.displayName = QStringLiteral("Home WG");
        connected.interfaceName = QStringLiteral("wg-home");
        connected.ipv4 = QStringLiteral("10.10.0.2");
        connected.state = VpnProfileState::Connected;
        connected.toggleable = true;

        VpnProfileEntry disconnected;
        disconnected.id = QStringLiteral("wg-office");
        disconnected.displayName = QStringLiteral("Office WG");
        disconnected.interfaceName = QStringLiteral("wg-office");
        disconnected.state = VpnProfileState::Disconnected;
        disconnected.toggleable = true;

        fakeBackend.profilesToReturn = {connected, disconnected};
        vpnMenu = menu->findChild<QMenu *>(QStringLiteral("trayVpnMenu"));
        QVERIFY(vpnMenu != nullptr);
        refreshAct = vpnMenu->findChild<QAction *>(QStringLiteral("trayVpnRefreshAction"));
        QVERIFY(refreshAct != nullptr);
        refreshAct->trigger();
        QCOMPARE(fakeBackend.discoverCount, 1);

        vpnMenu = menu->findChild<QMenu *>(QStringLiteral("trayVpnMenu"));
        QVERIFY(vpnMenu != nullptr);
        QAction *homeAct = nullptr;
        QAction *officeAct = nullptr;
        for (QAction *a : vpnMenu->actions()) {
            if (a->data().toString() == QLatin1String("wg-home")) homeAct = a;
            if (a->data().toString() == QLatin1String("wg-office")) officeAct = a;
        }
        QVERIFY(homeAct != nullptr && homeAct->isCheckable() && homeAct->isChecked());
        QVERIFY(officeAct != nullptr && officeAct->isCheckable() && !officeAct->isChecked());
        QVERIFY(homeAct->text().contains(QLatin1String("10.10.0.2")));

        officeAct->trigger();
        QCOMPARE(fakeBackend.toggleCalls.size(), 1);
        QCOMPARE(fakeBackend.toggleCalls[0].first, QStringLiteral("wg-office"));
        QCOMPARE(fakeBackend.toggleCalls[0].second, true);

        homeAct->trigger();
        QCOMPARE(fakeBackend.toggleCalls.size(), 2);
        QCOMPARE(fakeBackend.toggleCalls[1].first, QStringLiteral("wg-home"));
        QCOMPARE(fakeBackend.toggleCalls[1].second, false);
    }

private:
    GhosttyUnionTest::ShellTestIsolation m_iso;
};

QTEST_MAIN(SystemTrayTest)
#include "system_tray_test.moc"
