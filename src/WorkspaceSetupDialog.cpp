#include "WorkspaceSetupDialog.h"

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

#include <algorithm>

using namespace GhosttyUnionWorkspace;

WorkspaceSetupDialog::WorkspaceSetupDialog(WorkspaceRegistry *registry, QWidget *parent)
    : QWidget(parent), m_registry(registry) {
    setObjectName(QStringLiteral("workspaceSetupModal"));
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::StrongFocus);
    hide();

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(24, 24, 24, 24);
    outer->addStretch(1);
    auto *row = new QHBoxLayout();
    row->addStretch(1);
    auto *card = new QFrame(this);
    card->setObjectName(QStringLiteral("workspaceSetupCard"));
    card->setMinimumWidth(680);
    card->setMaximumWidth(820);
    card->setStyleSheet(workspaceModalStyleSheet(
        "workspaceSetupCard", "workspaceSetupTitle", "workspaceSetupErrorLabel",
        "QPushButton#workspaceSavePresetButton, QPushButton#workspaceLaunchPresetButton",
        "QPushButton#workspaceDeleteConfirmYesButton"));
    auto *cardCol = new QVBoxLayout(card);
    cardCol->setContentsMargins(18, 16, 18, 16);
    cardCol->setSpacing(10);
    auto *titleLbl = new QLabel(QStringLiteral("Workspace Setup Presets"), card);
    titleLbl->setObjectName(QStringLiteral("workspaceSetupTitle"));
    cardCol->addWidget(titleLbl);

    auto *body = new QHBoxLayout();
    body->setSpacing(14);
    auto *leftCol = new QVBoxLayout();
    m_presetList = new QListWidget(card);
    m_presetList->setObjectName(QStringLiteral("workspacePresetList"));
    m_presetList->setMinimumSize(210, 240);
    m_emptyHintLabel = new QLabel(QStringLiteral("No saved presets yet."), card);
    m_emptyHintLabel->setTextFormat(Qt::PlainText);

    auto *newBtn = makeModalButton("New Preset", "workspaceNewPresetButton", card);
    auto *capBtn = makeModalButton("Capture Current", "workspaceCaptureCurrentButton", card);
    m_launchBtn = makeModalButton("Launch", "workspaceLaunchPresetButton", card);
    m_launchNewWinBtn = makeModalButton("New Window", "workspaceLaunchNewWindowButton", card);
    m_deleteBtn = makeModalButton("Delete", "workspaceDeletePresetButton", card);

    auto addBtnRow = [](QVBoxLayout *parent, std::initializer_list<QWidget *> widgets) {
        auto *hb = new QHBoxLayout();
        for (QWidget *w : widgets) hb->addWidget(w);
        parent->addLayout(hb);
    };
    leftCol->addWidget(m_presetList, 1);
    leftCol->addWidget(m_emptyHintLabel);
    addBtnRow(leftCol, {newBtn, capBtn});
    addBtnRow(leftCol, {m_launchBtn, m_launchNewWinBtn, m_deleteBtn});

    auto *rightCol = new QVBoxLayout();
    auto *form = new QGridLayout();
    form->setHorizontalSpacing(8);
    form->setVerticalSpacing(7);

    m_nameEdit = makeModalLineEdit("workspacePresetNameEdit", card);
    m_tabCombo = makeModalComboBox("workspaceTabCombo", card);
    auto *addTabBtn = makeModalButton("+ Tab", "workspaceAddTabButton", card);
    auto *remTabBtn = makeModalButton("- Tab", "workspaceRemoveTabButton", card);
    auto *tabRow = new QHBoxLayout();
    tabRow->addWidget(m_tabCombo, 1);
    tabRow->addWidget(addTabBtn);
    tabRow->addWidget(remTabBtn);

    m_tabTitleEdit = makeModalLineEdit("workspaceTabTitleEdit", card);
    m_layoutCombo = makeModalComboBox("workspaceLayoutCombo", card);
    m_layoutCombo->addItems({QStringLiteral("Single Pane"), QStringLiteral("Horizontal Split (2 Panes)"),
                             QStringLiteral("Vertical Split (2 Panes)"), QStringLiteral("Custom / Captured Split Tree")});
    m_paneCombo = makeModalComboBox("workspacePaneCombo", card);
    m_paneLabelEdit = makeModalLineEdit("workspacePaneLabelEdit", card);
    m_paneProfileCombo = makeModalComboBox("workspacePaneProfileCombo", card);
    m_paneCwdEdit = makeModalLineEdit("workspacePaneCwdEdit", card, "Optional working directory");

    int r = 0;
    auto addFormRow = [&](const char *lbl, QWidget *w) {
        form->addWidget(new QLabel(QString::fromLatin1(lbl), card), r, 0);
        form->addWidget(w, r++, 1);
    };
    addFormRow("Preset Name", m_nameEdit);
    form->addWidget(new QLabel(QStringLiteral("Tab"), card), r, 0);
    form->addLayout(tabRow, r++, 1);
    addFormRow("Tab Title", m_tabTitleEdit);
    addFormRow("Tab Layout", m_layoutCombo);
    addFormRow("Pane", m_paneCombo);
    addFormRow("Pane Label", m_paneLabelEdit);
    addFormRow("Shell Profile", m_paneProfileCombo);
    addFormRow("Working Dir", m_paneCwdEdit);
    rightCol->addLayout(form);
    rightCol->addStretch(1);

    body->addLayout(leftCol, 2);
    body->addLayout(rightCol, 3);
    cardCol->addLayout(body);

    m_deleteConfirmBar = new QWidget(card);
    m_deleteConfirmBar->setObjectName(QStringLiteral("workspaceDeleteConfirmBar"));
    auto *delRow = new QHBoxLayout(m_deleteConfirmBar);
    delRow->setContentsMargins(0, 4, 0, 4);
    m_deleteConfirmLabel = new QLabel(m_deleteConfirmBar);
    m_deleteConfirmLabel->setTextFormat(Qt::PlainText);
    m_deleteConfirmLabel->setWordWrap(true);
    auto *delYes = makeModalButton("Confirm Delete", "workspaceDeleteConfirmYesButton", m_deleteConfirmBar);
    auto *delNo = makeModalButton("Cancel", "workspaceDeleteConfirmNoButton", m_deleteConfirmBar);
    delRow->addWidget(m_deleteConfirmLabel, 1);
    delRow->addWidget(delYes);
    delRow->addWidget(delNo);
    m_deleteConfirmBar->hide();
    cardCol->addWidget(m_deleteConfirmBar);

    m_errorLabel = new QLabel(card);
    m_errorLabel->setObjectName(QStringLiteral("workspaceSetupErrorLabel"));
    m_errorLabel->setTextFormat(Qt::PlainText);
    m_errorLabel->setWordWrap(true);
    m_errorLabel->hide();
    cardCol->addWidget(m_errorLabel);

    auto *footer = new QHBoxLayout();
    auto *cmdBtn = makeModalButton("Manage Common Commands…", "workspaceManageCommandsButton", card);
    auto *saveBtn = makeModalButton("Save Preset", "workspaceSavePresetButton", card);
    auto *closeBtn = makeModalButton("Close", "workspaceCloseButton", card);
    footer->addWidget(cmdBtn);
    footer->addStretch(1);
    footer->addWidget(saveBtn);
    footer->addWidget(closeBtn);
    cardCol->addLayout(footer);
    row->addWidget(card);
    row->addStretch(1);
    outer->addLayout(row);
    outer->addStretch(1);

    connect(m_presetList, &QListWidget::currentRowChanged, this, [this](int idx) {
        if (m_updatingUi || !m_registry || idx < 0) return;
        clearDeleteConfirmation();
        if (const auto p = m_registry->presetById(m_presetList->item(idx)->data(Qt::UserRole).toString())) {
            m_editingUnsavedDraft = false;
            loadDraftIntoForm(*p);
        }
    });
    auto beginUnsavedDraft = [this](const WorkspacePreset &draft) {
        clearDeleteConfirmation();
        m_editingUnsavedDraft = true;
        {
            const QSignalBlocker b(m_presetList);
            m_presetList->setCurrentRow(-1);
            m_presetList->clearSelection();
        }
        loadDraftIntoForm(draft);
        m_nameEdit->setFocus();
    };
    connect(newBtn, &QPushButton::clicked, this, [beginUnsavedDraft]() {
        beginUnsavedDraft(makeDefaultWorkspaceDraft());
    });
    connect(capBtn, &QPushButton::clicked, this, [this, beginUnsavedDraft]() {
        if (!m_captureProvider) return;
        WorkspacePreset cap = m_captureProvider();
        if (cap.name.trimmed().isEmpty()) cap.name = QStringLiteral("Captured Workspace");
        beginUnsavedDraft(cap);
    });
    for (const auto &[btn, newWin] : QList<std::pair<QPushButton *, bool>>{{m_launchBtn, false}, {m_launchNewWinBtn, true}}) {
        connect(btn, &QPushButton::clicked, this, [this, newWin]() {
            if (!m_registry || !m_registry->presetById(m_draft.id).has_value()) return;
            const QString id = m_draft.id;
            dismiss();
            Q_EMIT launchPresetRequested(id, newWin);
        });
    }
    connect(m_deleteBtn, &QPushButton::clicked, this, &WorkspaceSetupDialog::showDeleteConfirmation);
    connect(delNo, &QPushButton::clicked, this, &WorkspaceSetupDialog::clearDeleteConfirmation);
    connect(delYes, &QPushButton::clicked, this, [this]() {
        if (!m_registry || m_pendingDeleteId.isEmpty()) return;
        QString err;
        if (!m_registry->deletePreset(m_pendingDeleteId, &err)) { m_errorLabel->setText(err); m_errorLabel->show(); return; }
        clearDeleteConfirmation();
        m_editingUnsavedDraft = false;
        refreshPresetList();
    });
    connect(addTabBtn, &QPushButton::clicked, this, [this]() {
        syncFormToDraft();
        m_draft.tabs.append(WorkspaceTabSpec{QStringLiteral("Tab %1").arg(m_draft.tabs.size() + 1), false, {}});
        refreshTabControls();
        m_tabCombo->setCurrentIndex(static_cast<int>(m_draft.tabs.size()) - 1);
    });
    connect(remTabBtn, &QPushButton::clicked, this, [this]() {
        if (m_draft.tabs.size() <= 1) return;
        syncFormToDraft();
        m_draft.tabs.removeAt(std::clamp(m_tabCombo->currentIndex(), 0, static_cast<int>(m_draft.tabs.size()) - 1));
        refreshTabControls();
    });
    connect(m_tabCombo, &QComboBox::currentIndexChanged, this, [this](int) { if (!m_updatingUi) refreshPaneControls(); });
    connect(m_paneCombo, &QComboBox::currentIndexChanged, this, [this](int) { if (!m_updatingUi) refreshPaneControls(); });
    connect(m_layoutCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (m_updatingUi || m_draft.tabs.isEmpty() || idx > 2) return;
        const int ti = std::clamp(m_tabCombo->currentIndex(), 0, static_cast<int>(m_draft.tabs.size()) - 1);
        QList<WorkspacePaneSpec *> panes;
        collectPaneRefs(m_draft.tabs[ti].root, panes);
        m_draft.tabs[ti].root = buildWorkspaceTabLayoutNode(idx, panes);
        refreshPaneControls();
    });
    for (QLineEdit *ed : {m_nameEdit, m_tabTitleEdit, m_paneLabelEdit, m_paneCwdEdit}) {
        connect(ed, &QLineEdit::textEdited, this, [this]() { syncFormToDraft(); });
    }
    connect(m_paneProfileCombo, &QComboBox::currentIndexChanged, this, [this](int) { if (!m_updatingUi) syncFormToDraft(); });
    connect(saveBtn, &QPushButton::clicked, this, &WorkspaceSetupDialog::saveCurrentDraft);
    connect(closeBtn, &QPushButton::clicked, this, &WorkspaceSetupDialog::dismiss);
    connect(cmdBtn, &QPushButton::clicked, this, [this]() { dismiss(); Q_EMIT manageCommandsRequested(); });
    if (m_registry) {
        connect(m_registry, &WorkspaceRegistry::documentChanged, this, [this]() {
            if (isVisible()) refreshPresetList(m_draft.id, m_editingUnsavedDraft);
        });
    }
}

