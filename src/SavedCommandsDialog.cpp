#include "SavedCommandsDialog.h"

#include "CommandFilter.h"
#include "WorkspaceModalTheme.h"
#include "WorkspaceRegistry.h"

#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QSignalBlocker>
#include <QVBoxLayout>

using namespace GhosttyUnionWorkspace;

namespace {

QString scopeBadge(const SavedCommand &cmd) {
    switch (cmd.scope) {
    case CommandScope::Global:
        return QStringLiteral("[Global]");
    case CommandScope::Preset:
        return QStringLiteral("[Preset]");
    case CommandScope::Pane:
        return QStringLiteral("[Pane:%1]").arg(cmd.paneLabel);
    }
    return QStringLiteral("[Global]");
}

} // namespace

SavedCommandsDialog::SavedCommandsDialog(WorkspaceRegistry *registry, QWidget *parent)
    : QWidget(parent), m_registry(registry) {
    setObjectName(QStringLiteral("savedCommandsModal"));
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::StrongFocus);
    hide();

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(24, 24, 24, 24);
    outer->addStretch(1);
    auto *row = new QHBoxLayout();
    row->addStretch(1);

    auto *card = new QFrame(this);
    card->setObjectName(QStringLiteral("savedCommandsCard"));
    card->setMinimumWidth(650);
    card->setMaximumWidth(800);
    card->setStyleSheet(workspaceModalStyleSheet(
        "savedCommandsCard",
        "savedCmdTitle",
        "savedCmdErrorLabel",
        "QPushButton#savedCmdSaveButton"));

    auto *col = new QVBoxLayout(card);
    col->setContentsMargins(18, 16, 18, 16);
    col->setSpacing(10);

    auto *title = new QLabel(QStringLiteral("Common Commands (Easy Commands)"), card);
    title->setObjectName(QStringLiteral("savedCmdTitle"));
    col->addWidget(title);

    auto *body = new QHBoxLayout();
    body->setSpacing(14);

    auto *leftCol = new QVBoxLayout();
    m_commandList = new QListWidget(card);
    m_commandList->setObjectName(QStringLiteral("savedCommandsList"));
    m_commandList->setMinimumWidth(240);
    m_commandList->setMinimumHeight(240);

    auto *newBtn = makeModalButton("New", "savedCmdNewButton", card);
    m_upBtn = makeModalButton("Up", "savedCmdMoveUpButton", card);
    m_downBtn = makeModalButton("Down", "savedCmdMoveDownButton", card);
    m_deleteBtn = makeModalButton("Delete", "savedCmdDeleteButton", card);
    auto *listBtns = new QHBoxLayout();
    listBtns->addWidget(newBtn);
    listBtns->addWidget(m_upBtn);
    listBtns->addWidget(m_downBtn);
    listBtns->addWidget(m_deleteBtn);

    leftCol->addWidget(m_commandList, 1);
    leftCol->addLayout(listBtns);

    auto *rightCol = new QVBoxLayout();
    auto *form = new QGridLayout();
    form->setHorizontalSpacing(8);
    form->setVerticalSpacing(8);

    m_commandEdit = new QLineEdit(card);
    m_commandEdit->setObjectName(QStringLiteral("savedCmdTextEdit"));
    m_commandEdit->setPlaceholderText(QStringLiteral("Single-line shell command (appended without Enter)"));

    m_labelEdit = new QLineEdit(card);
    m_labelEdit->setObjectName(QStringLiteral("savedCmdLabelEdit"));
    m_labelEdit->setPlaceholderText(QStringLiteral("Optional short display label"));

    m_scopeCombo = new QComboBox(card);
    m_scopeCombo->setObjectName(QStringLiteral("savedCmdScopeCombo"));
    m_scopeCombo->addItem(QStringLiteral("Global (All Panes)"), static_cast<int>(CommandScope::Global));
    m_scopeCombo->addItem(QStringLiteral("Workspace Preset"), static_cast<int>(CommandScope::Preset));
    m_scopeCombo->addItem(QStringLiteral("Preset + Pane Label"), static_cast<int>(CommandScope::Pane));

    m_presetCombo = new QComboBox(card);
    m_presetCombo->setObjectName(QStringLiteral("savedCmdPresetCombo"));

    m_paneLabelEdit = new QLineEdit(card);
    m_paneLabelEdit->setObjectName(QStringLiteral("savedCmdPaneLabelEdit"));
    m_paneLabelEdit->setPlaceholderText(QStringLiteral("Target pane label (e.g., API)"));

    int r = 0;
    form->addWidget(new QLabel(QStringLiteral("Command"), card), r, 0);
    form->addWidget(m_commandEdit, r++, 1);
    form->addWidget(new QLabel(QStringLiteral("Label"), card), r, 0);
    form->addWidget(m_labelEdit, r++, 1);
    form->addWidget(new QLabel(QStringLiteral("Scope"), card), r, 0);
    form->addWidget(m_scopeCombo, r++, 1);
    form->addWidget(new QLabel(QStringLiteral("Preset"), card), r, 0);
    form->addWidget(m_presetCombo, r++, 1);
    form->addWidget(new QLabel(QStringLiteral("Pane Label"), card), r, 0);
    form->addWidget(m_paneLabelEdit, r++, 1);

    rightCol->addLayout(form);
    rightCol->addStretch(1);

    body->addLayout(leftCol, 2);
    body->addLayout(rightCol, 3);
    col->addLayout(body);

    m_errorLabel = new QLabel(card);
    m_errorLabel->setObjectName(QStringLiteral("savedCmdErrorLabel"));
    m_errorLabel->setTextFormat(Qt::PlainText);
    m_errorLabel->setWordWrap(true);
    m_errorLabel->hide();
    col->addWidget(m_errorLabel);

    auto *footer = new QHBoxLayout();
    auto *saveBtn = makeModalButton("Save Command", "savedCmdSaveButton", card);
    auto *closeBtn = makeModalButton("Close", "savedCmdCloseButton", card);
    footer->addStretch(1);
    footer->addWidget(saveBtn);
    footer->addWidget(closeBtn);
    col->addLayout(footer);

    row->addWidget(card);
    row->addStretch(1);
    outer->addLayout(row);
    outer->addStretch(1);

    connect(m_commandList, &QListWidget::currentRowChanged, this, [this](int idx) {
        if (m_updatingUi || !m_registry || idx < 0) return;
        const QString id = m_commandList->item(idx)->data(Qt::UserRole).toString();
        for (const auto &c : m_registry->commands()) {
            if (c.id == id) {
                m_creatingNew = false;
                loadCommandIntoForm(c);
                return;
            }
        }
    });
    connect(newBtn, &QPushButton::clicked, this, [this]() {
        m_creatingNew = true;
        {
            const QSignalBlocker b(m_commandList);
            m_commandList->setCurrentRow(-1);
            m_commandList->clearSelection();
        }
        loadCommandIntoForm(SavedCommand{});
        m_commandEdit->setFocus();
    });
    connect(m_upBtn, &QPushButton::clicked, this, [this]() { moveSelected(-1); });
    connect(m_downBtn, &QPushButton::clicked, this, [this]() { moveSelected(1); });
    connect(m_deleteBtn, &QPushButton::clicked, this, &SavedCommandsDialog::deleteSelected);
    connect(m_scopeCombo, &QComboBox::currentIndexChanged, this, [this](int) { updateScopeControls(); });
    connect(m_commandEdit, &QLineEdit::textEdited, this, [this]() { validateLiveInput(); });
    connect(saveBtn, &QPushButton::clicked, this, &SavedCommandsDialog::saveCommand);
    connect(closeBtn, &QPushButton::clicked, this, &SavedCommandsDialog::dismiss);
    if (m_registry) {
        connect(m_registry, &WorkspaceRegistry::documentChanged, this, [this]() {
            if (isVisible()) refreshLists(m_editingId, m_creatingNew);
        });
    }
}

