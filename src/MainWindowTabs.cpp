#include "MainWindow.h"
#include "MainWindowModals.h"
#include "MainWindowTabChrome.h"
#include "AppConfigWatcher.h"
#include "ConfigBannerWidget.h"
#include "ConfigHelpContent.h"
#include "ConfigHelpWidget.h"
#include "ContextMenuBuilder.h"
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
#include "TerminalLinkLauncher.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "Theme.h"
#include "WorkspaceModel.h"
#include "WorkspaceRegistry.h"
#include "WorkspaceSetupDialog.h"
#include "WorkspaceStore.h"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDir>
#include <QGuiApplication>
#include <QMenu>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTabWidget>
#include <QTextDocument>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

void MainWindow::reloadConfig() {
    const GhosttyUnionConfig::ConfigLoadResult res =
        GhosttyUnionConfig::loadAppConfig(m_cliOverrides, m_config);
    const QList<MainWindow *> wins = openWindows();
    if (res.fatalError) {
        uint64_t epoch = 0;
        if (m_configWatcher) {
            epoch = m_configWatcher->notifyManualReload(res.contentSha256, m_config);
        }
        for (MainWindow *mw : wins) {
            if (mw) {
                mw->showConfigDiagnostics(res.diagnostics);
            }
        }
        QTextStream(stderr) << "ghostty-union: seam_type=DELTA_AUDIT_GAP event_name=config.reload.propagated"
                            << " outcome=retained_lkg epoch=" << epoch
                            << " windows=" << wins.size()
                            << " diagnostics=" << res.diagnostics.size() << "\n";
        return;
    }

    uint64_t epoch = 0;
    if (m_configWatcher) {
        epoch = m_configWatcher->notifyManualReload(res.contentSha256, res.config);
        m_configWatcher->configure(res.resolvedPath, res.config->config.autoReload, res.contentSha256, res.config);
    }
    for (MainWindow *mw : wins) {
        if (mw) {
            mw->applyConfig(res.config, res.diagnostics);
        }
    }
    QTextStream(stderr) << "ghostty-union: seam_type=DELTA_AUDIT_GAP event_name=config.reload.propagated"
                        << " outcome=applied epoch=" << epoch
                        << " windows=" << wins.size()
                        << " diagnostics=" << res.diagnostics.size() << "\n";
}

void MainWindow::openConfigFile() {
    const QString path = GhosttyUnionConfig::resolveConfigPath(m_cliOverrides.configPath);
    QString err;
    const auto created = GhosttyUnionConfig::ensureStarterConfigExists(path, &err);
    if (created == GhosttyUnionConfig::StarterCreateResult::Failed) {
        if (m_configBanner) {
            m_configBanner->setDiagnostics(path, {GhosttyUnionConfig::ConfigDiagnostic{
                GhosttyUnionConfig::DiagnosticSeverity::Error,
                QStringLiteral("config.starter.create_failed"),
                QStringLiteral("Unable to create starter config '%1': %2").arg(path, err),
                0, 0}});
        }
        return;
    }
    if (!GhosttyUnionLink::openLocalFile(path, 0, 0, m_config->links)) {
        if (m_configBanner) {
            m_configBanner->setDiagnostics(path, {GhosttyUnionConfig::ConfigDiagnostic{
                GhosttyUnionConfig::DiagnosticSeverity::Error,
                QStringLiteral("config.open.failed"),
                QStringLiteral("Unable to open config '%1'. Open it manually or set [links] editor in config.toml.")
                    .arg(QDir::toNativeSeparators(path)),
                0, 0}});
        }
    }
}

void MainWindow::copyConfigPath() {
    const QString path = QDir::toNativeSeparators(
        GhosttyUnionConfig::resolveConfigPath(m_cliOverrides.configPath));
    if (QClipboard *cb = QApplication::clipboard()) {
        cb->setText(path, QClipboard::Clipboard);
    }
}

void MainWindow::openHelpGuide() {
    if (isAnyModalVisible()) {
        return;
    }
    if (isHelpVisible()) {
        syncHelpGuide();
        if (!m_helpDocked && m_helpDialog) {
            m_helpDialog->showNormal();
            m_helpDialog->raise();
            m_helpDialog->activateWindow();
        }
        return;
    }
    const auto prefs = GhosttyUnionHelp::loadHelpDockPreferences();
    m_helpDockWidth = prefs.dockWidth;
    if (prefs.docked) {
        dockHelpGuideInternal(/*reloadPrefs=*/false);
        return;
    }
    ensureHelpWidget();
    if (m_helpDockContainer && m_helpDockContainer->layout()) {
        m_helpDockContainer->layout()->removeWidget(m_helpWidget.data());
        m_helpDockContainer->hide();
    }
    if (m_helpDialog && m_helpDialog->layout() && m_helpWidget->parentWidget() != m_helpDialog.data()) {
        m_helpDialog->layout()->addWidget(m_helpWidget.data());
    }
    m_helpWidget->show();
    m_helpDocked = false;
    m_helpWidget->setDockedMode(false);
    if (m_helpDialog) {
        m_helpDialog->show();
        m_helpDialog->raise();
        m_helpDialog->activateWindow();
    }
}

void MainWindow::dockHelpGuide() {
    dockHelpGuideInternal(/*reloadPrefs=*/!m_helpDocked);
}

void MainWindow::dockHelpGuideInternal(bool reloadPrefs) {
    if (isAnyModalVisible() || !m_helpDockContainer || !m_workspaceSplitter) {
        return;
    }
    if (reloadPrefs) {
        m_helpDockWidth = GhosttyUnionHelp::loadHelpDockPreferences().dockWidth;
    }
    ensureHelpWidget();
    if (m_helpDialog && m_helpDialog->layout()) {
        m_helpDialog->layout()->removeWidget(m_helpWidget.data());
        m_helpDialog->hide();
    }
    if (m_helpDockContainer->layout() && m_helpWidget->parentWidget() != m_helpDockContainer) {
        m_helpDockContainer->layout()->addWidget(m_helpWidget.data());
    }
    m_helpWidget->show();
    m_helpDocked = true;
    m_helpWidget->setDockedMode(true);
    m_helpDockContainer->show();
    applyClampedHelpDockWidth();
    GhosttyUnionHelp::saveHelpDockPreferences({true, m_helpDockWidth});
    QTextStream(stderr)
        << "ghostty-union: seam_type=RULE_DIVERGENCE event_name=help.host.mode_transition"
        << " mode=docked width=" << m_helpDockContainer->width() << Qt::endl;
}

