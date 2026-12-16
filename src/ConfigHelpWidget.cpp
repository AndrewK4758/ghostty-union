#include "ConfigHelpWidget.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTimer>
#include <QVBoxLayout>

namespace {

QPushButton *makeCompactButton(const QString &label, const QString &objName, QWidget *parent) {
    auto *btn = new QPushButton(label, parent);
    if (!objName.isEmpty()) {
        btn->setObjectName(objName);
    }
    btn->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    btn->setAutoDefault(false);
    btn->setDefault(false);
    btn->setCursor(Qt::PointingHandCursor);
    return btn;
}

} // namespace

ConfigHelpWidget::ConfigHelpWidget(QWidget *parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("configHelpWidget"));
    buildUi();
}

void ConfigHelpWidget::buildUi() {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *header = new QFrame(this);
    header->setObjectName(QStringLiteral("helpHeaderFrame"));
    auto *headerVBox = new QVBoxLayout(header);
    headerVBox->setContentsMargins(8, 7, 8, 7);
    headerVBox->setSpacing(4);

    auto *topRow = new QHBoxLayout();
    topRow->setContentsMargins(0, 0, 0, 0);
    topRow->setSpacing(5);

    m_titleLabel = new QLabel(QStringLiteral("Config & Keymap"), header);
    m_titleLabel->setObjectName(QStringLiteral("helpTitleLabel"));
    m_titleLabel->setTextFormat(Qt::PlainText);
    m_titleLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_titleLabel->setMinimumWidth(0);

    m_presetBadge = new QLabel(QStringLiteral("default"), header);
    m_presetBadge->setObjectName(QStringLiteral("helpPresetBadge"));
    m_presetBadge->setTextFormat(Qt::PlainText);
    m_presetBadge->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);

    m_dockToggleButton = makeCompactButton(QStringLiteral("Dock to Pane"), QStringLiteral("helpDockToggleButton"), header);
    connect(m_dockToggleButton, &QPushButton::clicked, this, &ConfigHelpWidget::toggleDockRequested);

    m_closeButton = makeCompactButton(QStringLiteral("\u00D7"), QStringLiteral("helpCloseButton"), header);
    m_closeButton->setToolTip(QStringLiteral("Close Guide"));
    m_closeButton->setFixedSize(24, 24);
    connect(m_closeButton, &QPushButton::clicked, this, &ConfigHelpWidget::closeRequested);

    topRow->addWidget(m_titleLabel, 1);
    topRow->addWidget(m_presetBadge);
    topRow->addWidget(m_dockToggleButton);
    topRow->addWidget(m_closeButton);
    headerVBox->addLayout(topRow);

    m_pathLabel = new QLabel(header);
    m_pathLabel->setObjectName(QStringLiteral("helpConfigPathLabel"));
    m_pathLabel->setTextFormat(Qt::PlainText);
    m_pathLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_pathLabel->setMinimumWidth(0);
    headerVBox->addWidget(m_pathLabel);

    auto *actionRow = new QHBoxLayout();
    actionRow->setContentsMargins(0, 2, 0, 0);
    actionRow->setSpacing(5);

    m_openConfigButton = makeCompactButton(QStringLiteral("Open Config\u2026"), QStringLiteral("helpOpenConfigButton"), header);
    connect(m_openConfigButton, &QPushButton::clicked, this, &ConfigHelpWidget::openConfigRequested);

    m_reloadButton = makeCompactButton(QStringLiteral("Reload"), QStringLiteral("helpReloadConfigButton"), header);
    connect(m_reloadButton, &QPushButton::clicked, this, &ConfigHelpWidget::reloadConfigRequested);

    m_copyPathButton = makeCompactButton(QStringLiteral("Copy Path"), QStringLiteral("helpCopyPathButton"), header);
    connect(m_copyPathButton, &QPushButton::clicked, this, [this]() {
        copyToClipboardWithFeedback(m_copyPathButton, QDir::toNativeSeparators(m_configPath), QStringLiteral("Copy Path"));
        Q_EMIT copyConfigPathRequested();
    });

    actionRow->addWidget(m_openConfigButton);
    actionRow->addWidget(m_reloadButton);
    actionRow->addWidget(m_copyPathButton);
    actionRow->addStretch(1);
    headerVBox->addLayout(actionRow);
    root->addWidget(header);

    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("helpTabWidget"));
    m_tabs->setDocumentMode(true);
    m_tabs->setUsesScrollButtons(true);
    m_tabs->setElideMode(Qt::ElideRight);
    m_tabs->tabBar()->setExpanding(false);

    buildQuickGuideTab();
    buildKeymapTab();
    buildTomlReferenceTab();
    root->addWidget(m_tabs, 1);
}

