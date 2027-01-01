#include "CommandPaletteOverlay.h"

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QVBoxLayout>

#include <algorithm>

namespace {

int scoreText(const QString &needle, const QString &haystack) {
    if (needle.isEmpty()) {
        return 0;
    }
    const QString h = haystack.toLower();
    if (h.isEmpty()) {
        return -1;
    }
    if (h == needle) {
        return 1000;
    }
    if (h.startsWith(needle)) {
        return 800 - std::min(h.size(), qsizetype{200});
    }
    const qsizetype pos = h.indexOf(needle);
    if (pos >= 0) {
        const bool wordBoundary = (pos == 0 || !h.at(pos - 1).isLetterOrNumber());
        return (wordBoundary ? 600 : 450) - static_cast<int>(std::min<qsizetype>(pos, 200));
    }
    // Ordered fuzzy subsequence match.
    qsizetype hi = 0;
    int score = 120;
    int consecutive = 0;
    for (qsizetype ni = 0; ni < needle.size(); ++ni) {
        const QChar ch = needle.at(ni);
        const qsizetype found = h.indexOf(ch, hi);
        if (found < 0) {
            return -1;
        }
        if (found == hi) {
            ++consecutive;
            score += 12 + consecutive * 4;
        } else {
            consecutive = 0;
            score -= static_cast<int>(std::min<qsizetype>(found - hi, 10));
        }
        hi = found + 1;
    }
    return std::max(1, score);
}

QWidget *buildPaletteRowWidget(const CommandPaletteItem &item) {
    auto *row = new QWidget();
    auto *lay = new QHBoxLayout(row);
    lay->setContentsMargins(10, 6, 10, 6);
    lay->setSpacing(10);

    auto *cat = new QLabel(item.category, row);
    cat->setStyleSheet(QStringLiteral(
        "background: rgba(255, 211, 0, 26);"
        "color: #FFD300;"
        "border: 1px solid rgba(255, 211, 0, 72);"
        "border-radius: 4px;"
        "padding: 1px 6px;"
        "font-size: 10px;"
        "font-weight: 600;"));
    cat->setFixedHeight(19);
    lay->addWidget(cat);

    auto *textCol = new QVBoxLayout();
    textCol->setContentsMargins(0, 0, 0, 0);
    textCol->setSpacing(1);
    auto *title = new QLabel(item.title, row);
    title->setStyleSheet(QStringLiteral("color: #F1F0F6; font-size: 12px; font-weight: 600;"));
    textCol->addWidget(title);
    if (!item.subtitle.isEmpty()) {
        auto *sub = new QLabel(item.subtitle, row);
        sub->setStyleSheet(QStringLiteral("color: #9EA3B0; font-size: 10px;"));
        textCol->addWidget(sub);
    }
    lay->addLayout(textCol, 1);

    if (!item.shortcutHint.isEmpty()) {
        auto *hint = new QLabel(item.shortcutHint, row);
        hint->setStyleSheet(QStringLiteral(
            "color: #89DDF7;"
            "background: rgba(137, 221, 247, 20);"
            "border: 1px solid rgba(137, 221, 247, 65);"
            "border-radius: 4px;"
            "padding: 1px 6px;"
            "font-size: 10px;"));
        lay->addWidget(hint);
    }
    return row;
}

} // namespace

