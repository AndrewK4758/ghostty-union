#include "MainWindow.h"
#include "MainWindowModals.h"
#include "MainWindowTabChrome.h"
#include "AppConfigWatcher.h"
#include "CommandPaletteOverlay.h"
#include "ConfigBannerWidget.h"
#include "ConfigHelpContent.h"
#include "ConfigHelpWidget.h"
#include "GhosttyThemeLoader.h"
#include "LeasedCloseModal.h"
#include "MobileHandoffController.h"
#include "MobilePairDialog.h"
#include "PaneHistory.h"
#include "SavedCommandsDialog.h"
#include "ShellLauncher.h"
#include "ShellProfile.h"
#include "StatsBarWidget.h"
#include "SystemTrayController.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "Theme.h"
#include "WorkspaceRegistry.h"
#include "WorkspaceSetupDialog.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDialog>
#include <QDir>
#include <QEvent>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTabWidget>
#include <QTextEdit>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

bool MainWindow::s_multiWindowLayoutSavedThisSession = false;
QPointer<SystemTrayController> MainWindow::s_trayController;

MainWindow::MainWindow(const QString &initialCwd,
                       QWidget *parent,
                       std::optional<GhosttyUnionTheme::TerminalThemeId> themeOverride,
                       const std::optional<GhosttyUnionShell::ShellProfile> &initialProfile,
                       const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config,
                       const GhosttyUnionConfig::CliConfigOverrides &cliOverrides,
                       const QList<GhosttyUnionConfig::ConfigDiagnostic> &startupDiagnostics,
                       GhosttyUnionConfig::AppConfigWatcher *configWatcher,
                       GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry,
                       GhosttyUnionHandoff::MobileHandoffController *handoffController)
    : QMainWindow(parent),
      m_handoffController(handoffController),
      m_workspaceRegistry(workspaceRegistry),
      m_themeId(themeOverride.value_or(
          config ? config->theme.name : GhosttyUnionTheme::loadSavedTerminalTheme())),
      m_config(config ? config : GhosttyUnionConfig::AppConfig::defaults()),
      m_cliOverrides(cliOverrides),
      m_diagnostics(startupDiagnostics),
      m_configWatcher(configWatcher),
      m_telemetryVisible(m_config->telemetry.visible) {
    if (!m_workspaceRegistry) {
        m_workspaceRegistry = new GhosttyUnionWorkspace::WorkspaceRegistry(QString(), this);
    }
    if (!m_handoffController) {
        m_handoffController = new GhosttyUnionHandoff::MobileHandoffController({}, {}, {}, false, this);
        m_handoffController->applyConfig(m_config);
    }
    if (themeOverride.has_value()) {
        m_cliOverrides.themeOverride = themeOverride;
    }
    initWindowChrome();
    const GhosttyUnionShell::ShellProfile targetProfile =
        (initialProfile.has_value() && initialProfile->isValid())
            ? *initialProfile
            : GhosttyUnionShell::resolveDefaultProfile(
                  GhosttyUnionShell::discoverProfiles(
                      GhosttyUnionConfig::buildShellDiscoveryContext(*m_config, m_sessionDefaultProfileOverride)));
    const QString resolvedCwd = GhosttyUnionShell::resolveInitialCwd(
        targetProfile, initialCwd, QString(), std::nullopt,
        GhosttyUnionShell::currentTargetOs(), QDir::currentPath());
    addNewTab(resolvedCwd, targetProfile);
}

MainWindow::MainWindow(const GhosttyUnionSession::SessionWindowState &sessionState,
                       QWidget *parent,
                       std::optional<GhosttyUnionTheme::TerminalThemeId> themeOverride,
                       const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config,
                       const GhosttyUnionConfig::CliConfigOverrides &cliOverrides,
                       const QList<GhosttyUnionConfig::ConfigDiagnostic> &startupDiagnostics,
                       GhosttyUnionConfig::AppConfigWatcher *configWatcher,
                       GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry,
                       GhosttyUnionHandoff::MobileHandoffController *handoffController)
    : QMainWindow(parent),
      m_handoffController(handoffController),
      m_workspaceRegistry(workspaceRegistry),
      m_themeId(themeOverride.value_or(
          config ? config->theme.name : GhosttyUnionTheme::loadSavedTerminalTheme())),
      m_config(config ? config : GhosttyUnionConfig::AppConfig::defaults()),
      m_cliOverrides(cliOverrides),
      m_diagnostics(startupDiagnostics),
      m_configWatcher(configWatcher),
      m_telemetryVisible(m_config->telemetry.visible) {
    if (!m_workspaceRegistry) {
        m_workspaceRegistry = new GhosttyUnionWorkspace::WorkspaceRegistry(QString(), this);
    }
    if (!m_handoffController) {
        m_handoffController = new GhosttyUnionHandoff::MobileHandoffController({}, {}, {}, false, this);
        m_handoffController->applyConfig(m_config);
    }
    if (themeOverride.has_value()) {
        m_cliOverrides.themeOverride = themeOverride;
    }
    initWindowChrome();
    restoreSessionWindowState(sessionState);
}

MainWindow::MainWindow(const GhosttyUnionWorkspace::WorkspacePreset &preset,
                       std::optional<GhosttyUnionTheme::TerminalThemeId> themeOverride,
                       const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config,
                       const GhosttyUnionConfig::CliConfigOverrides &cliOverrides,
                       const QList<GhosttyUnionConfig::ConfigDiagnostic> &startupDiagnostics,
                       GhosttyUnionConfig::AppConfigWatcher *configWatcher,
                       GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry,
                       GhosttyUnionHandoff::MobileHandoffController *handoffController)
    : QMainWindow(nullptr),
      m_handoffController(handoffController),
      m_workspaceRegistry(workspaceRegistry),
      m_themeId(themeOverride.value_or(
          config ? config->theme.name : GhosttyUnionTheme::loadSavedTerminalTheme())),
      m_config(config ? config : GhosttyUnionConfig::AppConfig::defaults()),
      m_cliOverrides(cliOverrides),
      m_diagnostics(startupDiagnostics),
      m_configWatcher(configWatcher),
      m_telemetryVisible(m_config->telemetry.visible) {
    if (!m_workspaceRegistry) {
        m_workspaceRegistry = new GhosttyUnionWorkspace::WorkspaceRegistry(QString(), this);
    }
    if (!m_handoffController) {
        m_handoffController = new GhosttyUnionHandoff::MobileHandoffController({}, {}, {}, false, this);
        m_handoffController->applyConfig(m_config);
    }
    if (themeOverride.has_value()) {
        m_cliOverrides.themeOverride = themeOverride;
    }
    initWindowChrome();
    if (!appendWorkspacePresetTabs(preset)) {
        addNewTab(QDir::currentPath());
    }
}