void ConfigHelpWidget::buildQuickGuideTab() {
    auto *page = new QWidget(m_tabs);
    auto *vbox = new QVBoxLayout(page);
    vbox->setContentsMargins(6, 6, 6, 6);
    vbox->setSpacing(6);

    m_quickGuideBrowser = new QTextBrowser(page);
    m_quickGuideBrowser->setObjectName(QStringLiteral("helpQuickGuideBrowser"));
    m_quickGuideBrowser->setOpenExternalLinks(false);
    m_quickGuideBrowser->setOpenLinks(false);
    m_quickGuideBrowser->setReadOnly(true);
    vbox->addWidget(m_quickGuideBrowser, 1);

    auto *footer = new QHBoxLayout();
    footer->setContentsMargins(0, 0, 0, 0);
    m_copyPaneFocusButton = makeCompactButton(
        QStringLiteral("Copy Pane-Focus Snippet"), QStringLiteral("helpCopyPaneFocusButton"), page);
    connect(m_copyPaneFocusButton, &QPushButton::clicked, this, [this]() {
        copyToClipboardWithFeedback(m_copyPaneFocusButton, m_paneFocusSnippet, QStringLiteral("Copy Pane-Focus Snippet"));
    });
    footer->addWidget(m_copyPaneFocusButton);
    footer->addStretch(1);
    vbox->addLayout(footer);
    m_tabs->addTab(page, QStringLiteral("Quick Guide"));
}

void ConfigHelpWidget::buildKeymapTab() {
    auto *page = new QWidget(m_tabs);
    auto *vbox = new QVBoxLayout(page);
    vbox->setContentsMargins(6, 6, 6, 6);
    vbox->setSpacing(6);

    m_searchInput = new QLineEdit(page);
    m_searchInput->setObjectName(QStringLiteral("helpKeymapSearchInput"));
    m_searchInput->setPlaceholderText(QStringLiteral("Filter actions, chords, or descriptions\u2026"));
    m_searchInput->setClearButtonEnabled(true);
    connect(m_searchInput, &QLineEdit::textChanged, this, &ConfigHelpWidget::applyKeymapFilter);
    vbox->addWidget(m_searchInput);

    m_keymapTable = new QTableWidget(0, 4, page);
    m_keymapTable->setObjectName(QStringLiteral("helpKeymapTable"));
    m_keymapTable->setHorizontalHeaderLabels({
        QStringLiteral("Action"), QStringLiteral("Active Keys"), QStringLiteral("Scope"), QStringLiteral("Description"),
    });
    m_keymapTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_keymapTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_keymapTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_keymapTable->setTextElideMode(Qt::ElideRight);
    m_keymapTable->setWordWrap(false);
    m_keymapTable->verticalHeader()->setVisible(false);
    m_keymapTable->horizontalHeader()->setStretchLastSection(true);
    m_keymapTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_keymapTable->setColumnWidth(0, 145);
    m_keymapTable->setColumnWidth(1, 130);
    m_keymapTable->setColumnWidth(2, 65);
    vbox->addWidget(m_keymapTable, 1);

    auto *footer = new QHBoxLayout();
    footer->setContentsMargins(0, 0, 0, 0);
    m_copyActionSnippetButton = makeCompactButton(
        QStringLiteral("Copy Selected Action TOML"), QStringLiteral("helpCopyActionSnippetButton"), page);
    connect(m_copyActionSnippetButton, &QPushButton::clicked, this, [this]() {
        int row = m_keymapTable->currentRow();
        if (row < 0 || row >= m_keymapRows.size() || m_keymapTable->isRowHidden(row)) {
            row = -1;
            for (int i = 0; i < m_keymapTable->rowCount(); ++i) {
                if (!m_keymapTable->isRowHidden(i)) {
                    row = i;
                    break;
                }
            }
        }
        if (row >= 0 && row < m_keymapRows.size()) {
            copyToClipboardWithFeedback(m_copyActionSnippetButton,
                                        GhosttyUnionHelp::buildActionSnippet(m_keymapRows.at(row)),
                                        QStringLiteral("Copy Selected Action TOML"));
        }
    });
    footer->addWidget(m_copyActionSnippetButton);
    footer->addStretch(1);
    vbox->addLayout(footer);
    m_tabs->addTab(page, QStringLiteral("Key Map"));
}

