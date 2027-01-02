#pragma once

#include <QMainWindow>
#include <QPointer>
#include <QSet>
#include <memory>
#include <optional>

#include "AppConfig.h"
#include "SessionState.h"
#include "ShellProfile.h"
#include "TerminalWidget.h"
#include "Theme.h"
#include "UpdateChecker.h"

class CommandPaletteOverlay;
class ConfigBannerWidget;
class ConfigHelpWidget;
class QCloseEvent;
class QDialog;
class QMenu;
class QSplitter;
class QTabWidget;
class QToolButton;
class SavedCommandsDialog;
class StatsBarWidget;
class SystemTrayController;
class TerminalTabPane;
class WorkspaceSetupDialog;

namespace GhosttyUnionConfig {
class AppConfigWatcher;
}
namespace GhosttyUnionHandoff {
class LeasedCloseModal;
class MobileHandoffController;
class MobilePairDialog;
class WorkspaceLayoutSync;
}
namespace GhosttyUnionWorkspace {
struct WorkspacePreset;
class WorkspaceRegistry;
}

/**
 * Top-level Union-styled KDE window stacking the live StatsBarWidget directly
 * below KWin's title bar and above the always-visible QTabWidget terminal panes.
 */
class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(
        const QString &initialCwd = {},
        QWidget *parent = nullptr,
        std::optional<GhosttyUnionTheme::TerminalThemeId> themeOverride = std::nullopt,
        const std::optional<GhosttyUnionShell::ShellProfile> &initialProfile = std::nullopt,
        const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config = nullptr,
        const GhosttyUnionConfig::CliConfigOverrides &cliOverrides = {},
        const QList<GhosttyUnionConfig::ConfigDiagnostic> &startupDiagnostics = {},
        GhosttyUnionConfig::AppConfigWatcher *configWatcher = nullptr,
        GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry = nullptr,
        GhosttyUnionHandoff::MobileHandoffController *handoffController = nullptr);
    explicit MainWindow(
        const GhosttyUnionSession::SessionWindowState &sessionState,
        QWidget *parent = nullptr,
        std::optional<GhosttyUnionTheme::TerminalThemeId> themeOverride = std::nullopt,
        const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config = nullptr,
        const GhosttyUnionConfig::CliConfigOverrides &cliOverrides = {},
        const QList<GhosttyUnionConfig::ConfigDiagnostic> &startupDiagnostics = {},
        GhosttyUnionConfig::AppConfigWatcher *configWatcher = nullptr,
        GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry = nullptr,
        GhosttyUnionHandoff::MobileHandoffController *handoffController = nullptr);
    ~MainWindow() override;

    void applyConfig(const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config,
                     const QList<GhosttyUnionConfig::ConfigDiagnostic> &diagnostics = {});
    void showConfigDiagnostics(const QList<GhosttyUnionConfig::ConfigDiagnostic> &diagnostics);
    [[nodiscard]] std::shared_ptr<const GhosttyUnionConfig::AppConfig> activeConfig() const { return m_config; }
    [[nodiscard]] ConfigBannerWidget *configBanner() const { return m_configBanner; }
    [[nodiscard]] StatsBarWidget *statsBar() const { return m_statsBar; }
    [[nodiscard]] GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry() const;
    void showWorkspaceSetupMenu();
    void openWorkspaceSetupDialog(bool captureCurrent = false);
    void openSavedCommandsDialog();
    void openMobilePairDialog();
    [[nodiscard]] GhosttyUnionHandoff::MobileHandoffController *handoffController() const;
    [[nodiscard]] GhosttyUnionHandoff::MobilePairDialog *mobilePairDialog() const { return m_mobilePairModal; }
    [[nodiscard]] GhosttyUnionHandoff::LeasedCloseModal *leasedCloseModal() const { return m_leasedCloseModal; }
    [[nodiscard]] bool hasAnyMobileLeasedPane() const;
    void pullBackAllFromMobile();
    void sendWorkspaceToMobile();
    bool launchWorkspacePreset(const QString &presetId, bool openInNewWindow = false);
    [[nodiscard]] bool isAnyModalVisible() const;
    [[nodiscard]] bool shouldYieldShortcutDispatch() const;
    void reloadConfig();
    void openConfigFile();
    void copyConfigPath();
    void openHelpGuide();
    void dockHelpGuide();
    void popOutHelpGuide();
    void closeHelpGuide();
    [[nodiscard]] ConfigHelpWidget *helpWidget() const;
    [[nodiscard]] bool isHelpVisible() const;
    [[nodiscard]] bool isHelpDocked() const;
    void toggleTelemetryBar();

    void setTerminalTheme(GhosttyUnionTheme::TerminalThemeId id, bool persist = true);
    void setCustomTerminalTheme(const QString &name,
                                const GhosttyUnionTheme::TerminalPalette &palette,
                                bool persist = true);
    [[nodiscard]] GhosttyUnionTheme::TerminalThemeId terminalTheme() const { return m_themeId; }
    [[nodiscard]] QString customThemeName() const { return m_customThemeName; }
    void openCommandPalette();
    void dismissCommandPalette(bool restoreFocus = true);
    [[nodiscard]] bool isCommandPaletteVisible() const;
    void refreshDefaultProfileUi();
    void addNewTab(const QString &cwd = {},
                   const std::optional<GhosttyUnionShell::ShellProfile> &shellProfile = std::nullopt);

    [[nodiscard]] GhosttyUnionSession::SessionWindowState captureSessionState() const;
    bool saveSessionLayout(bool includeAllWindows, const QString &filePath = {}) const;
    void requestCloseWithSessionPrompt();
    void scheduleStartupUpdateCheck();
    void checkForUpdatesNow();
    void showUpdatePrompt(const GhosttyUnionUpdate::ReleaseInfo &info);
    [[nodiscard]] bool isUpdateModalVisible() const;
    void setForceQuitFromTray(bool force) noexcept { m_forceQuitFromTray = force; }
    [[nodiscard]] bool isClosing() const noexcept { return m_isClosing; }
    static void setGlobalTrayController(SystemTrayController *tray);
    [[nodiscard]] static QList<MainWindow *> openWindows();
    static void resetMultiWindowSessionSavedFlagForTesting();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void changeEvent(QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    class SessionSaveModalOverlay;
    class TabCloseModalOverlay;
    class TabRenameModalOverlay;
    class UpdatePromptModalOverlay;

    explicit MainWindow(
        const GhosttyUnionWorkspace::WorkspacePreset &preset,
        std::optional<GhosttyUnionTheme::TerminalThemeId> themeOverride,
        const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config,
        const GhosttyUnionConfig::CliConfigOverrides &cliOverrides,
        const QList<GhosttyUnionConfig::ConfigDiagnostic> &startupDiagnostics,
        GhosttyUnionConfig::AppConfigWatcher *configWatcher,
        GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry,
        GhosttyUnionHandoff::MobileHandoffController *handoffController = nullptr);

    void initWindowChrome();
    void restoreSessionWindowState(const GhosttyUnionSession::SessionWindowState &sessionState);
    [[nodiscard]] TerminalTabPane *currentPane() const;
    [[nodiscard]] bool isTabCloseModalVisible() const;
    [[nodiscard]] bool isTabRenameModalVisible() const;
    [[nodiscard]] bool isSessionSaveModalVisible() const;
    bool appendWorkspacePresetTabs(const GhosttyUnionWorkspace::WorkspacePreset &preset);
    void showShellProfileMenu();
    void adoptTerminalInNewTab(TerminalWidget *term);
    void wirePaneSignals(TerminalTabPane *pane);
    void recordTabVisit(TerminalTabPane *pane);
    void showTabContextMenu(int index, const QPoint &globalPos);
    void requestRenameTabAt(int index);
    void dismissTabRenameModal(bool restoreFocus);
    void applyPendingTabRename(const QString &newName);
    void requestCloseTabAt(int index);
    void presentLeasedClosePrompt(TerminalTabPane *targetPane, TerminalWidget *singleTerm);
    void terminateAllDaemonPanesOnClose();
    void ensureAllDaemonPanesSpawned();
    void initWorkspaceLayoutSync();
    void syncWorkspaceLayout(bool force = false);
    void scheduleWorkspaceLayoutSync(bool resetDedup = false);
    void dismissTabCloseModal(bool restoreFocus);
    void confirmPendingTabClose();
    void dismissSessionSaveModal(bool restoreFocus);
    void dismissUpdateModal(bool restoreFocus);
    void finishCloseAfterPrompt(bool saveLayout, bool includeAllWindows);
    void closeTabAt(int index);
    void wireShortcuts();
    void dispatchAction(GhosttyUnionKeybinds::ActionId action);
    [[nodiscard]] bool isFocusInsideDockedHelp() const;
    [[nodiscard]] bool isWidgetInsideDockedHelp(const QWidget *widget) const;
    void ensureHelpWidget();
    void dockHelpGuideInternal(bool reloadPrefs);
    void syncHelpGuide();
    void applyClampedHelpDockWidth();
    void teardownHelpHost();
    void ensureUpdateChecker();
    void updateWindowTitle();
    [[nodiscard]] QSet<QString> livePaneIds() const;
    void setPreserveHistoryOnDestroy(bool preserve);

    StatsBarWidget *m_statsBar = nullptr;
    ConfigBannerWidget *m_configBanner = nullptr;
    QSplitter *m_workspaceSplitter = nullptr;
    QTabWidget *m_tabs = nullptr;
    QWidget *m_helpDockContainer = nullptr;
    QPointer<QDialog> m_helpDialog;
    QPointer<ConfigHelpWidget> m_helpWidget;
    QToolButton *m_newTabButton = nullptr;
    QToolButton *m_shellProfileButton = nullptr;
    QToolButton *m_setupButton = nullptr;
    QPointer<QMenu> m_workspaceSetupMenu;
    QList<QPointer<TerminalTabPane>> m_tabHistory;
    TabCloseModalOverlay *m_closeModal = nullptr;
    TabRenameModalOverlay *m_renameModal = nullptr;
    SessionSaveModalOverlay *m_sessionSaveModal = nullptr;
    UpdatePromptModalOverlay *m_updateModal = nullptr;
    WorkspaceSetupDialog *m_workspaceSetupModal = nullptr;
    SavedCommandsDialog *m_savedCommandsModal = nullptr;
    CommandPaletteOverlay *m_commandPalette = nullptr;
    GhosttyUnionHandoff::MobilePairDialog *m_mobilePairModal = nullptr;
    GhosttyUnionHandoff::LeasedCloseModal *m_leasedCloseModal = nullptr;
    QPointer<GhosttyUnionHandoff::MobileHandoffController> m_handoffController;
    QPointer<GhosttyUnionHandoff::WorkspaceLayoutSync> m_layoutSync;
    QPointer<GhosttyUnionWorkspace::WorkspaceRegistry> m_workspaceRegistry;
    GhosttyUnionUpdate::UpdateCheckClient *m_updateChecker = nullptr;
    QPointer<TerminalTabPane> m_pendingClosePane;
    QPointer<TerminalTabPane> m_pendingRenamePane;
    GhosttyUnionTheme::TerminalThemeId m_themeId = GhosttyUnionTheme::TerminalThemeId::SolarForge;
    QString m_customThemeName;
    std::optional<GhosttyUnionTheme::TerminalPalette> m_customPalette;
    std::shared_ptr<const GhosttyUnionConfig::AppConfig> m_config;
    GhosttyUnionConfig::CliConfigOverrides m_cliOverrides;
    QList<GhosttyUnionConfig::ConfigDiagnostic> m_diagnostics;
    QPointer<GhosttyUnionConfig::AppConfigWatcher> m_configWatcher;
    std::optional<QString> m_sessionDefaultProfileOverride;
    bool m_telemetryVisible = true;
    bool m_bypassSavePrompt = false;
    bool m_forceQuitFromTray = false;
    bool m_isClosing = false;
    bool m_manualUpdateCheckPending = false;
    bool m_helpDocked = false;
    int m_helpDockWidth = 420;

    static bool s_multiWindowLayoutSavedThisSession;
    static QPointer<SystemTrayController> s_trayController;
};
