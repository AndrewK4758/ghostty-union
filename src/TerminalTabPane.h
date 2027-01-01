#pragma once

#include <QPointer>
#include <QSet>
#include <QSplitter>
#include <QWidget>
#include <memory>
#include <optional>

#include "AppConfig.h"
#include "SessionState.h"
#include "ShellProfile.h"
#include "Theme.h"
#include "WorkspaceModel.h"

class QResizeEvent;
class TerminalWidget;

namespace GhosttyUnionHandoff {
class MobileHandoffController;
}
namespace GhosttyUnionWorkspace {
class WorkspaceRegistry;
}

/**
 * Container managing a dynamic split tree of TerminalWidget panes inside one tab.
 *
 * Supports directional splitting, geometric focus navigation, MRU focus restoration,
 * live drag-and-drop swap/dock/detach rearrangement, orientation rotation, split
 * equalization, splitter resizing, split zoom, and clean collapse on exit.
 */
class TerminalTabPane final : public QWidget {
    Q_OBJECT

public:
    enum class DropZone {
        None,
        CenterSwap,
        Left,
        Right,
        Top,
        Bottom,
        RootLeft,
        RootRight,
        RootTop,
        RootBottom,
        DetachTab,
    };

    explicit TerminalTabPane(
        const QString &workingDirectory = {},
        QWidget *parent = nullptr,
        const std::optional<GhosttyUnionShell::ShellProfile> &shellProfile = std::nullopt,
        const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config = nullptr,
        GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry = nullptr,
        GhosttyUnionHandoff::MobileHandoffController *handoffController = nullptr);
    explicit TerminalTabPane(
        TerminalWidget *adoptedTerminal,
        QWidget *parent = nullptr,
        const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config = nullptr,
        GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry = nullptr,
        GhosttyUnionHandoff::MobileHandoffController *handoffController = nullptr);
    explicit TerminalTabPane(
        const GhosttyUnionSession::SessionTabState &sessionState,
        GhosttyUnionTheme::TerminalThemeId themeId,
        QWidget *parent = nullptr,
        const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config = nullptr,
        GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry = nullptr,
        const QString &presetId = {},
        const QList<QString> &leafLabels = {},
        QStringList *fallbackDiagnosticsOut = nullptr,
        GhosttyUnionHandoff::MobileHandoffController *handoffController = nullptr);
    ~TerminalTabPane() override = default;

    void applyConfig(const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config);
    [[nodiscard]] std::shared_ptr<const GhosttyUnionConfig::AppConfig> activeConfig() const { return m_config; }

    [[nodiscard]] GhosttyUnionSession::SessionTabState captureSessionState() const;
    [[nodiscard]] GhosttyUnionWorkspace::WorkspaceTabCapture captureWorkspaceTabSpec() const;
    [[nodiscard]] bool isZoomed() const { return m_zoomed; }

    [[nodiscard]] TerminalWidget *activeTerminal() const { return m_active; }
    [[nodiscard]] QList<TerminalWidget *> terminals() const;
    [[nodiscard]] std::optional<GhosttyUnionShell::ShellProfile> activeShellProfile() const;
    bool switchActiveShellProfile(const GhosttyUnionShell::ShellProfile &profile);
    [[nodiscard]] int terminalCount() const;
    [[nodiscard]] QSet<QString> livePaneIds() const;
    void setPreserveHistoryOnDestroy(bool preserve);
    void setHandoffController(GhosttyUnionHandoff::MobileHandoffController *controller);
    [[nodiscard]] bool hasMobileLeasedTerminal() const;
    [[nodiscard]] bool hasDaemonBackedTerminal() const;
    void detachAllDaemonTerminals();
    void terminateAllLeasedTerminals();
    void detachActiveDaemonTerminal();
    void terminateActiveDaemonTerminal();
    [[nodiscard]] QString title() const;
    [[nodiscard]] QString tabId() const { return m_tabId; }
    [[nodiscard]] QString customTitle() const { return m_customTitle; }
    [[nodiscard]] bool hasCustomTitle() const { return !m_customTitle.isEmpty(); }
    void setCustomTitle(const QString &name);
    [[nodiscard]] QString currentWorkingDirectory() const;
    [[nodiscard]] QString liveWorkingDirectory() const;

