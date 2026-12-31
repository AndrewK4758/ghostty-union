#include "AppConfig.h"
#include "MainWindow.h"
#include "MobileHandoffController.h"
#include "SystemTrayController.h"
#include "TestShellIsolation.h"
#include "WorkspaceRegistry.h"

#include <QAction>
#include <QApplication>
#include <QImage>
#include <QMenu>
#include <QPixmap>
#include <QScopeGuard>
#include <QtTest/QtTest>

using namespace GhosttyUnionConfig;
using namespace GhosttyUnionShell;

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

private:
    GhosttyUnionTest::ShellTestIsolation m_iso;
};

QTEST_MAIN(SystemTrayTest)
#include "system_tray_test.moc"