void WorkspaceSetupDialog::setCaptureProvider(std::function<WorkspacePreset()> provider) { m_captureProvider = std::move(provider); }

void WorkspaceSetupDialog::open(const GhosttyUnionShell::ShellCatalog &catalog,
                                const std::optional<WorkspacePreset> &initialDraft) {
    m_catalog = catalog;
    clearDeleteConfirmation();
    m_errorLabel->hide();
    if (initialDraft.has_value()) {
        m_editingUnsavedDraft = true;
        refreshPresetList({}, true);
        loadDraftIntoForm(*initialDraft);
    } else {
        m_editingUnsavedDraft = false;
        refreshPresetList();
    }
    show();
    raise();
    m_nameEdit->setFocus();
}

void WorkspaceSetupDialog::dismiss() { clearDeleteConfirmation(); hide(); Q_EMIT closed(); }
void WorkspaceSetupDialog::paintEvent(QPaintEvent *) { QPainter p(this); p.fillRect(rect(), QColor(8, 7, 12, 168)); }

void WorkspaceSetupDialog::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) { dismiss(); event->accept(); return; }
    QWidget::keyPressEvent(event);
}

void WorkspaceSetupDialog::refreshPresetList(const QString &selectId, bool preserveDraft) {
    m_updatingUi = true;
    const QSignalBlocker listBlocker(m_presetList);
    m_presetList->clear();
    const QList<WorkspacePreset> presets = m_registry ? m_registry->presets() : QList<WorkspacePreset>{};
    int targetRow = -1;
    for (int i = 0; i < presets.size(); ++i) {
        auto *item = new QListWidgetItem(presets[i].name, m_presetList);
        item->setData(Qt::UserRole, presets[i].id);
        item->setToolTip(Qt::convertFromPlainText(presets[i].name));
        if (!selectId.isEmpty() && presets[i].id.compare(selectId, Qt::CaseInsensitive) == 0) targetRow = i;
    }
    m_emptyHintLabel->setVisible(presets.isEmpty());
    if (preserveDraft) {
        m_presetList->setCurrentRow(-1);
        m_presetList->clearSelection();
        m_updatingUi = false;
        return;
    }
    const bool hasSaved = !presets.isEmpty();
    const int r = hasSaved ? ((targetRow >= 0) ? targetRow : 0) : -1;
    m_presetList->setCurrentRow(r);
    m_updatingUi = false;
    if (!hasSaved) m_editingUnsavedDraft = true;
    loadDraftIntoForm(r >= 0 ? presets[r] : makeDefaultWorkspaceDraft());
}

