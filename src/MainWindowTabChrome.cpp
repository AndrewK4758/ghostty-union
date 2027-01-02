#include "MainWindowTabChrome.h"
#include "ThemePalette.h"

#include <QAbstractAnimation>
#include <QCoreApplication>
#include <QEasingCurve>
#include <QFontMetrics>
#include <QImage>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QVariantAnimation>
#include <QWheelEvent>

#include <algorithm>
#include <functional>

SolarForgeTabCloseButton::SolarForgeTabCloseButton(QWidget *parent)
    : QAbstractButton(parent) {
    setObjectName(QStringLiteral("tabCloseButton"));
    setFixedSize(18, 18);
    setFocusPolicy(Qt::NoFocus);
    setCursor(Qt::PointingHandCursor);
    setToolTip(QStringLiteral("Close Tab"));
    setAttribute(Qt::WA_Hover, true);

    m_hoverAnim = new QVariantAnimation(this);
    m_hoverAnim->setDuration(120);
    m_hoverAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_hoverAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_hoverProgress = v.toReal();
        update();
    });
}

QSize SolarForgeTabCloseButton::sizeHint() const  { return {18, 18}; }

void SolarForgeTabCloseButton::enterEvent(QEnterEvent *event)  {
    m_hoverAnim->stop();
    m_hoverAnim->setStartValue(m_hoverProgress);
    m_hoverAnim->setEndValue(1.0);
    m_hoverAnim->start();
    QAbstractButton::enterEvent(event);
}

void SolarForgeTabCloseButton::leaveEvent(QEvent *event)  {
    m_hoverAnim->stop();
    m_hoverAnim->setStartValue(m_hoverProgress);
    m_hoverAnim->setEndValue(0.0);
    m_hoverAnim->start();
    QAbstractButton::leaveEvent(event);
}

void SolarForgeTabCloseButton::paintEvent(QPaintEvent * /*event*/)  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF pill = QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0);
    const qreal t = isDown() ? 1.0 : m_hoverProgress;

    // Always draw a subtle glass backing pill, transitioning to Solar Forge crimson on hover
    if (t > 0.01) {
        QLinearGradient bgGrad(pill.topLeft(), pill.bottomRight());
        if (isDown()) {
            bgGrad.setColorAt(0.0, QColor(0xC9, 0x2A, 0x2A, 235));
            bgGrad.setColorAt(1.0, QColor(0x9C, 0x1E, 0x24, 240));
        } else {
            bgGrad.setColorAt(0.0, QColor(0xFF, 0x5A, 0x1F, static_cast<int>(18 + 204 * t)));
            bgGrad.setColorAt(1.0, QColor(0xD6, 0x28, 0x28, static_cast<int>(16 + 210 * t)));
        }
        p.setBrush(bgGrad);
        p.setPen(QPen(QColor(255, 168, 96, static_cast<int>(28 + 142 * t)), 0.9));
    } else {
        p.setBrush(QColor(255, 255, 255, 16));
        p.setPen(QPen(QColor(255, 255, 255, 30), 0.8));
    }
    p.drawRoundedRect(pill, 5.0, 5.0);

    // Crisp always-visible antialiased vector "×"
    const QPointF c = pill.center();
    constexpr qreal half = 3.5;
    const QColor xCol(
        static_cast<int>(0xC8 + (0xFF - 0xC8) * t),
        static_cast<int>(0xCB + (0xFF - 0xCB) * t),
        static_cast<int>(0xDC + (0xFF - 0xDC) * t),
        static_cast<int>(225 + 30 * t));
    p.setPen(QPen(xCol, 1.55 + 0.25 * t, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(c.x() - half, c.y() - half), QPointF(c.x() + half, c.y() + half));
    p.drawLine(QPointF(c.x() + half, c.y() - half), QPointF(c.x() - half, c.y() + half));
}