void MainWindow::popOutHelpGuide() {
    if (isAnyModalVisible()) {
        return;
    }
    ensureHelpWidget();
    if (m_helpDockContainer) {
        if (m_helpDockContainer->isVisible()) {
            const int totalW = m_workspaceSplitter ? m_workspaceSplitter->width() : width();
            if (totalW >= GhosttyUnionHelp::kMinWorkspaceWidth + GhosttyUnionHelp::kMinHelpDockWidth) {
                const int curW = m_helpDockContainer->width();
                if (curW >= GhosttyUnionHelp::kMinHelpDockWidth && curW <= GhosttyUnionHelp::kMaxHelpDockWidth) {
                    m_helpDockWidth = curW;
                }
            }
        }
        if (m_helpDockContainer->layout()) {
            m_helpDockContainer->layout()->removeWidget(m_helpWidget.data());
        }
        m_helpDockContainer->hide();
    }
    if (m_helpDialog && m_helpDialog->layout() && m_helpWidget->parentWidget() != m_helpDialog.data()) {
        m_helpDialog->layout()->addWidget(m_helpWidget.data());
    }
    m_helpWidget->show();
    m_helpDocked = false;
    m_helpWidget->setDockedMode(false);
    GhosttyUnionHelp::saveHelpDockPreferences({false, m_helpDockWidth});
    if (m_helpDialog) {
        m_helpDialog->show();
        m_helpDialog->raise();
        m_helpDialog->activateWindow();
    }
    QTextStream(stderr)
        << "ghostty-union: seam_type=RULE_DIVERGENCE event_name=help.host.mode_transition"
        << " mode=floating" << Qt::endl;
}

void MainWindow::closeHelpGuide() {
    if (m_helpDialog && m_helpDialog->isVisible()) {
        m_helpDialog->hide();
    }
    if (m_helpDockContainer && m_helpDockContainer->isVisible()) {
        m_helpDockContainer->hide();
    }
    if (!isAnyModalVisible()) {
        if (auto *p = currentPane()) {
            p->focusActive();
        }
    }
}

ConfigHelpWidget *MainWindow::helpWidget() const {
    return m_helpWidget.data();
}

bool MainWindow::isHelpVisible() const {
    if (m_helpDocked) {
        return m_helpDockContainer && m_helpDockContainer->isVisible();
    }
    return m_helpDialog && m_helpDialog->isVisible();
}

bool MainWindow::isHelpDocked() const {
    return m_helpDocked && m_helpDockContainer && m_helpDockContainer->isVisible();
}

bool MainWindow::isWidgetInsideDockedHelp(const QWidget *widget) const {
    if (!m_helpDocked || !m_helpWidget || !m_helpDockContainer || !m_helpDockContainer->isVisible() || !widget) {
        return false;
    }
    return widget == m_helpWidget.data() || m_helpWidget->isAncestorOf(widget);
}

bool MainWindow::isFocusInsideDockedHelp() const {
    return isWidgetInsideDockedHelp(focusWidget());
}

void MainWindow::ensureHelpWidget() {
    if (!m_helpWidget) {
        m_helpWidget = new ConfigHelpWidget();
        connect(m_helpWidget.data(), &ConfigHelpWidget::openConfigRequested, this, &MainWindow::openConfigFile);
        connect(m_helpWidget.data(), &ConfigHelpWidget::reloadConfigRequested, this, &MainWindow::reloadConfig);
        connect(m_helpWidget.data(), &ConfigHelpWidget::copyConfigPathRequested, this, &MainWindow::copyConfigPath);
        connect(m_helpWidget.data(), &ConfigHelpWidget::toggleDockRequested, this, [this]() {
            if (m_helpDocked) {
                popOutHelpGuide();
            } else {
                dockHelpGuide();
            }
        });
        connect(m_helpWidget.data(), &ConfigHelpWidget::closeRequested, this, &MainWindow::closeHelpGuide);
        syncHelpGuide();
    }
    if (!m_helpDialog) {
        auto *dlg = new QDialog(nullptr, Qt::Window);
        m_helpDialog = dlg;
        dlg->setObjectName(QStringLiteral("configHelpDialog"));
        dlg->setModal(false);
        dlg->setWindowTitle(QStringLiteral("Ghostty Union \u2014 Config & Keymap Guide"));
        dlg->resize(760, 620);
        dlg->setMinimumSize(520, 440);
        auto *dlgLayout = new QVBoxLayout(dlg);
        dlgLayout->setContentsMargins(0, 0, 0, 0);
        dlgLayout->setSpacing(0);
        connect(dlg, &QDialog::rejected, this, [this]() {
            if (!isAnyModalVisible()) {
                if (auto *p = currentPane()) {
                    p->focusActive();
                }
            }
        });
    }
}

void MainWindow::syncHelpGuide() {
    if (!m_helpWidget) {
        return;
    }
    const QString cfgPath = GhosttyUnionConfig::resolveConfigPath(m_cliOverrides.configPath);
    m_helpWidget->updateContent(cfgPath, m_config, m_themeId);
}

void MainWindow::applyClampedHelpDockWidth() {
    if (!m_workspaceSplitter || !m_helpDockContainer || !m_helpDockContainer->isVisible()) {
        return;
    }
    const int totalW = m_workspaceSplitter->width() > 0 ? m_workspaceSplitter->width() : width();
    const int availW = std::max(2, totalW - m_workspaceSplitter->handleWidth());
    const int clamped = GhosttyUnionHelp::clampHelpDockWidth(m_helpDockWidth, totalW);
    const int rightW = std::min(clamped, std::max(1, availW - 1));
    const int leftW = std::max(1, availW - rightW);
    m_workspaceSplitter->setSizes({leftW, rightW});
    if (totalW < GhosttyUnionHelp::kMinWorkspaceWidth + GhosttyUnionHelp::kMinHelpDockWidth && rightW != m_helpDockWidth) {
        QTextStream(stderr)
            << "ghostty-union: seam_type=RULE_DIVERGENCE event_name=help.host.mode_transition"
            << " mode=dock_width_clamped requested=" << m_helpDockWidth
            << " applied=" << rightW << Qt::endl;
    }
}

void MainWindow::teardownHelpHost() {
    const bool wasVisible = isHelpVisible();
    const char *hostKind = m_helpDocked ? "docked" : "floating";
    if (m_helpDockContainer) {
        m_helpDockContainer->hide();
    }
    if (m_helpDialog) {
        QDialog *dlg = m_helpDialog.data();
        m_helpDialog.clear();
        dlg->hide();
        delete dlg;
    }
    if (wasVisible) {
        QTextStream(stderr)
            << "ghostty-union: seam_type=DELTA_AUDIT_GAP event_name=help.host.teardown_completed"
            << " host=" << hostKind << Qt::endl;
    }
}

void MainWindow::toggleTelemetryBar() {
    m_telemetryVisible = !m_telemetryVisible;
    if (m_statsBar) {
        GhosttyUnionConfig::TelemetryConfig tcfg = m_config->telemetry;
        tcfg.visible = m_telemetryVisible;
        m_statsBar->applyTelemetryConfig(tcfg);
        m_statsBar->setSensorsEnabled(m_telemetryVisible && isVisible() && !isMinimized());
    }
}