MainWindow::~MainWindow() {
    teardownHelpHost();
    if (qApp) {
        qApp->removeEventFilter(this);
    }
    if (MainWindow::s_trayController) {
        MainWindow::s_trayController->notifyWindowsChanged();
    }
}

void MainWindow::initWindowChrome() {
    setObjectName(QStringLiteral("GhosttyUnionMainWindow"));
    setWindowTitle(QStringLiteral("ghostty-union"));
    resize(m_config->window.width, m_config->window.height);
    setStyleSheet(QStringLiteral("QMainWindow { background-color: %1; }")
                      .arg(QString::fromLatin1(GhosttyUnionTheme::kChromeDeepHex)));

    auto *central = new QWidget(this);
    central->setStyleSheet(QStringLiteral("background-color: %1;")
                               .arg(QString::fromLatin1(GhosttyUnionTheme::kChromeDeepHex)));
    auto *vbox = new QVBoxLayout(central);
    vbox->setContentsMargins(0, 0, 0, 0);
    vbox->setSpacing(0);

    // Mounted right below the title bar, directly above the optional config banner and tab bar
    m_statsBar = new StatsBarWidget(central, /*startSensorsImmediately=*/false);
    if (MainWindow::s_trayController && MainWindow::s_trayController->vpnManager()) {
        m_statsBar->setVpnManager(MainWindow::s_trayController->vpnManager());
    }
    m_statsBar->applyTelemetryConfig(m_config->telemetry);
    vbox->addWidget(m_statsBar);

    m_configBanner = new ConfigBannerWidget(central);
    connect(m_configBanner, &ConfigBannerWidget::openConfigRequested, this, &MainWindow::openConfigFile);
    connect(m_configBanner, &ConfigBannerWidget::reloadConfigRequested, this, &MainWindow::reloadConfig);
    vbox->addWidget(m_configBanner);
    if (!m_diagnostics.isEmpty()) {
        m_configBanner->setDiagnostics(
            GhosttyUnionConfig::resolveConfigPath(m_cliOverrides.configPath), m_diagnostics);
    }

    m_workspaceSplitter = new QSplitter(Qt::Horizontal, central);
    m_workspaceSplitter->setObjectName(QStringLiteral("workspaceSplitter"));
    m_workspaceSplitter->setHandleWidth(3);
    m_workspaceSplitter->setChildrenCollapsible(false);
    m_workspaceSplitter->setStyleSheet(QStringLiteral(
        "QSplitter#workspaceSplitter::handle { background: %1; }"
        "QSplitter#workspaceSplitter::handle:hover { background: %2; }")
                                           .arg(QString::fromLatin1(GhosttyUnionTheme::kDividerHex),
                                                QString::fromLatin1(GhosttyUnionTheme::kGoldHex)));

    auto *tabWidget = new TerminalTabWidget(m_workspaceSplitter);
    m_tabs = tabWidget;
    m_tabs->setMinimumWidth(120);
    m_tabs->setDocumentMode(true);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    m_tabs->setFocusPolicy(Qt::NoFocus);
    m_tabs->tabBar()->setFocusPolicy(Qt::NoFocus);
    m_tabs->tabBar()->setExpanding(false);
    m_tabs->tabBar()->setAutoHide(false); // Always show tab bar
    m_tabs->tabBar()->setUsesScrollButtons(true);

    if (AdaptiveTabBar *bar = tabWidget->adaptiveTabBar()) {
        bar->setOnTabContextMenu([this](int idx, const QPoint &globalPos) {
            showTabContextMenu(idx, globalPos);
        });
        bar->setOnTabDoubleClicked([this](int idx) {
            requestRenameTabAt(idx);
        });
    }

    // Solar Forge non-text tab strip chrome (active sliding glow bar is custom-painted by AdaptiveTabBar)
    m_tabs->setStyleSheet(QStringLiteral(
        "QTabWidget::pane {"
        "  border: none;"
        "  border-top: 1px solid %1;"
        "  background: %2;"
        "}"
        "QTabWidget::tab-bar {"
        "  left: 4px;"
        "}"
        "QTabBar {"
        "  background: %3;"
        "  qproperty-drawBase: 0;"
        "}"
        "QTabBar::tab {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #1D1C23, stop:1 #18171D);"
        "  color: %4;"
        "  border: 1px solid rgba(255, 255, 255, 14);"
        "  border-bottom: none;"
        "  border-top-left-radius: 8px;"
        "  border-top-right-radius: 8px;"
        "  padding: 5px 10px 6px 12px;"
        "  margin-top: 3px;"
        "  margin-right: 3px;"
        "}"
        "QTabBar::tab:hover:!selected {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #26242E, stop:1 #1E1D25);"
        "  color: #DFE1ED;"
        "  border: 1px solid rgba(255, 211, 0, 52);"
        "  border-bottom: none;"
        "}"
        "QTabBar::tab:selected {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #2C2A35, stop:1 #222126);"
        "  color: %5;"
        "  font-weight: 600;"
        "  border: 1px solid rgba(255, 211, 0, 72);"
        "  border-bottom: none;"
        "}"
        "QToolButton#newTabButton {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #272530, stop:1 #1C1B22);"
        "  color: %6;"
        "  border: 1px solid #3F3C37;"
        "  border-right: none;"
        "  border-top-left-radius: 7px;"
        "  border-bottom-left-radius: 7px;"
        "  border-top-right-radius: 0px;"
        "  border-bottom-right-radius: 0px;"
        "  font-size: 15px;"
        "  font-weight: 700;"
        "  margin: 0px;"
        "  padding: 0px;"
        "}"
        "QToolButton#newTabButton:hover {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #35323F, stop:1 #26242E);"
        "  border: 1px solid %6;"
        "  color: #FFFFFF;"
        "}"
        "QToolButton#newTabButton:pressed {"
        "  background: #1C1B22;"
        "}"
        "QToolButton#shellProfileMenuButton {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #272530, stop:1 #1C1B22);"
        "  color: %6;"
        "  border: 1px solid #3F3C37;"
        "  border-top-left-radius: 0px;"
        "  border-bottom-left-radius: 0px;"
        "  border-top-right-radius: 7px;"
        "  border-bottom-right-radius: 7px;"
        "  font-size: 13px;"
        "  font-weight: 700;"
        "  margin: 0px;"
        "  padding: 0px;"
        "}"
        "QToolButton#shellProfileMenuButton:hover {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #35323F, stop:1 #26242E);"
        "  border: 1px solid %6;"
        "  color: #FFFFFF;"
        "}"
        "QToolButton#shellProfileMenuButton:pressed {"
        "  background: #1C1B22;"
        "}"
        "QToolButton#workspaceSetupButton {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #272530, stop:1 #1C1B22);"
        "  color: %6;"
        "  border: 1px solid #3F3C37;"
        "  border-radius: 7px;"
        "  margin: 0px;"
        "  padding: 0px;"
        "}"
        "QToolButton#workspaceSetupButton:hover {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #35323F, stop:1 #26242E);"
        "  border: 1px solid %6;"
        "}"
        "QToolButton#workspaceSetupButton:pressed {"
        "  background: #1C1B22;"
        "}"
    )
        .arg(QString::fromLatin1(GhosttyUnionTheme::kDividerHex),
             QString::fromLatin1(GhosttyUnionTheme::kChromeDeepHex),
             QString::fromLatin1(GhosttyUnionTheme::kChromeDeepHex),
             QString::fromLatin1(GhosttyUnionTheme::kDimTextHex),
             QString::fromLatin1(GhosttyUnionTheme::kChromeTextHex),
             QString::fromLatin1(GhosttyUnionTheme::kGoldHex)));

    auto *cornerWrap = new QWidget(m_tabs);
    cornerWrap->setObjectName(QStringLiteral("tabBarCornerWidget"));
    cornerWrap->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    auto *cornerLayout = new QHBoxLayout(cornerWrap);
    cornerLayout->setContentsMargins(4, 3, 6, 3);
    cornerLayout->setSpacing(0);

    m_newTabButton = new QToolButton(cornerWrap);
    m_newTabButton->setObjectName(QStringLiteral("newTabButton"));
    m_newTabButton->setText(QStringLiteral("+"));
    m_newTabButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    m_newTabButton->setFixedWidth(28);
    m_newTabButton->setMinimumHeight(27);
    m_newTabButton->setAutoRaise(false);
    m_newTabButton->setCursor(Qt::PointingHandCursor);
    m_newTabButton->setFocusPolicy(Qt::NoFocus);
    connect(m_newTabButton, &QToolButton::clicked, this, [this]() {
        if (!isAnyModalVisible()) {
            addNewTab();
        }
    });

    m_shellProfileButton = new QToolButton(cornerWrap);
    m_shellProfileButton->setObjectName(QStringLiteral("shellProfileMenuButton"));
    m_shellProfileButton->setText(QStringLiteral("\u25BE"));
    m_shellProfileButton->setToolTip(QStringLiteral("Shell Profiles (New Tab / Switch Pane Shell)…"));
    m_shellProfileButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    m_shellProfileButton->setFixedWidth(28);
    m_shellProfileButton->setMinimumHeight(27);
    m_shellProfileButton->setAutoRaise(false);
    m_shellProfileButton->setCursor(Qt::PointingHandCursor);
    m_shellProfileButton->setFocusPolicy(Qt::NoFocus);
    connect(m_shellProfileButton, &QToolButton::clicked, this, [this]() {
        if (!isAnyModalVisible()) {
            showShellProfileMenu();
        }
    });

    m_setupButton = new QToolButton(cornerWrap);
    m_setupButton->setObjectName(QStringLiteral("workspaceSetupButton"));
    m_setupButton->setIcon(GhosttyUnionTheme::makeSolarForgeMenuIcon(
        GhosttyUnionTheme::MenuIcon::WorkspaceSetup, QColor(GhosttyUnionTheme::kGoldHex)));
    m_setupButton->setIconSize(QSize(14, 14));
    m_setupButton->setToolTip(QStringLiteral("Workspace Setup…"));
    m_setupButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    m_setupButton->setFixedWidth(28);
    m_setupButton->setMinimumHeight(27);
    m_setupButton->setAutoRaise(false);
    m_setupButton->setCursor(Qt::PointingHandCursor);
    m_setupButton->setFocusPolicy(Qt::NoFocus);
    connect(m_setupButton, &QToolButton::clicked, this, [this]() {
        if (!isAnyModalVisible()) {
            showWorkspaceSetupMenu();
        }
    });

    cornerLayout->addWidget(m_newTabButton);
    cornerLayout->addWidget(m_shellProfileButton);
    cornerLayout->addSpacing(4);
    cornerLayout->addWidget(m_setupButton);
    m_tabs->setCornerWidget(cornerWrap, Qt::TopRightCorner);
    refreshDefaultProfileUi();

    if (m_workspaceRegistry) {
        connect(m_workspaceRegistry, &GhosttyUnionWorkspace::WorkspaceRegistry::diagnosticRaised,
                this, [this](const QString &msg) {
                    if (m_configBanner) m_configBanner->showInfoNotice(msg);
                });
        if (m_workspaceRegistry->hasCorruptFileOnDisk() && !m_workspaceRegistry->lastDiagnostic().isEmpty() &&
            m_configBanner) {
            m_configBanner->showInfoNotice(m_workspaceRegistry->lastDiagnostic());
        }
    }

    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &MainWindow::requestCloseTabAt);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int) {
        if (auto *p = currentPane()) {
            recordTabVisit(p);
            if (!isAnyModalVisible()) {
                p->focusActive();
            }
        }
        updateWindowTitle();
    });
    connect(m_tabs->tabBar(), &QTabBar::tabMoved, this, [this](int, int) {
        scheduleWorkspaceLayoutSync();
    });
    initWorkspaceLayoutSync();

    m_helpDockContainer = new QWidget(m_workspaceSplitter);
    m_helpDockContainer->setObjectName(QStringLiteral("helpDockContainer"));
    m_helpDockContainer->setMinimumWidth(120);
    auto *dockLayout = new QVBoxLayout(m_helpDockContainer);
    dockLayout->setContentsMargins(0, 0, 0, 0);
    dockLayout->setSpacing(0);
    m_helpDockContainer->hide();

    m_workspaceSplitter->addWidget(m_tabs);
    m_workspaceSplitter->addWidget(m_helpDockContainer);
    m_workspaceSplitter->setStretchFactor(0, 1);
    m_workspaceSplitter->setStretchFactor(1, 0);
    connect(m_workspaceSplitter, &QSplitter::splitterMoved, this, [this](int, int) {
        if (!m_helpDocked || !m_helpDockContainer || !m_helpDockContainer->isVisible()) {
            return;
        }
        const int totalW = m_workspaceSplitter->width();
        if (totalW < GhosttyUnionHelp::kMinWorkspaceWidth + GhosttyUnionHelp::kMinHelpDockWidth) {
            return;
        }
        const QList<int> sizes = m_workspaceSplitter->sizes();
        if (sizes.size() >= 2 && sizes[1] > 0) {
            m_helpDockWidth = std::clamp(sizes[1],
                                         GhosttyUnionHelp::kMinHelpDockWidth,
                                         GhosttyUnionHelp::kMaxHelpDockWidth);
            GhosttyUnionHelp::saveHelpDockPreferences({true, m_helpDockWidth});
        }
    });

    vbox->addWidget(m_workspaceSplitter, 1);
    setCentralWidget(central);

    m_closeModal = new TabCloseModalOverlay(this);
    m_closeModal->setGeometry(rect());

    m_renameModal = new TabRenameModalOverlay(this);
    m_renameModal->setGeometry(rect());

    m_sessionSaveModal = new SessionSaveModalOverlay(this);
    m_sessionSaveModal->setGeometry(rect());

    m_updateModal = new UpdatePromptModalOverlay(this);
    m_updateModal->setGeometry(rect());

    m_leasedCloseModal = new GhosttyUnionHandoff::LeasedCloseModal(this);
    m_leasedCloseModal->setGeometry(rect());

    wireShortcuts();
}