void WorkspaceSetupDialog::loadDraftIntoForm(const WorkspacePreset &preset) {
    m_draft = preset.tabs.isEmpty() ? makeDefaultWorkspaceDraft() : preset;
    m_updatingUi = true;
    m_nameEdit->setText(m_draft.name);
    const bool persisted = m_registry && m_registry->presetById(m_draft.id).has_value();
    m_launchBtn->setEnabled(persisted);
    m_launchNewWinBtn->setEnabled(persisted);
    m_deleteBtn->setEnabled(persisted);
    m_updatingUi = false;
    refreshTabControls();
}

void WorkspaceSetupDialog::refreshTabControls() {
    m_updatingUi = true;
    const int prev = std::max(0, m_tabCombo->currentIndex());
    m_tabCombo->clear();
    for (int i = 0; i < m_draft.tabs.size(); ++i) {
        const QString t = m_draft.tabs[i].title.trimmed();
        m_tabCombo->addItem(t.isEmpty() ? QStringLiteral("Tab %1").arg(i + 1) : t);
    }
    m_tabCombo->setCurrentIndex(std::clamp(prev, 0, static_cast<int>(m_draft.tabs.size()) - 1));
    m_updatingUi = false;
    refreshPaneControls();
}

void WorkspaceSetupDialog::collectPaneRefs(WorkspaceSplitNode &node, QList<WorkspacePaneSpec *> &out) {
    if (node.type == WorkspaceSplitNode::Type::Pane) { out.append(&node.pane); return; }
    for (WorkspaceSplitNode &c : node.children) collectPaneRefs(c, out);
}