void ConfigHelpWidget::buildTomlReferenceTab() {
    auto *page = new QWidget(m_tabs);
    auto *vbox = new QVBoxLayout(page);
    vbox->setContentsMargins(6, 6, 6, 6);
    vbox->setSpacing(6);

    auto *topBar = new QHBoxLayout();
    topBar->setContentsMargins(0, 0, 0, 0);
    m_copyStarterTemplateButton = makeCompactButton(
        QStringLiteral("Copy Full Starter Template"), QStringLiteral("helpCopyStarterTemplateButton"), page);
    connect(m_copyStarterTemplateButton, &QPushButton::clicked, this, [this]() {
        copyToClipboardWithFeedback(m_copyStarterTemplateButton,
                                    QString::fromUtf8(GhosttyUnionConfig::generateStarterConfigTemplate()),
                                    QStringLiteral("Copy Full Starter Template"));
    });
    topBar->addWidget(m_copyStarterTemplateButton);
    topBar->addStretch(1);
    vbox->addLayout(topBar);

    m_tomlScrollArea = new QScrollArea(page);
    m_tomlScrollArea->setObjectName(QStringLiteral("helpTomlScrollArea"));
    m_tomlScrollArea->setWidgetResizable(true);
    m_tomlScrollArea->setFrameShape(QFrame::NoFrame);

    auto *container = new QWidget(m_tomlScrollArea);
    container->setObjectName(QStringLiteral("helpTomlContainer"));
    m_tomlListLayout = new QVBoxLayout(container);
    m_tomlListLayout->setContentsMargins(2, 2, 2, 2);
    m_tomlListLayout->setSpacing(8);

    m_tomlSections = GhosttyUnionHelp::buildTomlReferenceSections();
    for (const auto &sec : m_tomlSections) {
        auto *card = new QFrame(container);
        card->setProperty("class", QStringLiteral("tomlCard"));
        auto *cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(8, 7, 8, 7);
        cardLayout->setSpacing(4);

        auto *headRow = new QHBoxLayout();
        headRow->setContentsMargins(0, 0, 0, 0);
        auto *hdrLbl = new QLabel(sec.sectionHeader, card);
        hdrLbl->setProperty("class", QStringLiteral("tomlHeader"));
        hdrLbl->setTextFormat(Qt::PlainText);

        auto *copyBtn = makeCompactButton(QStringLiteral("Copy"), {}, card);
        const QString snippet = sec.snippet + QLatin1Char('\n');
        connect(copyBtn, &QPushButton::clicked, this, [this, copyBtn, snippet]() {
            copyToClipboardWithFeedback(copyBtn, snippet, QStringLiteral("Copy"));
        });
        headRow->addWidget(hdrLbl, 1);
        headRow->addWidget(copyBtn);
        cardLayout->addLayout(headRow);

        auto *sumLbl = new QLabel(sec.summary, card);
        sumLbl->setProperty("class", QStringLiteral("tomlSummary"));
        sumLbl->setTextFormat(Qt::PlainText);
        sumLbl->setWordWrap(true);
        cardLayout->addWidget(sumLbl);

        auto *codeLbl = new QLabel(sec.snippet, card);
        codeLbl->setProperty("class", QStringLiteral("tomlCode"));
        codeLbl->setTextFormat(Qt::PlainText);
        codeLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
        codeLbl->setWordWrap(true);
        cardLayout->addWidget(codeLbl);
        m_tomlListLayout->addWidget(card);
    }
    m_tomlListLayout->addStretch(1);
    m_tomlScrollArea->setWidget(container);
    vbox->addWidget(m_tomlScrollArea, 1);
    m_tabs->addTab(page, QStringLiteral("TOML Reference"));
}