void MainWindow::restoreSessionWindowState(const GhosttyUnionSession::SessionWindowState &sessionState) {
    if (!sessionState.geometry.isEmpty()) {
        restoreGeometry(sessionState.geometry);
    }

    if (sessionState.tabs.isEmpty()) {
        addNewTab(QDir::currentPath());
        return;
    }

    {
        const QSignalBlocker blocker(m_tabs);
        for (const GhosttyUnionSession::SessionTabState &tabState : sessionState.tabs) {
            if (!tabState.isValid()) {
                continue;
            }
            auto *pane = new TerminalTabPane(tabState, m_themeId, m_tabs, m_config,
                                             m_workspaceRegistry.data(), {}, {}, nullptr,
                                             m_handoffController.data());
            wirePaneSignals(pane);
            const int idx = m_tabs->addTab(pane, pane->title());
            m_tabs->setTabToolTip(idx, pane->title());
        }
    }

    if (m_tabs->count() == 0) {
        addNewTab(QDir::currentPath());
        return;
    }

    const int activeIdx = std::clamp(sessionState.activeTabIndex, 0, m_tabs->count() - 1);
    m_tabs->setCurrentIndex(activeIdx);
    if (auto *active = currentPane()) {
        recordTabVisit(active);
        active->focusActive();
    }
    updateWindowTitle();
    scheduleWorkspaceLayoutSync();
}

