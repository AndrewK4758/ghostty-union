#include "PaneCommandOverlay.h"

#include "TerminalWidget.h"
#include "Theme.h"
#include "WorkspaceModel.h"
#include "WorkspaceRegistry.h"

#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QStyle>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>

namespace {

QString escapeMenuMnemonic(QString text) {
    text.replace(QLatin1Char('&'), QStringLiteral("&&"));
    return text;
}

void logSuggestionSaveFailed(const QString &reason) {
    QTextStream(stderr) << "ghostty-union: seam_type=DELTA_AUDIT_GAP"
                        << " event_name=workspace.suggestion.save_failed"
                        << " reason=" << reason << "\n";
}

void restoreTerminalFocus(TerminalWidget *terminal) {
    if (!terminal) return;
    if (QWidget *win = terminal->window()) win->activateWindow();
    terminal->setFocus(Qt::OtherFocusReason);
    QTimer::singleShot(0, terminal, [term = QPointer<TerminalWidget>(terminal)]() {
        if (term) {
            if (QWidget *win = term->window()) win->activateWindow();
            term->setFocus(Qt::OtherFocusReason);
        }
    });
}

QPushButton *makeToastBtn(const QString &text, const QString &objName, QWidget *parent) {
    auto *btn = new QPushButton(text, parent);
    btn->setObjectName(objName);
    btn->setFocusPolicy(Qt::NoFocus);
    btn->setAutoDefault(false);
    btn->setDefault(false);
    btn->setCursor(Qt::PointingHandCursor);
    return btn;
}

} // namespace