AdaptiveTabBar::AdaptiveTabBar(QWidget *parent)
    : QTabBar(parent) {
    setElideMode(Qt::ElideMiddle);
    setMouseTracking(true);

    m_indicatorAnim = new QVariantAnimation(this);
    m_indicatorAnim->setDuration(190);
    m_indicatorAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_indicatorAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        const qreal t = v.toReal();
        m_indicatorLeft = m_animStartLeft + (m_animEndLeft - m_animStartLeft) * t;
        m_indicatorWidth = m_animStartWidth + (m_animEndWidth - m_animStartWidth) * t;
        update();
    });

    connect(this, &QTabBar::currentChanged, this, [this](int idx) {
        animateIndicatorToTab(idx);
    });
    connect(this, &QTabBar::tabMoved, this, [this](int, int) {
        alignCloseButtonsInsideTabs();
        snapIndicatorToCurrent();
    });
}

void AdaptiveTabBar::setOnTabContextMenu(std::function<void(int, const QPoint &)> cb) {
    m_onContextMenu = std::move(cb);
}

void AdaptiveTabBar::setOnTabDoubleClicked(std::function<void(int)> cb) {
    m_onDoubleClicked = std::move(cb);
}

void AdaptiveTabBar::refreshTabGeometry() {
    QEvent ev(QEvent::FontChange);
    QCoreApplication::sendEvent(this, &ev);
    updateGeometry();
    alignCloseButtonsInsideTabs();
    snapIndicatorToCurrent();
}

QSize AdaptiveTabBar::tabSizeHint(int index) const  {
    const QSize base = QTabBar::tabSizeHint(index);
    return {targetTabWidth(), std::max(32, base.height())};
}

QSize AdaptiveTabBar::minimumTabSizeHint(int index) const  {
    const QSize base = QTabBar::minimumTabSizeHint(index);
    return {std::min(kMinTabWidth, targetTabWidth()), std::max(32, base.height())};
}

void AdaptiveTabBar::tabInserted(int index)  {
    QTabBar::tabInserted(index);
    if (tabsClosable()) {
        installCloseButton(index);
    }
    updateGeometry();
    snapIndicatorToCurrent();
}

void AdaptiveTabBar::tabRemoved(int index)  {
    QTabBar::tabRemoved(index);
    updateGeometry();
    snapIndicatorToCurrent();
}

void AdaptiveTabBar::tabLayoutChange()  {
    QTabBar::tabLayoutChange();
    alignCloseButtonsInsideTabs();
    if (m_indicatorAnim->state() != QAbstractAnimation::Running) {
        snapIndicatorToCurrent();
    }
}

void AdaptiveTabBar::resizeEvent(QResizeEvent *event)  {
    QTabBar::resizeEvent(event);
    alignCloseButtonsInsideTabs();
    snapIndicatorToCurrent();
}

void AdaptiveTabBar::contextMenuEvent(QContextMenuEvent *event)  {
    const int idx = tabAt(event->pos());
    if (idx >= 0 && m_onContextMenu) {
        m_onContextMenu(idx, event->globalPos());
        event->accept();
        return;
    }
    QTabBar::contextMenuEvent(event);
}

void AdaptiveTabBar::mouseDoubleClickEvent(QMouseEvent *event)  {
    if (event->button() == Qt::LeftButton) {
        const int idx = tabAt(event->position().toPoint());
        if (idx >= 0 && m_onDoubleClicked) {
            m_onDoubleClicked(idx);
            event->accept();
            return;
        }
    }
    QTabBar::mouseDoubleClickEvent(event);
}

void AdaptiveTabBar::paintEvent(QPaintEvent *event)  {
    QTabBar::paintEvent(event);

    if (currentIndex() < 0 || m_indicatorWidth <= 4.0) {
        return;
    }
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const qreal inset = std::min(10.0, m_indicatorWidth * 0.12);
    const qreal x = m_indicatorLeft + inset;
    const qreal w = std::max(8.0, m_indicatorWidth - 2.0 * inset);

    // Warm Solar Forge upward ambient underglow inside the active tab
    const QRectF glowRect(m_indicatorLeft + 2.0, std::max(0.0, static_cast<qreal>(height()) - 14.0),
                          std::max(0.0, m_indicatorWidth - 4.0), 12.0);
    if (glowRect.width() > 2.0) {
        QLinearGradient glowGrad(glowRect.bottomLeft(), glowRect.topLeft());
        glowGrad.setColorAt(0.0, QColor(255, 211, 0, 42));
        glowGrad.setColorAt(0.55, QColor(255, 152, 0, 14));
        glowGrad.setColorAt(1.0, QColor(0, 0, 0, 0));
        p.fillRect(glowRect, glowGrad);
    }

    // Sliding glowing Solar Forge active indicator bar
    const QRectF barRect(x, static_cast<qreal>(height()) - 2.8, w, 2.8);
    QLinearGradient barGrad(barRect.topLeft(), barRect.topRight());
    barGrad.setColorAt(0.0, QColor(GhosttyUnionTheme::kGoldHex));
    barGrad.setColorAt(0.65, QColor(GhosttyUnionTheme::kAmberHex));
    barGrad.setColorAt(1.0, QColor(GhosttyUnionTheme::kRedOrangeHex));
    p.setPen(Qt::NoPen);
    p.setBrush(barGrad);
    p.drawRoundedRect(barRect, 1.4, 1.4);
}

