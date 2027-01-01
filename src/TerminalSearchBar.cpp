#include "TerminalSearchBar.h"

#include "Theme.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>

TerminalSearchBar::TerminalSearchBar(QWidget *parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("terminalSearchBar"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(QStringLiteral(
        "QWidget#terminalSearchBar {"
        "  background: rgba(27, 26, 32, 245);"
        "  border: 1px solid #3E3B36;"
        "  border-radius: 8px;"
        "}"
        "QLineEdit#terminalSearchInput {"
        "  background: #151419;"
        "  color: #F1F0F6;"
        "  border: 1px solid #383530;"
        "  border-radius: 5px;"
        "  padding: 3px 8px;"
        "  selection-background-color: #332d22;"
        "}"
        "QLineEdit#terminalSearchInput:focus {"
        "  border-color: #FFD300;"
        "}"
        "QLabel#terminalSearchCount {"
        "  color: #9EA3B0;"
        "  font-size: 11px;"
        "  padding: 0 4px;"
        "}"
        "QPushButton {"
        "  background: #24222B;"
        "  color: #E8E2D5;"
        "  border: 1px solid #383530;"
        "  border-radius: 4px;"
        "  padding: 2px 6px;"
        "  min-width: 22px;"
        "  min-height: 22px;"
        "}"
        "QPushButton:hover {"
        "  border-color: #FFD300;"
        "}"
        "QPushButton:checked {"
        "  background: rgba(255, 211, 0, 42);"
        "  color: #FFD300;"
        "  border-color: #FFD300;"
        "}"));

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(4);

    m_input = new QLineEdit(this);
    m_input->setObjectName(QStringLiteral("terminalSearchInput"));
    m_input->setPlaceholderText(QStringLiteral("Find in scrollback\u2026"));
    m_input->setMinimumWidth(190);
    m_input->installEventFilter(this);
    layout->addWidget(m_input, 1);

    m_countLabel = new QLabel(QStringLiteral("0/0"), this);
    m_countLabel->setObjectName(QStringLiteral("terminalSearchCount"));
    m_countLabel->setAlignment(Qt::AlignCenter);
    m_countLabel->setMinimumWidth(42);
    layout->addWidget(m_countLabel);

    m_caseBtn = new QPushButton(QStringLiteral("Aa"), this);
    m_caseBtn->setObjectName(QStringLiteral("terminalSearchCaseBtn"));
    m_caseBtn->setCheckable(true);
    m_caseBtn->setToolTip(QStringLiteral("Match case"));
    m_caseBtn->setFocusPolicy(Qt::NoFocus);
    layout->addWidget(m_caseBtn);

    m_regexBtn = new QPushButton(QStringLiteral(".*"), this);
    m_regexBtn->setObjectName(QStringLiteral("terminalSearchRegexBtn"));
    m_regexBtn->setCheckable(true);
    m_regexBtn->setToolTip(QStringLiteral("Regular expression"));
    m_regexBtn->setFocusPolicy(Qt::NoFocus);
    layout->addWidget(m_regexBtn);

    m_olderBtn = new QPushButton(QStringLiteral("\u2191"), this);
    m_olderBtn->setObjectName(QStringLiteral("terminalSearchPrevBtn"));
    m_olderBtn->setToolTip(QStringLiteral("Previous match (older) — Enter"));
    m_olderBtn->setFocusPolicy(Qt::NoFocus);
    layout->addWidget(m_olderBtn);

    m_newerBtn = new QPushButton(QStringLiteral("\u2193"), this);
    m_newerBtn->setObjectName(QStringLiteral("terminalSearchNextBtn"));
    m_newerBtn->setToolTip(QStringLiteral("Next match (newer) — Shift+Enter"));
    m_newerBtn->setFocusPolicy(Qt::NoFocus);
    layout->addWidget(m_newerBtn);

    m_closeBtn = new QPushButton(QStringLiteral("\u00D7"), this);
    m_closeBtn->setObjectName(QStringLiteral("terminalSearchCloseBtn"));
    m_closeBtn->setToolTip(QStringLiteral("Close search (Escape)"));
    m_closeBtn->setFocusPolicy(Qt::NoFocus);
    layout->addWidget(m_closeBtn);

    connect(m_input, &QLineEdit::textChanged, this, [this]() { emitQueryChanged(); });
    connect(m_caseBtn, &QPushButton::toggled, this, [this]() { emitQueryChanged(); });
    connect(m_regexBtn, &QPushButton::toggled, this, [this]() { emitQueryChanged(); });
    connect(m_olderBtn, &QPushButton::clicked, this, &TerminalSearchBar::findOlderRequested);
    connect(m_newerBtn, &QPushButton::clicked, this, &TerminalSearchBar::findNewerRequested);
    connect(m_closeBtn, &QPushButton::clicked, this, &TerminalSearchBar::closed);

    adjustSize();
    hide();
}

void TerminalSearchBar::focusInputAndSelectAll() {
    m_input->setFocus(Qt::ShortcutFocusReason);
    m_input->selectAll();
}

void TerminalSearchBar::setQueryText(const QString &text, bool emitSignal) {
    if (!emitSignal) {
        const QSignalBlocker blocker(m_input);
        m_input->setText(text);
        return;
    }
    m_input->setText(text);
}

QString TerminalSearchBar::queryText() const {
    return m_input ? m_input->text() : QString();
}

bool TerminalSearchBar::isCaseSensitive() const {
    return m_caseBtn && m_caseBtn->isChecked();
}

bool TerminalSearchBar::isRegex() const {
    return m_regexBtn && m_regexBtn->isChecked();
}

void TerminalSearchBar::setOptions(bool caseSensitive, bool regex, bool emitSignal) {
    if (!emitSignal) {
        const QSignalBlocker b1(m_caseBtn);
        const QSignalBlocker b2(m_regexBtn);
        m_caseBtn->setChecked(caseSensitive);
        m_regexBtn->setChecked(regex);
        return;
    }
    m_caseBtn->setChecked(caseSensitive);
    m_regexBtn->setChecked(regex);
}

void TerminalSearchBar::setMatchStatus(int selectedIndexZeroBased, int totalMatches, bool invalidRegex) {
    if (!m_countLabel) {
        return;
    }
    if (invalidRegex) {
        m_countLabel->setText(QStringLiteral("Invalid regex"));
        m_countLabel->setStyleSheet(QStringLiteral("color: #FF5370; font-size: 11px; padding: 0 4px;"));
        return;
    }
    m_countLabel->setStyleSheet(QStringLiteral("color: #9EA3B0; font-size: 11px; padding: 0 4px;"));
    if (totalMatches <= 0 || selectedIndexZeroBased < 0) {
        m_countLabel->setText(QStringLiteral("0/%1").arg(std::max(0, totalMatches)));
        return;
    }
    m_countLabel->setText(QStringLiteral("%1/%2").arg(selectedIndexZeroBased + 1).arg(totalMatches));
}

bool TerminalSearchBar::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_input && event && event->type() == QEvent::KeyPress) {
        const auto *ke = static_cast<const QKeyEvent *>(event);
        if (ke->key() == Qt::Key_Escape) {
            Q_EMIT closed();
            return true;
        }
        if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
            if (ke->modifiers() & Qt::ShiftModifier) {
                Q_EMIT findNewerRequested();
            } else {
                Q_EMIT findOlderRequested();
            }
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void TerminalSearchBar::emitQueryChanged() {
    Q_EMIT queryChanged(queryText(), isCaseSensitive(), isRegex());
}
