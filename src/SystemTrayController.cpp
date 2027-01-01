#include "SystemTrayController.h"

#include "AppConfigWatcher.h"
#include "MainWindow.h"
#include "MobileHandoffController.h"
#include "StatsBarWidget.h"
#include "Theme.h"
#include "VpnManager.h"
#include "WorkspaceModel.h"
#include "WorkspaceRegistry.h"

#include <QAction>
#include <QApplication>
#include <QBrush>
#include <QColor>
#include <QCoreApplication>
#include <QLinearGradient>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QSet>
#include <QStringList>
#include <QSystemTrayIcon>
#include <QTimer>

namespace {

QSet<QString> splitDesktopTokens(const QString &raw) {
    QSet<QString> tokens;
    for (const QString &part : raw.split(QLatin1Char(':'), Qt::SkipEmptyParts)) {
        const QString norm = part.trimmed().toLower();
        if (!norm.isEmpty()) {
            tokens.insert(norm);
        }
    }
    return tokens;
}

bool containsAnyToken(const QSet<QString> &tokens, std::initializer_list<const char *> needles) {
    for (const char *needle : needles) {
        if (tokens.contains(QLatin1String(needle))) {
            return true;
        }
    }
    return false;
}

void drawGhostPaths(QPainter &p, const QPen &ghostPen, const QPen &chevronPen, const QPen &cursorPen) {
    QPainterPath ghost;
    ghost.moveTo(18.0, 30.0);
    ghost.lineTo(18.0, 24.0);
    ghost.cubicTo(18.0, 16.27, 24.27, 10.0, 32.0, 10.0);
    ghost.cubicTo(39.73, 10.0, 46.0, 16.27, 46.0, 24.0);
    ghost.lineTo(46.0, 47.0);
    ghost.cubicTo(46.0, 48.2, 44.6, 48.9, 43.6, 48.1);
    ghost.lineTo(39.8, 45.1);
    ghost.lineTo(36.0, 48.1);
    ghost.cubicTo(35.1, 48.8, 33.9, 48.8, 33.0, 48.1);
    ghost.lineTo(32.0, 47.3);
    ghost.lineTo(31.0, 48.1);
    ghost.cubicTo(30.1, 48.8, 28.9, 48.8, 28.0, 48.1);
    ghost.lineTo(24.2, 45.1);
    ghost.lineTo(20.4, 48.1);
    ghost.cubicTo(19.4, 48.9, 18.0, 48.2, 18.0, 47.0);
    ghost.closeSubpath();
    p.setBrush(Qt::NoBrush);
    p.setPen(ghostPen);
    p.drawPath(ghost);

    QPainterPath chevron;
    chevron.moveTo(24.5, 23.5);
    chevron.lineTo(30.5, 28.0);
    chevron.lineTo(24.5, 32.5);
    p.setPen(chevronPen);
    p.drawPath(chevron);

    p.setPen(cursorPen);
    p.drawLine(QPointF(33.5, 32.5), QPointF(40.0, 32.5));
}

QPixmap renderTrayPixmap(int px,
                         ResolvedTrayIconStyle style,
                         bool handoffActive,
                         bool mobileLeased) {
    QPixmap pm(px, px);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    const qreal scale = static_cast<qreal>(px) / 64.0;
    p.scale(scale, scale);

    if (style == ResolvedTrayIconStyle::MonochromeTemplate) {
        QPen monoPen(Qt::black, 4.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        drawGhostPaths(p, monoPen, monoPen, monoPen);
        return pm;
    }

    QLinearGradient bg(0.0, 0.0, 64.0, 64.0);
    bg.setColorAt(0.0, QColor(QStringLiteral("#2D2B36")));
    bg.setColorAt(1.0, QColor(QStringLiteral("#17161D")));

    QLinearGradient forge(0.0, 0.0, 64.0, 64.0);
    forge.setColorAt(0.0, QColor(QStringLiteral("#FFD300")));
    forge.setColorAt(0.55, QColor(QStringLiteral("#FF9800")));
    forge.setColorAt(1.0, QColor(QStringLiteral("#FF3D00")));

    p.setBrush(bg);
    p.setPen(QPen(QBrush(forge), 2.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawRoundedRect(QRectF(4.0, 4.0, 56.0, 56.0), 14.0, 14.0);

    const QPen ghostPen(QBrush(forge), 3.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    const QPen chevronPen(QColor(QStringLiteral("#FFD300")), 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    const QPen cursorPen(QColor(QStringLiteral("#89DDF7")), 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    drawGhostPaths(p, ghostPen, chevronPen, cursorPen);

    if (mobileLeased || handoffActive) {
        const QColor badge = mobileLeased ? QColor(QStringLiteral("#22C55E"))
                                          : QColor(QStringLiteral("#F59E0B"));
        p.setBrush(badge);
        p.setPen(QPen(QColor(QStringLiteral("#111016")), 3.0));
        p.drawEllipse(QPointF(51.0, 51.0), 9.0, 9.0);
    }

    return pm;
}

QString sanitizeMenuLabel(QString label) {
    label.replace(QLatin1Char('&'), QStringLiteral("&&"));
    return label;
}

void bringWindowToFront(MainWindow *win) {
    if (!win) {
        return;
    }
    if (!win->isVisible()) {
        win->show();
    }
    if (win->isMinimized()) {
        win->showNormal();
    }
    win->raise();
    win->activateWindow();
}

} // namespace

TrayDesktopEnv detectTrayDesktopEnv(GhosttyUnionShell::TargetOs os,
                                    const QString &xdgCurrentDesktop,
                                    const QString &xdgSessionDesktop) {
    if (os == GhosttyUnionShell::TargetOs::Windows) {
        return TrayDesktopEnv::Windows;
    }
    if (os == GhosttyUnionShell::TargetOs::MacOS) {
        return TrayDesktopEnv::MacOS;
    }
    QSet<QString> tokens = splitDesktopTokens(xdgCurrentDesktop);
    tokens.unite(splitDesktopTokens(xdgSessionDesktop));
    if (containsAnyToken(tokens, {"kde", "plasma"})) {
        return TrayDesktopEnv::LinuxKde;
    }
    if (containsAnyToken(tokens, {"gnome", "ubuntu", "budgie", "pantheon", "cosmic", "unity"})) {
        return TrayDesktopEnv::LinuxGnome;
    }
    if (containsAnyToken(tokens, {"hyprland", "sway", "river", "wayfire", "labwc", "niri", "i3", "wlroots"})) {
        return TrayDesktopEnv::LinuxWlroots;
    }
    if (containsAnyToken(tokens, {"xfce", "cinnamon", "x-cinnamon", "mate", "lxqt"})) {
        return TrayDesktopEnv::LinuxXfce;
    }
    return TrayDesktopEnv::LinuxOther;
}

TrayPlatformPolicy resolveTrayPlatformPolicy(TrayDesktopEnv env,
                                             GhosttyUnionConfig::TrayIconStyle stylePref) {
    TrayPlatformPolicy policy;
    policy.env = env;
    switch (stylePref) {
    case GhosttyUnionConfig::TrayIconStyle::Auto:
        policy.iconStyle = (env == TrayDesktopEnv::MacOS)
                               ? ResolvedTrayIconStyle::MonochromeTemplate
                               : ResolvedTrayIconStyle::Color;
        break;
    case GhosttyUnionConfig::TrayIconStyle::Monochrome:
        policy.iconStyle = ResolvedTrayIconStyle::MonochromeTemplate;
        break;
    case GhosttyUnionConfig::TrayIconStyle::Color:
        policy.iconStyle = ResolvedTrayIconStyle::Color;
        break;
    }
    policy.isMaskIcon =
        (env == TrayDesktopEnv::MacOS && policy.iconStyle == ResolvedTrayIconStyle::MonochromeTemplate);
    policy.leftClickTogglesWindow =
        (env != TrayDesktopEnv::MacOS && env != TrayDesktopEnv::LinuxGnome);
    policy.proactiveMenuSync = true;
    return policy;
}

QIcon renderSystemTrayIcon(ResolvedTrayIconStyle style,
                           bool isMaskIcon,
                           bool handoffActive,
                           bool mobileLeased) {
    QIcon icon;
    for (const int px : {16, 22, 24, 32, 44, 48, 64}) {
        icon.addPixmap(renderTrayPixmap(px, style, handoffActive, mobileLeased));
    }
    icon.setIsMask(isMaskIcon);
    return icon;
}

SystemTrayController::SystemTrayController(
    std::shared_ptr<const GhosttyUnionConfig::AppConfig> config,
    GhosttyUnionConfig::AppConfigWatcher *configWatcher,
    GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry,
    GhosttyUnionHandoff::MobileHandoffController *handoffController,
    CreateWindowFn createWindowFn,
    std::optional<bool> trayAvailableOverrideForTest,
    TrayDesktopEnv envOverride,
    QObject *parent)
    : QObject(parent),
      m_config(config ? std::move(config) : GhosttyUnionConfig::AppConfig::defaults()),
      m_configWatcher(configWatcher),
      m_workspaceRegistry(workspaceRegistry),
      m_handoffController(handoffController),
      m_createWindowFn(std::move(createWindowFn)),
      m_quitFn([]() { QCoreApplication::quit(); }),
      m_trayAvailableOverrideForTest(trayAvailableOverrideForTest),
      m_env(envOverride),
      m_policy(resolveTrayPlatformPolicy(m_env, m_config->window.trayIconStyle)),
      m_menu(new QMenu()) {
    // Keep native OS/DE menu styling (no custom QSS) so Windows, macOS, KDE, GNOME, and Waybar match host UI.
    m_menu->setObjectName(QStringLiteral("systemTrayMenu"));
    m_menu->setAttribute(Qt::WA_QuitOnClose, false);
    connect(m_menu, &QMenu::aboutToShow, this, [this]() {
        rebuildMenuInternal(/*allowInitialVpnRefresh=*/true);
    });

    m_tooltipTimer = new QTimer(this);
    m_tooltipTimer->setInterval(5000);
    connect(m_tooltipTimer, &QTimer::timeout, this, &SystemTrayController::refreshIconAndTooltip);

    if (m_workspaceRegistry) {
        connect(m_workspaceRegistry, &GhosttyUnionWorkspace::WorkspaceRegistry::documentChanged,
                this, [this](uint64_t) {
                    if (m_policy.proactiveMenuSync) {
                        rebuildMenuIfClosed();
                    }
                });
    }
    if (m_handoffController) {
        connect(m_handoffController, &GhosttyUnionHandoff::MobileHandoffController::pairedDevicesChanged,
                this, [this]() {
                    refreshIconAndTooltip();
                    if (m_policy.proactiveMenuSync) {
                        rebuildMenuIfClosed();
                    }
                });
        connect(m_handoffController, &GhosttyUnionHandoff::MobileHandoffController::pairingCompleted,
                this, [this](const QString &, const QString &) {
                    refreshIconAndTooltip();
                    if (m_policy.proactiveMenuSync) {
                        rebuildMenuIfClosed();
                    }
                });
        connect(m_handoffController, &GhosttyUnionHandoff::MobileHandoffController::mobileSessionWoken,
                this, [this](const QString &) {
                    refreshIconAndTooltip();
                    if (m_policy.proactiveMenuSync) {
                        rebuildMenuIfClosed();
                    }
                });
        connect(m_handoffController, &GhosttyUnionHandoff::MobileHandoffController::daemonAutostartChanged,
                this, [this](bool) {
                    if (m_policy.proactiveMenuSync) {
                        rebuildMenuIfClosed();
                    }
                });
        connect(m_handoffController, &GhosttyUnionHandoff::MobileHandoffController::daemonError,
                this, [this](const QString &) {
                    refreshIconAndTooltip();
                    if (m_policy.proactiveMenuSync) {
                        rebuildMenuIfClosed();
                    }
                });
    }

    syncTrayPresenceAndQuitPolicy();
    rebuildMenuInternal(/*allowInitialVpnRefresh=*/false);
    refreshIconAndTooltip();
}

SystemTrayController::~SystemTrayController() {
    if (m_tooltipTimer) {
        m_tooltipTimer->stop();
    }
    if (m_tray) {
        m_tray->hide();
        delete m_tray;
        m_tray = nullptr;
    }
    delete m_menu;
    m_menu = nullptr;
    if (qApp) {
        QApplication::setQuitOnLastWindowClosed(true);
    }
}

bool SystemTrayController::isPlatformTrayAvailable() const {
    if (m_trayAvailableOverrideForTest.has_value()) {
        return *m_trayAvailableOverrideForTest;
    }
    return QSystemTrayIcon::isSystemTrayAvailable();
}

bool SystemTrayController::isTrayActive() const noexcept {
    if (!m_config || !m_config->window.trayIcon || !isPlatformTrayAvailable()) {
        return false;
    }
    if (m_trayAvailableOverrideForTest.has_value()) {
        return true;
    }
    return m_tray != nullptr && m_tray->isVisible();
}

bool SystemTrayController::shouldKeepAliveWithoutWindows() const noexcept {
    return !m_quitting && m_config && m_config->window.closeToTray && isTrayActive();
}

bool SystemTrayController::shouldHideWindowOnClose(const MainWindow *win) const noexcept {
    return shouldKeepAliveWithoutWindows() && win != nullptr;
}

void SystemTrayController::setQuitFunctionForTest(QuitFn fn) {
    m_quitFn = std::move(fn);
}

void SystemTrayController::onVpnProfilesChanged() {
    refreshIconAndTooltip();
    if (m_policy.proactiveMenuSync) {
        rebuildMenuIfClosed();
    }
}

void SystemTrayController::setVpnManager(VpnManager *manager) {
    if (m_vpnManager == manager) {
        return;
    }
    m_vpnManager = manager;
    if (m_connectedVpnManager && m_connectedVpnManager != m_vpnManager) {
        disconnect(m_connectedVpnManager.data(), nullptr, this, nullptr);
        m_connectedVpnManager.clear();
    }
    if (m_vpnManager) {
        connect(m_vpnManager.data(), &VpnManager::profilesChanged, this,
                &SystemTrayController::onVpnProfilesChanged,
                Qt::UniqueConnection);
        m_connectedVpnManager = m_vpnManager;
    }
    refreshIconAndTooltip();
    if (m_policy.proactiveMenuSync) {
        rebuildMenuIfClosed();
    }
}

VpnManager *SystemTrayController::vpnManager() const noexcept {
    return m_vpnManager.data();
}

VpnManager *SystemTrayController::effectiveVpnManager() const {
    if (m_vpnManager) {
        return m_vpnManager.data();
    }
    for (MainWindow *mw : MainWindow::openWindows()) {
        if (mw && mw->statsBar() && mw->statsBar()->vpnManager()) {
            return mw->statsBar()->vpnManager();
        }
    }
    return nullptr;
}

void SystemTrayController::applyConfig(const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config) {
    if (!config) {
        return;
    }
    m_config = config;
    m_policy = resolveTrayPlatformPolicy(m_env, m_config->window.trayIconStyle);
    syncTrayPresenceAndQuitPolicy();
    refreshIconAndTooltip();
    if (m_policy.proactiveMenuSync) {
        rebuildMenuIfClosed();
    }
}

void SystemTrayController::notifyWindowsChanged() {
    syncTrayPresenceAndQuitPolicy();
    refreshIconAndTooltip();
    if (m_policy.proactiveMenuSync) {
        rebuildMenuIfClosed();
    }
}

void SystemTrayController::notifyWindowClosing(const MainWindow * /*closingWin*/) {
    syncTrayPresenceAndQuitPolicy();
    refreshIconAndTooltip();
    if (m_policy.proactiveMenuSync) {
        rebuildMenuIfClosed();
    }
    if (!MainWindow::openWindows().isEmpty() || shouldKeepAliveWithoutWindows()) {
        return;
    }
    m_quitting = true;
    if (m_tray) {
        m_tray->hide();
    }
    if (!m_quitScheduled) {
        m_quitScheduled = true;
        QMetaObject::invokeMethod(
            this,
            [self = QPointer<SystemTrayController>(this)]() {
                if (self && self->m_quitFn) {
                    self->m_quitFn();
                }
            },
            Qt::QueuedConnection);
    }
}

void SystemTrayController::syncTrayPresenceAndQuitPolicy() {
    const bool wantTray = m_config && m_config->window.trayIcon && isPlatformTrayAvailable();
    if (wantTray && !m_tray && !m_trayAvailableOverrideForTest.has_value()) {
        m_tray = new QSystemTrayIcon(this);
        m_tray->setContextMenu(m_menu);
        connect(m_tray, &QSystemTrayIcon::activated, this,
                [this](QSystemTrayIcon::ActivationReason reason) {
                    handleActivation(static_cast<int>(reason));
                });
        m_tray->setIcon(renderSystemTrayIcon(
            m_policy.iconStyle, m_policy.isMaskIcon,
            isHandoffActiveForDisplay(), anyPaneMobileLeased()));
        m_tray->show();
    } else if (!wantTray && m_tray) {
        m_tray->hide();
        delete m_tray;
        m_tray = nullptr;
    }

    if (m_tooltipTimer) {
        if (m_tray && m_tray->isVisible()) {
            if (!m_tooltipTimer->isActive()) {
                m_tooltipTimer->start();
            }
        } else if (m_tooltipTimer->isActive()) {
            m_tooltipTimer->stop();
        }
    }

    if (qApp) {
        const bool keepAlive = shouldKeepAliveWithoutWindows();
        QApplication::setQuitOnLastWindowClosed(!keepAlive);
    }
}

bool SystemTrayController::anyWindowVisible() const {
    for (MainWindow *mw : MainWindow::openWindows()) {
        if (mw && mw->isVisible() && !mw->isMinimized()) {
            return true;
        }
    }
    return false;
}

bool SystemTrayController::anyPaneMobileLeased() const {
    for (MainWindow *mw : MainWindow::openWindows()) {
        if (mw && mw->hasAnyMobileLeasedPane()) {
            return true;
        }
    }
    return false;
}

bool SystemTrayController::isHandoffActiveForDisplay() const {
    return m_handoffController && m_handoffController->isHandoffActive();
}

MainWindow *SystemTrayController::targetWindow(bool createIfMissing, bool bringToFront) {
    MainWindow *chosen = nullptr;
    const QList<MainWindow *> wins = MainWindow::openWindows();
    if (auto *active = qobject_cast<MainWindow *>(QApplication::activeWindow())) {
        chosen = active;
    } else {
        for (MainWindow *mw : wins) {
            if (mw && mw->isVisible()) {
                chosen = mw;
                break;
            }
        }
        if (!chosen && !wins.isEmpty()) {
            chosen = wins.first();
        }
    }
    if (!chosen && createIfMissing && m_createWindowFn) {
        chosen = m_createWindowFn();
    }
    if (chosen && bringToFront) {
        bringWindowToFront(chosen);
    }
    return chosen;
}

void SystemTrayController::toggleWindowsVisibility() {
    const QList<MainWindow *> wins = MainWindow::openWindows();
    if (wins.isEmpty()) {
        showOrCreateWindow();
        return;
    }
    if (anyWindowVisible()) {
        for (MainWindow *mw : wins) {
            if (mw && mw->isVisible()) {
                mw->hide();
            }
        }
    } else {
        for (MainWindow *mw : wins) {
            bringWindowToFront(mw);
        }
    }
    notifyWindowsChanged();
}

void SystemTrayController::showOrCreateWindow() {
    const QList<MainWindow *> wins = MainWindow::openWindows();
    if (wins.isEmpty()) {
        if (m_createWindowFn) {
            bringWindowToFront(m_createWindowFn());
        }
    } else {
        for (MainWindow *mw : wins) {
            bringWindowToFront(mw);
        }
    }
    notifyWindowsChanged();
}

void SystemTrayController::requestQuit() {
    if (m_quitting) {
        return;
    }
    m_quitting = true;
    if (qApp) {
        QApplication::setQuitOnLastWindowClosed(true);
    }
    const QList<MainWindow *> wins = MainWindow::openWindows();
    for (MainWindow *mw : wins) {
        if (mw) {
            mw->setForceQuitFromTray(true);
            mw->close();
        }
    }
    if (MainWindow::openWindows().isEmpty()) {
        if (m_tray) {
            m_tray->hide();
        }
        if (!m_quitScheduled) {
            m_quitScheduled = true;
            if (m_quitFn) {
                m_quitFn();
            }
        }
    } else {
        // User cancelled a close confirmation prompt on at least one window.
        m_quitting = false;
        for (MainWindow *mw : MainWindow::openWindows()) {
            if (mw) {
                mw->setForceQuitFromTray(false);
            }
        }
        syncTrayPresenceAndQuitPolicy();
    }
}

void SystemTrayController::handleActivation(int reason) {
    const auto act = static_cast<QSystemTrayIcon::ActivationReason>(reason);
    if (act == QSystemTrayIcon::Trigger || act == QSystemTrayIcon::DoubleClick) {
        if (m_policy.leftClickTogglesWindow) {
            toggleWindowsVisibility();
        }
    } else if (act == QSystemTrayIcon::MiddleClick) {
        if (m_createWindowFn) {
            bringWindowToFront(m_createWindowFn());
            notifyWindowsChanged();
        }
    }
}

void SystemTrayController::refreshIconAndTooltip() {
    if (!m_tray) {
        return;
    }
    const bool leased = anyPaneMobileLeased();
    const bool handoffActive = isHandoffActiveForDisplay();
    m_tray->setIcon(renderSystemTrayIcon(
        m_policy.iconStyle, m_policy.isMaskIcon, handoffActive, leased));
    QString tip = QStringLiteral("Ghostty Union");
    if (leased) {
        tip += QStringLiteral(" — Mobile leased");
    } else if (handoffActive) {
        tip += QStringLiteral(" — Mobile handoff active");
    }
    MainWindow *sampleWin = qobject_cast<MainWindow *>(QApplication::activeWindow());
    if (!sampleWin) {
        const QList<MainWindow *> wins = MainWindow::openWindows();
        if (!wins.isEmpty()) sampleWin = wins.first();
    }
    if (sampleWin && sampleWin->statsBar()) {
        const auto snap = sampleWin->statsBar()->telemetrySnapshot();
        if (!snap.cpuText.isEmpty() || !snap.ramText.isEmpty()) {
            tip += QStringLiteral("\n%1 | %2").arg(snap.cpuText, snap.ramText);
        }
        const QString lan = snap.privateIp.isEmpty() ? QStringLiteral("offline") : snap.privateIp;
        const QString vpn = snap.vpnSummary.isEmpty() ? QStringLiteral("VPN off") : snap.vpnSummary;
        tip += QStringLiteral("\nLAN %1 | %2").arg(lan, vpn);
    } else {
        const QString pri = StatsBarWidget::queryPrimaryPrivateIpv4();
        const auto activeVpns = StatsBarWidget::queryActiveVpns(
            m_config ? m_config->telemetry.vpnInterface : QString());
        const QString lan = pri.isEmpty() ? QStringLiteral("offline") : pri;
        const QString vpn = activeVpns.isEmpty()
                                ? QStringLiteral("VPN off")
                                : QStringLiteral("VPN %1").arg(activeVpns.first().ipv4);
        tip += QStringLiteral("\nLAN %1 | %2").arg(lan, vpn);
    }
    m_tray->setToolTip(tip);
}

void SystemTrayController::rebuildMenuIfClosed() {
    if (m_menu && m_menu->isVisible()) {
        return;
    }
    rebuildMenuInternal(/*allowInitialVpnRefresh=*/false);
}

void SystemTrayController::rebuildMenu() {
    rebuildMenuInternal(/*allowInitialVpnRefresh=*/false);
}

void SystemTrayController::rebuildMenuInternal(bool allowInitialVpnRefresh) {
    if (!m_menu || m_rebuildingMenu) {
        return;
    }
    m_rebuildingMenu = true;
    // Detach and defer-delete previous actions/submenus so a triggered QAction
    // that synchronously emits profilesChanged/documentChanged never suffers a
    // use-after-free inside QAction::activate(). Clear objectName so lookups
    // always resolve the newly built items before the event loop drains deletes.
    const QList<QAction *> prevActions = m_menu->actions();
    for (QAction *act : prevActions) {
        if (!act) continue;
        m_menu->removeAction(act);
        act->setObjectName(QString());
        if (QMenu *sub = act->menu()) {
            sub->setObjectName(QString());
            for (QAction *subAct : sub->actions()) {
                if (subAct) subAct->setObjectName(QString());
            }
            sub->deleteLater();
        }
        if (act->parent() == m_menu) {
            act->deleteLater();
        }
    }

    const bool visibleNow = anyWindowVisible();
    QAction *toggleAct = m_menu->addAction(
        visibleNow ? QStringLiteral("Hide Ghostty Union") : QStringLiteral("Show Ghostty Union"));
    toggleAct->setObjectName(QStringLiteral("trayToggleVisibilityAction"));
    connect(toggleAct, &QAction::triggered, this, &SystemTrayController::toggleWindowsVisibility);

    QAction *newWinAct = m_menu->addAction(QStringLiteral("New Window"));
    newWinAct->setObjectName(QStringLiteral("trayNewWindowAction"));
    connect(newWinAct, &QAction::triggered, this, [this]() {
        if (m_createWindowFn) {
            bringWindowToFront(m_createWindowFn());
            notifyWindowsChanged();
        }
    });

    QAction *newTabAct = m_menu->addAction(QStringLiteral("New Tab"));
    newTabAct->setObjectName(QStringLiteral("trayNewTabAction"));
    connect(newTabAct, &QAction::triggered, this, [this]() {
        if (MainWindow *win = targetWindow(true, true)) {
            win->addNewTab();
        }
    });

    m_menu->addSeparator();
    QString cpuRamLine;
    QString ipLine;
    MainWindow *sampleWin = qobject_cast<MainWindow *>(QApplication::activeWindow());
    if (!sampleWin) {
        const QList<MainWindow *> wins = MainWindow::openWindows();
        if (!wins.isEmpty()) sampleWin = wins.first();
    }
    if (sampleWin && sampleWin->statsBar()) {
        const auto snap = sampleWin->statsBar()->telemetrySnapshot();
        cpuRamLine = QStringLiteral("%1  |  %2")
                         .arg(snap.cpuText.isEmpty() ? QStringLiteral("CPU --") : snap.cpuText,
                              snap.ramText.isEmpty() ? QStringLiteral("RAM --") : snap.ramText);
        const QString lan = snap.privateIp.isEmpty() ? QStringLiteral("offline") : snap.privateIp;
        const QString vpn = snap.vpnSummary.isEmpty() ? QStringLiteral("VPN off") : snap.vpnSummary;
        ipLine = QStringLiteral("LAN %1  |  %2").arg(lan, vpn);
    } else {
        cpuRamLine = QStringLiteral("CPU --  |  RAM --");
        const QString pri = StatsBarWidget::queryPrimaryPrivateIpv4();
        const auto activeVpns = StatsBarWidget::queryActiveVpns(
            m_config ? m_config->telemetry.vpnInterface : QString());
        const QString lan = pri.isEmpty() ? QStringLiteral("offline") : pri;
        const QString vpn = activeVpns.isEmpty()
                                ? QStringLiteral("VPN off")
                                : QStringLiteral("VPN %1").arg(activeVpns.first().ipv4);
        ipLine = QStringLiteral("LAN %1  |  %2").arg(lan, vpn);
    }
    QAction *cpuRamAct = m_menu->addAction(sanitizeMenuLabel(cpuRamLine));
    cpuRamAct->setObjectName(QStringLiteral("trayTelemetryCpuRamAction"));
    cpuRamAct->setEnabled(false);
    QAction *ipAct = m_menu->addAction(sanitizeMenuLabel(ipLine));
    ipAct->setObjectName(QStringLiteral("trayTelemetryIpAction"));
    ipAct->setEnabled(false);

    m_menu->addSeparator();
    QMenu *wsMenu = m_menu->addMenu(QStringLiteral("Workspaces"));
    wsMenu->setObjectName(QStringLiteral("trayWorkspacesMenu"));
    const QList<GhosttyUnionWorkspace::WorkspacePreset> presets =
        m_workspaceRegistry ? m_workspaceRegistry->presets()
                            : QList<GhosttyUnionWorkspace::WorkspacePreset>{};
    if (presets.isEmpty()) {
        QAction *noneAct = wsMenu->addAction(QStringLiteral("No saved workspace presets"));
        noneAct->setEnabled(false);
    } else {
        for (const auto &preset : presets) {
            QAction *act = wsMenu->addAction(sanitizeMenuLabel(preset.name));
            act->setData(preset.id);
            connect(act, &QAction::triggered, this, [this, id = preset.id]() {
                if (MainWindow *win = targetWindow(true, true)) {
                    win->launchWorkspacePreset(id, false);
                }
            });
        }
    }
    wsMenu->addSeparator();
    QAction *manageWsAct = wsMenu->addAction(QStringLiteral("Manage Workspace Presets…"));
    manageWsAct->setObjectName(QStringLiteral("trayManageWorkspacesAction"));
    connect(manageWsAct, &QAction::triggered, this, [this]() {
        if (MainWindow *win = targetWindow(true, true)) {
            win->openWorkspaceSetupDialog(false);
        }
    });

    QMenu *vpnMenu = m_menu->addMenu(QStringLiteral("WireGuard VPN"));
    vpnMenu->setObjectName(QStringLiteral("trayVpnMenu"));
    VpnManager *vpnMgr = effectiveVpnManager();
    if (vpnMgr && m_connectedVpnManager != vpnMgr) {
        if (m_connectedVpnManager) {
            disconnect(m_connectedVpnManager.data(), nullptr, this, nullptr);
        }
        connect(vpnMgr, &VpnManager::profilesChanged, this,
                &SystemTrayController::onVpnProfilesChanged,
                Qt::UniqueConnection);
        m_connectedVpnManager = vpnMgr;
    }
    if (allowInitialVpnRefresh && vpnMgr && !m_vpnInitialRefreshed &&
        vpnMgr->profiles().isEmpty() && !vpnMgr->isDiscovering()) {
        m_vpnInitialRefreshed = true;
        vpnMgr->refreshProfiles();
    }
    const QList<VpnProfileEntry> vpnProfiles =
        vpnMgr ? vpnMgr->profiles() : QList<VpnProfileEntry>{};
    if (vpnProfiles.isEmpty()) {
        QAction *emptyVpnAct = vpnMenu->addAction(QStringLiteral("No WireGuard tunnels found"));
        emptyVpnAct->setObjectName(QStringLiteral("trayVpnEmptyAction"));
        emptyVpnAct->setEnabled(false);
    } else {
        for (const VpnProfileEntry &entry : vpnProfiles) {
            QString label = entry.displayName.isEmpty() ? entry.id : entry.displayName;
            if (entry.state == VpnProfileState::Connected && !entry.ipv4.isEmpty()) {
                label += QStringLiteral(" — %1").arg(entry.ipv4);
            } else if (entry.state == VpnProfileState::Connecting) {
                label += QStringLiteral(" — Connecting…");
            } else if (entry.state == VpnProfileState::Disconnecting) {
                label += QStringLiteral(" — Disconnecting…");
            } else if (entry.state == VpnProfileState::Error) {
                label += QStringLiteral(" — Error");
            }
            QAction *vpnAct = vpnMenu->addAction(sanitizeMenuLabel(label));
            vpnAct->setCheckable(true);
            vpnAct->setChecked(entry.isActive());
            vpnAct->setData(entry.id);
            const bool busy = (entry.state == VpnProfileState::Connecting ||
                               entry.state == VpnProfileState::Disconnecting);
            vpnAct->setEnabled(entry.toggleable && !busy);
            connect(vpnAct, &QAction::triggered, this,
                    [mgr = QPointer<VpnManager>(vpnMgr), id = entry.id,
                     nextActive = !entry.isActive()]() {
                        if (mgr) {
                            mgr->toggleProfile(id, nextActive);
                        }
                    });
        }
    }
    vpnMenu->addSeparator();
    QAction *refreshVpnAct = vpnMenu->addAction(QStringLiteral("Refresh Tunnels"));
    refreshVpnAct->setObjectName(QStringLiteral("trayVpnRefreshAction"));
    refreshVpnAct->setEnabled(vpnMgr != nullptr);
    connect(refreshVpnAct, &QAction::triggered, this,
            [mgr = QPointer<VpnManager>(vpnMgr)]() {
                if (mgr) {
                    mgr->refreshProfiles();
                }
            });

    if (GhosttyUnionHandoff::MobileHandoffController::isCompiledWithHandoff()) {
        m_menu->addSeparator();
        const bool leased = anyPaneMobileLeased();
        const bool handoffActive = isHandoffActiveForDisplay();
        const int pairedCount = m_handoffController ? m_handoffController->listPairedDevices().size() : 0;

        QString statusText;
        if (leased) {
            statusText = QStringLiteral("Mobile: Leased");
        } else if (handoffActive) {
            statusText = QStringLiteral("Mobile: Active");
        } else if (pairedCount > 0) {
            statusText = QStringLiteral("Mobile: Paired (%1)").arg(pairedCount);
        } else {
            statusText = QStringLiteral("Mobile: Not Paired");
        }
        QAction *statusAct = m_menu->addAction(statusText);
        statusAct->setObjectName(QStringLiteral("trayMobileStatusAction"));
        statusAct->setEnabled(false);

        if (leased || handoffActive) {
            QAction *pullAct = m_menu->addAction(QStringLiteral("Pull Back All from Mobile"));
            pullAct->setObjectName(QStringLiteral("trayPullBackAction"));
            connect(pullAct, &QAction::triggered, this, [this]() {
                for (MainWindow *mw : MainWindow::openWindows()) {
                    if (mw) {
                        mw->pullBackAllFromMobile();
                    }
                }
                notifyWindowsChanged();
            });
        } else {
            QAction *sendAct = m_menu->addAction(QStringLiteral("Send Workspace to Mobile"));
            sendAct->setObjectName(QStringLiteral("traySendWorkspaceAction"));
            connect(sendAct, &QAction::triggered, this, [this]() {
                if (MainWindow *win = targetWindow(true, true)) {
                    win->sendWorkspaceToMobile();
                }
                notifyWindowsChanged();
            });
        }

        QAction *pairAct = m_menu->addAction(QStringLiteral("Pair Mobile…"));
        pairAct->setObjectName(QStringLiteral("trayPairMobileAction"));
        connect(pairAct, &QAction::triggered, this, [this]() {
            if (MainWindow *win = targetWindow(true, true)) {
                win->openMobilePairDialog();
            }
        });

        QAction *autostartAct = m_menu->addAction(QStringLiteral("Start Daemon at Login"));
        autostartAct->setObjectName(QStringLiteral("trayDaemonAutostartAction"));
        autostartAct->setCheckable(true);
        const bool autostartEnabled =
            m_handoffController && m_handoffController->queryDaemonAutostartEnabled().value_or(false);
        autostartAct->setChecked(autostartEnabled);
        autostartAct->setEnabled(m_handoffController != nullptr);
        connect(autostartAct, &QAction::triggered, this, [this](bool checked) {
            if (m_handoffController) {
                (void)m_handoffController->setDaemonAutostart(checked);
            }
        });
    }

    m_menu->addSeparator();
    QAction *openCfgAct = m_menu->addAction(QStringLiteral("Open Config (config.toml)"));
    openCfgAct->setObjectName(QStringLiteral("trayOpenConfigAction"));
    connect(openCfgAct, &QAction::triggered, this, [this]() {
        if (MainWindow *win = targetWindow(true, true)) {
            win->openConfigFile();
        }
    });

    QAction *reloadCfgAct = m_menu->addAction(QStringLiteral("Reload Config"));
    reloadCfgAct->setObjectName(QStringLiteral("trayReloadConfigAction"));
    connect(reloadCfgAct, &QAction::triggered, this, [this]() {
        if (MainWindow *win = targetWindow(true, false)) {
            win->reloadConfig();
        }
    });

    QAction *updatesAct = m_menu->addAction(QStringLiteral("Check for Updates…"));
    updatesAct->setObjectName(QStringLiteral("trayCheckUpdatesAction"));
    connect(updatesAct, &QAction::triggered, this, [this]() {
        if (MainWindow *win = targetWindow(true, true)) {
            win->checkForUpdatesNow();
        }
    });

    m_menu->addSeparator();
    QAction *quitAct = m_menu->addAction(QStringLiteral("Quit Ghostty Union"));
    quitAct->setObjectName(QStringLiteral("trayQuitAction"));
    connect(quitAct, &QAction::triggered, this, &SystemTrayController::requestQuit);

    m_rebuildingMenu = false;
}
