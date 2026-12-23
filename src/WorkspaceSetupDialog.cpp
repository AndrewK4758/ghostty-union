#include "WorkspaceSetupDialog.h"

#include "WorkspaceLayoutCanvas.h"
#include "WorkspaceModalTheme.h"
#include "WorkspaceRegistry.h"
#include "WorkspaceStore.h"
#include "WorkspaceTabStrip.h"

#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTextStream>
#include <QVBoxLayout>
#include <algorithm>
using namespace GhosttyUnionWorkspace;

WorkspaceSetupDialog::WorkspaceSetupDialog(WorkspaceRegistry *registry, QWidget *parent)
    : QWidget(parent), m_registry(registry) {
    setObjectName(QStringLiteral("workspaceSetupModal"));
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::StrongFocus);
    hide();
    auto *rootLayout = new QVBoxLayout(this); rootLayout->setContentsMargins(0, 0, 0, 0); rootLayout->setSpacing(0);
    auto *scroll = new QScrollArea(this); scroll->setObjectName(QStringLiteral("workspaceSetupScrollArea"));
    scroll->setFrameShape(QFrame::NoFrame); scroll->setWidgetResizable(true); scroll->setFocusPolicy(Qt::NoFocus);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded); scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setStyleSheet(QStringLiteral("QScrollArea#workspaceSetupScrollArea, QWidget#workspaceSetupScrollViewport { background: transparent; border: none; }"));
    scroll->viewport()->setAutoFillBackground(false);
    auto *viewportHost = new QWidget(scroll); viewportHost->setObjectName(QStringLiteral("workspaceSetupScrollViewport"));
    auto *outer = new QVBoxLayout(viewportHost); outer->setContentsMargins(16, 16, 16, 16); outer->addStretch(1);
    auto *row = new QHBoxLayout(); row->addStretch(1);
    auto *card = new QFrame(viewportHost); card->setObjectName(QStringLiteral("workspaceSetupCard"));
    card->setMinimumWidth(620); card->setMaximumWidth(840);
    card->setStyleSheet(workspaceModalStyleSheet(
        "workspaceSetupCard", "workspaceSetupTitle", "workspaceSetupErrorLabel",
        "QPushButton#workspaceSavePresetButton, QPushButton#workspaceLaunchPresetButton",
        "QPushButton#workspaceDeleteConfirmYesButton") + workspaceOrganizerToolbarStyleSheet());
    auto *cardCol = new QVBoxLayout(card); cardCol->setContentsMargins(16, 14, 16, 14); cardCol->setSpacing(9);
    auto *titleLbl = new QLabel(QStringLiteral("Workspace Setup Presets"), card);
    titleLbl->setObjectName(QStringLiteral("workspaceSetupTitle")); cardCol->addWidget(titleLbl);
    auto *body = new QHBoxLayout(); body->setSpacing(12);
    auto *leftCol = new QVBoxLayout();
    m_presetList = new QListWidget(card); m_presetList->setObjectName(QStringLiteral("workspacePresetList"));
    m_presetList->setMinimumSize(176, 180);
    m_emptyHintLabel = new QLabel(QStringLiteral("No saved presets yet."), card); m_emptyHintLabel->setTextFormat(Qt::PlainText);
    auto *newBtn = makeModalButton("New Preset", "workspaceNewPresetButton", card);
    auto *capBtn = makeModalButton("Capture Current", "workspaceCaptureCurrentButton", card);
    m_launchBtn = makeModalButton("Launch", "workspaceLaunchPresetButton", card);
    m_launchNewWinBtn = makeModalButton("New Window", "workspaceLaunchNewWindowButton", card);
    m_deleteBtn = makeModalButton("Delete", "workspaceDeletePresetButton", card);
    leftCol->addWidget(m_presetList, 1); leftCol->addWidget(m_emptyHintLabel);
    addModalButtonRow(leftCol, {newBtn, capBtn}); addModalButtonRow(leftCol, {m_launchBtn, m_launchNewWinBtn, m_deleteBtn});
    auto *rightCol = new QVBoxLayout(); rightCol->setSpacing(7);
    auto *nameRow = new QHBoxLayout(); m_nameEdit = makeModalLineEdit("workspacePresetNameEdit", card);
    nameRow->addWidget(new QLabel(QStringLiteral("Preset Name"), card)); nameRow->addWidget(m_nameEdit, 1); rightCol->addLayout(nameRow);
    m_tabStrip = new WorkspaceTabStrip(card); rightCol->addWidget(m_tabStrip);
    auto *addTabBtn = makeModalButton("+ Tab", "workspaceAddTabButton", card);
    m_removeTabBtn = makeModalButton("- Tab", "workspaceRemoveTabButton", card);
    m_moveTabLeftBtn = makeModalButton("<", "workspaceMoveTabLeftButton", card); m_moveTabLeftBtn->setAccessibleName(QStringLiteral("Move Tab Left"));
    m_moveTabRightBtn = makeModalButton(">", "workspaceMoveTabRightButton", card); m_moveTabRightBtn->setAccessibleName(QStringLiteral("Move Tab Right"));
    m_setStartupTabBtn = makeModalButton("Set Startup Active", "workspaceSetStartupTabButton", card);
    addModalButtonRow(rightCol, {addTabBtn, m_removeTabBtn, m_moveTabLeftBtn, m_moveTabRightBtn, m_setStartupTabBtn});
    auto *tabTitleRow = new QHBoxLayout(); m_tabTitleEdit = makeModalLineEdit("workspaceTabTitleEdit", card, "Empty keeps dynamic shell title");
    tabTitleRow->addWidget(new QLabel(QStringLiteral("Tab Title"), card)); tabTitleRow->addWidget(m_tabTitleEdit, 1); rightCol->addLayout(tabTitleRow);
    m_canvas = new WorkspaceLayoutCanvas(card); rightCol->addWidget(m_canvas, 1);
    auto *splitRightBtn = makeModalButton("Split Right", "workspaceSplitRightButton", card);
    auto *splitDownBtn = makeModalButton("Split Down", "workspaceSplitDownButton", card);
    m_flipSplitBtn = makeModalButton("Flip Split", "workspaceFlipSplitButton", card);
    auto *equalizeBtn = makeModalButton("Equalize", "workspaceEqualizeButton", card);
    auto *setActiveBtn = makeModalButton("Set Active", "workspaceSetActivePaneButton", card);
    m_removePaneBtn = makeModalButton("Remove Pane", "workspaceRemovePaneButton", card);
    addModalButtonRow(rightCol, {splitRightBtn, splitDownBtn, m_flipSplitBtn});
    addModalButtonRow(rightCol, {equalizeBtn, setActiveBtn, m_removePaneBtn});
    auto *form = new QGridLayout(); form->setHorizontalSpacing(8); form->setVerticalSpacing(6);
    m_paneLabelEdit = makeModalLineEdit("workspacePaneLabelEdit", card);
    m_paneProfileCombo = makeModalComboBox("workspacePaneProfileCombo", card);
    m_paneCwdEdit = makeModalLineEdit("workspacePaneCwdEdit", card, "Optional working directory");
    form->addWidget(new QLabel(QStringLiteral("Pane Label"), card), 0, 0); form->addWidget(m_paneLabelEdit, 0, 1);
    form->addWidget(new QLabel(QStringLiteral("Shell Profile"), card), 1, 0); form->addWidget(m_paneProfileCombo, 1, 1);
    form->addWidget(new QLabel(QStringLiteral("Working Dir"), card), 2, 0); form->addWidget(m_paneCwdEdit, 2, 1);
    rightCol->addLayout(form); body->addLayout(leftCol, 2); body->addLayout(rightCol, 4); cardCol->addLayout(body);
    m_deleteConfirmBar = new QWidget(card); m_deleteConfirmBar->setObjectName(QStringLiteral("workspaceDeleteConfirmBar"));
    auto *delRow = new QHBoxLayout(m_deleteConfirmBar); delRow->setContentsMargins(0, 4, 0, 4);
    m_deleteConfirmLabel = new QLabel(m_deleteConfirmBar); m_deleteConfirmLabel->setTextFormat(Qt::PlainText); m_deleteConfirmLabel->setWordWrap(true);
    auto *delYes = makeModalButton("Confirm Delete", "workspaceDeleteConfirmYesButton", m_deleteConfirmBar);
    auto *delNo = makeModalButton("Cancel", "workspaceDeleteConfirmNoButton", m_deleteConfirmBar);
    delRow->addWidget(m_deleteConfirmLabel, 1); delRow->addWidget(delYes); delRow->addWidget(delNo);
    m_deleteConfirmBar->hide(); cardCol->addWidget(m_deleteConfirmBar);
    m_errorLabel = new QLabel(card); m_errorLabel->setObjectName(QStringLiteral("workspaceSetupErrorLabel"));
    m_errorLabel->setTextFormat(Qt::PlainText); m_errorLabel->setWordWrap(true); m_errorLabel->hide(); cardCol->addWidget(m_errorLabel);
    auto *footer = new QHBoxLayout();
    auto *cmdBtn = makeModalButton("Manage Common Commands…", "workspaceManageCommandsButton", card);
    auto *saveBtn = makeModalButton("Save Preset", "workspaceSavePresetButton", card);
    auto *closeBtn = makeModalButton("Close", "workspaceCloseButton", card);
    footer->addWidget(cmdBtn); footer->addStretch(1); footer->addWidget(saveBtn); footer->addWidget(closeBtn);
    cardCol->addLayout(footer); row->addWidget(card); row->addStretch(1); outer->addLayout(row); outer->addStretch(1);
    scroll->setWidget(viewportHost); rootLayout->addWidget(scroll);

    connect(m_presetList, &QListWidget::currentRowChanged, this, [this](int idx) {
        if (m_updatingUi || !m_registry || idx < 0) return;
        clearDeleteConfirmation();
        if (const auto p = m_registry->presetById(m_presetList->item(idx)->data(Qt::UserRole).toString())) {
            m_editingUnsavedDraft = false; loadDraftIntoForm(*p, {});
        }
    });
    connect(newBtn, &QPushButton::clicked, this, [this]() { beginUnsavedDraft(makeDefaultWorkspaceDraft(), {}); });
    connect(capBtn, &QPushButton::clicked, this, [this]() {
        if (!m_captureProvider) return;
        WorkspaceCaptureSnapshot snap = m_captureProvider();
        if (snap.preset.name.trimmed().isEmpty()) snap.preset.name = QStringLiteral("Captured Workspace");
        beginUnsavedDraft(snap.preset, snap.liveTabTitleHints);
    });
    for (const auto &[btn, newWin] : QList<std::pair<QPushButton *, bool>>{{m_launchBtn, false}, {m_launchNewWinBtn, true}}) {
        connect(btn, &QPushButton::clicked, this, [this, newWin]() {
            if (!m_registry || !m_registry->presetById(m_draft.id).has_value()) return;
            const QString id = m_draft.id; dismiss(); Q_EMIT launchPresetRequested(id, newWin);
        });
    }
    connect(m_deleteBtn, &QPushButton::clicked, this, &WorkspaceSetupDialog::showDeleteConfirmation);
    connect(delNo, &QPushButton::clicked, this, &WorkspaceSetupDialog::clearDeleteConfirmation);
    connect(delYes, &QPushButton::clicked, this, [this]() {
        if (!m_registry || m_pendingDeleteId.isEmpty()) return;
        QString err;
        if (!m_registry->deletePreset(m_pendingDeleteId, &err)) { showError(err); return; }
        clearDeleteConfirmation(); m_editingUnsavedDraft = false; refreshPresetList();
    });
    connect(m_tabStrip, &WorkspaceTabStrip::tabSelected, this, [this](int idx) { if (!m_updatingUi) selectTab(idx); });
    connect(m_tabStrip, &WorkspaceTabStrip::tabReorderRequested, this, [this](int from, int to) { if (!m_updatingUi) moveTab(from, to); });
    connect(addTabBtn, &QPushButton::clicked, this, &WorkspaceSetupDialog::addTab);
    connect(m_removeTabBtn, &QPushButton::clicked, this, [this]() { removeTabAt(m_currentTabIndex); });
    connect(m_moveTabLeftBtn, &QPushButton::clicked, this, [this]() { moveTab(m_currentTabIndex, m_currentTabIndex - 1); });
    connect(m_moveTabRightBtn, &QPushButton::clicked, this, [this]() { moveTab(m_currentTabIndex, m_currentTabIndex + 1); });
    connect(m_setStartupTabBtn, &QPushButton::clicked, this, [this]() { setStartupActiveTab(m_currentTabIndex); });
    connect(m_canvas, &WorkspaceLayoutCanvas::paneSelected, this, [this](const TreePath &path) {
        if (!m_updatingUi) { m_selectedPanePath = path; refreshPaneControls(false); }
    });
    connect(m_canvas, &WorkspaceLayoutCanvas::treeMutated, this, [this](const WorkspaceSplitNode &nextRoot, const TreePath &nextSel) {
        if (m_updatingUi || m_draft.tabs.isEmpty()) return;
        m_draft.tabs[m_currentTabIndex].root = nextRoot; m_selectedPanePath = nextSel;
        if (!m_canvas->isDragging()) refreshTabControls();
    });
    connect(m_canvas, &WorkspaceLayoutCanvas::actionRequested, this, &WorkspaceSetupDialog::applyOrganizerAction);
    for (const auto &[btn, act] : QList<std::pair<QPushButton *, const char *>>{
             {splitRightBtn, "split_right"}, {splitDownBtn, "split_down"}, {m_flipSplitBtn, "flip_split"},
             {equalizeBtn, "equalize"}, {setActiveBtn, "set_active"}, {m_removePaneBtn, "remove_pane"}}) {
        connect(btn, &QPushButton::clicked, this, [this, n = QString::fromLatin1(act)]() { applyOrganizerAction(n); });
    }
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