PaneCommandOverlay::PaneCommandOverlay(TerminalWidget *terminal,
                                       GhosttyUnionWorkspace::WorkspaceRegistry *registry)
    : QObject(terminal), m_terminal(terminal) {
    const QString gold = QString::fromLatin1(GhosttyUnionTheme::kGoldHex);
    const QString cyan = QString::fromLatin1(GhosttyUnionTheme::kCyanHex);
    const QString red = QString::fromLatin1(GhosttyUnionTheme::kRedOrangeHex);

    m_easyCommandsButton = new QToolButton(m_terminal);
    m_easyCommandsButton->setObjectName(QStringLiteral("paneEasyCommandsButton"));
    m_easyCommandsButton->setFocusPolicy(Qt::NoFocus);
    m_easyCommandsButton->setAutoRaise(false);
    m_easyCommandsButton->setCursor(Qt::PointingHandCursor);
    m_easyCommandsButton->setFixedSize(kEasyButtonWidth, kEasyButtonHeight);
    m_easyCommandsButton->setIcon(GhosttyUnionTheme::makeSolarForgeMenuIcon(
        GhosttyUnionTheme::MenuIcon::SavedCommands, QColor(GhosttyUnionTheme::kGoldHex)));
    m_easyCommandsButton->setIconSize(QSize(13, 13));
    m_easyCommandsButton->setToolTip(
        Qt::convertFromPlainText(QStringLiteral("Easy Commands — Insert saved command")));
    m_easyCommandsButton->setStyleSheet(QStringLiteral(
        "QToolButton#paneEasyCommandsButton { background: rgba(24,22,31,210);"
        "  border: 1px solid rgba(255,211,0,75); border-radius: 5px; padding: 0px; }"
        "QToolButton#paneEasyCommandsButton:hover { background: rgba(42,38,52,240); border: 1px solid %1; }")
                                            .arg(gold));
    connect(m_easyCommandsButton, &QToolButton::clicked, this, &PaneCommandOverlay::openEasyCommandsMenu);

    m_rowSaveButton = new QToolButton(m_terminal);
    m_rowSaveButton->setObjectName(QStringLiteral("commandRowSaveButton"));
    m_rowSaveButton->setFocusPolicy(Qt::NoFocus);
    m_rowSaveButton->setAutoRaise(false);
    m_rowSaveButton->setCursor(Qt::PointingHandCursor);
    m_rowSaveButton->setFixedHeight(20);
    m_rowSaveButton->setText(QStringLiteral("+ Save"));
    m_rowSaveButton->setStyleSheet(QStringLiteral(
        "QToolButton#commandRowSaveButton { background: rgba(24,22,31,230); color: %1;"
        "  border: 1px solid rgba(255,211,0,120); border-radius: 4px; padding: 1px 7px;"
        "  font-size: 11px; font-weight: 600; }"
        "QToolButton#commandRowSaveButton:hover { background: rgba(48,44,60,245); border: 1px solid %1; }"
        "QToolButton#commandRowSaveButton[savedState=\"true\"] { color: %2;"
        "  border: 1px solid rgba(137,221,247,110); }")
                                       .arg(gold, cyan));
    m_rowSaveButton->hide();
    connect(m_rowSaveButton, &QToolButton::clicked, this, &PaneCommandOverlay::handleRowSaveClicked);

    m_suggestionToast = new QWidget(m_terminal);
    m_suggestionToast->setObjectName(QStringLiteral("commandSuggestionToast"));
    m_suggestionToast->setFocusPolicy(Qt::NoFocus);
    m_suggestionToast->setAttribute(Qt::WA_StyledBackground, true);
    m_suggestionToast->setStyleSheet(QStringLiteral(
        "QWidget#commandSuggestionToast { background: rgba(26,24,34,244); border: 1px solid %1; border-radius: 8px; }"
        "QLabel#suggestionToastHeading { color: %1; font-size: 10.5px; font-weight: 700; background: transparent; }"
        "QLabel#suggestionToastLabel { color: #F2F1F8; font-size: 12px; background: transparent; }"
        "QLabel#suggestionToastError { color: %2; font-size: 11px; background: transparent; }"
        "QPushButton#suggestionToastSaveButton { background: %1; color: #16151C; border: none;"
        "  border-radius: 5px; padding: 3px 10px; font-size: 11px; font-weight: 700; }"
        "QPushButton#suggestionToastDismissButton { background: #32303D; color: #D8D7E4;"
        "  border: 1px solid #4C4959; border-radius: 5px; padding: 3px 9px; font-size: 11px; }")
                                         .arg(gold, red));

    auto *toastCol = new QVBoxLayout(m_suggestionToast);
    toastCol->setContentsMargins(10, 7, 10, 7);
    toastCol->setSpacing(4);

    auto *heading = new QLabel(QStringLiteral("FREQUENT COMMAND"), m_suggestionToast);
    heading->setObjectName(QStringLiteral("suggestionToastHeading"));
    heading->setFocusPolicy(Qt::NoFocus);

    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(8);

    m_toastLabel = new QLabel(m_suggestionToast);
    m_toastLabel->setObjectName(QStringLiteral("suggestionToastLabel"));
    m_toastLabel->setTextFormat(Qt::PlainText);
    m_toastLabel->setFocusPolicy(Qt::NoFocus);
    m_toastLabel->setMaximumWidth(230);

    m_toastSaveBtn = makeToastBtn(QStringLiteral("Save"), QStringLiteral("suggestionToastSaveButton"), m_suggestionToast);
    m_toastDismissBtn = makeToastBtn(QStringLiteral("Dismiss"), QStringLiteral("suggestionToastDismissButton"), m_suggestionToast);

    row->addWidget(m_toastLabel, 1);
    row->addWidget(m_toastSaveBtn);
    row->addWidget(m_toastDismissBtn);

    m_toastErrorLabel = new QLabel(m_suggestionToast);
    m_toastErrorLabel->setObjectName(QStringLiteral("suggestionToastError"));
    m_toastErrorLabel->setTextFormat(Qt::PlainText);
    m_toastErrorLabel->setFocusPolicy(Qt::NoFocus);
    m_toastErrorLabel->setWordWrap(true);
    m_toastErrorLabel->hide();

    toastCol->addWidget(heading);
    toastCol->addLayout(row);
    toastCol->addWidget(m_toastErrorLabel);
    m_suggestionToast->hide();

    connect(m_toastSaveBtn, &QPushButton::clicked, this, &PaneCommandOverlay::handleSuggestionSaveClicked);
    connect(m_toastDismissBtn, &QPushButton::clicked, this, &PaneCommandOverlay::handleSuggestionDismissClicked);

    setWorkspaceRegistry(registry);
    syncGeometry();
}