void WorkspaceSetupDialog::refreshPaneControls() {
    if (m_draft.tabs.isEmpty()) return;
    m_updatingUi = true;
    const int ti = std::clamp(m_tabCombo->currentIndex(), 0, static_cast<int>(m_draft.tabs.size()) - 1);
    WorkspaceTabSpec &tab = m_draft.tabs[ti];
    m_tabTitleEdit->setText(tab.title);
    const bool twoPanes = tab.root.type == WorkspaceSplitNode::Type::Split && tab.root.children.size() == 2 &&
                          tab.root.children[0].type == WorkspaceSplitNode::Type::Pane &&
                          tab.root.children[1].type == WorkspaceSplitNode::Type::Pane;
    m_layoutCombo->setCurrentIndex(tab.root.type == WorkspaceSplitNode::Type::Pane ? 0
                                   : twoPanes ? (tab.root.orientation == Qt::Horizontal ? 1 : 2) : 3);
    QList<WorkspacePaneSpec *> panes;
    collectPaneRefs(tab.root, panes);
    const int prevPane = std::max(0, m_paneCombo->currentIndex());
    m_paneCombo->clear();
    for (int i = 0; i < panes.size(); ++i) {
        const QString lbl = panes[i]->label.trimmed();
        m_paneCombo->addItem(lbl.isEmpty() ? QStringLiteral("Pane %1").arg(i + 1)
                                           : QStringLiteral("Pane %1 (%2)").arg(i + 1).arg(lbl));
    }
    const int pi = std::clamp(prevPane, 0, std::max(0, static_cast<int>(panes.size()) - 1));
    m_paneCombo->setCurrentIndex(pi);
    if (pi < panes.size()) {
        m_paneLabelEdit->setText(panes[pi]->label);
        m_paneCwdEdit->setText(panes[pi]->cwd);
        populateWorkspacePaneProfileCombo(m_paneProfileCombo, m_catalog, *panes[pi]);
    }
    m_updatingUi = false;
}