void WorkspaceSetupDialog::setCaptureProvider(CaptureProvider provider) { m_captureProvider = std::move(provider); }

void WorkspaceSetupDialog::open(const GhosttyUnionShell::ShellCatalog &catalog,
                                const std::optional<WorkspacePreset> &initialDraft,
                                const QStringList &liveTabTitleHints) {
    m_catalog = catalog; clearDeleteConfirmation(); m_errorLabel->hide();
    if (initialDraft.has_value()) {
        m_editingUnsavedDraft = true; refreshPresetList({}, true); loadDraftIntoForm(*initialDraft, liveTabTitleHints);
    } else {
        m_editingUnsavedDraft = false; refreshPresetList();
    }
    show(); raise(); m_nameEdit->setFocus();
    if (m_editingUnsavedDraft) m_nameEdit->selectAll();
}

void WorkspaceSetupDialog::dismiss() {
    if (m_canvas) static_cast<void>(m_canvas->cancelActiveDrag());
    clearDeleteConfirmation(); hide(); Q_EMIT closed();
}
void WorkspaceSetupDialog::paintEvent(QPaintEvent *) { QPainter p(this); p.fillRect(rect(), QColor(8, 7, 12, 168)); }

void WorkspaceSetupDialog::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) {
        if (m_canvas && m_canvas->cancelActiveDrag()) { event->accept(); return; }
        dismiss(); event->accept(); return;
    }
    QWidget::keyPressEvent(event);
}

