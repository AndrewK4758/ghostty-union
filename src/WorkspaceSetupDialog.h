#pragma once

#include "ShellProfile.h"
#include "WorkspaceModel.h"
#include "WorkspaceTreeOps.h"

#include <QPointer>
#include <QStringList>
#include <QWidget>

#include <functional>
#include <optional>

class QComboBox;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QListWidget;
class QPaintEvent;
class QPushButton;
class WorkspaceLayoutCanvas;
class WorkspaceTabStrip;

namespace GhosttyUnionWorkspace {
class WorkspaceRegistry;
}

class WorkspaceSetupDialog final : public QWidget {
    Q_OBJECT

public:
    using CaptureProvider = std::function<GhosttyUnionWorkspace::WorkspaceCaptureSnapshot()>;

    explicit WorkspaceSetupDialog(GhosttyUnionWorkspace::WorkspaceRegistry *registry,
                                  QWidget *parent = nullptr);
    ~WorkspaceSetupDialog() override = default;

    void setCaptureProvider(CaptureProvider provider);
    void open(const GhosttyUnionShell::ShellCatalog &catalog,
              const std::optional<GhosttyUnionWorkspace::WorkspacePreset> &initialDraft = std::nullopt,
              const QStringList &liveTabTitleHints = {});
    void dismiss();

    [[nodiscard]] const GhosttyUnionWorkspace::WorkspacePreset &currentDraftForTesting() const { return m_draft; }
    [[nodiscard]] const QStringList &liveTabTitleHintsForTesting() const { return m_liveTabTitleHints; }

Q_SIGNALS:
    void launchPresetRequested(const QString &presetId, bool openInNewWindow);
    void manageCommandsRequested();
    void closed();

protected:
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    void refreshPresetList(const QString &selectId = {}, bool preserveDraft = false);
    void loadDraftIntoForm(const GhosttyUnionWorkspace::WorkspacePreset &preset,
                           const QStringList &liveTabTitleHints = {});
    void ensureHintParity();
    void beginUnsavedDraft(const GhosttyUnionWorkspace::WorkspacePreset &draft,
                           const QStringList &liveTabTitleHints = {});
    void addTab();
    void removeTabAt(int index);
    void moveTab(int fromIndex, int toIndex);
    void setStartupActiveTab(int index);
    void selectTab(int index);
    void applyOrganizerAction(const QString &actionName);
    void syncFormToDraft();
    void refreshTabStripView();
    void refreshTabControls();
    void refreshPaneControls(bool syncCanvas = true);
    void showError(const QString &message);
    void showDeleteConfirmation();
    void clearDeleteConfirmation();
    void saveCurrentDraft();

    QPointer<GhosttyUnionWorkspace::WorkspaceRegistry> m_registry;
    CaptureProvider m_captureProvider;
    GhosttyUnionShell::ShellCatalog m_catalog;
    GhosttyUnionWorkspace::WorkspacePreset m_draft;
    QStringList m_liveTabTitleHints;
    int m_currentTabIndex = 0;
    GhosttyUnionWorkspace::TreePath m_selectedPanePath;
    bool m_updatingUi = false;
    bool m_editingUnsavedDraft = false;
    QString m_pendingDeleteId;

    QListWidget *m_presetList = nullptr;
    QLabel *m_emptyHintLabel = nullptr;
    QLineEdit *m_nameEdit = nullptr;
    WorkspaceTabStrip *m_tabStrip = nullptr;
    QPushButton *m_removeTabBtn = nullptr;
    QPushButton *m_moveTabLeftBtn = nullptr;
    QPushButton *m_moveTabRightBtn = nullptr;
    QPushButton *m_setStartupTabBtn = nullptr;
    QLineEdit *m_tabTitleEdit = nullptr;
    WorkspaceLayoutCanvas *m_canvas = nullptr;
    QPushButton *m_flipSplitBtn = nullptr;
    QPushButton *m_removePaneBtn = nullptr;
    QLineEdit *m_paneLabelEdit = nullptr;
    QComboBox *m_paneProfileCombo = nullptr;
    QLineEdit *m_paneCwdEdit = nullptr;
    QLabel *m_errorLabel = nullptr;
    QWidget *m_deleteConfirmBar = nullptr;
    QLabel *m_deleteConfirmLabel = nullptr;
    QPushButton *m_launchBtn = nullptr;
    QPushButton *m_launchNewWinBtn = nullptr;
    QPushButton *m_deleteBtn = nullptr;
};