GhosttyUnionSession::SessionWindowState MainWindow::captureSessionState() const {
    GhosttyUnionSession::SessionWindowState winState;
    winState.geometry = saveGeometry();
    winState.maximized = isMaximized();
    winState.activeTabIndex = m_tabs ? std::max(0, m_tabs->currentIndex()) : 0;

    if (m_tabs) {
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (const auto *pane = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
                winState.tabs.append(pane->captureSessionState());
            }
        }
    }
    return winState;
}

void MainWindow::setGlobalTrayController(SystemTrayController *tray) {
    MainWindow::s_trayController = tray;
}

QList<MainWindow *> MainWindow::openWindows() {
    QList<MainWindow *> result;
    const QWidgetList topLevels = QApplication::topLevelWidgets();
    for (QWidget *w : topLevels) {
        auto *mw = qobject_cast<MainWindow *>(w);
        if (mw && !mw->m_isClosing && mw->m_tabs && mw->m_tabs->count() > 0) {
            result.append(mw);
        }
    }
    return result;
}

void MainWindow::resetMultiWindowSessionSavedFlagForTesting() {
    MainWindow::s_multiWindowLayoutSavedThisSession = false;
}

bool MainWindow::saveSessionLayout(bool includeAllWindows, const QString &filePath) const {
    const QSet<QString> prevSavedIds =
        filePath.isEmpty() ? GhosttyUnionSession::savedSessionPaneIds() : QSet<QString>{};

    GhosttyUnionSession::SessionState session;
    session.version = 1;
    QList<MainWindow *> savedWindows;

    if (includeAllWindows) {
        const QList<MainWindow *> wins = openWindows();
        for (MainWindow *mw : wins) {
            const auto state = mw->captureSessionState();
            if (state.isValid()) {
                session.windows.append(state);
                savedWindows.append(mw);
            }
        }
    }
    if (session.windows.isEmpty()) {
        const auto selfState = captureSessionState();
        if (selfState.isValid()) {
            session.windows.append(selfState);
            savedWindows.append(const_cast<MainWindow *>(this));
        }
    }

    const bool ok = GhosttyUnionSession::saveToFile(session, filePath);
    if (ok) {
        MainWindow::s_multiWindowLayoutSavedThisSession = (session.windows.size() > 1);
        for (MainWindow *mw : savedWindows) {
            if (mw) {
                mw->setPreserveHistoryOnDestroy(true);
            }
        }
        if (filePath.isEmpty()) {
            QSet<QString> keepIds = GhosttyUnionSession::collectPaneIds(session);
            for (const MainWindow *mw : openWindows()) {
                if (mw) {
                    keepIds.unite(mw->livePaneIds());
                }
            }
            GhosttyUnionHistory::removeSpecificPaneHistories(prevSavedIds, keepIds);
        }
    }
    return ok;
}

QSet<QString> MainWindow::livePaneIds() const {
    QSet<QString> ids;
    if (!m_tabs) {
        return ids;
    }
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (const auto *p = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
            ids.unite(p->livePaneIds());
        }
    }
    return ids;
}

void MainWindow::setPreserveHistoryOnDestroy(bool preserve) {
    if (!m_tabs) {
        return;
    }
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto *p = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
            p->setPreserveHistoryOnDestroy(preserve);
        }
    }
}

TerminalTabPane *MainWindow::currentPane() const {
    return qobject_cast<TerminalTabPane *>(m_tabs->currentWidget());
}

bool MainWindow::isTabCloseModalVisible() const {
    return m_closeModal != nullptr && m_closeModal->isVisible();
}

bool MainWindow::isTabRenameModalVisible() const {
    return m_renameModal != nullptr && m_renameModal->isVisible();
}

bool MainWindow::isSessionSaveModalVisible() const {
    return m_sessionSaveModal != nullptr && m_sessionSaveModal->isVisible();
}

bool MainWindow::isUpdateModalVisible() const {
    return m_updateModal != nullptr && m_updateModal->isVisible();
}

bool MainWindow::isCommandPaletteVisible() const {
    return m_commandPalette != nullptr && m_commandPalette->isVisible();
}

void MainWindow::dismissCommandPalette(bool restoreFocus) {
    if (m_commandPalette) {
        m_commandPalette->dismiss();
    }
    if (restoreFocus && !isAnyModalVisible()) {
        if (auto *p = currentPane()) {
            p->focusActive();
        }
    }
}