void WorkspaceSetupDialog::ensureHintParity() {
    if (m_liveTabTitleHints.size() == m_draft.tabs.size()) return;
    QTextStream(stderr) << "ghostty-union: seam_type=BOUNDARY_FAULT event_name=workspace.tab.hint_desync_repaired"
                        << " branch=resized tabs=" << m_draft.tabs.size() << " hints=" << m_liveTabTitleHints.size() << "\n";
    m_liveTabTitleHints.resize(m_draft.tabs.size());
}

void WorkspaceSetupDialog::beginUnsavedDraft(const WorkspacePreset &draft, const QStringList &liveTabTitleHints) {
    clearDeleteConfirmation(); m_editingUnsavedDraft = true;
    { const QSignalBlocker b(m_presetList); m_presetList->setCurrentRow(-1); m_presetList->clearSelection(); }
    loadDraftIntoForm(draft, liveTabTitleHints); m_nameEdit->setFocus(); m_nameEdit->selectAll();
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
    if (preserveDraft) { m_presetList->setCurrentRow(-1); m_presetList->clearSelection(); m_updatingUi = false; return; }
    const bool hasSaved = !presets.isEmpty();
    const int r = hasSaved ? ((targetRow >= 0) ? targetRow : 0) : -1;
    m_presetList->setCurrentRow(r); m_updatingUi = false;
    if (!hasSaved) m_editingUnsavedDraft = true;
    loadDraftIntoForm(r >= 0 ? presets[r] : makeDefaultWorkspaceDraft(), {});
}