void AdaptiveTabBar::installCloseButton(int index) {
    if (index < 0 || index >= count()) {
        return;
    }
    if (dynamic_cast<SolarForgeTabCloseButton *>(tabButton(index, QTabBar::RightSide))) {
        return;
    }
    if (qobject_cast<QAbstractButton *>(tabButton(index, QTabBar::LeftSide))) {
        setTabButton(index, QTabBar::LeftSide, nullptr);
    }
    auto *btn = new SolarForgeTabCloseButton(this);
    connect(btn, &QAbstractButton::clicked, this, [this, btn]() {
        for (int i = 0; i < count(); ++i) {
            if (tabButton(i, QTabBar::RightSide) == btn || tabButton(i, QTabBar::LeftSide) == btn) {
                Q_EMIT tabCloseRequested(i);
                return;
            }
        }
    });
    setTabButton(index, QTabBar::RightSide, btn);
    alignCloseButtonsInsideTabs();
}

void AdaptiveTabBar::alignCloseButtonsInsideTabs() {
    for (int i = 0; i < count(); ++i) {
        auto *btn = dynamic_cast<SolarForgeTabCloseButton *>(tabButton(i, QTabBar::RightSide));
        if (!btn) {
            continue;
        }
        const QRect r = tabRect(i);
        if (!r.isValid() || r.width() < btn->width() + 8) {
            continue;
        }
        const int visualRight = r.right() - 3;
        const int targetX = std::max(r.left() + 4, visualRight - 6 - btn->width() + 1);
        const int visualTop = r.top() + 3;
        const int visualH = std::max(btn->height(), r.height() - 5);
        const int targetY = visualTop + (visualH - btn->height()) / 2;
        btn->move(targetX, targetY);
        btn->raise();
    }
}

void AdaptiveTabBar::snapIndicatorToCurrent() {
    const int idx = currentIndex();
    if (idx < 0 || idx >= count()) {
        m_indicatorWidth = 0.0;
        return;
    }
    const QRect r = tabRect(idx);
    if (r.isValid()) {
        m_indicatorLeft = static_cast<qreal>(r.left());
        m_indicatorWidth = static_cast<qreal>(r.width());
        m_hasIndicator = true;
        update();
    }
}

void AdaptiveTabBar::animateIndicatorToTab(int idx) {
    if (idx < 0 || idx >= count()) {
        m_indicatorWidth = 0.0;
        update();
        return;
    }
    const QRect r = tabRect(idx);
    if (!r.isValid()) {
        return;
    }
    if (!m_hasIndicator || !isVisible()) {
        snapIndicatorToCurrent();
        return;
    }
    m_animStartLeft = m_indicatorLeft;
    m_animStartWidth = m_indicatorWidth;
    m_animEndLeft = static_cast<qreal>(r.left());
    m_animEndWidth = static_cast<qreal>(r.width());
    m_indicatorAnim->stop();
    m_indicatorAnim->setStartValue(0.0);
    m_indicatorAnim->setEndValue(1.0);
    m_indicatorAnim->start();
}

int AdaptiveTabBar::availableContainerWidth() const {
    const auto *tw = qobject_cast<const QTabWidget *>(parentWidget());
    if (!tw) {
        return width();
    }
    int avail = tw->width();
    if (const QWidget *rightCorner = tw->cornerWidget(Qt::TopRightCorner)) {
        avail -= std::max(rightCorner->width(), rightCorner->sizeHint().width());
    }
    if (const QWidget *leftCorner = tw->cornerWidget(Qt::TopLeftCorner)) {
        avail -= std::max(leftCorner->width(), leftCorner->sizeHint().width());
    }
    return std::max(0, avail - 4);
}