void MainWindow::openCommandPalette() {
    if (isAnyModalVisible()) {
        if (isCommandPaletteVisible()) {
            dismissCommandPalette(true);
        }
        return;
    }
    if (!m_commandPalette) {
        m_commandPalette = new CommandPaletteOverlay(this);
        connect(m_commandPalette, &CommandPaletteOverlay::closed, this, [this]() {
            if (!isAnyModalVisible()) {
                if (auto *p = currentPane()) {
                    p->focusActive();
                }
            }
        });
    }

    using A = GhosttyUnionKeybinds::ActionId;
    const QPointer<MainWindow> self(this);
    auto hint = [this](A id) -> QString {
        return m_config ? m_config->keybinds.primaryDisplayString(id) : QString();
    };

    QList<CommandPaletteItem> items;
    items.append(CommandPaletteItem{QStringLiteral("act:new_tab"), QStringLiteral("Action"),
                  QStringLiteral("New Tab"), {}, hint(A::NewTab), {QStringLiteral("tab")},
                  [self]() { if (self) self->addNewTab(); }});
    items.append(CommandPaletteItem{QStringLiteral("act:new_window"), QStringLiteral("Action"),
                  QStringLiteral("New Window"), {}, hint(A::NewWindow), {QStringLiteral("window")},
                  [self]() { if (self) self->dispatchAction(A::NewWindow); }});
    items.append(CommandPaletteItem{QStringLiteral("act:split_right"), QStringLiteral("Pane"),
                  QStringLiteral("Split Right"), {}, hint(A::SplitRight), {QStringLiteral("horizontal")},
                  [self]() { if (self) self->dispatchAction(A::SplitRight); }});
    items.append(CommandPaletteItem{QStringLiteral("act:split_down"), QStringLiteral("Pane"),
                  QStringLiteral("Split Down"), {}, hint(A::SplitDown), {QStringLiteral("vertical")},
                  [self]() { if (self) self->dispatchAction(A::SplitDown); }});
    items.append(CommandPaletteItem{QStringLiteral("act:toggle_zoom"), QStringLiteral("Pane"),
                  QStringLiteral("Toggle Split Zoom"), {}, hint(A::ToggleSplitZoom), {QStringLiteral("maximize")},
                  [self]() { if (self) self->dispatchAction(A::ToggleSplitZoom); }});
    const bool bcastOn = currentPane() && currentPane()->isBroadcastInputEnabled();
    items.append(CommandPaletteItem{QStringLiteral("act:broadcast"), QStringLiteral("Pane"),
                  bcastOn ? QStringLiteral("Disable Broadcast Input") : QStringLiteral("Enable Broadcast Input"),
                  QStringLiteral("Mirror keystrokes to all split panes in active tab"),
                  hint(A::ToggleBroadcastInput),
                  {QStringLiteral("broadcast"), QStringLiteral("mirror"), QStringLiteral("sync")},
                  [self]() { if (self) self->dispatchAction(A::ToggleBroadcastInput); }});
    items.append(CommandPaletteItem{QStringLiteral("act:find"), QStringLiteral("Search"),
                  QStringLiteral("Find in Scrollback"), {}, hint(A::Find),
                  {QStringLiteral("search"), QStringLiteral("grep")},
                  [self]() { if (self) self->dispatchAction(A::Find); }});
    items.append(CommandPaletteItem{QStringLiteral("act:save_session"), QStringLiteral("Session"),
                  QStringLiteral("Save Session Layout"), {}, hint(A::SaveSession), {QStringLiteral("layout")},
                  [self]() { if (self) self->dispatchAction(A::SaveSession); }});
    items.append(CommandPaletteItem{QStringLiteral("act:open_config"), QStringLiteral("Config"),
                  QStringLiteral("Open config.toml"), {}, hint(A::OpenConfig), {QStringLiteral("settings")},
                  [self]() { if (self) self->openConfigFile(); }});
    items.append(CommandPaletteItem{QStringLiteral("act:reload_config"), QStringLiteral("Config"),
                  QStringLiteral("Reload config.toml"), {}, hint(A::ReloadConfig), {QStringLiteral("refresh")},
                  [self]() { if (self) self->reloadConfig(); }});
    items.append(CommandPaletteItem{QStringLiteral("act:help"), QStringLiteral("Help"),
                  QStringLiteral("Config & Keymap Guide"), {}, {}, {QStringLiteral("shortcuts"), QStringLiteral("keys")},
                  [self]() { if (self) self->openHelpGuide(); }});
    items.append(CommandPaletteItem{QStringLiteral("act:telemetry"), QStringLiteral("View"),
                  QStringLiteral("Toggle Telemetry Bar"), {}, hint(A::ToggleTelemetryBar), {QStringLiteral("stats")},
                  [self]() { if (self) self->toggleTelemetryBar(); }});
    items.append(CommandPaletteItem{QStringLiteral("act:updates"), QStringLiteral("App"),
                  QStringLiteral("Check for Updates"), {}, {}, {QStringLiteral("upgrade")},
                  [self]() { if (self) self->checkForUpdatesNow(); }});
    items.append(CommandPaletteItem{QStringLiteral("act:manage_ws"), QStringLiteral("Workspace"),
                  QStringLiteral("Manage Workspace Presets\u2026"), {}, {}, {QStringLiteral("preset")},
                  [self]() { if (self) self->openWorkspaceSetupDialog(false); }});

#if GHOSTTY_UNION_HAS_HANDOFF
    if (m_handoffController) {
        if (m_handoffController->isHandoffActive() || hasAnyMobileLeasedPane()) {
            items.append(CommandPaletteItem{QStringLiteral("mob:pull"), QStringLiteral("Mobile"),
                          QStringLiteral("Pull Back All from Mobile"), {}, {}, {QStringLiteral("handoff")},
                          [self]() { if (self) self->pullBackAllFromMobile(); }});
        } else {
            items.append(CommandPaletteItem{QStringLiteral("mob:send"), QStringLiteral("Mobile"),
                          QStringLiteral("Send Workspace to Mobile"), {}, {}, {QStringLiteral("handoff")},
                          [self]() { if (self) self->sendWorkspaceToMobile(); }});
        }
        items.append(CommandPaletteItem{QStringLiteral("mob:pair"), QStringLiteral("Mobile"),
                      QStringLiteral("Pair Mobile\u2026"), {}, {}, {QStringLiteral("qr")},
                      [self]() { if (self) self->openMobilePairDialog(); }});
    }
#endif

    if (m_tabs) {
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (auto *p = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
                items.append(CommandPaletteItem{QStringLiteral("tab:%1").arg(i), QStringLiteral("Tab"),
                              p->title(),
                              QStringLiteral("Tab %1 · %2").arg(i + 1).arg(p->currentWorkingDirectory()),
                              {}, {QStringLiteral("switch")},
                              [self, i]() {
                                  if (self && self->m_tabs && i >= 0 && i < self->m_tabs->count()) {
                                      self->m_tabs->setCurrentIndex(i);
                                  }
                              }});
            }
        }
    }

    if (m_workspaceRegistry) {
        for (const auto &preset : m_workspaceRegistry->presets()) {
            const QString id = preset.id;
            items.append(CommandPaletteItem{QStringLiteral("ws:%1").arg(id), QStringLiteral("Workspace"),
                          preset.name, QStringLiteral("Launch workspace preset"), {},
                          {QStringLiteral("launch"), QStringLiteral("project")},
                          [self, id]() { if (self) self->launchWorkspacePreset(id, false); }});
        }
        for (const auto &cmd : m_workspaceRegistry->commands()) {
            const QString text = cmd.command;
            items.append(CommandPaletteItem{QStringLiteral("cmd:%1").arg(cmd.id), QStringLiteral("Command"),
                          cmd.label.isEmpty() ? cmd.command : cmd.label, text, {},
                          {QStringLiteral("run"), QStringLiteral("snippet")},
                          [self, text]() {
                              if (self) {
                                  if (auto *p = self->currentPane(); p && p->activeTerminal()) {
                                      p->activeTerminal()->insertSavedCommand(text);
                                  }
                              }
                          }});
        }
    }

    for (const auto *pal : GhosttyUnionTheme::kAllTerminalPalettes) {
        const auto targetId = pal->id;
        items.append(CommandPaletteItem{QStringLiteral("theme:%1").arg(QString::fromLatin1(pal->key)),
                      QStringLiteral("Theme"),
                      QString::fromLatin1(pal->displayName),
                      QStringLiteral("Built-in theme"), {}, {QStringLiteral("color")},
                      [self, targetId]() { if (self) self->setTerminalTheme(targetId, true); }});
    }
    for (const auto &custom : GhosttyUnionTheme::discoverCustomThemes()) {
        items.append(CommandPaletteItem{QStringLiteral("theme:custom:%1").arg(custom.name),
                      QStringLiteral("Theme"),
                      custom.name,
                      custom.isSystemTheme ? QStringLiteral("Ghostty system theme")
                                           : QStringLiteral("Custom Ghostty theme"),
                      {}, {QStringLiteral("color")},
                      [self, custom]() { if (self) self->setCustomTerminalTheme(custom.name, custom.palette, true); }});
    }

    m_commandPalette->present(items);
}