void PaneCommandOverlay::setWorkspaceRegistry(GhosttyUnionWorkspace::WorkspaceRegistry *registry) {
    if (m_registry == registry) return;
    if (m_registry) disconnect(m_registry, nullptr, this, nullptr);
    m_registry = registry;
    if (m_registry) {
        connect(m_registry, &GhosttyUnionWorkspace::WorkspaceRegistry::documentChanged,
                this, &PaneCommandOverlay::onRegistryChanged);
    }
    onRegistryChanged();
}

void PaneCommandOverlay::syncGeometry() {
    if (!m_terminal) return;
    const int w = m_terminal->width();
    const int h = m_terminal->height();

    if (w < kMinPaneWidthForButton) {
        m_easyCommandsButton->hide();
    } else {
        m_easyCommandsButton->move(w - kScrollbarHitWidth - kEasyButtonWidth - 6, 4);
        m_easyCommandsButton->show();
        m_easyCommandsButton->raise();
    }

    if (m_rowSaveButton->isVisible() && m_hoveredMatch.has_value()) {
        const int cellH = std::max(1, m_terminal->cellSize().height());
        const int padY = m_terminal->activeViewportOffset().y();
        const int btnW = m_rowSaveButton->sizeHint().width();
        const int rowY = padY + static_cast<int>(m_hoveredMatch->viewportRow) * cellH;
        const int clampedY = std::clamp(rowY, 2, std::max(2, h - m_rowSaveButton->height() - 2));
        int btnX = std::max(4, w - kScrollbarHitWidth - btnW - 8);
        if (m_easyCommandsButton->isVisible() && clampedY < 4 + kEasyButtonHeight + 2) {
            btnX = std::max(4, m_easyCommandsButton->x() - btnW - 6);
        }
        m_rowSaveButton->resize(btnW, m_rowSaveButton->height());
        m_rowSaveButton->move(btnX, clampedY);
        m_rowSaveButton->raise();
    }

    if (m_suggestionToast->isVisible()) {
        m_suggestionToast->adjustSize();
        const int toastW = std::min(m_suggestionToast->sizeHint().width(), std::max(180, w - kScrollbarHitWidth - 16));
        const int toastH = m_suggestionToast->sizeHint().height();
        const int toastX = std::max(8, w - kScrollbarHitWidth - toastW - 8);
        const int cellH = std::max(1, m_terminal->cellSize().height());
        const int visibleRows = std::max(1, (h - m_terminal->activeViewportOffset().y() * 2) / cellH);
        const auto cursor = m_terminal->renderCursorForTesting();
        const bool cursorNearBottom =
            cursor.viewport_has_value && (static_cast<int>(cursor.viewport_y) >= visibleRows - 2);
        const int toastY = cursorNearBottom ? (4 + kEasyButtonHeight + 6) : std::max(8, h - toastH - 10);
        m_suggestionToast->setGeometry(toastX, toastY, toastW, toastH);
        m_suggestionToast->raise();
    }
}

void PaneCommandOverlay::hideRowSaveButton() {
    m_hoveredMatch.reset();
    m_rowSaveButton->hide();
}

void PaneCommandOverlay::updateHoverRow(std::optional<GhosttyUnionWorkspace::TrackedRowMatch> match,
                                        bool suppressOverlay) {
    if (suppressOverlay || !match.has_value() || !m_terminal ||
        m_terminal->width() < kMinPaneWidthForButton) {
        hideRowSaveButton();
        return;
    }
    m_hoveredMatch = std::move(match);
    refreshRowSaveState();
    m_rowSaveButton->show();
    syncGeometry();
}