int AdaptiveTabBar::targetTabWidth() const {
    const int n = std::max(1, count());
    const int avail = availableContainerWidth();
    if (avail <= 0) {
        return kPreferredTabWidth;
    }
    const int floorW = std::min(kMinTabWidth, avail);
    return std::clamp(avail / n, floorW, kPreferredTabWidth);
}

TerminalTabWidget::TerminalTabWidget(QWidget *parent)
    : QTabWidget(parent)
    , m_adaptiveTabBar(new AdaptiveTabBar(this)) {
    setTabBar(m_adaptiveTabBar);
}

AdaptiveTabBar *TerminalTabWidget::adaptiveTabBar() const { return m_adaptiveTabBar; }

void TerminalTabWidget::resizeEvent(QResizeEvent *event)  {
    if (m_adaptiveTabBar) {
        m_adaptiveTabBar->refreshTabGeometry();
    }
    QTabWidget::resizeEvent(event);
}

QPixmap createFrostedBackdrop(const QPixmap &source) {
    if (source.isNull()) {
        return {};
    }
    const QSize smallSize(std::max(1, source.width() / 4), std::max(1, source.height() / 4));
    QImage img = source.toImage()
                     .scaled(smallSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                     .convertToFormat(QImage::Format_ARGB32);
    const int w = img.width();
    const int h = img.height();
    if (w < 2 || h < 2) {
        return QPixmap::fromImage(img);
    }

    constexpr int radius = 3;
    constexpr int kernel = 2 * radius + 1;
    std::vector<QRgb> tmp(static_cast<size_t>(w) * static_cast<size_t>(h));

    for (int pass = 0; pass < 2; ++pass) {
        // Horizontal pass
        for (int y = 0; y < h; ++y) {
            const auto *row = reinterpret_cast<const QRgb *>(img.constScanLine(y));
            QRgb *dstRow = tmp.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
            int rSum = 0;
            int gSum = 0;
            int bSum = 0;
            for (int k = -radius; k <= radius; ++k) {
                const QRgb px = row[std::clamp(k, 0, w - 1)];
                rSum += qRed(px);
                gSum += qGreen(px);
                bSum += qBlue(px);
            }
            for (int x = 0; x < w; ++x) {
                dstRow[x] = qRgb(rSum / kernel, gSum / kernel, bSum / kernel);
                const QRgb sub = row[std::clamp(x - radius, 0, w - 1)];
                const QRgb add = row[std::clamp(x + radius + 1, 0, w - 1)];
                rSum += qRed(add) - qRed(sub);
                gSum += qGreen(add) - qGreen(sub);
                bSum += qBlue(add) - qBlue(sub);
            }
        }
        // Vertical pass
        for (int x = 0; x < w; ++x) {
            int rSum = 0;
            int gSum = 0;
            int bSum = 0;
            for (int k = -radius; k <= radius; ++k) {
                const QRgb px = tmp[static_cast<size_t>(std::clamp(k, 0, h - 1)) * static_cast<size_t>(w) +
                                    static_cast<size_t>(x)];
                rSum += qRed(px);
                gSum += qGreen(px);
                bSum += qBlue(px);
            }
            for (int y = 0; y < h; ++y) {
                reinterpret_cast<QRgb *>(img.scanLine(y))[x] = qRgb(rSum / kernel, gSum / kernel, bSum / kernel);
                const QRgb sub = tmp[static_cast<size_t>(std::clamp(y - radius, 0, h - 1)) * static_cast<size_t>(w) +
                                     static_cast<size_t>(x)];
                const QRgb add = tmp[static_cast<size_t>(std::clamp(y + radius + 1, 0, h - 1)) * static_cast<size_t>(w) +
                                     static_cast<size_t>(x)];
                rSum += qRed(add) - qRed(sub);
                gSum += qGreen(add) - qGreen(sub);
                bSum += qBlue(add) - qBlue(sub);
            }
        }
    }
    return QPixmap::fromImage(img);
}