bool MainWindow::isAnyModalVisible() const {
    return isTabCloseModalVisible() || isTabRenameModalVisible() ||
           isSessionSaveModalVisible() || isUpdateModalVisible() ||
           isCommandPaletteVisible() ||
           (m_workspaceSetupModal != nullptr && m_workspaceSetupModal->isVisible()) ||
           (m_savedCommandsModal != nullptr && m_savedCommandsModal->isVisible()) ||
           (m_mobilePairModal != nullptr && m_mobilePairModal->isVisible()) ||
           (m_leasedCloseModal != nullptr && m_leasedCloseModal->isVisible());
}

void MainWindow::recordTabVisit(TerminalTabPane *pane) {
    if (!pane) {
        return;
    }
    const auto removed = std::ranges::remove_if(
        m_tabHistory,
        [pane](const QPointer<TerminalTabPane> &p) { return p.isNull() || p.data() == pane; });
    m_tabHistory.erase(removed.begin(), removed.end());
    m_tabHistory.prepend(QPointer<TerminalTabPane>(pane));
}

void MainWindow::wirePaneSignals(TerminalTabPane *pane) {
    connect(pane, &TerminalTabPane::titleChanged, this, [this, pane](const QString &t) {
        const int tabIdx = m_tabs->indexOf(pane);
        if (tabIdx >= 0) {
            m_tabs->setTabText(tabIdx, t);
            m_tabs->setTabToolTip(tabIdx, t);
        }
        if (pane == currentPane()) {
            updateWindowTitle();
        }
        scheduleWorkspaceLayoutSync();
    });
    connect(pane, &TerminalTabPane::paneLayoutChanged, this, [this]() {
        scheduleWorkspaceLayoutSync();
    });
    connect(pane, &TerminalTabPane::emptied, this, [this](const TerminalTabPane *emptyPane) {
        if (const int tabIdx = m_tabs->indexOf(emptyPane); tabIdx >= 0) {
            closeTabAt(tabIdx);
        }
    });
    connect(pane, &TerminalTabPane::detachToNewTabRequested, this, &MainWindow::adoptTerminalInNewTab);
    connect(pane, &TerminalTabPane::renameTabRequested, this, [this](const TerminalTabPane *target) {
        if (const int tabIdx = m_tabs->indexOf(target); tabIdx >= 0) {
            requestRenameTabAt(tabIdx);
        }
    });
    connect(pane, &TerminalTabPane::terminalThemeRequested, this, [this](GhosttyUnionTheme::TerminalThemeId id) {
        setTerminalTheme(id, /*persist=*/true);
    });
    connect(pane, &TerminalTabPane::customTerminalThemeRequested, this,
            [this](const QString &name, const GhosttyUnionTheme::TerminalPalette &palette) {
                setCustomTerminalTheme(name, palette, /*persist=*/true);
            });
    connect(pane, &TerminalTabPane::checkForUpdatesRequested, this, &MainWindow::checkForUpdatesNow);
    connect(pane, &TerminalTabPane::openConfigRequested, this, &MainWindow::openConfigFile);
    connect(pane, &TerminalTabPane::reloadConfigRequested, this, &MainWindow::reloadConfig);
    connect(pane, &TerminalTabPane::copyConfigPathRequested, this, &MainWindow::copyConfigPath);
    connect(pane, &TerminalTabPane::openHelpGuideRequested, this, &MainWindow::openHelpGuide);
    connect(pane, &TerminalTabPane::dockHelpGuideRequested, this, &MainWindow::dockHelpGuide);
    connect(pane, &TerminalTabPane::manageSavedCommandsRequested, this, &MainWindow::openSavedCommandsDialog);
    connect(pane, &TerminalTabPane::commandInsertionBlocked, this, [this](const QString &reason) {
        if (m_configBanner) {
            m_configBanner->showInfoNotice(reason);
        }
    });
    connect(pane, &TerminalTabPane::pairMobileRequested, this, &MainWindow::openMobilePairDialog);
    connect(pane, &TerminalTabPane::sendToMobileRequested, this, [this](TerminalWidget *) {
        if (m_handoffController) {
            m_handoffController->setHandoffOwner(this);
        }
        ensureAllDaemonPanesSpawned();
        syncWorkspaceLayout(/*force=*/true);
    });
    connect(pane, &TerminalTabPane::leasedCloseRequested, this,
            [this](TerminalTabPane *targetPane, TerminalWidget *term) {
                presentLeasedClosePrompt(targetPane, term);
            });
}

void MainWindow::setTerminalTheme(GhosttyUnionTheme::TerminalThemeId id, bool persist) {
    m_themeId = id;
    m_customThemeName.clear();
    m_customPalette.reset();
    if (persist) {
        GhosttyUnionTheme::saveTerminalTheme(id);
        GhosttyUnionTheme::saveCustomThemeName({});
        if (m_config && m_config->themePinnedInToml && m_configBanner) {
            m_configBanner->showInfoNotice(QStringLiteral(
                "Theme updated for this session; [theme].name in config.toml will re-apply on reload."));
        }
    }
    if (!m_tabs) {
        return;
    }
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto *pane = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
            pane->setTerminalTheme(id);
        }
    }
    syncHelpGuide();
}