void MainWindow::refreshDefaultProfileUi() {
    if (!m_newTabButton) {
        return;
    }
    const GhosttyUnionShell::ShellProfile def = GhosttyUnionShell::resolveDefaultProfile(
        GhosttyUnionShell::discoverProfiles(
            GhosttyUnionConfig::buildShellDiscoveryContext(*m_config, m_sessionDefaultProfileOverride)));
    const QString chord = m_config->keybinds.formatTooltipChord(GhosttyUnionKeybinds::ActionId::NewTab);
    m_newTabButton->setToolTip(QStringLiteral("New Tab — %1%2").arg(def.fallbackTitle(), chord));
}

void MainWindow::showShellProfileMenu() {
    if (isAnyModalVisible() || !m_shellProfileButton) {
        return;
    }
    const GhosttyUnionShell::ShellCatalog catalog = GhosttyUnionShell::discoverProfiles(
        GhosttyUnionConfig::buildShellDiscoveryContext(*m_config, m_sessionDefaultProfileOverride));
    auto *menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("shellProfileMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    GhosttyUnionTheme::styleSolarForgeMenu(menu);

    const QColor goldCol(GhosttyUnionTheme::kGoldHex);
    const QColor amberCol(GhosttyUnionTheme::kAmberHex);

    for (const GhosttyUnionShell::ShellProfile &prof : catalog.visibleProfiles) {
        const bool isDefault = (prof.id.compare(catalog.defaultProfileId, Qt::CaseInsensitive) == 0);
        const QString label = isDefault ? QStringLiteral("%1 (Default)").arg(prof.displayName)
                                        : prof.displayName;
        QAction *act = menu->addAction(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::NewTab,
                                                      isDefault ? goldCol : amberCol),
            label);
        act->setData(prof.id);
        connect(act, &QAction::triggered, this, [this, prof]() {
            addNewTab(QString(), prof);
        });
    }

    if (!catalog.visibleProfiles.isEmpty()) {
        menu->addSeparator();
        if (QPointer<TerminalTabPane> activePane = currentPane()) {
            const auto activeProf = activePane->activeShellProfile();
            const QColor cyanCol(QStringLiteral("#38BDF8"));
            QMenu *switchPaneMenu = menu->addMenu(
                GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Palette, cyanCol),
                QStringLiteral("Switch Current Pane Shell"));
            switchPaneMenu->setObjectName(QStringLiteral("dropdownSwitchPaneShellMenu"));
            GhosttyUnionTheme::styleSolarForgeMenu(switchPaneMenu);
            auto *switchGroup = new QActionGroup(switchPaneMenu);
            switchGroup->setExclusive(true);
            for (const GhosttyUnionShell::ShellProfile &prof : catalog.visibleProfiles) {
                QAction *swAct = switchPaneMenu->addAction(prof.displayName);
                swAct->setCheckable(true);
                swAct->setChecked(activeProf.has_value() &&
                                  prof.id.compare(activeProf->id, Qt::CaseInsensitive) == 0);
                swAct->setData(prof.id);
                switchGroup->addAction(swAct);
                connect(swAct, &QAction::triggered, this, [activePane, prof]() {
                    if (!activePane) {
                        return;
                    }
                    if (const auto cur = activePane->activeShellProfile();
                        cur.has_value() &&
                        cur->id.compare(prof.id, Qt::CaseInsensitive) == 0 &&
                        cur->program == prof.program &&
                        cur->args == prof.args) {
                        return;
                    }
                    activePane->switchActiveShellProfile(prof);
                    activePane->focusActive();
                });
            }
        }
        QMenu *defaultMenu = menu->addMenu(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Palette, goldCol),
            QStringLiteral("Set Default Profile"));
        defaultMenu->setObjectName(QStringLiteral("setDefaultProfileMenu"));
        GhosttyUnionTheme::styleSolarForgeMenu(defaultMenu);
        auto *group = new QActionGroup(defaultMenu);
        group->setExclusive(true);
        for (const GhosttyUnionShell::ShellProfile &prof : catalog.visibleProfiles) {
            QAction *defAct = defaultMenu->addAction(prof.displayName);
            defAct->setCheckable(true);
            defAct->setChecked(prof.id.compare(catalog.defaultProfileId, Qt::CaseInsensitive) == 0);
            defAct->setData(prof.id);
            group->addAction(defAct);
            const QString targetId = prof.id;
            connect(defAct, &QAction::triggered, this, [targetId]() {
                GhosttyUnionShell::saveDefaultProfileId(targetId);
                for (MainWindow *mw : openWindows()) {
                    if (mw) {
                        mw->m_sessionDefaultProfileOverride = targetId;
                        mw->refreshDefaultProfileUi();
                        if (mw->m_config && mw->m_config->defaultProfilePinnedInToml && mw->m_configBanner) {
                            mw->m_configBanner->showInfoNotice(QStringLiteral(
                                "Default shell updated for this session; [shells].default_profile in config.toml will re-apply on reload."));
                        }
                    }
                }
            });
        }
    }

    const QPoint popupPos = m_shellProfileButton->mapToGlobal(QPoint(0, m_shellProfileButton->height()));
    GhosttyUnionTheme::popupSolarForgeMenuAnimated(menu, popupPos);
}

void MainWindow::addNewTab(const QString &cwd,
                           const std::optional<GhosttyUnionShell::ShellProfile> &shellProfile) {
    const GhosttyUnionShell::ShellProfile targetProfile =
        (shellProfile.has_value() && shellProfile->isValid())
            ? *shellProfile
            : GhosttyUnionShell::resolveDefaultProfile(
                  GhosttyUnionShell::discoverProfiles(
                      GhosttyUnionConfig::buildShellDiscoveryContext(*m_config, m_sessionDefaultProfileOverride)));

    QString inheritedCwd;
    std::optional<GhosttyUnionShell::ShellKind> inheritedKind;
    if (const auto *p = currentPane()) {
        inheritedCwd = p->liveWorkingDirectory();
        if (const auto activeProf = p->activeShellProfile()) {
            inheritedKind = activeProf->kind;
        }
    }

    const QString dir = GhosttyUnionShell::resolveInitialCwd(
        targetProfile, cwd, inheritedCwd, inheritedKind);

    auto *pane = new TerminalTabPane(dir, m_tabs, targetProfile, m_config,
                                     m_workspaceRegistry.data(), m_handoffController.data());
    if (m_customPalette.has_value()) {
        pane->setCustomTerminalTheme(m_customThemeName, *m_customPalette);
    } else {
        pane->setTerminalTheme(m_themeId);
    }
    wirePaneSignals(pane);
    const int idx = m_tabs->addTab(pane, pane->title());
    m_tabs->setTabToolTip(idx, pane->title());

    m_tabs->setCurrentIndex(idx);
    recordTabVisit(pane);
    pane->focusActive();
    updateWindowTitle();
    scheduleWorkspaceLayoutSync();
}