void WorkspaceSetupDialog::loadDraftIntoForm(const WorkspacePreset &preset, const QStringList &liveTabTitleHints) {
    m_draft = preset.tabs.isEmpty() ? makeDefaultWorkspaceDraft() : preset;
    m_draft.activeTabIndex = std::clamp(m_draft.activeTabIndex, 0, static_cast<int>(m_draft.tabs.size()) - 1);
    m_liveTabTitleHints = liveTabTitleHints.isEmpty() ? QStringList(m_draft.tabs.size(), QString()) : liveTabTitleHints;
    ensureHintParity();
    m_currentTabIndex = m_draft.activeTabIndex;
    m_selectedPanePath = activeLeafPath(m_draft.tabs[m_currentTabIndex].root);
    m_updatingUi = true;
    m_nameEdit->setText(m_draft.name);
    const bool persisted = m_registry && m_registry->presetById(m_draft.id).has_value();
    m_launchBtn->setEnabled(persisted); m_launchNewWinBtn->setEnabled(persisted); m_deleteBtn->setEnabled(persisted);
    m_updatingUi = false;
    refreshTabControls();
}

void WorkspaceSetupDialog::addTab() {
    syncFormToDraft(); ensureHintParity();
    m_draft.tabs.append(makeDefaultWorkspaceTab(QStringLiteral("Tab %1").arg(m_draft.tabs.size() + 1)));
    m_liveTabTitleHints.append(QString());
    m_currentTabIndex = static_cast<int>(m_draft.tabs.size()) - 1;
    m_selectedPanePath = activeLeafPath(m_draft.tabs[m_currentTabIndex].root);
    refreshTabControls();
}