void MainWindow::setCustomTerminalTheme(const QString &name,
                                        const GhosttyUnionTheme::TerminalPalette &palette,
                                        bool persist) {
    m_customThemeName = name;
    m_customPalette = palette;
    if (persist) {
        GhosttyUnionTheme::saveCustomThemeName(name);
        if (m_config && m_config->themePinnedInToml && m_configBanner) {
            m_configBanner->showInfoNotice(QStringLiteral(
                "Theme updated for this session; [theme].name in config.toml will re-apply on reload."));
        }
    }
    if (!m_tabs) {
        return;
    }
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto *pane = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
            pane->setCustomTerminalTheme(name, palette);
        }
    }
    syncHelpGuide();
}

void MainWindow::applyConfig(const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config,
                             const QList<GhosttyUnionConfig::ConfigDiagnostic> &diagnostics) {
    m_config = config ? config : GhosttyUnionConfig::AppConfig::defaults();
    m_diagnostics = diagnostics;
    m_sessionDefaultProfileOverride.reset();
    m_themeId = m_config->theme.name;
    m_customThemeName = m_config->theme.customThemeName;
    m_customPalette = m_config->theme.customPalette;
    m_telemetryVisible = m_config->telemetry.visible;

    if (m_statsBar) {
        m_statsBar->applyTelemetryConfig(m_config->telemetry);
        m_statsBar->setSensorsEnabled(m_telemetryVisible && isVisible() && !isMinimized());
    }
    if (m_tabs) {
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (auto *pane = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
                if (m_customPalette.has_value()) {
                    pane->setCustomTerminalTheme(m_customThemeName, *m_customPalette);
                } else {
                    pane->setTerminalTheme(m_themeId);
                }
                pane->applyConfig(m_config);
            }
        }
    }
    refreshDefaultProfileUi();
    if (m_handoffController) {
        m_handoffController->applyConfig(m_config);
    }
    showConfigDiagnostics(diagnostics);
    syncHelpGuide();
}

void MainWindow::showConfigDiagnostics(const QList<GhosttyUnionConfig::ConfigDiagnostic> &diagnostics) {
    m_diagnostics = diagnostics;
    if (m_configBanner) {
        m_configBanner->setDiagnostics(
            GhosttyUnionConfig::resolveConfigPath(m_cliOverrides.configPath), diagnostics);
    }
}


void MainWindow::wireShortcuts() {
    if (qApp) {
        qApp->installEventFilter(this);
    }
}

bool MainWindow::shouldYieldShortcutDispatch() const {
    if (isAnyModalVisible() || isFocusInsideDockedHelp()) {
        return true;
    }
    if (QWidget *fw = focusWidget()) {
        if (qobject_cast<QLineEdit *>(fw)
            || qobject_cast<QTextEdit *>(fw)
            || qobject_cast<QPlainTextEdit *>(fw)) {
            return true;
        }
    }
    if (auto *lb = findChild<QWidget *>(QStringLiteral("imagePreviewLightbox")); lb && lb->isVisible()) {
        return true;
    }
    if (auto *p = currentPane()) {
        if (auto *term = p->activeTerminal(); term && term->isSplitDragging()) {
            return true;
        }
    }
    return false;
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
    if (!event || (event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress)) {
        return QMainWindow::eventFilter(watched, event);
    }
    auto *w = qobject_cast<QWidget *>(watched);
    if (!w) {
        return false;
    }
    if (m_helpDialog && w->window() == m_helpDialog.data()) {
        if (!m_config || isAnyModalVisible()) {
            return false;
        }
        const auto *keyEv = static_cast<const QKeyEvent *>(event);
        if (m_config->keybinds.matchKeyEvent(keyEv) == GhosttyUnionKeybinds::ActionId::ReloadConfig) {
            if (event->type() == QEvent::ShortcutOverride) {
                event->accept();
                return true;
            }
            reloadConfig();
            event->accept();
            return true;
        }
        return false;
    }
    if (w->window() != this) {
        return false;
    }
    if (!m_config) {
        return false;
    }
    const bool insideDockedHelp = isFocusInsideDockedHelp() || isWidgetInsideDockedHelp(w);
    if (insideDockedHelp || shouldYieldShortcutDispatch()) {
        if (insideDockedHelp && event->type() == QEvent::KeyPress) {
            const QWidget *fw = focusWidget();
            const bool isPrimaryTarget = (fw && w == fw) || (!isFocusInsideDockedHelp() && isWidgetInsideDockedHelp(w));
            const auto *keyEv = static_cast<const QKeyEvent *>(event);
            if (isPrimaryTarget && m_config->keybinds.matchKeyEvent(keyEv).has_value()) {
                QTextStream(stderr)
                    << "ghostty-union: seam_type=BOUNDARY_FAULT event_name=help.shortcut.yielded_while_docked"
                    << Qt::endl;
            }
        }
        return false;
    }
    const auto *keyEv = static_cast<const QKeyEvent *>(event);
    const auto actionOpt = m_config->keybinds.matchKeyEvent(keyEv);
    if (!actionOpt.has_value()) {
        return false;
    }
    if (event->type() == QEvent::ShortcutOverride) {
        event->accept();
        return true;
    }
    dispatchAction(*actionOpt);
    event->accept();
    return true;
}

