#include "WorkspaceTabStrip.h"

#include "Theme.h"
#include "WorkspaceModalTheme.h"

#include <QPainter>
#include <QSignalBlocker>
#include <QStyleOptionTab>
#include <QTextDocument>

#include <algorithm>

WorkspaceTabStrip::WorkspaceTabStrip(QWidget *parent)
    : QTabBar(parent) {
    setObjectName(QStringLiteral("workspaceTabStrip"));
    setMovable(true);
    setExpanding(false);
    setDrawBase(false);
    setDocumentMode(true);
    setUsesScrollButtons(true);
    setElideMode(Qt::ElideRight);
    setMouseTracking(true);
    setAccessibleName(QStringLiteral("Workspace Tabs"));
    setAccessibleDescription(QStringLiteral("Select tabs, drag to reorder, or use move buttons."));

    connect(this, &QTabBar::currentChanged, this, [this](int index) {
        if (index >= 0 && index < m_items.size()) {
            Q_EMIT tabSelected(index);
        }
    });
    connect(this, &QTabBar::tabMoved, this, [this](int from, int to) {
        if (from >= 0 && to >= 0 && from < m_items.size() && to < m_items.size() && from != to) {
            m_items.move(from, to);
            syncTabMetadata(from);
            syncTabMetadata(to);
            Q_EMIT tabReorderRequested(from, to);
        }
    });
}

QString WorkspaceTabStrip::resolveDisplayTitle(const TabItemView &item, int index) {
    const QString persisted = item.persistedTitle.trimmed();
    if (!persisted.isEmpty()) return persisted;
    const QString live = item.liveTitleHint.trimmed();
    if (!live.isEmpty()) return live;
    return QStringLiteral("Tab %1").arg(index + 1);
}

QString WorkspaceTabStrip::resolveTooltipText(const TabItemView &item, int index) {
    QString tip = resolveDisplayTitle(item, index);
    if (item.persistedTitle.trimmed().isEmpty() && !item.liveTitleHint.trimmed().isEmpty()) {
        tip += QStringLiteral("\nDynamic shell title (not saved statically)");
    }
    tip += QStringLiteral("\nPanes: %1").arg(std::max(1, item.paneCount));
    if (item.isStartupActive) {
        tip += QStringLiteral("\nStartup active tab");
    }
    return tip;
}

void WorkspaceTabStrip::syncTabMetadata(int index) {
    if (index < 0 || index >= m_items.size() || index >= count()) return;
    QString escaped = resolveDisplayTitle(m_items[index], index);
    escaped.replace(QLatin1Char('&'), QStringLiteral("&&"));
    setTabText(index, escaped);
    setTabToolTip(index, Qt::convertFromPlainText(resolveTooltipText(m_items[index], index)));
}

void WorkspaceTabStrip::setTabs(const QList<TabItemView> &items, int currentIndex) {
    const QSignalBlocker blocker(this);
    m_items = items;
    while (count() > m_items.size()) {
        removeTab(count() - 1);
    }
    for (int i = 0; i < m_items.size(); ++i) {
        if (i >= count()) {
            addTab(QString());
        }
        syncTabMetadata(i);
    }
    if (!m_items.isEmpty()) {
        setCurrentIndex(std::clamp(currentIndex, 0, static_cast<int>(m_items.size()) - 1));
    }
    updateGeometry();
    update();
}

void WorkspaceTabStrip::setStartupActiveIndex(int index) {
    for (int i = 0; i < m_items.size(); ++i) {
        m_items[i].isStartupActive = (i == index);
        syncTabMetadata(i);
    }
    update();
}

QString WorkspaceTabStrip::displayTitleAt(int index) const {
    if (index < 0 || index >= m_items.size()) return {};
    return resolveDisplayTitle(m_items[index], index);
}

int WorkspaceTabStrip::paneCountAt(int index) const {
    if (index < 0 || index >= m_items.size()) return 0;
    return m_items[index].paneCount;
}

bool WorkspaceTabStrip::isStartupActiveAt(int index) const {
    if (index < 0 || index >= m_items.size()) return false;
    return m_items[index].isStartupActive;
}

