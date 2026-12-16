#pragma once

#include "ShellProfile.h"
#include "WorkspaceModel.h"

#include <QPointer>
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

namespace GhosttyUnionWorkspace {
class WorkspaceRegistry;
}

class WorkspaceSetupDialog final : public QWidget {
    Q_OBJECT

public:
    explicit WorkspaceSetupDialog(GhosttyUnionWorkspace::WorkspaceRegistry *registry,
                                  QWidget *parent = nullptr);
    ~WorkspaceSetupDialog() override = default;

    void setCaptureProvider(std::function<GhosttyUnionWorkspace::WorkspacePreset()> provider);
    void open(const GhosttyUnionShell::ShellCatalog &catalog,
              const std::optional<GhosttyUnionWorkspace::WorkspacePreset> &initialDraft = std::nullopt);
    void dismiss();

Q_SIGNALS:
    void launchPresetRequested(const QString &presetId, bool openInNewWindow);
    void manageCommandsRequested();
    void closed();

protected:
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    void refreshPresetList(const QString &selectId = {}, bool preserveDraft = false);
    void loadDraftIntoForm(const GhosttyUnionWorkspace::WorkspacePreset &preset);
    void syncFormToDraft();
    void refreshTabControls();
    void refreshPaneControls();
    void collectPaneRefs(GhosttyUnionWorkspace::WorkspaceSplitNode &node,
                         QList<GhosttyUnionWorkspace::WorkspacePaneSpec *> &out);
    void showDeleteConfirmation();
    void clearDeleteConfirmation();
    void saveCurrentDraft();

    QPointer<GhosttyUnionWorkspace::WorkspaceRegistry> m_registry;
    std::function<GhosttyUnionWorkspace::WorkspacePreset()> m_captureProvider;
    GhosttyUnionShell::ShellCatalog m_catalog;
    GhosttyUnionWorkspace::WorkspacePreset m_draft;
    bool m_updatingUi = false;
    bool m_editingUnsavedDraft = false;
    QString m_pendingDeleteId;

    QListWidget *m_presetList = nullptr;
    QLabel *m_emptyHintLabel = nullptr;
    QLineEdit *m_nameEdit = nullptr;
    QComboBox *m_tabCombo = nullptr;
    QLineEdit *m_tabTitleEdit = nullptr;
    QComboBox *m_layoutCombo = nullptr;
    QComboBox *m_paneCombo = nullptr;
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