void MainWindow::adoptTerminalInNewTab(TerminalWidget *term) {
    if (!term) {
        return;
    }
    auto *pane = new TerminalTabPane(term, m_tabs, m_config,
                                     m_workspaceRegistry.data(), m_handoffController.data());
    if (m_customPalette.has_value()) {
        pane->setCustomTerminalTheme(m_customThemeName, *m_customPalette);
    } else {
        pane->setTerminalTheme(m_themeId);
    }
    wirePaneSignals(pane);
    const int idx = m_tabs->addTab(pane, pane->title());
    m_tabs->setTabToolTip(idx, pane->title());

    m_tabs->setCurrentIndex(idx);
    recordTabVisit(pane);
    pane->focusActive();
    updateWindowTitle();
    scheduleWorkspaceLayoutSync();
}

void MainWindow::showTabContextMenu(int index, const QPoint &globalPos) {
    if (isAnyModalVisible() || index < 0 || index >= m_tabs->count()) {
        return;
    }
    const QPointer<TerminalTabPane> targetPane(qobject_cast<TerminalTabPane *>(m_tabs->widget(index)));
    if (!targetPane) {
        return;
    }

    auto *menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("tabBarContextMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    GhosttyUnionTheme::styleSolarForgeMenu(menu);

    const QColor goldCol(GhosttyUnionTheme::kGoldHex);
    const QColor cyanCol(GhosttyUnionTheme::kCyanHex);
    const QColor amberCol(GhosttyUnionTheme::kAmberHex);
    const QColor redCol(GhosttyUnionTheme::kRedOrangeHex);

    auto kbLabel = [this](const QString &base, GhosttyUnionKeybinds::ActionId act) {
        return m_config->keybinds.formatMenuLabel(base, act);
    };

    QAction *newTabAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::NewTab, amberCol),
        kbLabel(QStringLiteral("New Tab"), GhosttyUnionKeybinds::ActionId::NewTab));
    connect(newTabAct, &QAction::triggered, this, [this]() { addNewTab(); });

    QAction *dupTabAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Duplicate, amberCol),
        QStringLiteral("Duplicate Tab"));
    connect(dupTabAct, &QAction::triggered, this, [this, targetPane]() {
        if (targetPane) {
            addNewTab(targetPane->liveWorkingDirectory(), targetPane->activeShellProfile());
        }
    });

    QAction *renameAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Rename, goldCol),
        kbLabel(QStringLiteral("Rename Tab…"), GhosttyUnionKeybinds::ActionId::RenameTab));
    connect(renameAct, &QAction::triggered, this, [this, targetPane]() {
        if (targetPane) {
            if (const int idx = m_tabs->indexOf(targetPane.data()); idx >= 0) {
                requestRenameTabAt(idx);
            }
        }
    });

    QAction *resetNameAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::ResetName, cyanCol),
        QStringLiteral("Reset Tab Name"));
    resetNameAct->setEnabled(targetPane->hasCustomTitle());
    connect(resetNameAct, &QAction::triggered, this, [targetPane]() {
        if (targetPane) {
            targetPane->setCustomTitle(QString());
        }
    });

    menu->addSeparator();

    const GhosttyUnionShell::ShellCatalog shellCatalog = GhosttyUnionShell::discoverProfiles(
        GhosttyUnionConfig::buildShellDiscoveryContext(*m_config, m_sessionDefaultProfileOverride));
    if (!shellCatalog.visibleProfiles.isEmpty()) {
        QMenu *shellSubMenu = menu->addMenu(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::NewTab, goldCol),
            QStringLiteral("Shell"));
        shellSubMenu->setObjectName(QStringLiteral("tabShellSubMenu"));
        GhosttyUnionTheme::styleSolarForgeMenu(shellSubMenu);

        QMenu *newWithShellMenu = shellSubMenu->addMenu(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::NewTab, goldCol),
            QStringLiteral("New Tab With Shell"));
        newWithShellMenu->setObjectName(QStringLiteral("newTabWithShellMenu"));
        GhosttyUnionTheme::styleSolarForgeMenu(newWithShellMenu);
        for (const GhosttyUnionShell::ShellProfile &prof : shellCatalog.visibleProfiles) {
            QAction *act = newWithShellMenu->addAction(prof.displayName);
            act->setData(prof.id);
            connect(act, &QAction::triggered, this, [this, prof]() {
                addNewTab(QString(), prof);
            });
        }

        const auto activeProf = targetPane->activeShellProfile();
        QMenu *switchTabShellMenu = shellSubMenu->addMenu(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Palette, cyanCol),
            QStringLiteral("Switch Active Pane Shell"));
        switchTabShellMenu->setObjectName(QStringLiteral("switchTabShellMenu"));
        GhosttyUnionTheme::styleSolarForgeMenu(switchTabShellMenu);
        auto *switchGroup = new QActionGroup(switchTabShellMenu);
        switchGroup->setExclusive(true);
        for (const GhosttyUnionShell::ShellProfile &prof : shellCatalog.visibleProfiles) {
            QAction *act = switchTabShellMenu->addAction(prof.displayName);
            act->setCheckable(true);
            act->setChecked(activeProf.has_value() &&
                            prof.id.compare(activeProf->id, Qt::CaseInsensitive) == 0);
            act->setData(prof.id);
            switchGroup->addAction(act);
            connect(act, &QAction::triggered, this, [targetPane, prof]() {
                if (!targetPane) {
                    return;
                }
                if (const auto cur = targetPane->activeShellProfile();
                    cur.has_value() &&
                    cur->id.compare(prof.id, Qt::CaseInsensitive) == 0 &&
                    cur->program == prof.program &&
                    cur->args == prof.args) {
                    return;
                }
                targetPane->switchActiveShellProfile(prof);
                targetPane->focusActive();
            });
        }
    }

    QMenu *layoutMenu = menu->addMenu(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Rearrange, amberCol),
        QStringLiteral("Layout & Session"));
    layoutMenu->setObjectName(QStringLiteral("layoutSessionSubMenu"));
    GhosttyUnionTheme::styleSolarForgeMenu(layoutMenu);

    QAction *saveLayoutAct = layoutMenu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Duplicate, goldCol),
        kbLabel(QStringLiteral("Save Layout Now"), GhosttyUnionKeybinds::ActionId::SaveSession));
    connect(saveLayoutAct, &QAction::triggered, this, [this]() {
        saveSessionLayout(/*includeAllWindows=*/openWindows().size() > 1);
    });

    QAction *clearLayoutAct = layoutMenu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::ResetName, cyanCol),
        QStringLiteral("Clear Saved Layout"));
    connect(clearLayoutAct, &QAction::triggered, this, []() {
        const QSet<QString> prevSavedIds = GhosttyUnionSession::savedSessionPaneIds();
        GhosttyUnionSession::clearSessionFile();
        MainWindow::s_multiWindowLayoutSavedThisSession = false;
        QSet<QString> liveIds;
        for (MainWindow *mw : openWindows()) {
            if (mw) {
                mw->setPreserveHistoryOnDestroy(false);
                liveIds.unite(mw->livePaneIds());
            }
        }
        GhosttyUnionHistory::removeSpecificPaneHistories(prevSavedIds, liveIds);
    });

    const QPointer<MainWindow> selfGuard(this);
    GhosttyUnionMenus::SharedMenuCallbacks sharedCbs;
    sharedCbs.onOpenConfig = [selfGuard]() { if (selfGuard) selfGuard->openConfigFile(); };
    sharedCbs.onReloadConfig = [selfGuard]() { if (selfGuard) selfGuard->reloadConfig(); };
    sharedCbs.onCopyConfigPath = [selfGuard]() { if (selfGuard) selfGuard->copyConfigPath(); };
    sharedCbs.onOpenHelpGuide = [selfGuard]() { if (selfGuard) selfGuard->openHelpGuide(); };
    sharedCbs.onDockHelpGuide = [selfGuard]() { if (selfGuard) selfGuard->dockHelpGuide(); };
    sharedCbs.onCheckForUpdates = [selfGuard]() { if (selfGuard) selfGuard->checkForUpdatesNow(); };

    GhosttyUnionMenus::addConfigSubmenu(menu, &m_config->keybinds, sharedCbs);
    GhosttyUnionMenus::addHelpSubmenu(menu, sharedCbs);

    menu->addSeparator();
    if (TerminalWidget *active = targetPane->activeTerminal()) {
        if (active->isMobileLeased()) {
            QAction *pullAct = menu->addAction(QStringLiteral("Pull Back from Mobile"));
            connect(pullAct, &QAction::triggered, active, &TerminalWidget::requestPullBack);
        } else {
            QAction *sendAct = menu->addAction(QStringLiteral("Send to Mobile\u2026"));
            connect(sendAct, &QAction::triggered, active, &TerminalWidget::requestSendToMobile);
        }
    }
    QAction *pairAct = menu->addAction(QStringLiteral("Pair Mobile\u2026"));
    connect(pairAct, &QAction::triggered, this, &MainWindow::openMobilePairDialog);

    menu->addSeparator();

    QAction *closeAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::CloseTab, redCol),
        kbLabel(QStringLiteral("Close Tab"), GhosttyUnionKeybinds::ActionId::ClosePaneOrTab));
    connect(closeAct, &QAction::triggered, this, [this, targetPane]() {
        if (targetPane) {
            if (const int idx = m_tabs->indexOf(targetPane.data()); idx >= 0) {
                requestCloseTabAt(idx);
            }
        }
    });

    GhosttyUnionTheme::popupSolarForgeMenuAnimated(menu, globalPos);
}