void WorkspaceSetupDialog::removeTabAt(int idx) {
    if (m_draft.tabs.size() <= 1 || idx < 0 || idx >= m_draft.tabs.size()) {
        QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION event_name=workspace.tree.mutation_rejected reason=remove_last_tab\n";
        return;
    }
    syncFormToDraft(); ensureHintParity();
    m_draft.tabs.removeAt(idx); m_liveTabTitleHints.removeAt(idx);
    if (idx < m_draft.activeTabIndex) --m_draft.activeTabIndex;
    m_draft.activeTabIndex = std::clamp(m_draft.activeTabIndex, 0, static_cast<int>(m_draft.tabs.size()) - 1);
    m_currentTabIndex = std::clamp(m_currentTabIndex, 0, static_cast<int>(m_draft.tabs.size()) - 1);
    m_selectedPanePath = activeLeafPath(m_draft.tabs[m_currentTabIndex].root);
    refreshTabControls();
}

void WorkspaceSetupDialog::moveTab(int from, int to) {
    const int n = static_cast<int>(m_draft.tabs.size());
    if (from < 0 || to < 0 || from >= n || to >= n || from == to) return;
    syncFormToDraft(); ensureHintParity();
    m_draft.tabs.move(from, to); m_liveTabTitleHints.move(from, to);
    auto track = [from, to](int idx) {
        if (idx == from) return to;
        if (from < idx && idx <= to) return idx - 1;
        if (to <= idx && idx < from) return idx + 1;
        return idx;
    };
    m_draft.activeTabIndex = track(m_draft.activeTabIndex);
    m_currentTabIndex = track(m_currentTabIndex);
    refreshTabControls();
}