void PaneCommandOverlay::showSuggestion(const QString &normalizedCommand) {
    const QString trimmed = normalizedCommand.trimmed();
    if (trimmed.isEmpty()) return;
    if (m_registry && m_terminal &&
        m_registry->isCommandSaved(trimmed, m_terminal->presetId(), m_terminal->paneLabel())) {
        return;
    }
    m_suggestedCommand = trimmed;
    const QFontMetrics fm(m_toastLabel->font());
    m_toastLabel->setText(fm.elidedText(trimmed, Qt::ElideMiddle, 220));
    m_toastLabel->setToolTip(Qt::convertFromPlainText(trimmed));
    m_toastErrorLabel->clear();
    m_toastErrorLabel->hide();
    m_suggestionToast->show();
    syncGeometry();
}

void PaneCommandOverlay::hideSuggestion() {
    m_suggestedCommand.clear();
    m_toastErrorLabel->clear();
    m_toastErrorLabel->hide();
    m_suggestionToast->hide();
}

void PaneCommandOverlay::openEasyCommandsMenu() {
    if (!m_terminal || !m_easyCommandsButton) return;
    auto *menu = new QMenu(m_terminal);
    menu->setObjectName(QStringLiteral("paneEasyCommandsMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    GhosttyUnionTheme::styleSolarForgeMenu(menu);

    const QColor gold(GhosttyUnionTheme::kGoldHex);
    const QColor cyan(GhosttyUnionTheme::kCyanHex);
    const QString lastCmd =
        (m_terminal->commandTracker() && m_registry)
            ? m_terminal->commandTracker()->lastTrackedCommand().trimmed()
            : QString();
    if (!lastCmd.isEmpty() &&
        !m_registry->isCommandSaved(lastCmd, m_terminal->presetId(), m_terminal->paneLabel())) {
        const QFontMetrics fm(menu->font());
        const QString elided = fm.elidedText(lastCmd, Qt::ElideMiddle, 220);
        QAction *saveLastAct = menu->addAction(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Bookmark, gold),
            escapeMenuMnemonic(QStringLiteral("Save Last Command — %1").arg(elided)));
        saveLastAct->setObjectName(QStringLiteral("easyCommandsSaveLastAction"));
        saveLastAct->setData(lastCmd);
        saveLastAct->setToolTip(Qt::convertFromPlainText(lastCmd));
        connect(saveLastAct, &QAction::triggered, this, [this, lastCmd]() {
            saveCommandToGlobal(lastCmd);
            restoreTerminalFocus(m_terminal);
        });
        menu->addSeparator();
    }

    const QList<GhosttyUnionWorkspace::SavedCommand> cmds =
        m_registry ? m_registry->applicableCommands(m_terminal->presetId(), m_terminal->paneLabel())
                   : QList<GhosttyUnionWorkspace::SavedCommand>{};

    if (cmds.isEmpty()) {
        QAction *emptyAct = menu->addAction(QStringLiteral("No saved commands for this pane"));
        emptyAct->setEnabled(false);
    } else {
        for (const auto &cmd : cmds) {
            const QString display =
                cmd.label.isEmpty() ? cmd.command : QStringLiteral("%1 — %2").arg(cmd.label, cmd.command);
            QAction *act = menu->addAction(
                GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::SavedCommands, gold),
                escapeMenuMnemonic(display));
            act->setData(cmd.command);
            act->setToolTip(Qt::convertFromPlainText(cmd.command));
            connect(act, &QAction::triggered, this, [this, cmdText = cmd.command]() {
                if (m_terminal) {
                    m_terminal->insertSavedCommand(cmdText);
                    restoreTerminalFocus(m_terminal);
                }
            });
        }
    }

    menu->addSeparator();
    QAction *manageAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Config, cyan),
        QStringLiteral("Manage Common Commands…"));
    manageAct->setObjectName(QStringLiteral("easyCommandsManageAction"));
    connect(manageAct, &QAction::triggered, this, [this]() {
        if (m_terminal) Q_EMIT m_terminal->manageSavedCommandsRequested();
    });

    const QPoint pos = m_easyCommandsButton->mapToGlobal(QPoint(0, m_easyCommandsButton->height() + 2));
    GhosttyUnionTheme::popupSolarForgeMenuAnimated(menu, pos);
}