void SavedCommandsDialog::open() {
    m_creatingNew = false;
    m_errorLabel->hide();
    refreshLists();
    show();
    raise();
    m_commandEdit->setFocus();
}

void SavedCommandsDialog::dismiss() {
    hide();
    Q_EMIT closed();
}

void SavedCommandsDialog::paintEvent(QPaintEvent * /*event*/) {
    QPainter p(this);
    p.fillRect(rect(), QColor(8, 7, 12, 168));
}

void SavedCommandsDialog::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) {
        dismiss();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void SavedCommandsDialog::refreshLists(const QString &selectId, bool preserveDraft) {
    m_updatingUi = true;
    const QSignalBlocker listBlocker(m_commandList);
    const QString prevPresetId = m_presetCombo->currentData().toString();
    m_presetCombo->clear();
    if (m_registry) {
        for (const auto &p : m_registry->presets()) {
            m_presetCombo->addItem(p.name, p.id);
        }
    }
    if (preserveDraft) {
        const int prevIdx = m_presetCombo->findData(prevPresetId);
        if (prevIdx >= 0) m_presetCombo->setCurrentIndex(prevIdx);
    }
    m_commandList->clear();
    const QList<SavedCommand> cmds = m_registry ? m_registry->commands() : QList<SavedCommand>{};
    int targetRow = -1;
    for (int i = 0; i < cmds.size(); ++i) {
        const QString display =
            cmds[i].label.isEmpty()
                ? QStringLiteral("%1 %2").arg(scopeBadge(cmds[i]), cmds[i].command)
                : QStringLiteral("%1 %2 — %3").arg(scopeBadge(cmds[i]), cmds[i].label, cmds[i].command);
        auto *item = new QListWidgetItem(display, m_commandList);
        item->setData(Qt::UserRole, cmds[i].id);
        item->setToolTip(Qt::convertFromPlainText(cmds[i].command));
        if (!selectId.isEmpty() && cmds[i].id == selectId) {
            targetRow = i;
        }
    }
    if (preserveDraft) {
        m_commandList->setCurrentRow(-1);
        m_commandList->clearSelection();
        m_upBtn->setEnabled(false);
        m_downBtn->setEnabled(false);
        m_deleteBtn->setEnabled(false);
        m_updatingUi = false;
        updateScopeControls();
        return;
    }
    const bool hasAny = !cmds.isEmpty();
    if (hasAny && targetRow >= 0) {
        m_commandList->setCurrentRow(targetRow);
        m_updatingUi = false;
        loadCommandIntoForm(cmds[targetRow]);
    } else if (hasAny && m_editingId.isEmpty()) {
        m_commandList->setCurrentRow(0);
        m_updatingUi = false;
        loadCommandIntoForm(cmds[0]);
    } else {
        m_commandList->setCurrentRow(-1);
        m_updatingUi = false;
        if (!hasAny) {
            m_creatingNew = true;
            loadCommandIntoForm(SavedCommand{});
        }
    }
    updateScopeControls();
}

void SavedCommandsDialog::loadCommandIntoForm(const SavedCommand &cmd) {
    m_updatingUi = true;
    m_editingId = cmd.id;
    m_commandEdit->setText(cmd.command);
    m_labelEdit->setText(cmd.label);
    const int scopeIdx = m_scopeCombo->findData(static_cast<int>(cmd.scope));
    m_scopeCombo->setCurrentIndex(scopeIdx >= 0 ? scopeIdx : 0);
    const int presetIdx = m_presetCombo->findData(cmd.presetId);
    if (presetIdx >= 0) m_presetCombo->setCurrentIndex(presetIdx);
    m_paneLabelEdit->setText(cmd.paneLabel);
    const bool hasPersisted = !m_editingId.isEmpty();
    m_upBtn->setEnabled(hasPersisted);
    m_downBtn->setEnabled(hasPersisted);
    m_deleteBtn->setEnabled(hasPersisted);
    m_errorLabel->hide();
    m_updatingUi = false;
    updateScopeControls();
}

void SavedCommandsDialog::updateScopeControls() {
    const auto scope = static_cast<CommandScope>(m_scopeCombo->currentData().toInt());
    m_presetCombo->setEnabled(scope != CommandScope::Global);
    m_paneLabelEdit->setEnabled(scope == CommandScope::Pane);
}

void SavedCommandsDialog::validateLiveInput() {
    const auto check = validateSavedCommandInput(m_commandEdit->text());
    if (!check.valid && !m_commandEdit->text().isEmpty()) {
        m_errorLabel->setText(check.reason);
        m_errorLabel->show();
    } else {
        m_errorLabel->hide();
    }
}

void SavedCommandsDialog::saveCommand() {
    if (!m_registry) return;
    SavedCommand cmd;
    cmd.id = m_editingId.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : m_editingId;
    cmd.command = m_commandEdit->text();
    cmd.label = m_labelEdit->text().trimmed();
    cmd.scope = static_cast<CommandScope>(m_scopeCombo->currentData().toInt());
    if (cmd.scope != CommandScope::Global) {
        cmd.presetId = m_presetCombo->currentData().toString();
    }
    if (cmd.scope == CommandScope::Pane) {
        cmd.paneLabel = m_paneLabelEdit->text().trimmed();
    }
    QString err;
    if (!m_registry->upsertCommand(cmd, &err)) {
        m_errorLabel->setText(err.isEmpty() ? QStringLiteral("Unable to save command.") : err);
        m_errorLabel->show();
        return;
    }
    m_creatingNew = false;
    m_editingId = cmd.id;
    m_errorLabel->hide();
    refreshLists(m_editingId);
}

void SavedCommandsDialog::moveSelected(int delta) {
    if (!m_registry || m_editingId.isEmpty()) return;
    const int row = m_commandList->currentRow();
    const QList<SavedCommand> cmds = m_registry->commands();
    const int target = row + delta;
    if (row < 0 || row >= cmds.size() || target < 0 || target >= cmds.size()) return;

    QStringList ids;
    for (const auto &c : cmds) ids.append(c.id);
    ids.swapItemsAt(row, target);
    const QString movedId = ids[target];
    QString err;
    if (!m_registry->reorderCommands(ids, &err)) {
        m_errorLabel->setText(err);
        m_errorLabel->show();
        return;
    }
    refreshLists(movedId);
}

void SavedCommandsDialog::deleteSelected() {
    if (!m_registry || m_editingId.isEmpty()) return;
    QString err;
    if (!m_registry->deleteCommand(m_editingId, &err)) {
        m_errorLabel->setText(err);
        m_errorLabel->show();
        return;
    }
    m_creatingNew = false;
    m_editingId.clear();
    refreshLists();
}