void MainWindow::requestRenameTabAt(int index) {
    if (isAnyModalVisible() || index < 0 || index >= m_tabs->count()) {
        return;
    }
    auto *targetPane = qobject_cast<TerminalTabPane *>(m_tabs->widget(index));
    if (!targetPane || !m_renameModal) {
        return;
    }

    m_pendingRenamePane = targetPane;
    const QString initialText = targetPane->hasCustomTitle() ? targetPane->customTitle() : m_tabs->tabText(index);
    m_renameModal->present(
        initialText,
        targetPane->hasCustomTitle(),
        [this](const QString &newName) { applyPendingTabRename(newName); },
        [this]() { dismissTabRenameModal(/*restoreFocus=*/true); });
}

void MainWindow::dismissTabRenameModal(bool restoreFocus) {
    m_pendingRenamePane = nullptr;
    if (m_renameModal && m_renameModal->isVisible()) {
        m_renameModal->dismiss();
    }
    if (restoreFocus) {
        if (auto *active = currentPane()) {
            active->focusActive();
        }
    }
}

void MainWindow::applyPendingTabRename(const QString &newName) {
    const QPointer<TerminalTabPane> targetPane = m_pendingRenamePane;
    m_pendingRenamePane = nullptr;
    if (targetPane) {
        targetPane->setCustomTitle(newName);
    }
    if (auto *active = currentPane()) {
        active->focusActive();
    }
}

void MainWindow::requestCloseTabAt(int index) {
    if (isAnyModalVisible() || index < 0 || index >= m_tabs->count()) {
        return;
    }
    auto *targetPane = qobject_cast<TerminalTabPane *>(m_tabs->widget(index));
    if (!targetPane) {
        return;
    }
    if (targetPane->hasMobileLeasedTerminal()) {
        presentLeasedClosePrompt(targetPane, nullptr);
        return;
    }
    if (m_config && !m_config->window.confirmTabClose) {
        closeTabAt(index);
        return;
    }
    if (!m_closeModal) {
        return;
    }

    m_pendingClosePane = targetPane;
    const QString tabTitle = m_tabs->tabText(index);
    const int paneCount = targetPane->terminalCount();
    const bool isLastTab = (m_tabs->count() <= 1);

    m_closeModal->present(
        tabTitle,
        paneCount,
        isLastTab,
        [this]() { confirmPendingTabClose(); },
        [this]() { dismissTabCloseModal(/*restoreFocus=*/true); });
}

void MainWindow::dismissTabCloseModal(bool restoreFocus) {
    m_pendingClosePane = nullptr;
    if (m_closeModal && m_closeModal->isVisible()) {
        m_closeModal->dismiss();
    }
    if (restoreFocus) {
        if (auto *active = currentPane()) {
            active->focusActive();
        }
    }
}

void MainWindow::confirmPendingTabClose() {
    const QPointer<TerminalTabPane> targetPane = m_pendingClosePane;
    m_pendingClosePane = nullptr;
    if (!targetPane) {
        if (auto *active = currentPane()) {
            active->focusActive();
        }
        return;
    }
    if (const int currentIdx = m_tabs->indexOf(targetPane.data()); currentIdx >= 0) {
        closeTabAt(currentIdx);
    } else if (auto *active = currentPane()) {
        active->focusActive();
    }
}