void WorkspaceSetupDialog::setStartupActiveTab(int index) {
    if (index < 0 || index >= m_draft.tabs.size()) return;
    m_draft.activeTabIndex = index; refreshTabStripView();
    m_setStartupTabBtn->setEnabled(m_currentTabIndex != m_draft.activeTabIndex);
}

void WorkspaceSetupDialog::selectTab(int index) {
    if (index < 0 || index >= m_draft.tabs.size()) return;
    syncFormToDraft(); m_currentTabIndex = index;
    m_selectedPanePath = activeLeafPath(m_draft.tabs[m_currentTabIndex].root);
    refreshTabControls();
}

void WorkspaceSetupDialog::applyOrganizerAction(const QString &actionName) {
    if (m_draft.tabs.isEmpty()) return;
    syncFormToDraft();
    WorkspaceTabSpec &tab = m_draft.tabs[m_currentTabIndex];
    TreeResult res;
    if (actionName == QLatin1String("split_right")) res = splitPane(tab.root, m_selectedPanePath, Qt::Horizontal);
    else if (actionName == QLatin1String("split_down")) res = splitPane(tab.root, m_selectedPanePath, Qt::Vertical);
    else if (actionName == QLatin1String("flip_split")) res = flipParentSplit(tab.root, m_selectedPanePath);
    else if (actionName == QLatin1String("equalize")) res = equalizeTree(tab.root, m_selectedPanePath);
    else if (actionName == QLatin1String("set_active")) res = setActivePane(tab.root, m_selectedPanePath);
    else if (actionName == QLatin1String("remove_pane")) res = removePane(tab.root, m_selectedPanePath);
    else return;
    if (!res.ok()) { showError(res.diagnostic); return; }
    m_errorLabel->hide(); tab.root = std::move(res.root); m_selectedPanePath = res.selectedPath;
    refreshTabControls();
}

void WorkspaceSetupDialog::refreshTabStripView() {
    ensureHintParity();
    QList<WorkspaceTabStrip::TabItemView> items;
    items.reserve(m_draft.tabs.size());
    for (int i = 0; i < m_draft.tabs.size(); ++i) {
        items.append({m_draft.tabs[i].title, m_liveTabTitleHints[i], m_draft.tabs[i].paneCount(), i == m_draft.activeTabIndex});
    }
    m_tabStrip->setTabs(items, m_currentTabIndex);
}

void WorkspaceSetupDialog::refreshTabControls() {
    if (m_draft.tabs.isEmpty()) return;
    m_currentTabIndex = std::clamp(m_currentTabIndex, 0, static_cast<int>(m_draft.tabs.size()) - 1);
    m_updatingUi = true;
    refreshTabStripView();
    m_removeTabBtn->setEnabled(m_draft.tabs.size() > 1);
    m_moveTabLeftBtn->setEnabled(m_currentTabIndex > 0);
    m_moveTabRightBtn->setEnabled(m_currentTabIndex + 1 < m_draft.tabs.size());
    m_setStartupTabBtn->setEnabled(m_currentTabIndex != m_draft.activeTabIndex);
    m_updatingUi = false;
    refreshPaneControls();
}