int scoreCommandPaletteMatch(const QString &query, const CommandPaletteItem &item) {
    const QString q = query.trimmed().toLower();
    if (q.isEmpty()) {
        return 0;
    }
    int best = std::max(scoreText(q, item.title), -1);
    const int catScore = scoreText(q, item.category);
    if (catScore >= 0) {
        best = std::max(best, catScore - 180);
    }
    const int subScore = scoreText(q, item.subtitle);
    if (subScore >= 0) {
        best = std::max(best, subScore - 140);
    }
    for (const QString &kw : item.keywords) {
        const int ks = scoreText(q, kw);
        if (ks >= 0) {
            best = std::max(best, ks - 80);
        }
    }
    // Also support multi-token queries (e.g. "theme ollie").
    const QStringList tokens = q.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (tokens.size() > 1) {
        const QString combined = item.category + QLatin1Char(' ') + item.title + QLatin1Char(' ') +
                                 item.subtitle + QLatin1Char(' ') + item.keywords.join(QLatin1Char(' '));
        int total = 0;
        bool allHit = true;
        for (const QString &tok : tokens) {
            const int ts = scoreText(tok, combined);
            if (ts < 0) {
                allHit = false;
                break;
            }
            total += ts;
        }
        if (allHit) {
            best = std::max(best, total / static_cast<int>(tokens.size()));
        }
    }
    return best;
}

CommandPaletteOverlay::CommandPaletteOverlay(QWidget *parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("commandPaletteOverlay"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(QStringLiteral("QWidget#commandPaletteOverlay { background: rgba(12, 11, 15, 165); }"));

    m_card = new QFrame(this);
    m_card->setObjectName(QStringLiteral("commandPaletteCard"));
    m_card->setStyleSheet(QStringLiteral(
        "QFrame#commandPaletteCard {"
        "  background: #1B1A20;"
        "  border: 1px solid #3E3B36;"
        "  border-radius: 10px;"
        "}"
        "QLineEdit#commandPaletteInput {"
        "  background: #151419;"
        "  color: #F1F0F6;"
        "  border: 1px solid #383530;"
        "  border-radius: 6px;"
        "  padding: 8px 12px;"
        "  font-size: 13px;"
        "  selection-background-color: #332d22;"
        "}"
        "QLineEdit#commandPaletteInput:focus { border-color: #FFD300; }"
        "QListWidget#commandPaletteList {"
        "  background: transparent;"
        "  border: none;"
        "  outline: none;"
        "}"
        "QListWidget#commandPaletteList::item {"
        "  border-radius: 6px;"
        "  margin: 1px 0;"
        "}"
        "QListWidget#commandPaletteList::item:selected {"
        "  background: rgba(255, 211, 0, 36);"
        "  border: 1px solid rgba(255, 211, 0, 110);"
        "}"
        "QListWidget#commandPaletteList::item:hover {"
        "  background: rgba(255, 255, 255, 14);"
        "}"));

    auto *cardLay = new QVBoxLayout(m_card);
    cardLay->setContentsMargins(12, 12, 12, 10);
    cardLay->setSpacing(8);

    m_input = new QLineEdit(m_card);
    m_input->setObjectName(QStringLiteral("commandPaletteInput"));
    m_input->setPlaceholderText(
        QStringLiteral("Type a command, tab, workspace, theme, or saved command\u2026"));
    m_input->installEventFilter(this);
    cardLay->addWidget(m_input);

    m_list = new QListWidget(m_card);
    m_list->setObjectName(QStringLiteral("commandPaletteList"));
    m_list->setUniformItemSizes(false);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->installEventFilter(this);
    cardLay->addWidget(m_list, 1);

    connect(m_input, &QLineEdit::textChanged, this, [this](const QString &text) {
        rebuildFilteredList(text);
    });
    connect(m_list, &QListWidget::itemActivated, this, [this](QListWidgetItem *) {
        activateSelectedRow();
    });
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem *) {
        activateSelectedRow();
    });

    hide();
}

void CommandPaletteOverlay::present(const QList<CommandPaletteItem> &items) {
    m_allItems = items;
    if (QWidget *pw = parentWidget()) {
        setGeometry(pw->rect());
    }
    positionCard();
    {
        const QSignalBlocker blocker(m_input);
        m_input->clear();
    }
    rebuildFilteredList({});
    raise();
    show();
    m_input->setFocus(Qt::ShortcutFocusReason);
}