void MainWindow::requestCloseWithSessionPrompt() {
    if (!m_tabs || m_tabs->count() == 0 || !m_sessionSaveModal) {
        m_bypassSavePrompt = true;
        close();
        return;
    }
    if (isSessionSaveModalVisible()) {
        return;
    }
    if (isTabCloseModalVisible()) {
        dismissTabCloseModal(/*restoreFocus=*/false);
    }
    if (isTabRenameModalVisible()) {
        dismissTabRenameModal(/*restoreFocus=*/false);
    }

    const QList<MainWindow *> wins = openWindows();
    const int winCount = std::max(1, static_cast<int>(wins.size()));
    const bool includeAll = (winCount > 1);
    int totalTabs = 0;
    int totalPanes = 0;
    if (includeAll) {
        for (const MainWindow *mw : wins) {
            if (!mw || !mw->m_tabs) {
                continue;
            }
            totalTabs += mw->m_tabs->count();
            for (int i = 0; i < mw->m_tabs->count(); ++i) {
                if (const auto *p = qobject_cast<TerminalTabPane *>(mw->m_tabs->widget(i))) {
                    totalPanes += p->terminalCount();
                }
            }
        }
    } else {
        totalTabs = m_tabs->count();
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (const auto *p = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
                totalPanes += p->terminalCount();
            }
        }
    }

    m_sessionSaveModal->present(
        winCount,
        std::max(1, totalTabs),
        std::max(1, totalPanes),
        MainWindow::s_multiWindowLayoutSavedThisSession,
        [this, includeAll]() { finishCloseAfterPrompt(/*saveLayout=*/true, includeAll); },
        [this]() { finishCloseAfterPrompt(/*saveLayout=*/false, /*includeAllWindows=*/false); },
        [this]() { dismissSessionSaveModal(/*restoreFocus=*/true); });
}

void MainWindow::dismissSessionSaveModal(bool restoreFocus) {
    if (m_sessionSaveModal && m_sessionSaveModal->isVisible()) {
        m_sessionSaveModal->dismiss();
    }
    if (restoreFocus) {
        if (auto *active = currentPane()) {
            active->focusActive();
        }
    }
}

void MainWindow::dismissUpdateModal(bool restoreFocus) {
    m_manualUpdateCheckPending = false;
    if (m_updateChecker) {
        m_updateChecker->cancel();
    }
    if (m_updateModal && m_updateModal->isVisible()) {
        m_updateModal->dismiss();
    }
    if (restoreFocus) {
        if (auto *active = currentPane()) {
            active->focusActive();
        }
    }
}

void MainWindow::showUpdatePrompt(const GhosttyUnionUpdate::ReleaseInfo &info) {
    if (!m_updateModal || !info.valid) {
        return;
    }
    m_updateModal->present(info, this);
}

void MainWindow::ensureUpdateChecker() {
    if (m_updateChecker) {
        return;
    }
    m_updateChecker = new GhosttyUnionUpdate::UpdateCheckClient(this);
    connect(m_updateChecker, &GhosttyUnionUpdate::UpdateCheckClient::updateAvailable,
            this, [this](const GhosttyUnionUpdate::ReleaseInfo &info) {
                m_manualUpdateCheckPending = false;
                if (!isAnyModalVisible() || isUpdateModalVisible()) {
                    showUpdatePrompt(info);
                }
            });
    connect(m_updateChecker, &GhosttyUnionUpdate::UpdateCheckClient::upToDate,
            this, [this](const QString &latestTag) {
                if (!m_manualUpdateCheckPending) {
                    return;
                }
                m_manualUpdateCheckPending = false;
                if (m_updateModal && (!isAnyModalVisible() || isUpdateModalVisible())) {
                    m_updateModal->presentUpToDate(latestTag, this);
                }
            });
    connect(m_updateChecker, &GhosttyUnionUpdate::UpdateCheckClient::checkFailed,
            this, [this](const QString &reason) {
                if (!m_manualUpdateCheckPending) {
                    return;
                }
                m_manualUpdateCheckPending = false;
                if (m_updateModal && (!isAnyModalVisible() || isUpdateModalVisible())) {
                    m_updateModal->presentCheckFailed(reason, this);
                }
            });
}

void MainWindow::checkForUpdatesNow() {
    if ((isAnyModalVisible() && !isUpdateModalVisible()) || !m_updateModal ||
        m_updateModal->isInstalling()) {
        return;
    }
    ensureUpdateChecker();
    m_manualUpdateCheckPending = true;
    m_updateModal->presentChecking(this);
    m_updateChecker->checkForUpdate(/*ignoreThrottle=*/true, /*ignoreSkipped=*/true);
}

void MainWindow::scheduleStartupUpdateCheck() {
    if (qEnvironmentVariableIntValue("GHOSTTY_UNION_NO_UPDATE_CHECK") != 0 ||
        QGuiApplication::platformName() == QLatin1String("offscreen") ||
        (m_config && !m_config->updates.checkOnStartup)) {
        return;
    }
    QPointer<MainWindow> self(this);
    QTimer::singleShot(1500, this, [self]() {
        if (!self || self->isUpdateModalVisible()) {
            return;
        }
        self->ensureUpdateChecker();
        const int hours = self->m_config ? self->m_config->updates.minIntervalHours : 0;
        const bool ignoreThrottle = (hours <= 0);
        const qint64 minIntervalSec = static_cast<qint64>(std::max(0, hours)) * 3600LL;
        self->m_updateChecker->checkForUpdate(ignoreThrottle, /*ignoreSkipped=*/false, minIntervalSec);
    });
}

void MainWindow::finishCloseAfterPrompt(bool saveLayout, bool includeAllWindows) {
    if (saveLayout) {
        saveSessionLayout(includeAllWindows);
    }
    m_bypassSavePrompt = true;
    close();
}

void MainWindow::closeTabAt(int index) {
    if (index < 0 || index >= m_tabs->count()) {
        return;
    }
    const bool wasCurrent = (index == m_tabs->currentIndex());
    QWidget *w = m_tabs->widget(index);
    auto *closingPane = qobject_cast<TerminalTabPane *>(w);

    if (m_pendingClosePane && m_pendingClosePane.data() == closingPane) {
        dismissTabCloseModal(/*restoreFocus=*/false);
    }
    if (m_pendingRenamePane && m_pendingRenamePane.data() == closingPane) {
        dismissTabRenameModal(/*restoreFocus=*/false);
    }

    const auto removed = std::ranges::remove_if(
        m_tabHistory,
        [closingPane](const QPointer<TerminalTabPane> &p) {
            return p.isNull() || p.data() == closingPane;
        });
    m_tabHistory.erase(removed.begin(), removed.end());

    TerminalTabPane *nextMru = nullptr;
    if (wasCurrent) {
        for (const QPointer<TerminalTabPane> &candidate : m_tabHistory) {
            if (candidate && candidate.data() != closingPane && m_tabs->indexOf(candidate.data()) >= 0) {
                nextMru = candidate.data();
                break;
            }
        }
    }

    {
        const QSignalBlocker blocker(m_tabs);
        m_tabs->removeTab(index);
    }
    if (w) {
        w->deleteLater();
    }
    if (m_tabs->count() == 0) {
        close();
        return;
    }

    if (isTabCloseModalVisible() && m_closeModal) {
        m_closeModal->setLastTabState(m_tabs->count() <= 1);
    }

    if (wasCurrent && nextMru && m_tabs->indexOf(nextMru) >= 0) {
        const QSignalBlocker blocker(m_tabs);
        m_tabs->setCurrentWidget(nextMru);
    }
    if (auto *active = currentPane()) {
        recordTabVisit(active);
        if (!isAnyModalVisible()) {
            active->focusActive();
            const QPointer<TerminalTabPane> guard(active);
            QTimer::singleShot(0, this, [this, guard]() {
                if (!isAnyModalVisible() && guard && guard->isVisible()) {
                    guard->focusActive();
                }
            });
        }
    }
    updateWindowTitle();
    scheduleWorkspaceLayoutSync();
}