QSize WorkspaceTabStrip::tabSizeHint(int index) const {
    if (index < 0 || index >= m_items.size()) return QTabBar::tabSizeHint(index);
    const QString label = resolveDisplayTitle(m_items[index], index);
    const int textW = fontMetrics().horizontalAdvance(label);
    const int dotW = m_items[index].isStartupActive ? 14 : 0;
    const QFont badgeFont = GhosttyUnionWorkspace::makeScaledUiFont(font(), 0.85, 7.5, 9, true);
    const QFontMetrics badgeFm(badgeFont);
    const int badgeW = std::max(
        badgeFm.height() + 4,
        badgeFm.horizontalAdvance(QString::number(std::max(1, m_items[index].paneCount))) + 10);
    const int h = std::max(30, std::max(fontMetrics().height(), badgeFm.height()) + 12);
    const int w = std::clamp(textW + dotW + badgeW + 24, 92, 204);
    return {w, h};
}

QSize WorkspaceTabStrip::minimumTabSizeHint(int index) const {
    const QSize hint = tabSizeHint(index);
    return {std::min(76, hint.width()), hint.height()};
}

void WorkspaceTabStrip::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QColor gold(GhosttyUnionTheme::kGoldHex);
    const QColor cyan(GhosttyUnionTheme::kCyanHex);
    const QColor barBg(GhosttyUnionTheme::kChromeDeepHex);
    p.fillRect(rect(), barBg);

    const int cur = currentIndex();
    for (int i = 0; i < count() && i < m_items.size(); ++i) {
        const QRect r = tabRect(i);
        if (!r.isValid() || r.right() < 0 || r.left() > width()) continue;
        const bool selected = (i == cur);
        const QRectF card = QRectF(r).adjusted(1.5, 2.0, -1.5, -1.5);
        p.setPen(QPen(selected ? gold : QColor(GhosttyUnionTheme::kChromeBorderHex), selected ? 1.2 : 1.0));
        p.setBrush(selected ? QColor(QStringLiteral("#2B2836")) : QColor(QStringLiteral("#1B1A22")));
        p.drawRoundedRect(card, 6.0, 6.0);

        if (selected) {
            p.setPen(Qt::NoPen);
            p.setBrush(gold);
            p.drawRoundedRect(QRectF(card.left() + 6.0, card.top(), card.width() - 12.0, 2.2), 1.0, 1.0);
        }

        const TabItemView &item = m_items[i];
        qreal textLeft = card.left() + 8.0;
        if (item.isStartupActive) {
            p.setPen(Qt::NoPen);
            p.setBrush(cyan);
            p.drawEllipse(QPointF(textLeft + 3.5, card.center().y()), 3.5, 3.5);
            textLeft += 12.0;
        }

        const QString badgeText = QString::number(std::max(1, item.paneCount));
        const QFont badgeFont = GhosttyUnionWorkspace::makeScaledUiFont(font(), 0.85, 7.5, 9, true);
        const QFontMetrics badgeFm(badgeFont);
        const qreal badgeH = std::min(card.height() - 4.0, static_cast<qreal>(badgeFm.height() + 4));
        const qreal badgeW = std::max(badgeH, static_cast<qreal>(badgeFm.horizontalAdvance(badgeText) + 10));
        const QRectF badgeRect(card.right() - badgeW - 6.0, card.center().y() - badgeH * 0.5, badgeW, badgeH);
        p.setPen(Qt::NoPen);
        p.setBrush(selected ? QColor(255, 211, 0, 48) : QColor(QStringLiteral("#2E2B3A")));
        p.drawRoundedRect(badgeRect, badgeH * 0.5, badgeH * 0.5);
        p.setPen(selected ? gold : QColor(GhosttyUnionTheme::kDimTextHex));
        p.setFont(badgeFont);
        p.drawText(badgeRect, Qt::AlignCenter, badgeText);

        p.setFont(font());
        const bool isHint = item.persistedTitle.trimmed().isEmpty() && !item.liveTitleHint.trimmed().isEmpty();
        p.setPen(selected ? QColor(GhosttyUnionTheme::kChromeTextHex)
                          : (isHint ? QColor(QStringLiteral("#B5BAC9")) : QColor(QStringLiteral("#D9D8E4"))));
        const QRectF textRect(textLeft, card.top() + 1.0, std::max(8.0, badgeRect.left() - textLeft - 5.0),
                              card.height() - 2.0);
        const QString rawTitle = resolveDisplayTitle(item, i);
        const QString elided = fontMetrics().elidedText(rawTitle, Qt::ElideRight, static_cast<int>(textRect.width()));
        p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, elided);
    }
}