void MainWindow::dispatchAction(GhosttyUnionKeybinds::ActionId action) {
    using A = GhosttyUnionKeybinds::ActionId;
    switch (action) {
    case A::NewWindow: {
        MainWindow::s_multiWindowLayoutSavedThisSession = false;
        const QString cwd = currentPane() ? currentPane()->liveWorkingDirectory() : QDir::homePath();
        const auto prof = currentPane() ? currentPane()->activeShellProfile() : std::nullopt;
        auto *win = new MainWindow(cwd, nullptr, m_cliOverrides.themeOverride, prof, m_config, m_cliOverrides,
                                   m_diagnostics, m_configWatcher.data(), m_workspaceRegistry.data(),
                                   m_handoffController.data());
        if (m_themeId != win->terminalTheme()) {
            win->setTerminalTheme(m_themeId, /*persist=*/false);
        }
        win->setAttribute(Qt::WA_DeleteOnClose);
        win->show();
        return;
    }
    case A::SaveSession:
        saveSessionLayout(/*includeAllWindows=*/openWindows().size() > 1);
        return;
    case A::ReloadConfig:
        reloadConfig();
        return;
    case A::OpenConfig:
        openConfigFile();
        return;
    case A::ToggleTelemetryBar:
        toggleTelemetryBar();
        return;
    case A::NewTab:
        addNewTab();
        return;
    case A::RenameTab:
        requestRenameTabAt(m_tabs->currentIndex());
        return;
    case A::ClosePaneOrTab:
        if (auto *p = currentPane()) {
            if (!p->closeActive()) {
                requestCloseTabAt(m_tabs->currentIndex());
            }
        }
        return;
    case A::NextTab:
        if (m_tabs->count() > 1) {
            m_tabs->setCurrentIndex((m_tabs->currentIndex() + 1) % m_tabs->count());
        }
        return;
    case A::PrevTab:
        if (m_tabs->count() > 1) {
            m_tabs->setCurrentIndex((m_tabs->currentIndex() - 1 + m_tabs->count()) % m_tabs->count());
        }
        return;
    case A::SelectTab1:
    case A::SelectTab2:
    case A::SelectTab3:
    case A::SelectTab4:
    case A::SelectTab5:
    case A::SelectTab6:
    case A::SelectTab7:
    case A::SelectTab8: {
        const int idx = static_cast<int>(action) - static_cast<int>(A::SelectTab1);
        if (idx >= 0 && idx < m_tabs->count()) {
            m_tabs->setCurrentIndex(idx);
        }
        return;
    }
    case A::SelectTabLast:
        if (m_tabs->count() > 0) {
            m_tabs->setCurrentIndex(m_tabs->count() - 1);
        }
        return;
    case A::SplitRight:
        if (auto *p = currentPane()) p->splitActive(Qt::Horizontal);
        return;
    case A::SplitDown:
        if (auto *p = currentPane()) p->splitActive(Qt::Vertical);
        return;
    case A::ToggleSplitZoom:
        if (auto *p = currentPane()) p->toggleZoom();
        return;
    case A::RotateSplit:
        if (auto *p = currentPane()) p->rotateSplitOrientation();
        return;
    case A::EqualizeSplits:
        if (auto *p = currentPane()) p->equalizeSplits();
        return;
    case A::NavigateSplitLeft:
        if (auto *p = currentPane()) p->navigateSplit(-1, 0);
        return;
    case A::NavigateSplitRight:
        if (auto *p = currentPane()) p->navigateSplit(1, 0);
        return;
    case A::NavigateSplitUp:
        if (auto *p = currentPane()) p->navigateSplit(0, -1);
        return;
    case A::NavigateSplitDown:
        if (auto *p = currentPane()) p->navigateSplit(0, 1);
        return;
    case A::ResizeSplitLeft:
        if (auto *p = currentPane()) p->resizeSplit(-1, 0);
        return;
    case A::ResizeSplitRight:
        if (auto *p = currentPane()) p->resizeSplit(1, 0);
        return;
    case A::ResizeSplitUp:
        if (auto *p = currentPane()) p->resizeSplit(0, -1);
        return;
    case A::ResizeSplitDown:
        if (auto *p = currentPane()) p->resizeSplit(0, 1);
        return;
    case A::MoveSplitLeft:
        if (auto *p = currentPane()) p->moveSplit(-1, 0);
        return;
    case A::MoveSplitRight:
        if (auto *p = currentPane()) p->moveSplit(1, 0);
        return;
    case A::MoveSplitUp:
        if (auto *p = currentPane()) p->moveSplit(0, -1);
        return;
    case A::MoveSplitDown:
        if (auto *p = currentPane()) p->moveSplit(0, 1);
        return;
    case A::CommandPalette:
        openCommandPalette();
        return;
    case A::ToggleBroadcastInput:
        if (auto *p = currentPane()) p->toggleBroadcastInput();
        return;
    default:
        if (auto *p = currentPane(); p && p->activeTerminal()) {
            p->activeTerminal()->executeTerminalAction(action);
        }
        return;
    }
}

void MainWindow::changeEvent(QEvent *event) {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) {
        if (m_statsBar) {
            m_statsBar->setSensorsEnabled(m_telemetryVisible && !isMinimized() && isVisible());
        }
        if (MainWindow::s_trayController) {
            MainWindow::s_trayController->notifyWindowsChanged();
        }
    }
}

void MainWindow::closeEvent(QCloseEvent *event) {
    if (!m_forceQuitFromTray && event && event->spontaneous() &&
        MainWindow::s_trayController && MainWindow::s_trayController->shouldHideWindowOnClose(this)) {
        hide();
        event->ignore();
        MainWindow::s_trayController->notifyWindowsChanged();
        return;
    }
    const bool confirmClose = !m_config || m_config->window.confirmWindowCloseSession;
    if (confirmClose && !m_bypassSavePrompt && event && event->spontaneous() && m_tabs && m_tabs->count() > 0) {
        requestCloseWithSessionPrompt();
        event->ignore();
        return;
    }
    m_isClosing = true;
    terminateAllDaemonPanesOnClose();
    teardownHelpHost();
    QMainWindow::closeEvent(event);
    if (MainWindow::s_trayController) {
        MainWindow::s_trayController->notifyWindowClosing(this);
    }
}

void MainWindow::hideEvent(QHideEvent *event) {
    QMainWindow::hideEvent(event);
    if (m_statsBar) {
        m_statsBar->setSensorsEnabled(false);
    }
    if (MainWindow::s_trayController) {
        MainWindow::s_trayController->notifyWindowsChanged();
    }
}

void MainWindow::showEvent(QShowEvent *event) {
    QMainWindow::showEvent(event);
    if (m_statsBar) {
        m_statsBar->setSensorsEnabled(m_telemetryVisible && !isMinimized());
    }
    if (MainWindow::s_trayController) {
        MainWindow::s_trayController->notifyWindowsChanged();
    }
}

void MainWindow::resizeEvent(QResizeEvent *event) {
    QMainWindow::resizeEvent(event);
    if (m_closeModal) {
        m_closeModal->setGeometry(rect());
    }
    if (m_renameModal) {
        m_renameModal->setGeometry(rect());
    }
    if (m_sessionSaveModal) {
        m_sessionSaveModal->setGeometry(rect());
    }
    if (m_updateModal) {
        m_updateModal->setGeometry(rect());
    }
    if (m_workspaceSetupModal) {
        m_workspaceSetupModal->setGeometry(rect());
    }
    if (m_savedCommandsModal) {
        m_savedCommandsModal->setGeometry(rect());
    }
    if (m_commandPalette) {
        m_commandPalette->setGeometry(rect());
    }
    if (m_mobilePairModal) {
        m_mobilePairModal->setGeometry(rect());
    }
    if (m_leasedCloseModal) {
        m_leasedCloseModal->setGeometry(rect());
    }
    if (m_helpDocked && m_helpDockContainer && m_helpDockContainer->isVisible()) {
        applyClampedHelpDockWidth();
    }
}