void MainWindow::updateWindowTitle() {
    if (const auto *p = currentPane()) {
        setWindowTitle(QStringLiteral("%1 — ghostty-union").arg(p->title()));
    } else {
        setWindowTitle(QStringLiteral("ghostty-union"));
    }
}


GhosttyUnionWorkspace::WorkspaceRegistry *MainWindow::workspaceRegistry() const {
    return m_workspaceRegistry.data();
}

void MainWindow::showWorkspaceSetupMenu() {
    if (isAnyModalVisible() || !m_setupButton || m_workspaceSetupMenu) {
        return;
    }
    auto *menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("workspaceSetupMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    m_workspaceSetupMenu = menu;
    GhosttyUnionTheme::styleSolarForgeMenu(menu);

    const QColor gold(GhosttyUnionTheme::kGoldHex);
    const QColor cyan(GhosttyUnionTheme::kCyanHex);
    const QList<GhosttyUnionWorkspace::WorkspacePreset> presets =
        m_workspaceRegistry ? m_workspaceRegistry->presets()
                            : QList<GhosttyUnionWorkspace::WorkspacePreset>{};

    if (presets.isEmpty()) {
        QAction *emptyAct = menu->addAction(QStringLiteral("No saved workspace presets"));
        emptyAct->setObjectName(QStringLiteral("workspaceSetupEmptyAction"));
        emptyAct->setEnabled(false);
    } else {
        for (const auto &preset : presets) {
            QString safeLabel = preset.name;
            safeLabel.replace(QLatin1Char('&'), QStringLiteral("&&"));
            QAction *act = menu->addAction(
                GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Launch, gold),
                safeLabel);
            act->setData(preset.id);
            connect(act, &QAction::triggered, this, [this, id = preset.id]() {
                launchWorkspacePreset(id, false);
            });
        }
        QMenu *newWinMenu = menu->addMenu(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Duplicate, cyan),
            QStringLiteral("Launch in New Window"));
        newWinMenu->setObjectName(QStringLiteral("workspaceLaunchNewWindowMenu"));
        GhosttyUnionTheme::styleSolarForgeMenu(newWinMenu);
        for (const auto &preset : presets) {
            QString safeLabel = preset.name;
            safeLabel.replace(QLatin1Char('&'), QStringLiteral("&&"));
            QAction *act = newWinMenu->addAction(safeLabel);
            act->setData(preset.id);
            connect(act, &QAction::triggered, this, [this, id = preset.id]() {
                launchWorkspacePreset(id, true);
            });
        }
    }

    menu->addSeparator();
    QAction *capAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Bookmark, gold),
        QStringLiteral("Capture Current Window Layout…"));
    capAct->setObjectName(QStringLiteral("workspaceCaptureAction"));
    connect(capAct, &QAction::triggered, this, [this]() { openWorkspaceSetupDialog(true); });

    QAction *managePresetsAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::WorkspaceSetup, cyan),
        QStringLiteral("Manage Workspace Presets…"));
    managePresetsAct->setObjectName(QStringLiteral("workspaceManagePresetsAction"));
    connect(managePresetsAct, &QAction::triggered, this, [this]() { openWorkspaceSetupDialog(false); });

    QAction *manageCmdsAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::SavedCommands, gold),
        QStringLiteral("Manage Common Commands…"));
    manageCmdsAct->setObjectName(QStringLiteral("workspaceManageCommandsAction"));
    connect(manageCmdsAct, &QAction::triggered, this, &MainWindow::openSavedCommandsDialog);

    menu->addSeparator();
    QAction *pairMobileAct = menu->addAction(QStringLiteral("Pair Mobile…"));
    pairMobileAct->setObjectName(QStringLiteral("mobilePairAction"));
    connect(pairMobileAct, &QAction::triggered, this, &MainWindow::openMobilePairDialog);
    const bool handoffActive =
        m_handoffController && m_handoffController->isHandoffActive() &&
        (m_handoffController->handoffOwner() == nullptr ||
         m_handoffController->handoffOwner() == this);
    if (hasAnyMobileLeasedPane() || handoffActive) {
        QAction *pullAct = menu->addAction(QStringLiteral("Pull Back All from Mobile"));
        pullAct->setObjectName(QStringLiteral("mobilePullBackAction"));
        connect(pullAct, &QAction::triggered, this, &MainWindow::pullBackAllFromMobile);
    } else {
        QAction *sendAct = menu->addAction(QStringLiteral("Send Workspace to Mobile"));
        sendAct->setObjectName(QStringLiteral("mobileSendAction"));
        connect(sendAct, &QAction::triggered, this, &MainWindow::sendWorkspaceToMobile);
    }

    const QPoint pos = m_setupButton->mapToGlobal(QPoint(0, m_setupButton->height() + 2));
    GhosttyUnionTheme::popupSolarForgeMenuAnimated(menu, pos);
}

void MainWindow::openWorkspaceSetupDialog(bool captureCurrent) {
    if (isAnyModalVisible()) {
        return;
    }
    auto captureSnapshot = [this]() -> GhosttyUnionWorkspace::WorkspaceCaptureSnapshot {
        GhosttyUnionWorkspace::WorkspaceCaptureSnapshot snap;
        snap.preset.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        snap.preset.name = QStringLiteral("Captured Workspace");
        if (m_tabs) {
            for (int i = 0; i < m_tabs->count(); ++i) {
                if (const auto *pane = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
                    auto cap = pane->captureWorkspaceTabSpec();
                    if (cap.spec.isValid()) {
                        snap.preset.tabs.append(std::move(cap.spec));
                        snap.liveTabTitleHints.append(std::move(cap.liveTitleHint));
                    }
                }
            }
            if (!snap.preset.tabs.isEmpty()) {
                snap.preset.activeTabIndex =
                    std::clamp(m_tabs->currentIndex(), 0, static_cast<int>(snap.preset.tabs.size()) - 1);
            }
        }
        return snap;
    };
    if (!m_workspaceSetupModal) {
        m_workspaceSetupModal = new WorkspaceSetupDialog(m_workspaceRegistry.data(), this);
        m_workspaceSetupModal->setCaptureProvider(captureSnapshot);
        connect(m_workspaceSetupModal, &WorkspaceSetupDialog::launchPresetRequested,
                this, &MainWindow::launchWorkspacePreset);
        connect(m_workspaceSetupModal, &WorkspaceSetupDialog::manageCommandsRequested,
                this, &MainWindow::openSavedCommandsDialog);
        connect(m_workspaceSetupModal, &WorkspaceSetupDialog::closed, this, [this]() {
            if (!isAnyModalVisible()) {
                if (auto *p = currentPane()) p->focusActive();
            }
        });
    }
    m_workspaceSetupModal->setGeometry(rect());
    const auto catalog = GhosttyUnionShell::discoverProfiles(
        GhosttyUnionConfig::buildShellDiscoveryContext(*m_config, m_sessionDefaultProfileOverride));
    if (captureCurrent) {
        const auto snap = captureSnapshot();
        m_workspaceSetupModal->open(catalog, snap.preset, snap.liveTabTitleHints);
    } else {
        m_workspaceSetupModal->open(catalog);
    }
}

