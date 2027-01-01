#pragma once

#include "AppConfig.h"
#include "ShellProfile.h"

#include <QIcon>
#include <QObject>
#include <QPointer>
#include <QString>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

class MainWindow;
class QMenu;
class QSystemTrayIcon;
class QTimer;
class VpnManager;

namespace GhosttyUnionConfig {
class AppConfigWatcher;
}
namespace GhosttyUnionHandoff {
class MobileHandoffController;
}
namespace GhosttyUnionWorkspace {
class WorkspaceRegistry;
}

/**
 * Cross-OS and cross-DE system tray controller supporting Windows 10/11, macOS
 * Menu Bar (template mask icon), KDE Plasma (SNI), GNOME/Ubuntu (AppIndicator),
 * wlroots compositors (Hyprland/Sway/Waybar), and XFCE/Cinnamon/MATE/LXQt.
 */
enum class TrayDesktopEnv : uint8_t {
    Windows,
    MacOS,
    LinuxKde,
    LinuxGnome,
    LinuxWlroots,
    LinuxXfce,
    LinuxOther,
};

enum class ResolvedTrayIconStyle : uint8_t {
    Color,
    MonochromeTemplate,
};

struct TrayPlatformPolicy {
    TrayDesktopEnv env = TrayDesktopEnv::LinuxOther;
    ResolvedTrayIconStyle iconStyle = ResolvedTrayIconStyle::Color;
    bool isMaskIcon = false;
    bool leftClickTogglesWindow = true;
    bool proactiveMenuSync = true;
};

[[nodiscard]] TrayDesktopEnv detectTrayDesktopEnv(
    GhosttyUnionShell::TargetOs os = GhosttyUnionShell::currentTargetOs(),
    const QString &xdgCurrentDesktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP"),
    const QString &xdgSessionDesktop = qEnvironmentVariable("XDG_SESSION_DESKTOP"));

[[nodiscard]] TrayPlatformPolicy resolveTrayPlatformPolicy(
    TrayDesktopEnv env,
    GhosttyUnionConfig::TrayIconStyle stylePref);

[[nodiscard]] QIcon renderSystemTrayIcon(
    ResolvedTrayIconStyle style,
    bool isMaskIcon,
    bool handoffActive = false,
    bool mobileLeased = false);

class SystemTrayController final : public QObject {
    Q_OBJECT

public:
    using CreateWindowFn = std::function<MainWindow *()>;
    using QuitFn = std::function<void()>;

    explicit SystemTrayController(
        std::shared_ptr<const GhosttyUnionConfig::AppConfig> config,
        GhosttyUnionConfig::AppConfigWatcher *configWatcher = nullptr,
        GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry = nullptr,
        GhosttyUnionHandoff::MobileHandoffController *handoffController = nullptr,
        CreateWindowFn createWindowFn = {},
        std::optional<bool> trayAvailableOverrideForTest = std::nullopt,
        TrayDesktopEnv envOverride = detectTrayDesktopEnv(),
        QObject *parent = nullptr);
    ~SystemTrayController() override;

    void applyConfig(const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config);
    void notifyWindowsChanged();
    void notifyWindowClosing(const MainWindow *closingWin);
    void setQuitFunctionForTest(QuitFn fn);
    void setVpnManager(VpnManager *manager);
    [[nodiscard]] VpnManager *vpnManager() const noexcept;

    [[nodiscard]] TrayPlatformPolicy platformPolicy() const noexcept { return m_policy; }
    [[nodiscard]] bool isPlatformTrayAvailable() const;
    [[nodiscard]] bool isTrayActive() const noexcept;
    [[nodiscard]] bool shouldKeepAliveWithoutWindows() const noexcept;
    [[nodiscard]] bool shouldHideWindowOnClose(const MainWindow *win) const noexcept;
    [[nodiscard]] QMenu *contextMenu() const noexcept { return m_menu; }
    [[nodiscard]] QSystemTrayIcon *trayIcon() const noexcept { return m_tray; }

    void toggleWindowsVisibility();
    void showOrCreateWindow();
    void requestQuit();
    void rebuildMenu();
    void refreshIconAndTooltip();

private:
    void syncTrayPresenceAndQuitPolicy();
    void onVpnProfilesChanged();
    void rebuildMenuIfClosed();
    void rebuildMenuInternal(bool allowInitialVpnRefresh);
    [[nodiscard]] VpnManager *effectiveVpnManager() const;
    [[nodiscard]] MainWindow *targetWindow(bool createIfMissing, bool bringToFront);
    [[nodiscard]] bool anyWindowVisible() const;
    [[nodiscard]] bool anyPaneMobileLeased() const;
    [[nodiscard]] bool isHandoffActiveForDisplay() const;
    void handleActivation(int reason);

    std::shared_ptr<const GhosttyUnionConfig::AppConfig> m_config;
    QPointer<GhosttyUnionConfig::AppConfigWatcher> m_configWatcher;
    QPointer<GhosttyUnionWorkspace::WorkspaceRegistry> m_workspaceRegistry;
    QPointer<GhosttyUnionHandoff::MobileHandoffController> m_handoffController;
    QPointer<VpnManager> m_vpnManager;
    QPointer<VpnManager> m_connectedVpnManager;
    CreateWindowFn m_createWindowFn;
    QuitFn m_quitFn;
    std::optional<bool> m_trayAvailableOverrideForTest;
    TrayDesktopEnv m_env;
    TrayPlatformPolicy m_policy;
    QSystemTrayIcon *m_tray = nullptr;
    QMenu *m_menu = nullptr;
    QTimer *m_tooltipTimer = nullptr;
    bool m_vpnInitialRefreshed = false;
    bool m_quitting = false;
    bool m_quitScheduled = false;
    bool m_rebuildingMenu = false;
};