void WorkspaceSetupDialog::syncFormToDraft() {
    if (m_updatingUi || m_draft.tabs.isEmpty()) return;
    m_draft.name = m_nameEdit->text().trimmed();
    const int ti = std::clamp(m_tabCombo->currentIndex(), 0, static_cast<int>(m_draft.tabs.size()) - 1);
    m_draft.tabs[ti].title = m_tabTitleEdit->text().trimmed();
    QList<WorkspacePaneSpec *> panes;
    collectPaneRefs(m_draft.tabs[ti].root, panes);
    const int pi = std::clamp(m_paneCombo->currentIndex(), 0, std::max(0, static_cast<int>(panes.size()) - 1));
    if (pi < panes.size()) {
        panes[pi]->label = m_paneLabelEdit->text().trimmed();
        panes[pi]->cwd = m_paneCwdEdit->text().trimmed();
        const QString selectedProf = m_paneProfileCombo->currentData().toString();
        if (selectedProf != QLatin1String("__adhoc__")) {
            const bool profileChanged = (panes[pi]->shellProfileId != selectedProf) ||
                                        (selectedProf.isEmpty() && !panes[pi]->shellProgram.isEmpty());
            panes[pi]->shellProfileId = selectedProf;
            if (profileChanged) {
                panes[pi]->shellProgram.clear();
                panes[pi]->shellArgs.clear();
            }
        }
    }
}

void WorkspaceSetupDialog::showDeleteConfirmation() {
    if (!m_registry || !m_registry->presetById(m_draft.id).has_value()) return;
    m_pendingDeleteId = m_draft.id;
    const int n = m_registry->commandCountForPreset(m_pendingDeleteId);
    m_deleteConfirmLabel->setText(
        n > 0 ? QStringLiteral("Delete preset \"%1\" and its %2 preset-scoped command(s)?").arg(m_draft.name).arg(n)
              : QStringLiteral("Delete preset \"%1\"?").arg(m_draft.name));
    m_deleteConfirmBar->show();
}

void WorkspaceSetupDialog::clearDeleteConfirmation() { m_pendingDeleteId.clear(); m_deleteConfirmBar->hide(); }

void WorkspaceSetupDialog::saveCurrentDraft() {
    syncFormToDraft();
    m_errorLabel->hide();
    if (!m_registry) return;
    QString err;
    if (!m_registry->upsertPreset(m_draft, &err)) {
        m_errorLabel->setText(err.isEmpty() ? QStringLiteral("Unable to save workspace preset.") : err);
        m_errorLabel->show();
        return;
    }
    m_editingUnsavedDraft = false;
    refreshPresetList(m_draft.id);
}