void MainWindow::openSavedCommandsDialog() {
    if (isAnyModalVisible()) {
        return;
    }
    if (!m_savedCommandsModal) {
        m_savedCommandsModal = new SavedCommandsDialog(m_workspaceRegistry.data(), this);
        connect(m_savedCommandsModal, &SavedCommandsDialog::closed, this, [this]() {
            if (!isAnyModalVisible()) {
                if (auto *p = currentPane()) p->focusActive();
            }
        });
    }
    m_savedCommandsModal->setGeometry(rect());
    m_savedCommandsModal->open();
}

bool MainWindow::appendWorkspacePresetTabs(const GhosttyUnionWorkspace::WorkspacePreset &preset) {
    const int firstAddedIdx = m_tabs->count();
    QStringList fallbacks;
    int addedCount = 0;
    {
        const QSignalBlocker blocker(m_tabs);
        for (const auto &tabSpec : preset.tabs) {
            if (!tabSpec.isValid()) {
                continue;
            }
            QList<QString> leafLabels;
            const auto sessionTab = GhosttyUnionWorkspace::toSessionTabState(tabSpec, &leafLabels);
            auto *pane = new TerminalTabPane(sessionTab,
                                             m_themeId,
                                             m_tabs,
                                             m_config,
                                             m_workspaceRegistry.data(),
                                             preset.id,
                                             leafLabels,
                                             &fallbacks,
                                             m_handoffController.data());
            wirePaneSignals(pane);
            const int idx = m_tabs->addTab(pane, pane->title());
            m_tabs->setTabToolTip(idx, Qt::convertFromPlainText(pane->title()));
            ++addedCount;
        }
    }
    if (addedCount == 0) {
        return false;
    }
    const int targetIdx = firstAddedIdx + std::clamp(preset.activeTabIndex, 0, addedCount - 1);
    m_tabs->setCurrentIndex(targetIdx);
    if (auto *active = currentPane()) {
        recordTabVisit(active);
        if (!isAnyModalVisible()) {
            active->focusActive();
        }
    }
    updateWindowTitle();
    scheduleWorkspaceLayoutSync();

    if (!fallbacks.isEmpty()) {
        QTextStream(stderr) << "ghostty-union: seam_type=BOUNDARY_FAULT"
                            << " event_name=workspace.preset.launch_fallback"
                            << " id=" << preset.id << " count=" << fallbacks.size() << "\n";
        if (m_configBanner) {
            m_configBanner->showInfoNotice(
                QStringLiteral("Workspace \"%1\" launched with fallbacks: %2")
                    .arg(preset.name, fallbacks.join(QStringLiteral("; "))));
        }
    }
    return true;
}

bool MainWindow::launchWorkspacePreset(const QString &presetId, bool openInNewWindow) {
    const auto preset = m_workspaceRegistry ? m_workspaceRegistry->presetById(presetId) : std::nullopt;
    if (!preset.has_value() || !preset->isValid()) {
        QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION"
                            << " event_name=workspace.preset.launch_rejected"
                            << " id=" << presetId << " reason=not_found_or_invalid\n";
        if (m_configBanner) {
            m_configBanner->showInfoNotice(
                QStringLiteral("Workspace preset \"%1\" was not found or has no valid tabs.").arg(presetId));
        }
        return false;
    }

    if (openInNewWindow) {
        auto *win = new MainWindow(*preset,
                                   m_cliOverrides.themeOverride,
                                   m_config,
                                   m_cliOverrides,
                                   m_diagnostics,
                                   m_configWatcher.data(),
                                   m_workspaceRegistry.data(),
                                   m_handoffController.data());
        win->setAttribute(Qt::WA_DeleteOnClose);
        win->show();
        return true;
    }

    return appendWorkspacePresetTabs(*preset);
}

GhosttyUnionHandoff::MobileHandoffController *MainWindow::handoffController() const {
    return m_handoffController.data();
}

void MainWindow::openMobilePairDialog() {
    if (isAnyModalVisible()) {
        return;
    }
    if (!m_mobilePairModal) {
        m_mobilePairModal = new GhosttyUnionHandoff::MobilePairDialog(m_handoffController.data(), this);
        connect(m_mobilePairModal, &GhosttyUnionHandoff::MobilePairDialog::closed, this, [this]() {
            if (!isAnyModalVisible()) {
                if (auto *p = currentPane()) p->focusActive();
            }
        });
    }
    m_mobilePairModal->setGeometry(rect());
    m_mobilePairModal->open();
}

void MainWindow::presentLeasedClosePrompt(TerminalTabPane *targetPane, TerminalWidget *singleTerm) {
    if (!targetPane || !m_leasedCloseModal) {
        return;
    }
    const QPointer<TerminalTabPane> paneGuard(targetPane);
    const QPointer<TerminalWidget> termGuard(singleTerm);
    const QString title = termGuard ? termGuard->title() : targetPane->title();
    m_leasedCloseModal->setGeometry(rect());
    m_leasedCloseModal->present(
        title,
        [this, paneGuard, termGuard]() {
            if (!paneGuard) return;
            if (termGuard) {
                paneGuard->detachActiveDaemonTerminal();
            } else {
                paneGuard->detachAllDaemonTerminals();
                if (const int idx = m_tabs->indexOf(paneGuard.data()); idx >= 0) closeTabAt(idx);
            }
        },
        [this, paneGuard, termGuard]() {
            if (!paneGuard) return;
            if (termGuard) {
                paneGuard->terminateActiveDaemonTerminal();
            } else {
                paneGuard->terminateAllLeasedTerminals();
                if (const int idx = m_tabs->indexOf(paneGuard.data()); idx >= 0) closeTabAt(idx);
            }
        },
        [this]() {
            if (auto *active = currentPane()) active->focusActive();
        });
}