void ConfigHelpWidget::updateContent(const QString &configPath,
                                     const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config,
                                     GhosttyUnionTheme::TerminalThemeId themeId) {
    const auto effectiveCfg = config ? config : GhosttyUnionConfig::AppConfig::defaults();
    const auto palette = GhosttyUnionConfig::resolvePalette(themeId, effectiveCfg->theme.colors);

    m_configPath = configPath;
    const QString nativePath = QDir::toNativeSeparators(configPath);
    m_pathLabel->setText(nativePath);
    m_pathLabel->setToolTip(Qt::convertFromPlainText(nativePath));

    m_presetName = GhosttyUnionKeybinds::desktopPresetName(effectiveCfg->keybinds.activePreset());
    m_presetBadge->setText(m_presetName);

    const int quickScroll = m_quickGuideBrowser->verticalScrollBar()->value();
    m_quickGuideBrowser->setHtml(GhosttyUnionHelp::buildQuickGuideHtml(configPath, effectiveCfg->keybinds, palette));
    m_quickGuideBrowser->verticalScrollBar()->setValue(quickScroll);

    m_paneFocusSnippet = GhosttyUnionHelp::buildPaneFocusSnippet(effectiveCfg->keybinds);

    const int tableScroll = m_keymapTable->verticalScrollBar()->value();
    m_keymapRows = GhosttyUnionHelp::buildKeymapRows(effectiveCfg->keybinds);
    populateKeymapTable();
    applyKeymapFilter(m_searchInput->text());
    m_keymapTable->verticalScrollBar()->setValue(tableScroll);

    setStyleSheet(GhosttyUnionHelp::buildHelpStyleSheet(palette));
}

void ConfigHelpWidget::populateKeymapTable() {
    m_keymapTable->setRowCount(static_cast<int>(m_keymapRows.size()));
    for (int i = 0; i < m_keymapRows.size(); ++i) {
        const auto &row = m_keymapRows.at(i);
        m_keymapTable->setItem(i, 0, new QTableWidgetItem(row.actionName));
        m_keymapTable->setItem(i, 1, new QTableWidgetItem(row.chordsDisplay));
        m_keymapTable->setItem(i, 2, new QTableWidgetItem(row.scopeLabel));
        m_keymapTable->setItem(i, 3, new QTableWidgetItem(row.description));
    }
}

void ConfigHelpWidget::applyKeymapFilter(const QString &query) {
    const QString needle = query.trimmed().toLower();
    for (int i = 0; i < m_keymapRows.size(); ++i) {
        if (needle.isEmpty()) {
            m_keymapTable->setRowHidden(i, false);
            continue;
        }
        const auto &row = m_keymapRows.at(i);
        const bool match = row.actionName.toLower().contains(needle)
            || row.chordsDisplay.toLower().contains(needle)
            || row.scopeLabel.toLower().contains(needle)
            || row.description.toLower().contains(needle);
        m_keymapTable->setRowHidden(i, !match);
    }
}

void ConfigHelpWidget::copyToClipboardWithFeedback(QPushButton *button,
                                                   const QString &text,
                                                   const QString &idleLabel) {
    if (QClipboard *cb = QApplication::clipboard()) {
        cb->setText(text, QClipboard::Clipboard);
    }
    if (!button) {
        return;
    }
    button->setText(QStringLiteral("Copied!"));
    const QPointer<QPushButton> guard(button);
    QTimer::singleShot(1400, this, [guard, idleLabel]() {
        if (guard) {
            guard->setText(idleLabel);
        }
    });
}

void ConfigHelpWidget::setDockedMode(bool docked) {
    m_docked = docked;
    if (m_dockToggleButton) {
        m_dockToggleButton->setText(docked ? QStringLiteral("Pop Out") : QStringLiteral("Dock to Pane"));
    }
}

int ConfigHelpWidget::currentTabIndex() const { return m_tabs ? m_tabs->currentIndex() : 0; }
void ConfigHelpWidget::setCurrentTabIndex(int index) {
    if (m_tabs && index >= 0 && index < m_tabs->count()) {
        m_tabs->setCurrentIndex(index);
    }
}
QString ConfigHelpWidget::searchFilterText() const { return m_searchInput ? m_searchInput->text() : QString(); }
void ConfigHelpWidget::setSearchFilterText(const QString &text) {
    if (m_searchInput) {
        m_searchInput->setText(text);
    }
}
int ConfigHelpWidget::visibleKeymapRowCount() const {
    if (!m_keymapTable) {
        return 0;
    }
    int count = 0;
    for (int i = 0; i < m_keymapTable->rowCount(); ++i) {
        if (!m_keymapTable->isRowHidden(i)) {
            ++count;
        }
    }
    return count;
}
QString ConfigHelpWidget::displayedConfigPath() const { return m_pathLabel ? m_pathLabel->text() : QString(); }
QString ConfigHelpWidget::displayedPresetBadge() const { return m_presetBadge ? m_presetBadge->text() : QString(); }
QSize ConfigHelpWidget::minimumSizeHint() const { return {220, 260}; }