void WorkspaceSetupDialog::refreshPaneControls(bool syncCanvas) {
    if (m_draft.tabs.isEmpty()) return;
    m_updatingUi = true;
    WorkspaceTabSpec &tab = m_draft.tabs[m_currentTabIndex];
    m_tabTitleEdit->setText(tab.title);
    if (syncCanvas) { m_canvas->setTabTree(tab.root, m_selectedPanePath); m_selectedPanePath = m_canvas->selectedPath(); }
    if (const WorkspacePaneSpec *pane = findPaneAt(tab.root, m_selectedPanePath)) {
        m_paneLabelEdit->setText(pane->label); m_paneCwdEdit->setText(pane->cwd);
        populateWorkspacePaneProfileCombo(m_paneProfileCombo, m_catalog, *pane);
    }
    m_flipSplitBtn->setEnabled(!m_selectedPanePath.isEmpty() && tab.root.type == WorkspaceSplitNode::Type::Split);
    m_removePaneBtn->setEnabled(tab.root.paneCount() > 1);
    m_updatingUi = false;
}

void WorkspaceSetupDialog::syncFormToDraft() {
    if (m_updatingUi || m_draft.tabs.isEmpty()) return;
    m_draft.name = m_nameEdit->text().trimmed();
    WorkspaceTabSpec &tab = m_draft.tabs[m_currentTabIndex];
    tab.title = m_tabTitleEdit->text().trimmed();
    if (WorkspacePaneSpec *pane = findPaneAt(tab.root, m_selectedPanePath)) {
        pane->label = m_paneLabelEdit->text().trimmed();
        pane->cwd = m_paneCwdEdit->text().trimmed();
        const QString prof = m_paneProfileCombo->currentData().toString();
        if (prof != QLatin1String("__adhoc__")) {
            const bool changed = (pane->shellProfileId != prof) || (prof.isEmpty() && !pane->shellProgram.isEmpty());
            pane->shellProfileId = prof;
            if (changed) { pane->shellProgram.clear(); pane->shellArgs.clear(); }
        }
    }
    refreshTabStripView();
    m_canvas->setTabTree(tab.root, m_selectedPanePath);
}

void WorkspaceSetupDialog::showError(const QString &message) { m_errorLabel->setText(message); m_errorLabel->show(); }

void WorkspaceSetupDialog::showDeleteConfirmation() {
    if (!m_registry || !m_registry->presetById(m_draft.id).has_value()) return;
    m_pendingDeleteId = m_draft.id;
    const int n = m_registry->commandCountForPreset(m_pendingDeleteId);
    m_deleteConfirmLabel->setText(n > 0 ? QStringLiteral("Delete preset \"%1\" and its %2 preset-scoped command(s)?").arg(m_draft.name).arg(n)
                                        : QStringLiteral("Delete preset \"%1\"?").arg(m_draft.name));
    m_deleteConfirmBar->show();
}

void WorkspaceSetupDialog::clearDeleteConfirmation() { m_pendingDeleteId.clear(); m_deleteConfirmBar->hide(); }

void WorkspaceSetupDialog::saveCurrentDraft() {
    syncFormToDraft(); m_errorLabel->hide();
    if (!m_registry) return;
    QString err;
    const bool ok = m_registry->upsertPreset(m_draft, &err);
    QTextStream(stderr) << "ghostty-union: seam_type=DELTA_AUDIT_GAP event_name=workspace.setup.save_outcome"
                        << " outcome=" << (ok ? "ok" : "rejected") << " version=" << kCurrentWorkspacesVersion
                        << " tabs=" << m_draft.tabs.size() << " active_tab=" << m_draft.activeTabIndex << "\n";
    if (!ok) { showError(err.isEmpty() ? QStringLiteral("Unable to save workspace preset.") : err); return; }
    m_editingUnsavedDraft = false; refreshPresetList(m_draft.id);
}