void PaneCommandOverlay::onRegistryChanged() {
    refreshRowSaveState();
    if (!m_suggestedCommand.isEmpty() && m_registry && m_terminal &&
        m_registry->isCommandSaved(m_suggestedCommand, m_terminal->presetId(), m_terminal->paneLabel())) {
        hideSuggestion();
    }
}

void PaneCommandOverlay::refreshRowSaveState() {
    if (!m_hoveredMatch.has_value() || !m_terminal) return;
    const bool alreadySaved =
        m_registry && m_registry->isCommandSaved(
                          m_hoveredMatch->normalizedCommand, m_terminal->presetId(), m_terminal->paneLabel());
    m_rowSaveButton->setText(alreadySaved ? QStringLiteral("Saved") : QStringLiteral("+ Save"));
    m_rowSaveButton->setProperty("savedState", alreadySaved);
    m_rowSaveButton->setToolTip(Qt::convertFromPlainText(
        alreadySaved ? QStringLiteral("Already saved: %1").arg(m_hoveredMatch->normalizedCommand)
                     : QStringLiteral("Save to Common Commands: %1").arg(m_hoveredMatch->normalizedCommand)));
    m_rowSaveButton->style()->unpolish(m_rowSaveButton);
    m_rowSaveButton->style()->polish(m_rowSaveButton);
}

bool PaneCommandOverlay::saveCommandToGlobal(const QString &normalizedCommand, QString *errorOut) {
    if (errorOut) errorOut->clear();
    const QString trimmed = normalizedCommand.trimmed();
    if (trimmed.isEmpty() || !m_terminal || !m_registry) return false;
    if (m_registry->isCommandSaved(trimmed, m_terminal->presetId(), m_terminal->paneLabel())) {
        refreshRowSaveState();
        syncGeometry();
        return true;
    }
    GhosttyUnionWorkspace::SavedCommand cmd;
    cmd.command = trimmed;
    cmd.scope = GhosttyUnionWorkspace::CommandScope::Global;
    QString err;
    if (!m_registry->upsertCommand(cmd, &err)) {
        logSuggestionSaveFailed(QStringLiteral("store_write_failed"));
        const QString msg = err.isEmpty() ? QStringLiteral("Failed to save command.") : err;
        if (errorOut) *errorOut = msg;
        Q_EMIT m_terminal->commandInsertionBlocked(msg);
        return false;
    }
    refreshRowSaveState();
    syncGeometry();
    return true;
}

void PaneCommandOverlay::handleRowSaveClicked() {
    if (!m_hoveredMatch.has_value()) return;
    saveCommandToGlobal(m_hoveredMatch->normalizedCommand);
}

void PaneCommandOverlay::handleSuggestionSaveClicked() {
    if (m_suggestedCommand.isEmpty() || !m_terminal || !m_registry) return;
    QString err;
    if (!saveCommandToGlobal(m_suggestedCommand, &err)) {
        const QString msg = err.isEmpty() ? QStringLiteral("Failed to save command.") : err;
        m_toastErrorLabel->setText(msg);
        m_toastErrorLabel->show();
        syncGeometry();
        return;
    }
    hideSuggestion();
}

void PaneCommandOverlay::handleSuggestionDismissClicked() {
    if (m_terminal && m_terminal->commandTracker() && !m_suggestedCommand.isEmpty()) {
        m_terminal->commandTracker()->dismissSuggestion(m_suggestedCommand);
    }
    hideSuggestion();
}