    void splitActive(
        Qt::Orientation orientation,
        const std::optional<GhosttyUnionShell::ShellProfile> &profileOverride = std::nullopt);
    bool splitTerminal(
        TerminalWidget *term,
        Qt::Orientation orientation,
        const std::optional<GhosttyUnionShell::ShellProfile> &profileOverride = std::nullopt);
    bool closeActive();
    bool closeTerminal(TerminalWidget *term);
    void navigateSplit(int dx, int dy);
    void resizeSplit(int dx, int dy, int stepPx = 40) const;
    bool swapTerminals(TerminalWidget *a, TerminalWidget *b);
    bool dockTerminal(TerminalWidget *source, TerminalWidget *target, DropZone zone);
    bool moveSplit(int dx, int dy);
    void rotateSplitOrientation();
    void equalizeSplits();
    bool detachTerminalToNewTab(TerminalWidget *term);
    void toggleZoom();
    void focusActive();
    void setTerminalTheme(GhosttyUnionTheme::TerminalThemeId id);
    void setCustomTerminalTheme(const QString &name, const GhosttyUnionTheme::TerminalPalette &palette);
    [[nodiscard]] GhosttyUnionTheme::TerminalThemeId terminalTheme() const { return m_themeId; }
    [[nodiscard]] QString customThemeName() const { return m_customThemeName; }
    [[nodiscard]] bool isBroadcastInputEnabled() const { return m_broadcastInput; }
    void setBroadcastInputEnabled(bool enabled);
    void toggleBroadcastInput();

    DropZone previewDropZoneForTesting(TerminalWidget *source, const QPoint &globalPos) const;

Q_SIGNALS:
    void titleChanged(const QString &title);
    void paneLayoutChanged();
    void emptied(TerminalTabPane *self);
    void detachToNewTabRequested(TerminalWidget *term);
    void renameTabRequested(TerminalTabPane *self);
    void terminalThemeRequested(GhosttyUnionTheme::TerminalThemeId id);
    void customTerminalThemeRequested(const QString &name, const GhosttyUnionTheme::TerminalPalette &palette);
    void broadcastInputChanged(bool enabled);
    void checkForUpdatesRequested();
    void openConfigRequested();
    void reloadConfigRequested();
    void copyConfigPathRequested();
    void openHelpGuideRequested();
    void dockHelpGuideRequested();
    void manageSavedCommandsRequested();
    void commandInsertionBlocked(const QString &reason);
    void pairMobileRequested();
    void sendToMobileRequested(TerminalWidget *term);
    void leasedCloseRequested(TerminalTabPane *self, TerminalWidget *term);

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    struct DropOverlayWidget;
    struct PreZoomSplitterEntry {
        QPointer<QSplitter> splitter;
        QList<double> ratios;
    };

    static void fillLeafShellProfile(const TerminalWidget *term,
                                     QString &profileIdOut,
                                     QString &programOut,
                                     QStringList &argsOut);
    void snapshotPreZoomRatios();
    void clearPreZoomRatios();

    void initLayout(TerminalWidget *firstTerminal);
    TerminalWidget *createTerminal(
        const QString &cwd,
        const QString &paneId = {},
        const std::optional<GhosttyUnionShell::ShellProfile> &shellProfile = std::nullopt);
    void wireTerminal(TerminalWidget *term);
    void recordFocusedTerminal(TerminalWidget *term);
    void activateTerminal(TerminalWidget *term);
    TerminalWidget *chooseNextFocusAfterRemoving(const TerminalWidget *removing,
                                                 const QSplitter *parentSplitter,
                                                 int removedIdx) const;
    TerminalWidget *findDirectionalNeighbor(const TerminalWidget *origin, int dx, int dy) const;
    void removeTerminalWidget(TerminalWidget *term, bool deleteIt);
    void collapseSingleChildSplitter(QSplitter *splitter) const;
    static void collectTerminals(const QSplitter *root, QList<TerminalWidget *> &out);
    void setSplitTreeVisibility(QWidget *node, bool unzoomed);
    void updateSplitDimming() const;
    void syncBroadcastState() const;
    bool computeDropTarget(TerminalWidget *source,
                           const QPoint &globalPos,
                           TerminalWidget *&targetOut,
                           DropZone &zoneOut,
                           QRect &previewRectOut,
                           QString &labelOut) const;
    void onSplitDragMoved(TerminalWidget *source, const QPoint &globalPos) const;
    void onSplitDragReleased(TerminalWidget *source, const QPoint &globalPos);
    void clearDropOverlay() const;

    QSplitter *m_rootSplitter = nullptr;
    TerminalWidget *m_active = nullptr;
    QList<QPointer<TerminalWidget>> m_focusHistory;
    bool m_suppressFocusTracking = false;
    bool m_zoomed = false;
    bool m_broadcastInput = false;
    QList<PreZoomSplitterEntry> m_preZoomRatios;
    QString m_tabId;
    QString m_customTitle;
    GhosttyUnionTheme::TerminalThemeId m_themeId = GhosttyUnionTheme::TerminalThemeId::SolarForge;
    QString m_customThemeName;
    std::optional<GhosttyUnionTheme::TerminalPalette> m_customPalette;
    std::shared_ptr<const GhosttyUnionConfig::AppConfig> m_config;
    QPointer<GhosttyUnionWorkspace::WorkspaceRegistry> m_workspaceRegistry;
    QPointer<GhosttyUnionHandoff::MobileHandoffController> m_handoffController;
    DropOverlayWidget *m_dropOverlay = nullptr;
};