void CommandPaletteOverlay::dismiss() {
    if (!isVisible()) {
        return;
    }
    hide();
    m_allItems.clear();
    m_filteredIndices.clear();
    m_list->clear();
    Q_EMIT closed();
}

void CommandPaletteOverlay::setFilterText(const QString &text) {
    m_input->setText(text);
}

int CommandPaletteOverlay::visibleItemCount() const {
    return m_list ? m_list->count() : 0;
}

void CommandPaletteOverlay::rebuildFilteredList(const QString &query) {
    struct Scored {
        int index;
        int score;
    };
    QList<Scored> matches;
    matches.reserve(m_allItems.size());
    for (int i = 0; i < m_allItems.size(); ++i) {
        const int s = scoreCommandPaletteMatch(query, m_allItems.at(i));
        if (s >= 0) {
            matches.append(Scored{i, s});
        }
    }
    if (!query.trimmed().isEmpty()) {
        std::stable_sort(matches.begin(), matches.end(), [](const Scored &a, const Scored &b) {
            return a.score > b.score;
        });
    }

    m_list->clear();
    m_filteredIndices.clear();
    m_filteredIndices.reserve(matches.size());
    for (const Scored &m : matches) {
        m_filteredIndices.append(m.index);
        const auto &entry = m_allItems.at(m.index);
        auto *listItem = new QListWidgetItem(m_list);
        QWidget *row = buildPaletteRowWidget(entry);
        row->adjustSize();
        listItem->setSizeHint(QSize(std::max(100, m_list->width() - 12), std::max(38, row->sizeHint().height())));
        m_list->addItem(listItem);
        m_list->setItemWidget(listItem, row);
    }
    if (m_list->count() > 0) {
        m_list->setCurrentRow(0);
    }
}

void CommandPaletteOverlay::activateSelectedRow() {
    const int row = m_list->currentRow();
    if (row < 0 || row >= m_filteredIndices.size()) {
        return;
    }
    const int idx = m_filteredIndices.at(row);
    if (idx < 0 || idx >= m_allItems.size()) {
        return;
    }
    auto cb = m_allItems.at(idx).callback;
    dismiss();
    if (cb) {
        cb();
    }
}

void CommandPaletteOverlay::positionCard() {
    if (!m_card) {
        return;
    }
    const int cardW = std::clamp(width() - 48, 320, 620);
    const int cardH = std::clamp(height() - 120, 220, 420);
    const int x = (width() - cardW) / 2;
    const int y = std::max(28, height() / 10);
    m_card->setGeometry(x, y, cardW, cardH);
}

void CommandPaletteOverlay::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    positionCard();
}

void CommandPaletteOverlay::mousePressEvent(QMouseEvent *event) {
    if (m_card && !m_card->geometry().contains(event->pos())) {
        dismiss();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

bool CommandPaletteOverlay::eventFilter(QObject *watched, QEvent *event) {
    if ((watched == m_input || watched == m_list) && event && event->type() == QEvent::KeyPress) {
        const auto *ke = static_cast<const QKeyEvent *>(event);
        if (ke->key() == Qt::Key_Escape) {
            dismiss();
            return true;
        }
        if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
            activateSelectedRow();
            return true;
        }
        if (watched == m_input && m_list->count() > 0) {
            const int cur = m_list->currentRow();
            if (ke->key() == Qt::Key_Down) {
                m_list->setCurrentRow(std::min(m_list->count() - 1, cur + 1));
                return true;
            }
            if (ke->key() == Qt::Key_Up) {
                m_list->setCurrentRow(std::max(0, cur - 1));
                return true;
            }
            if (ke->key() == Qt::Key_PageDown) {
                m_list->setCurrentRow(std::min(m_list->count() - 1, cur + 6));
                return true;
            }
            if (ke->key() == Qt::Key_PageUp) {
                m_list->setCurrentRow(std::max(0, cur - 6));
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}
