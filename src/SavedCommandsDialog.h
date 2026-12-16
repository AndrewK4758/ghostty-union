#pragma once

#include "WorkspaceModel.h"

#include <QPointer>
#include <QWidget>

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

class SavedCommandsDialog final : public QWidget {
    Q_OBJECT

public:
    explicit SavedCommandsDialog(GhosttyUnionWorkspace::WorkspaceRegistry *registry,
                                 QWidget *parent = nullptr);
    ~SavedCommandsDialog() override = default;

    void open();
    void dismiss();

Q_SIGNALS:
    void closed();

protected:
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    void refreshLists(const QString &selectId = {}, bool preserveDraft = false);
    void loadCommandIntoForm(const GhosttyUnionWorkspace::SavedCommand &cmd);
    void updateScopeControls();
    void validateLiveInput();
    void saveCommand();
    void moveSelected(int delta);
    void deleteSelected();

    QPointer<GhosttyUnionWorkspace::WorkspaceRegistry> m_registry;
    QString m_editingId;
    bool m_updatingUi = false;
    bool m_creatingNew = false;

    QListWidget *m_commandList = nullptr;
    QLineEdit *m_commandEdit = nullptr;
    QLineEdit *m_labelEdit = nullptr;
    QComboBox *m_scopeCombo = nullptr;
    QComboBox *m_presetCombo = nullptr;
    QLineEdit *m_paneLabelEdit = nullptr;
    QLabel *m_errorLabel = nullptr;
    QPushButton *m_upBtn = nullptr;
    QPushButton *m_downBtn = nullptr;
    QPushButton *m_deleteBtn = nullptr;
};
