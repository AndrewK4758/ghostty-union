#include "MainWindow.h"
#include "LeasedCloseModal.h"
#include "MobileHandoffController.h"
#include "MobilePairDialog.h"
#include "AppConfigWatcher.h"
#include "CommandPaletteOverlay.h"
#include "ConfigBannerWidget.h"
#include "ConfigHelpContent.h"
#include "ConfigHelpWidget.h"
#include "ContextMenuBuilder.h"
#include "GhosttyThemeLoader.h"
#include "PaneHistory.h"
#include "SavedCommandsDialog.h"
#include "ShellLauncher.h"
#include "ShellProfile.h"
#include "StatsBarWidget.h"
#include "SystemTrayController.h"
#include "TerminalLinkLauncher.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "Theme.h"
#include "WorkspaceModel.h"
#include "WorkspaceRegistry.h"
#include "WorkspaceSetupDialog.h"
#include "WorkspaceStore.h"

#include <QAbstractButton>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QEasingCurve>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRadialGradient>
#include <QResizeEvent> // IWYU pragma: keep
#include <QScrollBar>
#include <QShowEvent>
#include <QSplitter>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTextEdit>
#include <QTextStream>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QUuid>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <vector>

#if defined(Q_OS_WIN)
#include <windows.h>
#endif

namespace {

class SolarForgeTabCloseButton final : public QAbstractButton {
public:
    explicit SolarForgeTabCloseButton(QWidget *parent = nullptr)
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

    [[nodiscard]] QSize sizeHint() const override { return {18, 18}; }

protected:
    void enterEvent(QEnterEvent *event) override {
        m_hoverAnim->stop();
        m_hoverAnim->setStartValue(m_hoverProgress);
        m_hoverAnim->setEndValue(1.0);
        m_hoverAnim->start();
        QAbstractButton::enterEvent(event);
    }

    void leaveEvent(QEvent *event) override {
        m_hoverAnim->stop();
        m_hoverAnim->setStartValue(m_hoverProgress);
        m_hoverAnim->setEndValue(0.0);
        m_hoverAnim->start();
        QAbstractButton::leaveEvent(event);
    }

    void paintEvent(QPaintEvent * /*event*/) override {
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

private:
    QVariantAnimation *m_hoverAnim = nullptr;
    qreal m_hoverProgress = 0.0;
};

class AdaptiveTabBar final : public QTabBar {
public:
    static constexpr int kPreferredTabWidth = 200;
    static constexpr int kMinTabWidth = 90;

    explicit AdaptiveTabBar(QWidget *parent = nullptr)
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

    void setOnTabContextMenu(std::function<void(int, const QPoint &)> cb) {
        m_onContextMenu = std::move(cb);
    }

    void setOnTabDoubleClicked(std::function<void(int)> cb) {
        m_onDoubleClicked = std::move(cb);
    }

    void refreshTabGeometry() {
        QEvent ev(QEvent::FontChange);
        QCoreApplication::sendEvent(this, &ev);
        updateGeometry();
        alignCloseButtonsInsideTabs();
        snapIndicatorToCurrent();
    }

protected:
    [[nodiscard]] QSize tabSizeHint(int index) const override {
        const QSize base = QTabBar::tabSizeHint(index);
        return {targetTabWidth(), std::max(32, base.height())};
    }

    [[nodiscard]] QSize minimumTabSizeHint(int index) const override {
        const QSize base = QTabBar::minimumTabSizeHint(index);
        return {std::min(kMinTabWidth, targetTabWidth()), std::max(32, base.height())};
    }

    void tabInserted(int index) override {
        QTabBar::tabInserted(index);
        if (tabsClosable()) {
            installCloseButton(index);
        }
        updateGeometry();
        snapIndicatorToCurrent();
    }

    void tabRemoved(int index) override {
        QTabBar::tabRemoved(index);
        updateGeometry();
        snapIndicatorToCurrent();
    }

    void tabLayoutChange() override {
        QTabBar::tabLayoutChange();
        alignCloseButtonsInsideTabs();
        if (m_indicatorAnim->state() != QAbstractAnimation::Running) {
            snapIndicatorToCurrent();
        }
    }

    void resizeEvent(QResizeEvent *event) override {
        QTabBar::resizeEvent(event);
        alignCloseButtonsInsideTabs();
        snapIndicatorToCurrent();
    }

    void contextMenuEvent(QContextMenuEvent *event) override {
        const int idx = tabAt(event->pos());
        if (idx >= 0 && m_onContextMenu) {
            m_onContextMenu(idx, event->globalPos());
            event->accept();
            return;
        }
        QTabBar::contextMenuEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override {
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

    void paintEvent(QPaintEvent *event) override {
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

private:
    void installCloseButton(int index) {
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

    void alignCloseButtonsInsideTabs() {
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

    void snapIndicatorToCurrent() {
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

    void animateIndicatorToTab(int idx) {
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

    [[nodiscard]] int availableContainerWidth() const {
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

    [[nodiscard]] int targetTabWidth() const {
        const int n = std::max(1, count());
        const int avail = availableContainerWidth();
        if (avail <= 0) {
            return kPreferredTabWidth;
        }
        const int floorW = std::min(kMinTabWidth, avail);
        return std::clamp(avail / n, floorW, kPreferredTabWidth);
    }

    QVariantAnimation *m_indicatorAnim = nullptr;
    bool m_hasIndicator = false;
    qreal m_indicatorLeft = 0.0;
    qreal m_indicatorWidth = 0.0;
    qreal m_animStartLeft = 0.0;
    qreal m_animStartWidth = 0.0;
    qreal m_animEndLeft = 0.0;
    qreal m_animEndWidth = 0.0;
    std::function<void(int, const QPoint &)> m_onContextMenu;
    std::function<void(int)> m_onDoubleClicked;
};

class TerminalTabWidget final : public QTabWidget {
public:
    explicit TerminalTabWidget(QWidget *parent = nullptr)
        : QTabWidget(parent)
        , m_adaptiveTabBar(new AdaptiveTabBar(this)) {
        setTabBar(m_adaptiveTabBar);
    }

    [[nodiscard]] AdaptiveTabBar *adaptiveTabBar() const { return m_adaptiveTabBar; }

protected:
    void resizeEvent(QResizeEvent *event) override {
        if (m_adaptiveTabBar) {
            m_adaptiveTabBar->refreshTabGeometry();
        }
        QTabWidget::resizeEvent(event);
    }

private:
    AdaptiveTabBar *m_adaptiveTabBar = nullptr;
};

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

class ModalEmblemBadge final : public QWidget {
public:
    explicit ModalEmblemBadge(QWidget *parent = nullptr)
        : QWidget(parent) {
        setFixedSize(56, 56);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

    void setDangerMode(bool closingWindow) {
        if (m_closingWindow != closingWindow) {
            m_closingWindow = closingWindow;
            update();
        }
    }

protected:
    void paintEvent(QPaintEvent * /*event*/) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const QPointF center(width() * 0.5, height() * 0.5);
        const QColor primaryAccent = m_closingWindow
                                         ? QColor(GhosttyUnionTheme::kRedOrangeHex)
                                         : QColor(GhosttyUnionTheme::kAmberHex);
        const QColor secondaryAccent(GhosttyUnionTheme::kGoldHex);

        // Soft outer luminous halo
        QRadialGradient halo(center, 27.0);
        QColor haloInner = primaryAccent;
        haloInner.setAlpha(68);
        QColor haloMid = primaryAccent;
        haloMid.setAlpha(20);
        halo.setColorAt(0.0, haloInner);
        halo.setColorAt(0.68, haloMid);
        halo.setColorAt(1.0, QColor(0, 0, 0, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(halo);
        p.drawEllipse(center, 27.0, 27.0);

        // Medallion surface with luminous gradient ring
        const QRectF medallion(center.x() - 21.0, center.y() - 21.0, 42.0, 42.0);
        QLinearGradient fillGrad(medallion.topLeft(), medallion.bottomRight());
        fillGrad.setColorAt(0.0, m_closingWindow ? QColor(0x3D, 0x22, 0x26, 235) : QColor(0x3A, 0x2F, 0x22, 235));
        fillGrad.setColorAt(1.0, QColor(0x21, 0x1F, 0x26, 245));

        QLinearGradient ringGrad(medallion.topLeft(), medallion.bottomRight());
        ringGrad.setColorAt(0.0, m_closingWindow ? primaryAccent : secondaryAccent);
        ringGrad.setColorAt(1.0, primaryAccent);

        p.setBrush(fillGrad);
        p.setPen(QPen(ringGrad, 1.4));
        p.drawEllipse(medallion);

        // Crisp vector terminal frame (>_) inside medallion
        const QRectF termRect(center.x() - 10.5, center.y() - 8.5, 21.0, 17.0);
        p.setBrush(QColor(0x16, 0x15, 0x1A, 220));
        p.setPen(QPen(QColor(255, 255, 255, 175), 1.35));
        p.drawRoundedRect(termRect, 3.5, 3.5);

        // Prompt chevron ">"
        QPainterPath chev;
        chev.moveTo(termRect.left() + 4.5, termRect.top() + 5.5);
        chev.lineTo(termRect.left() + 8.5, termRect.top() + 8.5);
        chev.lineTo(termRect.left() + 4.5, termRect.top() + 11.5);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(secondaryAccent, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(chev);

        // Prompt cursor "_"
        p.setPen(QPen(QColor(GhosttyUnionTheme::kCyanHex), 1.6, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(termRect.left() + 11.0, termRect.top() + 11.5),
                   QPointF(termRect.left() + 16.0, termRect.top() + 11.5));

        // Top-right crimson close badge dot
        const QPointF xCenter(center.x() + 14.5, center.y() - 14.0);
        p.setPen(QPen(QColor(0x25, 0x24, 0x2B), 1.8));
        p.setBrush(QColor(0xE0, 0x3D, 0x3B));
        p.drawEllipse(xCenter, 7.5, 7.5);

        p.setPen(QPen(Qt::white, 1.6, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(xCenter.x() - 2.6, xCenter.y() - 2.6),
                   QPointF(xCenter.x() + 2.6, xCenter.y() + 2.6));
        p.drawLine(QPointF(xCenter.x() + 2.6, xCenter.y() - 2.6),
                   QPointF(xCenter.x() - 2.6, xCenter.y() + 2.6));
    }

private:
    bool m_closingWindow = false;
};

class ModalCardWidget final : public QWidget {
public:
    explicit ModalCardWidget(QWidget *parent = nullptr)
        : QWidget(parent) {
        setObjectName(QStringLiteral("tabCloseConfirmCard"));
        setMinimumWidth(368);
        setMaximumWidth(428);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }

    void setDangerMode(bool closingWindow) {
        if (m_closingWindow != closingWindow) {
            m_closingWindow = closingWindow;
            update();
        }
    }

    void setRevealProgress(qreal progress) {
        m_revealProgress = std::clamp(progress, 0.0, 1.0);
        update();
    }

protected:
    void paintEvent(QPaintEvent * /*event*/) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        constexpr qreal radius = 16.0;

        QPainterPath clipPath;
        clipPath.addRoundedRect(r, radius, radius);

        p.save();
        p.setClipPath(clipPath);

        // Rich obsidian-Ollie glassmorphic surface gradient
        QLinearGradient bgGrad(r.topLeft(), r.bottomLeft());
        bgGrad.setColorAt(0.0, QColor(0x2D, 0x2B, 0x35, 248));
        bgGrad.setColorAt(0.45, QColor(0x24, 0x23, 0x2A, 250));
        bgGrad.setColorAt(1.0, QColor(0x1D, 0x1C, 0x22, 252));
        p.fillRect(r, bgGrad);

        // Ambient warm Solar Forge glow behind the top emblem
        QRadialGradient topGlow(QPointF(r.center().x(), r.top() + 26.0), r.width() * 0.56);
        QColor glowCol = m_closingWindow
                             ? QColor(GhosttyUnionTheme::kRedOrangeHex)
                             : QColor(GhosttyUnionTheme::kAmberHex);
        glowCol.setAlpha(static_cast<int>((m_closingWindow ? 42.0 : 32.0) * (0.4 + 0.6 * m_revealProgress)));
        topGlow.setColorAt(0.0, glowCol);
        topGlow.setColorAt(1.0, QColor(0, 0, 0, 0));
        p.fillRect(r, topGlow);

        // Luminous 3px Solar Forge top accent ribbon
        QLinearGradient topBar(r.topLeft(), r.topRight());
        if (m_closingWindow) {
            topBar.setColorAt(0.0, QColor(GhosttyUnionTheme::kAmberHex));
            topBar.setColorAt(0.5, QColor(GhosttyUnionTheme::kRedOrangeHex));
            topBar.setColorAt(1.0, QColor(0xFF, 0x2A, 0x55));
        } else {
            topBar.setColorAt(0.0, QColor(GhosttyUnionTheme::kGoldHex));
            topBar.setColorAt(0.55, QColor(GhosttyUnionTheme::kAmberHex));
            topBar.setColorAt(1.0, QColor(GhosttyUnionTheme::kRedOrangeHex));
        }
        p.fillRect(QRectF(r.left(), r.top(), r.width(), 3.0), topBar);
        p.restore();

        // Crisp glassmorphic rim highlight border
        QLinearGradient borderGrad(r.topLeft(), r.bottomLeft());
        borderGrad.setColorAt(0.0, QColor(255, 255, 255, 46));
        borderGrad.setColorAt(0.45, QColor(255, 255, 255, 20));
        borderGrad.setColorAt(1.0, QColor(255, 255, 255, 12));
        p.setPen(QPen(borderGrad, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(clipPath);
    }

private:
    bool m_closingWindow = false;
    qreal m_revealProgress = 1.0;
};

} // namespace

class MainWindow::TabCloseModalOverlay final : public QWidget {
public:
    explicit TabCloseModalOverlay(QWidget *parent)
        : QWidget(parent) {
        setObjectName(QStringLiteral("tabCloseConfirmModal"));
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::StrongFocus);
        hide();

        auto *outerLayout = new QVBoxLayout(this);
        outerLayout->setContentsMargins(24, 24, 24, 24);
        outerLayout->addStretch(1);

        auto *centerRow = new QHBoxLayout();
        centerRow->addStretch(1);

        m_card = new ModalCardWidget(this);
        m_card->setStyleSheet(QStringLiteral(
            "QLabel#tabCloseModalTitle {"
            "  color: #F6F5FA;"
            "  font-size: 16px;"
            "  font-weight: 700;"
            "  background: transparent;"
            "}"
            "QFrame#tabCloseTargetPill {"
            "  background-color: rgba(20, 19, 25, 215);"
            "  border: 1px solid rgba(255, 255, 255, 24);"
            "  border-radius: 9px;"
            "}"
            "QLabel#tabCloseTargetDot {"
            "  color: %2;"
            "  font-size: 10px;"
            "  background: transparent;"
            "}"
            "QLabel#tabCloseModalTarget {"
            "  color: %2;"
            "  font-size: 12.5px;"
            "  font-weight: 600;"
            "  background: transparent;"
            "}"
            "QLabel#tabClosePaneBadge {"
            "  background-color: rgba(255, 211, 0, 34);"
            "  color: %1;"
            "  border: 1px solid rgba(255, 211, 0, 90);"
            "  border-radius: 6px;"
            "  padding: 1px 6px;"
            "  font-size: 11px;"
            "  font-weight: 700;"
            "}"
            "QLabel#tabCloseModalBody {"
            "  color: #A9ACC0;"
            "  font-size: 12.5px;"
            "  background: transparent;"
            "}"
            "QLabel#tabCloseKeyHint {"
            "  color: #787B90;"
            "  font-size: 11px;"
            "  background: transparent;"
            "}"
            "QPushButton#tabCloseCancelButton {"
            "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #3A3945, stop:1 #2F2E38);"
            "  color: #F0EFF6;"
            "  border: 1px solid rgba(255, 255, 255, 32);"
            "  border-radius: 10px;"
            "  padding: 8px 18px;"
            "  font-size: 13px;"
            "  font-weight: 600;"
            "  min-height: 22px;"
            "}"
            "QPushButton#tabCloseCancelButton:hover {"
            "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #464554, stop:1 #383743);"
            "  border: 1px solid rgba(255, 255, 255, 48);"
            "}"
            "QPushButton#tabCloseCancelButton:pressed {"
            "  background-color: #2A2932;"
            "}"
            "QPushButton#tabCloseCancelButton:focus {"
            "  border: 2px solid %1;"
            "}"
            "QPushButton#tabCloseConfirmButton {"
            "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #E3443C, stop:1 #B6262C);"
            "  color: #FFFFFF;"
            "  border: 1px solid rgba(255, 138, 128, 110);"
            "  border-radius: 10px;"
            "  padding: 8px 18px;"
            "  font-size: 13px;"
            "  font-weight: 700;"
            "  min-height: 22px;"
            "}"
            "QPushButton#tabCloseConfirmButton:hover {"
            "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #F35249, stop:1 #CA2E34);"
            "  border: 1px solid rgba(255, 168, 160, 150);"
            "}"
            "QPushButton#tabCloseConfirmButton:pressed {"
            "  background-color: #9A2025;"
            "}"
            "QPushButton#tabCloseConfirmButton:focus {"
            "  border: 2px solid %1;"
            "}"
        )
            .arg(QString::fromLatin1(GhosttyUnionTheme::kGoldHex),
                 QString::fromLatin1(GhosttyUnionTheme::kCyanHex)));

        auto *shadow = new QGraphicsDropShadowEffect(m_card);
        shadow->setBlurRadius(46.0);
        shadow->setOffset(0.0, 14.0);
        shadow->setColor(QColor(0, 0, 0, 195));
        m_card->setGraphicsEffect(shadow);

        auto *cardLayout = new QVBoxLayout(m_card);
        cardLayout->setContentsMargins(24, 24, 24, 18);
        cardLayout->setSpacing(10);

        auto *badgeRow = new QHBoxLayout();
        badgeRow->addStretch(1);
        m_badge = new ModalEmblemBadge(m_card);
        badgeRow->addWidget(m_badge);
        badgeRow->addStretch(1);
        cardLayout->addLayout(badgeRow);

        m_titleLabel = new QLabel(QStringLiteral("Close Tab?"), m_card);
        m_titleLabel->setObjectName(QStringLiteral("tabCloseModalTitle"));
        m_titleLabel->setAlignment(Qt::AlignHCenter);
        cardLayout->addWidget(m_titleLabel);

        auto *pillWrap = new QHBoxLayout();
        pillWrap->addStretch(1);
        auto *targetPill = new QFrame(m_card);
        targetPill->setObjectName(QStringLiteral("tabCloseTargetPill"));
        auto *pillLayout = new QHBoxLayout(targetPill);
        pillLayout->setContentsMargins(10, 5, 10, 5);
        pillLayout->setSpacing(7);

        auto *targetDot = new QLabel(QStringLiteral("●"), targetPill);
        targetDot->setObjectName(QStringLiteral("tabCloseTargetDot"));
        pillLayout->addWidget(targetDot);

        m_targetLabel = new QLabel(targetPill);
        m_targetLabel->setObjectName(QStringLiteral("tabCloseModalTarget"));
        pillLayout->addWidget(m_targetLabel);

        m_paneBadge = new QLabel(targetPill);
        m_paneBadge->setObjectName(QStringLiteral("tabClosePaneBadge"));
        m_paneBadge->hide();
        pillLayout->addWidget(m_paneBadge);

        pillWrap->addWidget(targetPill);
        pillWrap->addStretch(1);
        cardLayout->addLayout(pillWrap);

        m_bodyLabel = new QLabel(m_card);
        m_bodyLabel->setObjectName(QStringLiteral("tabCloseModalBody"));
        m_bodyLabel->setAlignment(Qt::AlignHCenter);
        m_bodyLabel->setWordWrap(true);
        cardLayout->addWidget(m_bodyLabel);

        cardLayout->addSpacing(8);

        auto *btnRow = new QHBoxLayout();
        btnRow->setSpacing(12);

        m_cancelBtn = new QPushButton(QStringLiteral("Cancel"), m_card);
        m_cancelBtn->setObjectName(QStringLiteral("tabCloseCancelButton"));
        m_cancelBtn->setAutoDefault(false);
        m_cancelBtn->setDefault(false);
        m_cancelBtn->setCursor(Qt::PointingHandCursor);
        m_cancelBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

        m_closeBtn = new QPushButton(QStringLiteral("Close Tab"), m_card);
        m_closeBtn->setObjectName(QStringLiteral("tabCloseConfirmButton"));
        m_closeBtn->setAutoDefault(false);
        m_closeBtn->setDefault(false);
        m_closeBtn->setCursor(Qt::PointingHandCursor);
        m_closeBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

        connect(m_cancelBtn, &QPushButton::clicked, this, [this]() { triggerCancel(); });
        connect(m_closeBtn, &QPushButton::clicked, this, [this]() { triggerConfirm(); });

        btnRow->addWidget(m_cancelBtn, 1);
        btnRow->addWidget(m_closeBtn, 1);
        cardLayout->addLayout(btnRow);

        cardLayout->addSpacing(2);
        auto *hintLabel = new QLabel(QStringLiteral("Esc  Cancel   ·   ← →  Switch   ·   Enter  Confirm"), m_card);
        hintLabel->setObjectName(QStringLiteral("tabCloseKeyHint"));
        hintLabel->setAlignment(Qt::AlignHCenter);
        cardLayout->addWidget(hintLabel);

        centerRow->addWidget(m_card);
        centerRow->addStretch(1);
        outerLayout->addLayout(centerRow);
        outerLayout->addStretch(1);

        m_revealAnim = new QVariantAnimation(this);
        m_revealAnim->setDuration(140);
        m_revealAnim->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_revealAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            m_revealProgress = v.toReal();
            if (m_card) {
                m_card->setRevealProgress(m_revealProgress);
            }
            update();
        });
    }

    void present(const QString &tabTitle,
                 int paneCount,
                 bool isLastTab,
                 std::function<void()> onConfirm,
                 std::function<void()> onCancel) {
        m_onConfirm = std::move(onConfirm);
        m_onCancel = std::move(onCancel);
        m_tabTitle = tabTitle.trimmed().isEmpty() ? QStringLiteral("zsh") : tabTitle.trimmed();
        m_paneCount = std::max(1, paneCount);
        m_isLastTab = isLastTab;

        applyCopyAndAccent();

        m_frostedBackdrop = {};
        if (QWidget *pw = parentWidget()) {
            setGeometry(pw->rect());
            m_frostedBackdrop = createFrostedBackdrop(pw->grab());
        }

        m_revealProgress = 0.0;
        if (m_card) {
            m_card->setRevealProgress(0.0);
        }
        raise();
        show();
        m_cancelBtn->setFocus(Qt::PopupFocusReason);

        m_revealAnim->stop();
        m_revealAnim->setStartValue(0.0);
        m_revealAnim->setEndValue(1.0);
        m_revealAnim->start();
        update();
    }

    void setLastTabState(bool isLastTab) {
        if (m_isLastTab != isLastTab) {
            m_isLastTab = isLastTab;
            applyCopyAndAccent();
            update();
        }
    }

    void dismiss() {
        m_revealAnim->stop();
        m_frostedBackdrop = {};
        m_onConfirm = nullptr;
        m_onCancel = nullptr;
        hide();
    }

protected:
    void paintEvent(QPaintEvent * /*event*/) override {
        QPainter p(this);
        const qreal t = std::clamp(m_revealProgress, 0.25, 1.0);

        if (!m_frostedBackdrop.isNull()) {
            p.save();
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            p.setOpacity(0.92 * t);
            p.drawPixmap(rect(), m_frostedBackdrop);
            p.restore();
        }

        // Radial vignette scrim over the frosted glass
        const QPointF center(width() * 0.5, height() * 0.5);
        const qreal rad = std::max(width(), height()) * 0.72;
        QRadialGradient scrim(center, std::max(1.0, rad));
        scrim.setColorAt(0.0, QColor(0x11, 0x10, 0x16, static_cast<int>(155.0 * t)));
        scrim.setColorAt(1.0, QColor(0x09, 0x08, 0x0C, static_cast<int>(222.0 * t)));
        p.fillRect(rect(), scrim);
    }

    void mousePressEvent(QMouseEvent *event) override {
        if (m_card && !m_card->geometry().contains(event->position().toPoint())) {
            triggerCancel();
        }
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override {
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent *event) override {
        event->accept();
    }

    void wheelEvent(QWheelEvent *event) override {
        event->accept();
    }

    bool focusNextPrevChild(bool /*next*/) override {
        if (m_cancelBtn && m_closeBtn) {
            if (m_cancelBtn->hasFocus()) {
                m_closeBtn->setFocus(Qt::TabFocusReason);
            } else {
                m_cancelBtn->setFocus(Qt::TabFocusReason);
            }
            return true;
        }
        return false;
    }

    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Escape) {
            triggerCancel();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Left && m_cancelBtn) {
            m_cancelBtn->setFocus(Qt::OtherFocusReason);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Right && m_closeBtn) {
            m_closeBtn->setFocus(Qt::OtherFocusReason);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            if (m_closeBtn && m_closeBtn->hasFocus()) {
                triggerConfirm();
            } else {
                triggerCancel();
            }
            event->accept();
            return;
        }
        event->accept();
    }

private:
    void applyCopyAndAccent() {
        if (m_card) {
            m_card->setDangerMode(m_isLastTab);
        }
        if (m_badge) {
            m_badge->setDangerMode(m_isLastTab);
        }

        const QFontMetrics fm(m_targetLabel->font());
        const QString elided = fm.elidedText(m_tabTitle, Qt::ElideMiddle, 240);
        m_targetLabel->setText(elided);
        m_targetLabel->setToolTip(m_tabTitle);

        if (m_paneCount > 1) {
            m_paneBadge->setText(QStringLiteral("%1 panes").arg(m_paneCount));
            m_paneBadge->show();
        } else {
            m_paneBadge->hide();
        }

        if (m_isLastTab) {
            m_closeBtn->setText(QStringLiteral("Close Window"));
            if (m_paneCount > 1) {
                m_titleLabel->setText(QStringLiteral("Close Window with %1 Panes?").arg(m_paneCount));
                m_bodyLabel->setText(
                    QStringLiteral("This is the last open tab. Closing it will exit ghostty-union and terminate all %1 split panes.")
                        .arg(m_paneCount));
            } else {
                m_titleLabel->setText(QStringLiteral("Close Window?"));
                m_bodyLabel->setText(
                    QStringLiteral("This is the last open tab. Closing it will exit ghostty-union and terminate any running process."));
            }
        } else {
            m_closeBtn->setText(QStringLiteral("Close Tab"));
            if (m_paneCount > 1) {
                m_titleLabel->setText(QStringLiteral("Close Tab with %1 Panes?").arg(m_paneCount));
                m_bodyLabel->setText(
                    QStringLiteral("Running processes in all %1 split panes of this tab will be terminated.")
                        .arg(m_paneCount));
            } else {
                m_titleLabel->setText(QStringLiteral("Close Tab?"));
                m_bodyLabel->setText(
                    QStringLiteral("Any running process in this tab will be terminated."));
            }
        }
    }

    void triggerConfirm() {
        auto cb = std::move(m_onConfirm);
        dismiss();
        if (cb) {
            cb();
        }
    }

    void triggerCancel() {
        auto cb = std::move(m_onCancel);
        dismiss();
        if (cb) {
            cb();
        }
    }

    ModalCardWidget *m_card = nullptr;
    ModalEmblemBadge *m_badge = nullptr;
    QLabel *m_titleLabel = nullptr;
    QLabel *m_targetLabel = nullptr;
    QLabel *m_paneBadge = nullptr;
    QLabel *m_bodyLabel = nullptr;
    QPushButton *m_cancelBtn = nullptr;
    QPushButton *m_closeBtn = nullptr;
    QVariantAnimation *m_revealAnim = nullptr;
    QPixmap m_frostedBackdrop;
    qreal m_revealProgress = 1.0;
    QString m_tabTitle;
    int m_paneCount = 1;
    bool m_isLastTab = false;
    std::function<void()> m_onConfirm;
    std::function<void()> m_onCancel;
};

namespace {

class ModalRenameBadge final : public QWidget {
public:
    explicit ModalRenameBadge(QWidget *parent = nullptr)
        : QWidget(parent) {
        setFixedSize(56, 56);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent * /*event*/) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const QPointF center(width() * 0.5, height() * 0.5);
        const QColor gold(GhosttyUnionTheme::kGoldHex);
        const QColor amber(GhosttyUnionTheme::kAmberHex);

        QRadialGradient halo(center, 27.0);
        halo.setColorAt(0.0, QColor(255, 211, 0, 72));
        halo.setColorAt(0.68, QColor(255, 152, 0, 22));
        halo.setColorAt(1.0, QColor(0, 0, 0, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(halo);
        p.drawEllipse(center, 27.0, 27.0);

        const QRectF medallion(center.x() - 21.0, center.y() - 21.0, 42.0, 42.0);
        QLinearGradient fillGrad(medallion.topLeft(), medallion.bottomRight());
        fillGrad.setColorAt(0.0, QColor(0x3B, 0x32, 0x22, 238));
        fillGrad.setColorAt(1.0, QColor(0x21, 0x1F, 0x27, 245));

        QLinearGradient ringGrad(medallion.topLeft(), medallion.bottomRight());
        ringGrad.setColorAt(0.0, gold);
        ringGrad.setColorAt(1.0, amber);

        p.setBrush(fillGrad);
        p.setPen(QPen(ringGrad, 1.4));
        p.drawEllipse(medallion);

        // Crisp vector pencil glyph inside medallion
        QPainterPath penBody;
        penBody.moveTo(center.x() - 7.5, center.y() + 7.5);
        penBody.lineTo(center.x() - 3.2, center.y() + 6.4);
        penBody.lineTo(center.x() + 7.2, center.y() - 4.0);
        penBody.lineTo(center.x() + 4.0, center.y() - 7.2);
        penBody.lineTo(center.x() - 6.4, center.y() + 3.2);
        penBody.closeSubpath();

        p.setPen(QPen(gold, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(QColor(255, 211, 0, 38));
        p.drawPath(penBody);
        p.drawLine(QPointF(center.x() + 1.8, center.y() - 5.0),
                   QPointF(center.x() + 5.0, center.y() - 1.8));
    }
};

} // namespace

class MainWindow::TabRenameModalOverlay final : public QWidget {
public:
    explicit TabRenameModalOverlay(QWidget *parent)
        : QWidget(parent) {
        setObjectName(QStringLiteral("tabRenameModal"));
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::StrongFocus);
        hide();

        auto *outerLayout = new QVBoxLayout(this);
        outerLayout->setContentsMargins(24, 24, 24, 24);
        outerLayout->addStretch(1);

        auto *centerRow = new QHBoxLayout();
        centerRow->addStretch(1);

        m_card = new ModalCardWidget(this);
        m_card->setObjectName(QStringLiteral("tabRenameCard"));
        m_card->setStyleSheet(QStringLiteral(
            "QLabel#tabRenameTitle {"
            "  color: #F6F5FA;"
            "  font-size: 16px;"
            "  font-weight: 700;"
            "  background: transparent;"
            "}"
            "QLabel#tabRenameHint {"
            "  color: #A9ACC0;"
            "  font-size: 12px;"
            "  background: transparent;"
            "}"
            "QLineEdit#tabRenameInput {"
            "  background-color: rgba(18, 17, 23, 235);"
            "  color: #F4F3FA;"
            "  border: 1px solid rgba(255, 255, 255, 36);"
            "  border-radius: 10px;"
            "  padding: 9px 12px;"
            "  font-size: 13.5px;"
            "  selection-background-color: rgba(255, 211, 0, 120);"
            "  selection-color: #FFFFFF;"
            "}"
            "QLineEdit#tabRenameInput:focus {"
            "  border: 2px solid %1;"
            "}"
            "QLabel#tabRenameKeyHint {"
            "  color: #787B90;"
            "  font-size: 11px;"
            "  background: transparent;"
            "}"
            "QPushButton#tabRenameCancelButton {"
            "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #3A3945, stop:1 #2F2E38);"
            "  color: #F0EFF6;"
            "  border: 1px solid rgba(255, 255, 255, 32);"
            "  border-radius: 10px;"
            "  padding: 8px 16px;"
            "  font-size: 13px;"
            "  font-weight: 600;"
            "  min-height: 22px;"
            "}"
            "QPushButton#tabRenameCancelButton:hover {"
            "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #464554, stop:1 #383743);"
            "}"
            "QPushButton#tabRenameCancelButton:focus {"
            "  border: 2px solid %1;"
            "}"
            "QPushButton#tabRenameResetButton {"
            "  background: rgba(137, 221, 247, 24);"
            "  color: %3;"
            "  border: 1px solid rgba(137, 221, 247, 85);"
            "  border-radius: 10px;"
            "  padding: 8px 14px;"
            "  font-size: 12.5px;"
            "  font-weight: 600;"
            "  min-height: 22px;"
            "}"
            "QPushButton#tabRenameResetButton:hover {"
            "  background: rgba(137, 221, 247, 42);"
            "}"
            "QPushButton#tabRenameResetButton:focus {"
            "  border: 2px solid %1;"
            "}"
            "QPushButton#tabRenameSaveButton {"
            "  background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 %1, stop:1 %2);"
            "  color: #19181D;"
            "  border: 1px solid rgba(255, 232, 110, 170);"
            "  border-radius: 10px;"
            "  padding: 8px 18px;"
            "  font-size: 13px;"
            "  font-weight: 700;"
            "  min-height: 22px;"
            "}"
            "QPushButton#tabRenameSaveButton:hover {"
            "  background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #FFE047, stop:1 #FFA929);"
            "}"
            "QPushButton#tabRenameSaveButton:focus {"
            "  border: 2px solid #FFFFFF;"
            "}"
        )
            .arg(QString::fromLatin1(GhosttyUnionTheme::kGoldHex),
                 QString::fromLatin1(GhosttyUnionTheme::kAmberHex),
                 QString::fromLatin1(GhosttyUnionTheme::kCyanHex)));

        auto *shadow = new QGraphicsDropShadowEffect(m_card);
        shadow->setBlurRadius(46.0);
        shadow->setOffset(0.0, 14.0);
        shadow->setColor(QColor(0, 0, 0, 195));
        m_card->setGraphicsEffect(shadow);

        auto *cardLayout = new QVBoxLayout(m_card);
        cardLayout->setContentsMargins(24, 24, 24, 18);
        cardLayout->setSpacing(10);

        auto *badgeRow = new QHBoxLayout();
        badgeRow->addStretch(1);
        badgeRow->addWidget(new ModalRenameBadge(m_card));
        badgeRow->addStretch(1);
        cardLayout->addLayout(badgeRow);

        auto *titleLbl = new QLabel(QStringLiteral("Rename Tab"), m_card);
        titleLbl->setObjectName(QStringLiteral("tabRenameTitle"));
        titleLbl->setAlignment(Qt::AlignHCenter);
        cardLayout->addWidget(titleLbl);

        auto *hintLbl = new QLabel(QStringLiteral("Set a custom label, or leave blank to follow the shell title."), m_card);
        hintLbl->setObjectName(QStringLiteral("tabRenameHint"));
        hintLbl->setAlignment(Qt::AlignHCenter);
        hintLbl->setWordWrap(true);
        cardLayout->addWidget(hintLbl);

        m_input = new QLineEdit(m_card);
        m_input->setObjectName(QStringLiteral("tabRenameInput"));
        m_input->setPlaceholderText(QStringLiteral("Automatic shell title…"));
        m_input->setClearButtonEnabled(true);
        m_input->setMaxLength(120);
        connect(m_input, &QLineEdit::returnPressed, this, [this]() { triggerSave(m_input->text()); });
        cardLayout->addWidget(m_input);

        cardLayout->addSpacing(6);

        auto *btnRow = new QHBoxLayout();
        btnRow->setSpacing(10);

        m_cancelBtn = new QPushButton(QStringLiteral("Cancel"), m_card);
        m_cancelBtn->setObjectName(QStringLiteral("tabRenameCancelButton"));
        m_cancelBtn->setAutoDefault(false);
        m_cancelBtn->setDefault(false);
        m_cancelBtn->setCursor(Qt::PointingHandCursor);

        m_resetBtn = new QPushButton(QStringLiteral("Reset"), m_card);
        m_resetBtn->setObjectName(QStringLiteral("tabRenameResetButton"));
        m_resetBtn->setAutoDefault(false);
        m_resetBtn->setDefault(false);
        m_resetBtn->setCursor(Qt::PointingHandCursor);

        m_saveBtn = new QPushButton(QStringLiteral("Save Name"), m_card);
        m_saveBtn->setObjectName(QStringLiteral("tabRenameSaveButton"));
        m_saveBtn->setAutoDefault(false);
        m_saveBtn->setDefault(false);
        m_saveBtn->setCursor(Qt::PointingHandCursor);

        connect(m_cancelBtn, &QPushButton::clicked, this, [this]() { triggerCancel(); });
        connect(m_resetBtn, &QPushButton::clicked, this, [this]() { triggerSave(QString()); });
        connect(m_saveBtn, &QPushButton::clicked, this, [this]() { triggerSave(m_input->text()); });

        btnRow->addWidget(m_cancelBtn, 1);
        btnRow->addWidget(m_resetBtn);
        btnRow->addWidget(m_saveBtn, 1);
        cardLayout->addLayout(btnRow);

        cardLayout->addSpacing(2);
        auto *keyHint = new QLabel(QStringLiteral("Enter  Save   ·   Esc  Cancel"), m_card);
        keyHint->setObjectName(QStringLiteral("tabRenameKeyHint"));
        keyHint->setAlignment(Qt::AlignHCenter);
        cardLayout->addWidget(keyHint);

        centerRow->addWidget(m_card);
        centerRow->addStretch(1);
        outerLayout->addLayout(centerRow);
        outerLayout->addStretch(1);

        m_revealAnim = new QVariantAnimation(this);
        m_revealAnim->setDuration(140);
        m_revealAnim->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_revealAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            m_revealProgress = v.toReal();
            if (m_card) {
                m_card->setRevealProgress(m_revealProgress);
            }
            update();
        });
    }

    void present(const QString &currentTitle,
                 bool hasCustomTitle,
                 std::function<void(const QString &)> onSave,
                 std::function<void()> onCancel) {
        m_onSave = std::move(onSave);
        m_onCancel = std::move(onCancel);

        m_input->setText(currentTitle);
        m_resetBtn->setVisible(hasCustomTitle);

        m_frostedBackdrop = {};
        if (QWidget *pw = parentWidget()) {
            setGeometry(pw->rect());
            m_frostedBackdrop = createFrostedBackdrop(pw->grab());
        }

        m_revealProgress = 0.0;
        if (m_card) {
            m_card->setRevealProgress(0.0);
        }
        raise();
        show();
        m_input->setFocus(Qt::PopupFocusReason);
        m_input->selectAll();

        m_revealAnim->stop();
        m_revealAnim->setStartValue(0.0);
        m_revealAnim->setEndValue(1.0);
        m_revealAnim->start();
        update();
    }

    void dismiss() {
        m_revealAnim->stop();
        m_frostedBackdrop = {};
        m_onSave = nullptr;
        m_onCancel = nullptr;
        hide();
    }

protected:
    void paintEvent(QPaintEvent * /*event*/) override {
        QPainter p(this);
        const qreal t = std::clamp(m_revealProgress, 0.25, 1.0);
        if (!m_frostedBackdrop.isNull()) {
            p.save();
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            p.setOpacity(0.92 * t);
            p.drawPixmap(rect(), m_frostedBackdrop);
            p.restore();
        }
        const QPointF center(width() * 0.5, height() * 0.5);
        const qreal rad = std::max(width(), height()) * 0.72;
        QRadialGradient scrim(center, std::max(1.0, rad));
        scrim.setColorAt(0.0, QColor(0x11, 0x10, 0x16, static_cast<int>(150.0 * t)));
        scrim.setColorAt(1.0, QColor(0x09, 0x08, 0x0C, static_cast<int>(218.0 * t)));
        p.fillRect(rect(), scrim);
    }

    void mousePressEvent(QMouseEvent *event) override {
        if (m_card && !m_card->geometry().contains(event->position().toPoint())) {
            triggerCancel();
        }
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override { event->accept(); }
    void mouseMoveEvent(QMouseEvent *event) override { event->accept(); }
    void wheelEvent(QWheelEvent *event) override { event->accept(); }

    bool focusNextPrevChild(bool next) override {
        QList<QWidget *> ring{m_input, m_cancelBtn};
        if (m_resetBtn && m_resetBtn->isVisible()) {
            ring.append(m_resetBtn);
        }
        ring.append(m_saveBtn);
        int cur = -1;
        for (int i = 0; i < ring.size(); ++i) {
            if (ring[i] && ring[i]->hasFocus()) {
                cur = i;
                break;
            }
        }
        const int step = next ? 1 : -1;
        const int target = (cur < 0) ? 0 : (cur + step + ring.size()) % ring.size();
        if (ring[target]) {
            ring[target]->setFocus(Qt::TabFocusReason);
            return true;
        }
        return false;
    }

    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Escape) {
            triggerCancel();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            if (m_cancelBtn && m_cancelBtn->hasFocus()) {
                triggerCancel();
            } else if (m_resetBtn && m_resetBtn->isVisible() && m_resetBtn->hasFocus()) {
                triggerSave(QString());
            } else {
                triggerSave(m_input->text());
            }
            event->accept();
            return;
        }
        event->accept();
    }

private:
    void triggerSave(const QString &name) {
        auto cb = std::move(m_onSave);
        dismiss();
        if (cb) {
            cb(name);
        }
    }

    void triggerCancel() {
        auto cb = std::move(m_onCancel);
        dismiss();
        if (cb) {
            cb();
        }
    }

    ModalCardWidget *m_card = nullptr;
    QLineEdit *m_input = nullptr;
    QPushButton *m_cancelBtn = nullptr;
    QPushButton *m_resetBtn = nullptr;
    QPushButton *m_saveBtn = nullptr;
    QVariantAnimation *m_revealAnim = nullptr;
    QPixmap m_frostedBackdrop;
    qreal m_revealProgress = 1.0;
    std::function<void(const QString &)> m_onSave;
    std::function<void()> m_onCancel;
};

namespace {

bool g_multiWindowLayoutSavedThisSession = false;
QPointer<SystemTrayController> g_trayController;

class ModalSessionBadge final : public QWidget {
public:
    explicit ModalSessionBadge(QWidget *parent = nullptr)
        : QWidget(parent) {
        setFixedSize(56, 56);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent * /*event*/) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const QPointF center(width() * 0.5, height() * 0.5);
        const QColor gold(GhosttyUnionTheme::kGoldHex);
        const QColor amber(GhosttyUnionTheme::kAmberHex);

        QRadialGradient halo(center, 27.0);
        halo.setColorAt(0.0, QColor(255, 211, 0, 72));
        halo.setColorAt(0.68, QColor(255, 152, 0, 22));
        halo.setColorAt(1.0, QColor(0, 0, 0, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(halo);
        p.drawEllipse(center, 27.0, 27.0);

        const QRectF medallion(center.x() - 21.0, center.y() - 21.0, 42.0, 42.0);
        QLinearGradient fillGrad(medallion.topLeft(), medallion.bottomRight());
        fillGrad.setColorAt(0.0, QColor(0x3B, 0x32, 0x22, 238));
        fillGrad.setColorAt(1.0, QColor(0x21, 0x1F, 0x27, 245));

        QLinearGradient ringGrad(medallion.topLeft(), medallion.bottomRight());
        ringGrad.setColorAt(0.0, gold);
        ringGrad.setColorAt(1.0, amber);

        p.setBrush(fillGrad);
        p.setPen(QPen(ringGrad, 1.4));
        p.drawEllipse(medallion);

        // Crisp vector split-pane layout glyph inside medallion
        const QRectF frame(center.x() - 8.5, center.y() - 7.5, 17.0, 15.0);
        p.setPen(QPen(gold, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(QColor(255, 211, 0, 28));
        p.drawRoundedRect(frame, 2.5, 2.5);
        // Vertical split divider + horizontal sub-split divider
        p.drawLine(QPointF(center.x() - 0.5, frame.top() + 1.0),
                   QPointF(center.x() - 0.5, frame.bottom() - 1.0));
        p.drawLine(QPointF(center.x() - 0.5, center.y() + 0.5),
                   QPointF(frame.right() - 1.0, center.y() + 0.5));
    }
};

} // namespace

class MainWindow::SessionSaveModalOverlay final : public QWidget {
public:
    explicit SessionSaveModalOverlay(QWidget *parent)
        : QWidget(parent) {
        setObjectName(QStringLiteral("sessionSaveModal"));
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::StrongFocus);
        hide();

        auto *outerLayout = new QVBoxLayout(this);
        outerLayout->setContentsMargins(24, 24, 24, 24);
        outerLayout->addStretch(1);

        auto *centerRow = new QHBoxLayout();
        centerRow->addStretch(1);

        m_card = new ModalCardWidget(this);
        m_card->setObjectName(QStringLiteral("sessionSaveCard"));
        m_card->setFixedWidth(452);
        m_card->setDangerMode(false);
        m_card->setStyleSheet(QStringLiteral(
            "QLabel#sessionSaveTitle {"
            "  color: #F6F7FB;"
            "  font-size: 16.5px;"
            "  font-weight: 700;"
            "  background: transparent;"
            "}"
            "QFrame#sessionSaveSummaryPill {"
            "  background-color: rgba(255, 255, 255, 12);"
            "  border: 1px solid rgba(255, 255, 255, 22);"
            "  border-radius: 10px;"
            "}"
            "QLabel#sessionSaveSummaryDot {"
            "  color: %1;"
            "  font-size: 9px;"
            "  background: transparent;"
            "}"
            "QLabel#sessionSaveSummaryText {"
            "  color: #E7E9F4;"
            "  font-size: 12.5px;"
            "  font-weight: 600;"
            "  background: transparent;"
            "}"
            "QLabel#sessionSaveBody {"
            "  color: #A9ACC0;"
            "  font-size: 12.5px;"
            "  background: transparent;"
            "}"
            "QLabel#sessionSaveKeyHint {"
            "  color: #787B90;"
            "  font-size: 11px;"
            "  background: transparent;"
            "}"
            "QPushButton#sessionSaveCancelButton, QPushButton#sessionSaveSkipButton {"
            "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #3A3945, stop:1 #2F2E38);"
            "  color: #F0EFF6;"
            "  border: 1px solid rgba(255, 255, 255, 32);"
            "  border-radius: 10px;"
            "  padding: 8px 14px;"
            "  font-size: 13px;"
            "  font-weight: 600;"
            "  min-height: 22px;"
            "}"
            "QPushButton#sessionSaveCancelButton:hover, QPushButton#sessionSaveSkipButton:hover {"
            "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #464554, stop:1 #383743);"
            "  border: 1px solid rgba(255, 255, 255, 48);"
            "}"
            "QPushButton#sessionSaveCancelButton:pressed, QPushButton#sessionSaveSkipButton:pressed {"
            "  background-color: #2A2932;"
            "}"
            "QPushButton#sessionSaveCancelButton:focus, QPushButton#sessionSaveSkipButton:focus {"
            "  border: 2px solid %1;"
            "}"
            "QPushButton#sessionSaveConfirmButton {"
            "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #F3B321, stop:1 #D97917);"
            "  color: #17161B;"
            "  border: 1px solid rgba(255, 230, 140, 145);"
            "  border-radius: 10px;"
            "  padding: 8px 14px;"
            "  font-size: 13px;"
            "  font-weight: 700;"
            "  min-height: 22px;"
            "}"
            "QPushButton#sessionSaveConfirmButton:hover {"
            "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #FFC63B, stop:1 #E88721);"
            "  border: 1px solid rgba(255, 240, 175, 190);"
            "}"
            "QPushButton#sessionSaveConfirmButton:pressed {"
            "  background-color: #C36912;"
            "}"
            "QPushButton#sessionSaveConfirmButton:focus {"
            "  border: 2px solid #FFFFFF;"
            "}"
        ).arg(QString::fromLatin1(GhosttyUnionTheme::kGoldHex)));

        auto *shadow = new QGraphicsDropShadowEffect(m_card);
        shadow->setBlurRadius(46.0);
        shadow->setOffset(0.0, 14.0);
        shadow->setColor(QColor(0, 0, 0, 195));
        m_card->setGraphicsEffect(shadow);

        auto *cardLayout = new QVBoxLayout(m_card);
        cardLayout->setContentsMargins(24, 24, 24, 18);
        cardLayout->setSpacing(10);

        auto *badgeRow = new QHBoxLayout();
        badgeRow->addStretch(1);
        badgeRow->addWidget(new ModalSessionBadge(m_card));
        badgeRow->addStretch(1);
        cardLayout->addLayout(badgeRow);

        m_titleLabel = new QLabel(QStringLiteral("Save Layout Before Closing?"), m_card);
        m_titleLabel->setObjectName(QStringLiteral("sessionSaveTitle"));
        m_titleLabel->setAlignment(Qt::AlignHCenter);
        cardLayout->addWidget(m_titleLabel);

        auto *pillWrap = new QHBoxLayout();
        pillWrap->addStretch(1);
        auto *summaryPill = new QFrame(m_card);
        summaryPill->setObjectName(QStringLiteral("sessionSaveSummaryPill"));
        auto *pillLayout = new QHBoxLayout(summaryPill);
        pillLayout->setContentsMargins(10, 5, 10, 5);
        pillLayout->setSpacing(7);

        auto *summaryDot = new QLabel(QStringLiteral("●"), summaryPill);
        summaryDot->setObjectName(QStringLiteral("sessionSaveSummaryDot"));
        pillLayout->addWidget(summaryDot);

        m_summaryLabel = new QLabel(summaryPill);
        m_summaryLabel->setObjectName(QStringLiteral("sessionSaveSummaryText"));
        pillLayout->addWidget(m_summaryLabel);

        pillWrap->addWidget(summaryPill);
        pillWrap->addStretch(1);
        cardLayout->addLayout(pillWrap);

        m_bodyLabel = new QLabel(m_card);
        m_bodyLabel->setObjectName(QStringLiteral("sessionSaveBody"));
        m_bodyLabel->setAlignment(Qt::AlignHCenter);
        m_bodyLabel->setWordWrap(true);
        cardLayout->addWidget(m_bodyLabel);

        cardLayout->addSpacing(8);

        auto *btnRow = new QHBoxLayout();
        btnRow->setSpacing(10);

        m_cancelBtn = new QPushButton(QStringLiteral("Cancel"), m_card);
        m_cancelBtn->setObjectName(QStringLiteral("sessionSaveCancelButton"));
        m_cancelBtn->setAutoDefault(false);
        m_cancelBtn->setDefault(false);
        m_cancelBtn->setCursor(Qt::PointingHandCursor);

        m_skipBtn = new QPushButton(QStringLiteral("Don't Save"), m_card);
        m_skipBtn->setObjectName(QStringLiteral("sessionSaveSkipButton"));
        m_skipBtn->setAutoDefault(false);
        m_skipBtn->setDefault(false);
        m_skipBtn->setCursor(Qt::PointingHandCursor);

        m_saveBtn = new QPushButton(QStringLiteral("Save && Close"), m_card);
        m_saveBtn->setObjectName(QStringLiteral("sessionSaveConfirmButton"));
        m_saveBtn->setAutoDefault(false);
        m_saveBtn->setDefault(false);
        m_saveBtn->setCursor(Qt::PointingHandCursor);

        connect(m_cancelBtn, &QPushButton::clicked, this, [this]() { triggerCancel(); });
        connect(m_skipBtn, &QPushButton::clicked, this, [this]() { triggerSkip(); });
        connect(m_saveBtn, &QPushButton::clicked, this, [this]() { triggerSave(); });

        btnRow->addWidget(m_cancelBtn, 1);
        btnRow->addWidget(m_skipBtn, 1);
        btnRow->addWidget(m_saveBtn, 1);
        cardLayout->addLayout(btnRow);

        cardLayout->addSpacing(2);
        auto *hintLabel = new QLabel(QStringLiteral("Esc  Cancel   ·   ← →  Switch   ·   Enter  Confirm"), m_card);
        hintLabel->setObjectName(QStringLiteral("sessionSaveKeyHint"));
        hintLabel->setAlignment(Qt::AlignHCenter);
        cardLayout->addWidget(hintLabel);

        centerRow->addWidget(m_card);
        centerRow->addStretch(1);
        outerLayout->addLayout(centerRow);
        outerLayout->addStretch(1);

        m_revealAnim = new QVariantAnimation(this);
        m_revealAnim->setDuration(140);
        m_revealAnim->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_revealAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            m_revealProgress = v.toReal();
            if (m_card) {
                m_card->setRevealProgress(m_revealProgress);
            }
            update();
        });
    }

    void present(int openWindowCount,
                 int totalTabs,
                 int totalPanes,
                 bool multiWindowAlreadySaved,
                 std::function<void()> onSave,
                 std::function<void()> onSkip,
                 std::function<void()> onCancel) {
        m_onSave = std::move(onSave);
        m_onSkip = std::move(onSkip);
        m_onCancel = std::move(onCancel);

        const QString tabWord = (totalTabs == 1) ? QStringLiteral("tab") : QStringLiteral("tabs");
        const QString paneWord = (totalPanes == 1) ? QStringLiteral("pane") : QStringLiteral("panes");
        if (openWindowCount > 1) {
            m_summaryLabel->setText(QStringLiteral("%1 open windows · %2 %3 · %4 %5")
                                        .arg(openWindowCount)
                                        .arg(totalTabs)
                                        .arg(tabWord)
                                        .arg(totalPanes)
                                        .arg(paneWord));
            m_saveBtn->setText(QStringLiteral("Save All (%1)").arg(openWindowCount));
            if (multiWindowAlreadySaved) {
                m_bodyLabel->setText(QStringLiteral(
                    "All open windows were already saved this session. Choose Don't Save to keep that layout, or Save All to update it."));
            } else {
                m_bodyLabel->setText(QStringLiteral(
                    "Save all %1 open windows to reopen together next time, or close without saving to decide on the last window.")
                                         .arg(openWindowCount));
            }
        } else {
            m_summaryLabel->setText(QStringLiteral("%1 %2 · %3 %4")
                                        .arg(totalTabs)
                                        .arg(tabWord)
                                        .arg(totalPanes)
                                        .arg(paneWord));
            m_saveBtn->setText(QStringLiteral("Save && Close"));
            if (multiWindowAlreadySaved) {
                m_bodyLabel->setText(QStringLiteral(
                    "A multi-window layout was already saved this session. Choose Don't Save to keep it, or Save & Close to replace it with just this window."));
            } else {
                m_bodyLabel->setText(QStringLiteral(
                    "Save your tabs, split layout, and working directories so ghostty-union restores this layout next time."));
            }
        }

        m_frostedBackdrop = {};
        if (QWidget *pw = parentWidget()) {
            setGeometry(pw->rect());
            m_frostedBackdrop = createFrostedBackdrop(pw->grab());
        }

        m_revealProgress = 0.0;
        if (m_card) {
            m_card->setRevealProgress(0.0);
        }
        raise();
        show();
        if (multiWindowAlreadySaved) {
            m_skipBtn->setFocus(Qt::PopupFocusReason);
        } else {
            m_saveBtn->setFocus(Qt::PopupFocusReason);
        }

        m_revealAnim->stop();
        m_revealAnim->setStartValue(0.0);
        m_revealAnim->setEndValue(1.0);
        m_revealAnim->start();
        update();
    }

    void dismiss() {
        m_revealAnim->stop();
        m_frostedBackdrop = {};
        m_onSave = nullptr;
        m_onSkip = nullptr;
        m_onCancel = nullptr;
        hide();
    }

protected:
    void paintEvent(QPaintEvent * /*event*/) override {
        QPainter p(this);
        const qreal t = std::clamp(m_revealProgress, 0.25, 1.0);

        if (!m_frostedBackdrop.isNull()) {
            p.save();
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            p.setOpacity(0.92 * t);
            p.drawPixmap(rect(), m_frostedBackdrop);
            p.restore();
        }

        const QPointF center(width() * 0.5, height() * 0.5);
        const qreal rad = std::max(width(), height()) * 0.72;
        QRadialGradient scrim(center, std::max(1.0, rad));
        scrim.setColorAt(0.0, QColor(0x11, 0x10, 0x16, static_cast<int>(155.0 * t)));
        scrim.setColorAt(1.0, QColor(0x09, 0x08, 0x0C, static_cast<int>(222.0 * t)));
        p.fillRect(rect(), scrim);
    }

    void mousePressEvent(QMouseEvent *event) override {
        if (m_card && !m_card->geometry().contains(event->position().toPoint())) {
            triggerCancel();
        }
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override { event->accept(); }
    void mouseMoveEvent(QMouseEvent *event) override { event->accept(); }
    void wheelEvent(QWheelEvent *event) override { event->accept(); }

    bool focusNextPrevChild(bool next) override {
        return stepFocus(next ? 1 : -1);
    }

    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Escape) {
            triggerCancel();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Left) {
            stepFocus(-1);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Right) {
            stepFocus(1);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            if (m_cancelBtn && m_cancelBtn->hasFocus()) {
                triggerCancel();
            } else if (m_skipBtn && m_skipBtn->hasFocus()) {
                triggerSkip();
            } else {
                triggerSave();
            }
            event->accept();
            return;
        }
        event->accept();
    }

private:
    bool stepFocus(int delta) {
        const QList<QPushButton *> ring = {m_cancelBtn, m_skipBtn, m_saveBtn};
        int cur = -1;
        for (int i = 0; i < ring.size(); ++i) {
            if (ring[i] && ring[i]->hasFocus()) {
                cur = i;
                break;
            }
        }
        const int target = (cur < 0) ? 0 : (cur + delta + ring.size()) % ring.size();
        if (ring[target]) {
            ring[target]->setFocus(Qt::TabFocusReason);
            return true;
        }
        return false;
    }

    void triggerSave() {
        auto cb = std::move(m_onSave);
        dismiss();
        if (cb) {
            cb();
        }
    }

    void triggerSkip() {
        auto cb = std::move(m_onSkip);
        dismiss();
        if (cb) {
            cb();
        }
    }

    void triggerCancel() {
        auto cb = std::move(m_onCancel);
        dismiss();
        if (cb) {
            cb();
        }
    }

    ModalCardWidget *m_card = nullptr;
    QLabel *m_titleLabel = nullptr;
    QLabel *m_summaryLabel = nullptr;
    QLabel *m_bodyLabel = nullptr;
    QPushButton *m_cancelBtn = nullptr;
    QPushButton *m_skipBtn = nullptr;
    QPushButton *m_saveBtn = nullptr;
    QVariantAnimation *m_revealAnim = nullptr;
    QPixmap m_frostedBackdrop;
    qreal m_revealProgress = 1.0;
    std::function<void()> m_onSave;
    std::function<void()> m_onSkip;
    std::function<void()> m_onCancel;
};

class MainWindow::UpdatePromptModalOverlay final : public QWidget {
public:
    explicit UpdatePromptModalOverlay(QWidget *parent)
        : QWidget(parent) {
        setObjectName(QStringLiteral("updatePromptModal"));
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::StrongFocus);
        hide();

        auto *outerLayout = new QVBoxLayout(this);
        outerLayout->setContentsMargins(24, 24, 24, 24);
        outerLayout->addStretch(1);

        auto *centerRow = new QHBoxLayout();
        centerRow->addStretch(1);

        m_card = new ModalCardWidget(this);
        m_card->setObjectName(QStringLiteral("updatePromptCard"));
        m_card->setFixedWidth(492);
        m_card->setDangerMode(false);
        m_card->setStyleSheet(QStringLiteral(
            "QLabel#updatePromptTitle {"
            "  color: #F6F7FB;"
            "  font-size: 16.5px;"
            "  font-weight: 700;"
            "  background: transparent;"
            "}"
            "QFrame#updatePromptSummaryPill {"
            "  background-color: rgba(255, 255, 255, 12);"
            "  border: 1px solid rgba(255, 255, 255, 22);"
            "  border-radius: 10px;"
            "}"
            "QLabel#updatePromptSummaryDot {"
            "  color: %1;"
            "  font-size: 9px;"
            "  background: transparent;"
            "}"
            "QLabel#updatePromptSummaryText {"
            "  color: #E7E9F4;"
            "  font-size: 12.5px;"
            "  font-weight: 600;"
            "  background: transparent;"
            "}"
            "QLabel#updatePromptBody {"
            "  color: #A9ACC0;"
            "  font-size: 12.5px;"
            "  background: transparent;"
            "}"
            "QPlainTextEdit#updateLogOutput {"
            "  background-color: #131218;"
            "  color: #D7D9E4;"
            "  border: 1px solid rgba(255, 255, 255, 24);"
            "  border-radius: 8px;"
            "  font-family: monospace;"
            "  font-size: 11px;"
            "  padding: 6px;"
            "}"
            "QLabel#updatePromptKeyHint {"
            "  color: #787B90;"
            "  font-size: 11px;"
            "  background: transparent;"
            "}"
            "QPushButton#updateLaterButton, QPushButton#updateSkipButton {"
            "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #3A3945, stop:1 #2F2E38);"
            "  color: #F0EFF6;"
            "  border: 1px solid rgba(255, 255, 255, 32);"
            "  border-radius: 10px;"
            "  padding: 8px 14px;"
            "  font-size: 13px;"
            "  font-weight: 600;"
            "  min-height: 22px;"
            "}"
            "QPushButton#updateLaterButton:hover, QPushButton#updateSkipButton:hover {"
            "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #464554, stop:1 #383743);"
            "  border: 1px solid rgba(255, 255, 255, 48);"
            "}"
            "QPushButton#updateLaterButton:pressed, QPushButton#updateSkipButton:pressed {"
            "  background-color: #2A2932;"
            "}"
            "QPushButton#updateLaterButton:focus, QPushButton#updateSkipButton:focus {"
            "  border: 2px solid %1;"
            "}"
            "QPushButton#updateLaterButton:disabled, QPushButton#updateSkipButton:disabled {"
            "  color: #6B6D7E;"
            "}"
            "QPushButton#updateConfirmButton {"
            "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #F3B321, stop:1 #D97917);"
            "  color: #17161B;"
            "  border: 1px solid rgba(255, 230, 140, 145);"
            "  border-radius: 10px;"
            "  padding: 8px 14px;"
            "  font-size: 13px;"
            "  font-weight: 700;"
            "  min-height: 22px;"
            "}"
            "QPushButton#updateConfirmButton:hover {"
            "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #FFC63B, stop:1 #E88721);"
            "  border: 1px solid rgba(255, 240, 175, 190);"
            "}"
            "QPushButton#updateConfirmButton:pressed {"
            "  background-color: #C36912;"
            "}"
            "QPushButton#updateConfirmButton:focus {"
            "  border: 2px solid #FFFFFF;"
            "}"
            "QPushButton#updateConfirmButton:disabled {"
            "  background: #6B5733;"
            "  color: #2B2A30;"
            "}"
        ).arg(QString::fromLatin1(GhosttyUnionTheme::kGoldHex)));

        auto *shadow = new QGraphicsDropShadowEffect(m_card);
        shadow->setBlurRadius(46.0);
        shadow->setOffset(0.0, 14.0);
        shadow->setColor(QColor(0, 0, 0, 195));
        m_card->setGraphicsEffect(shadow);

        auto *cardLayout = new QVBoxLayout(m_card);
        cardLayout->setContentsMargins(24, 24, 24, 18);
        cardLayout->setSpacing(10);

        auto *badgeRow = new QHBoxLayout();
        badgeRow->addStretch(1);
        badgeRow->addWidget(new ModalSessionBadge(m_card));
        badgeRow->addStretch(1);
        cardLayout->addLayout(badgeRow);

        m_titleLabel = new QLabel(QStringLiteral("Update Available"), m_card);
        m_titleLabel->setObjectName(QStringLiteral("updatePromptTitle"));
        m_titleLabel->setAlignment(Qt::AlignHCenter);
        cardLayout->addWidget(m_titleLabel);

        auto *pillWrap = new QHBoxLayout();
        pillWrap->addStretch(1);
        auto *summaryPill = new QFrame(m_card);
        summaryPill->setObjectName(QStringLiteral("updatePromptSummaryPill"));
        auto *pillLayout = new QHBoxLayout(summaryPill);
        pillLayout->setContentsMargins(10, 5, 10, 5);
        pillLayout->setSpacing(7);

        auto *summaryDot = new QLabel(QStringLiteral("●"), summaryPill);
        summaryDot->setObjectName(QStringLiteral("updatePromptSummaryDot"));
        pillLayout->addWidget(summaryDot);

        m_summaryLabel = new QLabel(summaryPill);
        m_summaryLabel->setObjectName(QStringLiteral("updatePromptSummaryText"));
        pillLayout->addWidget(m_summaryLabel);

        pillWrap->addWidget(summaryPill);
        pillWrap->addStretch(1);
        cardLayout->addLayout(pillWrap);

        m_bodyLabel = new QLabel(m_card);
        m_bodyLabel->setObjectName(QStringLiteral("updatePromptBody"));
        m_bodyLabel->setAlignment(Qt::AlignHCenter);
        m_bodyLabel->setWordWrap(true);
        cardLayout->addWidget(m_bodyLabel);

        m_logOutput = new QPlainTextEdit(m_card);
        m_logOutput->setObjectName(QStringLiteral("updateLogOutput"));
        m_logOutput->setReadOnly(true);
        m_logOutput->setMaximumHeight(160);
        m_logOutput->hide();
        cardLayout->addWidget(m_logOutput);

        cardLayout->addSpacing(8);

        auto *btnRow = new QHBoxLayout();
        btnRow->setSpacing(10);

        m_laterBtn = new QPushButton(QStringLiteral("Later"), m_card);
        m_laterBtn->setObjectName(QStringLiteral("updateLaterButton"));
        m_laterBtn->setAutoDefault(false);
        m_laterBtn->setDefault(false);
        m_laterBtn->setCursor(Qt::PointingHandCursor);

        m_skipBtn = new QPushButton(QStringLiteral("Skip Version"), m_card);
        m_skipBtn->setObjectName(QStringLiteral("updateSkipButton"));
        m_skipBtn->setAutoDefault(false);
        m_skipBtn->setDefault(false);
        m_skipBtn->setCursor(Qt::PointingHandCursor);

        m_confirmBtn = new QPushButton(QStringLiteral("Update Now"), m_card);
        m_confirmBtn->setObjectName(QStringLiteral("updateConfirmButton"));
        m_confirmBtn->setAutoDefault(false);
        m_confirmBtn->setDefault(false);
        m_confirmBtn->setCursor(Qt::PointingHandCursor);

        connect(m_laterBtn, &QPushButton::clicked, this, [this]() { triggerLater(); });
        connect(m_skipBtn, &QPushButton::clicked, this, [this]() { triggerSkip(); });
        connect(m_confirmBtn, &QPushButton::clicked, this, [this]() { triggerConfirm(); });

        btnRow->addWidget(m_laterBtn, 1);
        btnRow->addWidget(m_skipBtn, 1);
        btnRow->addWidget(m_confirmBtn, 1);
        cardLayout->addLayout(btnRow);

        cardLayout->addSpacing(2);
        auto *hintLabel = new QLabel(QStringLiteral("Esc  Later   ·   ← →  Switch   ·   Enter  Confirm"), m_card);
        hintLabel->setObjectName(QStringLiteral("updatePromptKeyHint"));
        hintLabel->setAlignment(Qt::AlignHCenter);
        cardLayout->addWidget(hintLabel);

        centerRow->addWidget(m_card);
        centerRow->addStretch(1);
        outerLayout->addLayout(centerRow);
        outerLayout->addStretch(1);

        m_revealAnim = new QVariantAnimation(this);
        m_revealAnim->setDuration(140);
        m_revealAnim->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_revealAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            m_revealProgress = v.toReal();
            if (m_card) {
                m_card->setRevealProgress(m_revealProgress);
            }
            update();
        });
    }

    ~UpdatePromptModalOverlay() override {
        if (m_proc) {
            static_cast<void>(m_proc->disconnect(this));
            m_proc->kill();
            m_proc->waitForFinished(500);
            m_proc.clear();
        }
    }

    void present(const GhosttyUnionUpdate::ReleaseInfo &info, MainWindow *owner) {
        if (m_proc && m_proc->state() != QProcess::NotRunning) {
            return;
        }
        m_info = info;
        m_owner = owner;
        m_mode = ActionMode::PromptUpdate;
        m_copyCommand.clear();

        m_titleLabel->setText(QStringLiteral("Update Available"));
        m_summaryLabel->setText(
            QStringLiteral("v%1 -> %2").arg(GhosttyUnionUpdate::currentVersion(), info.tagName));
        if (GhosttyUnionUpdate::isPackagedBuild()) {
            redirectToPackagedCopyCommand();
            m_logOutput->clear();
            m_logOutput->hide();
            m_laterBtn->setText(QStringLiteral("Later"));
            m_laterBtn->setEnabled(true);
            m_laterBtn->show();
            m_skipBtn->setText(QStringLiteral("Skip Version"));
            m_skipBtn->setEnabled(true);
            m_skipBtn->show();
            m_confirmBtn->setText(QStringLiteral("Copy Command"));
            m_confirmBtn->setEnabled(!m_copyCommand.isEmpty());
            m_confirmBtn->show();
            showModalCard(m_confirmBtn);
            return;
        }
        if (!info.releaseName.isEmpty() && info.releaseName != info.tagName) {
            m_bodyLabel->setText(QStringLiteral("%1 is available to pull and install (installed: v%2).")
                                     .arg(info.releaseName, GhosttyUnionUpdate::currentVersion()));
        } else {
            m_bodyLabel->setText(QStringLiteral("Ghostty Union %1 is available to pull and install (installed: v%2).")
                                     .arg(info.tagName, GhosttyUnionUpdate::currentVersion()));
        }

        m_logOutput->clear();
        m_logOutput->hide();
        m_laterBtn->setText(QStringLiteral("Later"));
        m_laterBtn->setEnabled(true);
        m_laterBtn->show();
        m_skipBtn->setText(QStringLiteral("Skip Version"));
        m_skipBtn->setEnabled(true);
        m_skipBtn->show();
        m_confirmBtn->setText(QStringLiteral("Update Now"));
        m_confirmBtn->setEnabled(true);
        m_confirmBtn->show();

        showModalCard(m_confirmBtn);
    }

    void presentChecking(MainWindow *owner) {
        if (m_proc && m_proc->state() != QProcess::NotRunning) {
            return;
        }
        m_owner = owner;
        m_mode = ActionMode::Checking;
        m_copyCommand.clear();

        m_titleLabel->setText(QStringLiteral("Checking for Updates..."));
        m_summaryLabel->setText(
            QStringLiteral("v%1").arg(GhosttyUnionUpdate::currentVersion()));
        m_bodyLabel->setText(QStringLiteral(
            "Querying GitHub Releases for a newer version of Ghostty Union..."));

        m_logOutput->clear();
        m_logOutput->hide();
        m_laterBtn->setText(QStringLiteral("Close"));
        m_laterBtn->setEnabled(true);
        m_laterBtn->show();
        m_skipBtn->hide();
        m_confirmBtn->hide();

        showModalCard(m_laterBtn);
    }

    void presentUpToDate(const QString &latestTag, MainWindow *owner) {
        if (m_proc && m_proc->state() != QProcess::NotRunning) {
            return;
        }
        m_owner = owner;
        m_mode = ActionMode::UpToDate;
        m_copyCommand.clear();

        const QString cur = GhosttyUnionUpdate::currentVersion();
        m_titleLabel->setText(QStringLiteral("Up to Date"));
        m_summaryLabel->setText(latestTag.isEmpty()
                                    ? QStringLiteral("v%1").arg(cur)
                                    : QStringLiteral("v%1 (%2)").arg(cur, latestTag));
        m_bodyLabel->setText(QStringLiteral(
            "You are already running the latest release of Ghostty Union."));

        m_logOutput->clear();
        m_logOutput->hide();
        m_laterBtn->hide();
        m_skipBtn->hide();
        m_confirmBtn->setText(QStringLiteral("OK"));
        m_confirmBtn->setEnabled(true);
        m_confirmBtn->show();

        showModalCard(m_confirmBtn);
    }

    void presentCheckFailed(const QString &reason, MainWindow *owner) {
        if (m_proc && m_proc->state() != QProcess::NotRunning) {
            return;
        }
        m_owner = owner;
        m_mode = ActionMode::CheckFailed;
        m_copyCommand.clear();

        m_titleLabel->setText(QStringLiteral("Update Check Failed"));
        m_summaryLabel->setText(
            QStringLiteral("v%1").arg(GhosttyUnionUpdate::currentVersion()));
        m_bodyLabel->setText(
            QStringLiteral("Could not check GitHub Releases (%1).").arg(reason));

        m_logOutput->clear();
        m_logOutput->hide();
        m_laterBtn->setText(QStringLiteral("Close"));
        m_laterBtn->setEnabled(true);
        m_laterBtn->show();
        m_skipBtn->hide();
        m_confirmBtn->setText(QStringLiteral("Retry"));
        m_confirmBtn->setEnabled(true);
        m_confirmBtn->show();

        showModalCard(m_confirmBtn);
    }

    [[nodiscard]] bool isInstalling() const {
        return m_mode == ActionMode::Installing || (m_proc && m_proc->state() != QProcess::NotRunning);
    }

    void dismiss() {
        m_revealAnim->stop();
        m_frostedBackdrop = {};
        hide();
    }

protected:
    void paintEvent(QPaintEvent * /*event*/) override {
        QPainter p(this);
        const qreal t = std::clamp(m_revealProgress, 0.25, 1.0);

        if (!m_frostedBackdrop.isNull()) {
            p.save();
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            p.setOpacity(0.92 * t);
            p.drawPixmap(rect(), m_frostedBackdrop);
            p.restore();
        }

        const QPointF center(width() * 0.5, height() * 0.5);
        const qreal rad = std::max(width(), height()) * 0.72;
        QRadialGradient scrim(center, std::max(1.0, rad));
        scrim.setColorAt(0.0, QColor(0x11, 0x10, 0x16, static_cast<int>(155.0 * t)));
        scrim.setColorAt(1.0, QColor(0x09, 0x08, 0x0C, static_cast<int>(222.0 * t)));
        p.fillRect(rect(), scrim);
    }

    void mousePressEvent(QMouseEvent *event) override {
        if (m_mode != ActionMode::Installing && m_card &&
            !m_card->geometry().contains(event->position().toPoint())) {
            triggerLater();
        }
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override { event->accept(); }
    void mouseMoveEvent(QMouseEvent *event) override { event->accept(); }
    void wheelEvent(QWheelEvent *event) override { event->accept(); }

    bool focusNextPrevChild(bool next) override {
        return stepFocus(next ? 1 : -1);
    }

    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Escape) {
            if (m_mode != ActionMode::Installing) {
                triggerLater();
            }
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Left) {
            stepFocus(-1);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Right) {
            stepFocus(1);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            if (m_laterBtn && m_laterBtn->isVisible() && m_laterBtn->isEnabled() && m_laterBtn->hasFocus()) {
                triggerLater();
            } else if (m_skipBtn && m_skipBtn->isVisible() && m_skipBtn->isEnabled() && m_skipBtn->hasFocus()) {
                triggerSkip();
            } else if (m_confirmBtn && m_confirmBtn->isVisible() && m_confirmBtn->isEnabled()) {
                triggerConfirm();
            }
            event->accept();
            return;
        }
        event->accept();
    }

private:
    enum class ActionMode {
        Checking,
        UpToDate,
        CheckFailed,
        PromptUpdate,
        Installing,
        CopyCommand,
        RestartReady,
    };

    void showModalCard(QWidget *focusTarget) {
        if (!isVisible()) {
            m_frostedBackdrop = {};
            if (QWidget *pw = parentWidget()) {
                setGeometry(pw->rect());
                m_frostedBackdrop = createFrostedBackdrop(pw->grab());
            }
            m_revealProgress = 0.0;
            if (m_card) {
                m_card->setRevealProgress(0.0);
            }
            raise();
            show();
            m_revealAnim->stop();
            m_revealAnim->setStartValue(0.0);
            m_revealAnim->setEndValue(1.0);
            m_revealAnim->start();
        } else {
            m_revealProgress = 1.0;
            if (m_card) {
                m_card->setRevealProgress(1.0);
            }
            raise();
        }
        if (focusTarget) {
            focusTarget->setFocus(Qt::PopupFocusReason);
        }
        update();
    }

    bool stepFocus(int delta) {
        QList<QPushButton *> ring;
        for (QPushButton *btn : {m_laterBtn, m_skipBtn, m_confirmBtn}) {
            if (btn && btn->isVisible() && btn->isEnabled()) {
                ring.append(btn);
            }
        }
        if (ring.isEmpty()) {
            return false;
        }
        int cur = -1;
        for (int i = 0; i < ring.size(); ++i) {
            if (ring[i]->hasFocus()) {
                cur = i;
                break;
            }
        }
        const int target = (cur < 0) ? 0 : (cur + delta + ring.size()) % ring.size();
        ring[target]->setFocus(Qt::TabFocusReason);
        return true;
    }

    void redirectToPackagedCopyCommand() {
        const QString pmId = GhosttyUnionUpdate::packageManagerId();
        const GhosttyUnionUpdate::PackageManager pm =
            GhosttyUnionUpdate::parsePackageManager(pmId);
        m_mode = ActionMode::CopyCommand;
        m_copyCommand = GhosttyUnionUpdate::packageUpgradeCommand(pm);
        m_bodyLabel->setText(GhosttyUnionUpdate::packagedUpdateDialogBody(
            pm, m_info.tagName, GhosttyUnionUpdate::currentVersion()));
        std::fprintf(stderr,
                     "[ghostty-union] update.dialog.packaged_mode_redirect "
                     "package_manager=%s action=copy_command\n",
                     pmId.toUtf8().constData());
        std::fflush(stderr);
    }

    void appendLogChunk(const QByteArray &raw) {
        if (raw.isEmpty() || !m_logOutput) {
            return;
        }
        m_logOutput->moveCursor(QTextCursor::End);
        m_logOutput->insertPlainText(QString::fromUtf8(raw));
        if (QScrollBar *sb = m_logOutput->verticalScrollBar()) {
            sb->setValue(sb->maximum());
        }
    }

    void triggerLater() {
        if (m_mode == ActionMode::Installing) {
            return;
        }
        if (m_owner) {
            m_owner->dismissUpdateModal(/*restoreFocus=*/true);
        } else {
            dismiss();
        }
    }

    void triggerSkip() {
        if (m_mode == ActionMode::Installing) {
            return;
        }
        GhosttyUnionUpdate::UpdateState state = GhosttyUnionUpdate::loadUpdateState();
        state.skippedVersion = m_info.tagName;
        static_cast<void>(GhosttyUnionUpdate::saveUpdateState(state));
        if (m_owner) {
            m_owner->dismissUpdateModal(/*restoreFocus=*/true);
        } else {
            dismiss();
        }
    }

    void triggerConfirm() {
        if (m_mode == ActionMode::UpToDate) {
            triggerLater();
            return;
        }
        if (m_mode == ActionMode::CheckFailed) {
            if (m_owner) {
                m_owner->checkForUpdatesNow();
            }
            return;
        }
        if (m_mode == ActionMode::CopyCommand) {
            if (QClipboard *cb = QApplication::clipboard()) {
                cb->setText(m_copyCommand);
            }
            m_bodyLabel->setText(
                QStringLiteral("Copied command to clipboard:\n%1").arg(m_copyCommand));
            return;
        }

        if (m_mode == ActionMode::RestartReady) {
            const QList<MainWindow *> wins = MainWindow::openWindows();
            if (m_owner) {
                static_cast<void>(m_owner->saveSessionLayout(wins.size() > 1));
            }
            for (MainWindow *mw : wins) {
                if (mw) {
                    mw->m_bypassSavePrompt = true;
                }
            }
            const QString exe = QCoreApplication::applicationFilePath();
            if (!QProcess::startDetached(exe, {})) {
                m_bodyLabel->setText(
                    QStringLiteral("Installed %1, but could not relaunch %2 automatically. Please restart manually.")
                        .arg(m_info.tagName, exe));
                return;
            }
            QApplication::quit();
            return;
        }

        if (m_mode != ActionMode::PromptUpdate) {
            return;
        }

        if (GhosttyUnionUpdate::isPackagedBuild()) {
            redirectToPackagedCopyCommand();
            if (!m_copyCommand.isEmpty()) {
                if (QClipboard *cb = QApplication::clipboard()) {
                    cb->setText(m_copyCommand);
                }
                m_bodyLabel->setText(
                    QStringLiteral("Copied command to clipboard:\n%1").arg(m_copyCommand));
            }
            m_confirmBtn->setText(QStringLiteral("Copy Command"));
            m_confirmBtn->setEnabled(!m_copyCommand.isEmpty());
            return;
        }

        const QString scriptPath = GhosttyUnionUpdate::resolveUpdateScriptPath();
        if (scriptPath.isEmpty()) {
            m_bodyLabel->setText(
                QStringLiteral("Could not locate the update script next to Ghostty Union. Re-run the installer to update to %1.")
                    .arg(m_info.tagName));
            return;
        }

#if defined(Q_OS_WIN)
        const QString psExe = GhosttyUnionUpdate::resolveWindowsPowerShellExecutable();
        if (psExe.isEmpty()) {
            m_bodyLabel->setText(
                QStringLiteral("Could not locate a working pwsh.exe or powershell.exe to run %1.")
                    .arg(GhosttyUnionUpdate::normalizeWindowsPath(scriptPath)));
            return;
        }

        const QList<MainWindow *> wins = MainWindow::openWindows();
        if (m_owner) {
            static_cast<void>(m_owner->saveSessionLayout(wins.size() > 1));
        }

        const QStringList args = GhosttyUnionUpdate::buildWindowsUpdaterArguments(
            scriptPath,
            m_info.tagName,
            QCoreApplication::applicationDirPath(),
            QCoreApplication::applicationPid(),
            /*pauseOnError=*/true);

        // Ghostty Union is built with WIN32_EXECUTABLE TRUE (GetConsoleWindow() == nullptr),
        // so static QProcess::startDetached() injects CREATE_NO_WINDOW and runs PowerShell
        // completely invisibly. Explicitly allocate a visible console window with clean
        // standard handles and no inherited handles before exiting so the user sees progress
        // and any error messages.
        QProcess updaterProc;
        updaterProc.setProgram(psExe);
        updaterProc.setArguments(args);
        updaterProc.setWorkingDirectory(QDir::toNativeSeparators(QDir::homePath()));
        updaterProc.setCreateProcessArgumentsModifier(
            [](QProcess::CreateProcessArguments *cpArgs) {
                cpArgs->flags = (cpArgs->flags & ~(CREATE_NO_WINDOW | DETACHED_PROCESS)) |
                                CREATE_NEW_CONSOLE;
                cpArgs->inheritHandles = false;
                if (cpArgs->startupInfo) {
                    cpArgs->startupInfo->dwFlags &= ~STARTF_USESTDHANDLES;
                    cpArgs->startupInfo->dwFlags |= STARTF_USESHOWWINDOW;
                    cpArgs->startupInfo->wShowWindow = static_cast<WORD>(SW_SHOWNORMAL);
                    cpArgs->startupInfo->hStdInput = nullptr;
                    cpArgs->startupInfo->hStdOutput = nullptr;
                    cpArgs->startupInfo->hStdError = nullptr;
                }
            });
        if (!updaterProc.startDetached()) {
            m_bodyLabel->setText(
                QStringLiteral("Failed to launch Windows updater (%1).")
                    .arg(GhosttyUnionUpdate::normalizeWindowsPath(scriptPath)));
            return;
        }
        for (MainWindow *mw : wins) {
            if (mw) {
                mw->m_bypassSavePrompt = true;
            }
        }
        QApplication::quit();
#else
        const QString prefix = GhosttyUnionUpdate::inferInstallPrefix();
        if (!GhosttyUnionUpdate::isDirectoryWritableForInstall(prefix)) {
            m_mode = ActionMode::CopyCommand;
            m_copyCommand = QStringLiteral("ghostty-union-update --ref %1").arg(m_info.tagName);
            m_bodyLabel->setText(QStringLiteral(
                "Install prefix %1 requires elevated permissions. Run this command in a terminal:\n%2")
                                     .arg(prefix, m_copyCommand));
            m_confirmBtn->setText(QStringLiteral("Copy Command"));
            return;
        }

        m_mode = ActionMode::Installing;
        m_titleLabel->setText(QStringLiteral("Installing Update..."));
        m_bodyLabel->setText(
            QStringLiteral("Pulling and installing Ghostty Union %1 into %2...")
                .arg(m_info.tagName, prefix));
        m_laterBtn->setEnabled(false);
        m_skipBtn->setEnabled(false);
        m_skipBtn->hide();
        m_confirmBtn->setEnabled(false);
        m_logOutput->clear();
        m_logOutput->show();

        auto *proc = new QProcess(this);
        m_proc = proc;
        proc->setProcessChannelMode(QProcess::MergedChannels);
        connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc]() {
            appendLogChunk(proc->readAllStandardOutput());
        });
        connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError err) {
            if (err == QProcess::FailedToStart && m_proc == proc) {
                m_proc.clear();
                proc->deleteLater();
                m_mode = ActionMode::PromptUpdate;
                m_titleLabel->setText(QStringLiteral("Update Failed"));
                m_bodyLabel->setText(QStringLiteral("Failed to start updater process."));
                m_laterBtn->setEnabled(true);
                m_skipBtn->setEnabled(true);
                m_skipBtn->show();
                m_confirmBtn->setText(QStringLiteral("Update Now"));
                m_confirmBtn->setEnabled(true);
            }
        });
        connect(proc, &QProcess::finished, this,
                [this, proc](int exitCode, QProcess::ExitStatus exitStatus) {
                    appendLogChunk(proc->readAllStandardOutput());
                    if (m_proc == proc) {
                        m_proc.clear();
                    }
                    proc->deleteLater();

                    if (exitStatus == QProcess::NormalExit && exitCode == 0) {
                        m_mode = ActionMode::RestartReady;
                        m_titleLabel->setText(QStringLiteral("Update Installed"));
                        m_bodyLabel->setText(QStringLiteral(
                            "Ghostty Union %1 is installed. Restart now to switch to the updated version.")
                                                 .arg(m_info.tagName));
                        m_laterBtn->setEnabled(true);
                        m_confirmBtn->setText(QStringLiteral("Restart Now"));
                        m_confirmBtn->setEnabled(true);
                        m_confirmBtn->setFocus(Qt::PopupFocusReason);
                    } else {
                        m_mode = ActionMode::PromptUpdate;
                        m_titleLabel->setText(QStringLiteral("Update Failed"));
                        m_bodyLabel->setText(QStringLiteral(
                            "Update exited with code %1. Review the log below or run ghostty-union-update in a terminal.")
                                                 .arg(exitCode));
                        m_laterBtn->setEnabled(true);
                        m_skipBtn->setEnabled(true);
                        m_skipBtn->show();
                        m_confirmBtn->setText(QStringLiteral("Update Now"));
                        m_confirmBtn->setEnabled(true);
                    }
                });
        proc->start(scriptPath, {
            QStringLiteral("--yes"),
            QStringLiteral("--ref"),
            m_info.tagName,
            QStringLiteral("--prefix"),
            prefix,
        });
#endif
    }

    ModalCardWidget *m_card = nullptr;
    QLabel *m_titleLabel = nullptr;
    QLabel *m_summaryLabel = nullptr;
    QLabel *m_bodyLabel = nullptr;
    QPlainTextEdit *m_logOutput = nullptr;
    QPushButton *m_laterBtn = nullptr;
    QPushButton *m_skipBtn = nullptr;
    QPushButton *m_confirmBtn = nullptr;
    QVariantAnimation *m_revealAnim = nullptr;
    QPixmap m_frostedBackdrop;
    qreal m_revealProgress = 1.0;
    QPointer<MainWindow> m_owner;
    QPointer<QProcess> m_proc;
    GhosttyUnionUpdate::ReleaseInfo m_info;
    ActionMode m_mode = ActionMode::PromptUpdate;
    QString m_copyCommand;
};

MainWindow::MainWindow(const QString &initialCwd,
                       QWidget *parent,
                       std::optional<GhosttyUnionTheme::TerminalThemeId> themeOverride,
                       const std::optional<GhosttyUnionShell::ShellProfile> &initialProfile,
                       const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config,
                       const GhosttyUnionConfig::CliConfigOverrides &cliOverrides,
                       const QList<GhosttyUnionConfig::ConfigDiagnostic> &startupDiagnostics,
                       GhosttyUnionConfig::AppConfigWatcher *configWatcher,
                       GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry,
                       GhosttyUnionHandoff::MobileHandoffController *handoffController)
    : QMainWindow(parent),
      m_handoffController(handoffController),
      m_workspaceRegistry(workspaceRegistry),
      m_themeId(themeOverride.value_or(
          config ? config->theme.name : GhosttyUnionTheme::loadSavedTerminalTheme())),
      m_config(config ? config : GhosttyUnionConfig::AppConfig::defaults()),
      m_cliOverrides(cliOverrides),
      m_diagnostics(startupDiagnostics),
      m_configWatcher(configWatcher),
      m_telemetryVisible(m_config->telemetry.visible) {
    if (!m_workspaceRegistry) {
        m_workspaceRegistry = new GhosttyUnionWorkspace::WorkspaceRegistry(QString(), this);
    }
    if (!m_handoffController) {
        m_handoffController = new GhosttyUnionHandoff::MobileHandoffController({}, {}, {}, false, this);
        m_handoffController->applyConfig(m_config);
    }
    if (themeOverride.has_value()) {
        m_cliOverrides.themeOverride = themeOverride;
    }
    initWindowChrome();
    const GhosttyUnionShell::ShellProfile targetProfile =
        (initialProfile.has_value() && initialProfile->isValid())
            ? *initialProfile
            : GhosttyUnionShell::resolveDefaultProfile(
                  GhosttyUnionShell::discoverProfiles(
                      GhosttyUnionConfig::buildShellDiscoveryContext(*m_config, m_sessionDefaultProfileOverride)));
    const QString resolvedCwd = GhosttyUnionShell::resolveInitialCwd(
        targetProfile, initialCwd, QString(), std::nullopt,
        GhosttyUnionShell::currentTargetOs(), QDir::currentPath());
    addNewTab(resolvedCwd, targetProfile);
}

MainWindow::MainWindow(const GhosttyUnionSession::SessionWindowState &sessionState,
                       QWidget *parent,
                       std::optional<GhosttyUnionTheme::TerminalThemeId> themeOverride,
                       const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config,
                       const GhosttyUnionConfig::CliConfigOverrides &cliOverrides,
                       const QList<GhosttyUnionConfig::ConfigDiagnostic> &startupDiagnostics,
                       GhosttyUnionConfig::AppConfigWatcher *configWatcher,
                       GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry,
                       GhosttyUnionHandoff::MobileHandoffController *handoffController)
    : QMainWindow(parent),
      m_handoffController(handoffController),
      m_workspaceRegistry(workspaceRegistry),
      m_themeId(themeOverride.value_or(
          config ? config->theme.name : GhosttyUnionTheme::loadSavedTerminalTheme())),
      m_config(config ? config : GhosttyUnionConfig::AppConfig::defaults()),
      m_cliOverrides(cliOverrides),
      m_diagnostics(startupDiagnostics),
      m_configWatcher(configWatcher),
      m_telemetryVisible(m_config->telemetry.visible) {
    if (!m_workspaceRegistry) {
        m_workspaceRegistry = new GhosttyUnionWorkspace::WorkspaceRegistry(QString(), this);
    }
    if (!m_handoffController) {
        m_handoffController = new GhosttyUnionHandoff::MobileHandoffController({}, {}, {}, false, this);
        m_handoffController->applyConfig(m_config);
    }
    if (themeOverride.has_value()) {
        m_cliOverrides.themeOverride = themeOverride;
    }
    initWindowChrome();
    restoreSessionWindowState(sessionState);
}

MainWindow::MainWindow(const GhosttyUnionWorkspace::WorkspacePreset &preset,
                       std::optional<GhosttyUnionTheme::TerminalThemeId> themeOverride,
                       const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config,
                       const GhosttyUnionConfig::CliConfigOverrides &cliOverrides,
                       const QList<GhosttyUnionConfig::ConfigDiagnostic> &startupDiagnostics,
                       GhosttyUnionConfig::AppConfigWatcher *configWatcher,
                       GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry,
                       GhosttyUnionHandoff::MobileHandoffController *handoffController)
    : QMainWindow(nullptr),
      m_handoffController(handoffController),
      m_workspaceRegistry(workspaceRegistry),
      m_themeId(themeOverride.value_or(
          config ? config->theme.name : GhosttyUnionTheme::loadSavedTerminalTheme())),
      m_config(config ? config : GhosttyUnionConfig::AppConfig::defaults()),
      m_cliOverrides(cliOverrides),
      m_diagnostics(startupDiagnostics),
      m_configWatcher(configWatcher),
      m_telemetryVisible(m_config->telemetry.visible) {
    if (!m_workspaceRegistry) {
        m_workspaceRegistry = new GhosttyUnionWorkspace::WorkspaceRegistry(QString(), this);
    }
    if (!m_handoffController) {
        m_handoffController = new GhosttyUnionHandoff::MobileHandoffController({}, {}, {}, false, this);
        m_handoffController->applyConfig(m_config);
    }
    if (themeOverride.has_value()) {
        m_cliOverrides.themeOverride = themeOverride;
    }
    initWindowChrome();
    if (!appendWorkspacePresetTabs(preset)) {
        addNewTab(QDir::currentPath());
    }
}

MainWindow::~MainWindow() {
    teardownHelpHost();
    if (qApp) {
        qApp->removeEventFilter(this);
    }
    if (g_trayController) {
        g_trayController->notifyWindowsChanged();
    }
}

void MainWindow::initWindowChrome() {
    setObjectName(QStringLiteral("GhosttyUnionMainWindow"));
    setWindowTitle(QStringLiteral("ghostty-union"));
    resize(m_config->window.width, m_config->window.height);
    setStyleSheet(QStringLiteral("QMainWindow { background-color: %1; }")
                      .arg(QString::fromLatin1(GhosttyUnionTheme::kChromeDeepHex)));

    auto *central = new QWidget(this);
    central->setStyleSheet(QStringLiteral("background-color: %1;")
                               .arg(QString::fromLatin1(GhosttyUnionTheme::kChromeDeepHex)));
    auto *vbox = new QVBoxLayout(central);
    vbox->setContentsMargins(0, 0, 0, 0);
    vbox->setSpacing(0);

    // Mounted right below the title bar, directly above the optional config banner and tab bar
    m_statsBar = new StatsBarWidget(central, /*startSensorsImmediately=*/false);
    if (g_trayController && g_trayController->vpnManager()) {
        m_statsBar->setVpnManager(g_trayController->vpnManager());
    }
    m_statsBar->applyTelemetryConfig(m_config->telemetry);
    vbox->addWidget(m_statsBar);

    m_configBanner = new ConfigBannerWidget(central);
    connect(m_configBanner, &ConfigBannerWidget::openConfigRequested, this, &MainWindow::openConfigFile);
    connect(m_configBanner, &ConfigBannerWidget::reloadConfigRequested, this, &MainWindow::reloadConfig);
    vbox->addWidget(m_configBanner);
    if (!m_diagnostics.isEmpty()) {
        m_configBanner->setDiagnostics(
            GhosttyUnionConfig::resolveConfigPath(m_cliOverrides.configPath), m_diagnostics);
    }

    m_workspaceSplitter = new QSplitter(Qt::Horizontal, central);
    m_workspaceSplitter->setObjectName(QStringLiteral("workspaceSplitter"));
    m_workspaceSplitter->setHandleWidth(3);
    m_workspaceSplitter->setChildrenCollapsible(false);
    m_workspaceSplitter->setStyleSheet(QStringLiteral(
        "QSplitter#workspaceSplitter::handle { background: %1; }"
        "QSplitter#workspaceSplitter::handle:hover { background: %2; }")
                                           .arg(QString::fromLatin1(GhosttyUnionTheme::kDividerHex),
                                                QString::fromLatin1(GhosttyUnionTheme::kGoldHex)));

    auto *tabWidget = new TerminalTabWidget(m_workspaceSplitter);
    m_tabs = tabWidget;
    m_tabs->setMinimumWidth(120);
    m_tabs->setDocumentMode(true);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    m_tabs->setFocusPolicy(Qt::NoFocus);
    m_tabs->tabBar()->setFocusPolicy(Qt::NoFocus);
    m_tabs->tabBar()->setExpanding(false);
    m_tabs->tabBar()->setAutoHide(false); // Always show tab bar
    m_tabs->tabBar()->setUsesScrollButtons(true);

    if (AdaptiveTabBar *bar = tabWidget->adaptiveTabBar()) {
        bar->setOnTabContextMenu([this](int idx, const QPoint &globalPos) {
            showTabContextMenu(idx, globalPos);
        });
        bar->setOnTabDoubleClicked([this](int idx) {
            requestRenameTabAt(idx);
        });
    }

    // Solar Forge non-text tab strip chrome (active sliding glow bar is custom-painted by AdaptiveTabBar)
    m_tabs->setStyleSheet(QStringLiteral(
        "QTabWidget::pane {"
        "  border: none;"
        "  border-top: 1px solid %1;"
        "  background: %2;"
        "}"
        "QTabWidget::tab-bar {"
        "  left: 4px;"
        "}"
        "QTabBar {"
        "  background: %3;"
        "  qproperty-drawBase: 0;"
        "}"
        "QTabBar::tab {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #1D1C23, stop:1 #18171D);"
        "  color: %4;"
        "  border: 1px solid rgba(255, 255, 255, 14);"
        "  border-bottom: none;"
        "  border-top-left-radius: 8px;"
        "  border-top-right-radius: 8px;"
        "  padding: 5px 10px 6px 12px;"
        "  margin-top: 3px;"
        "  margin-right: 3px;"
        "}"
        "QTabBar::tab:hover:!selected {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #26242E, stop:1 #1E1D25);"
        "  color: #DFE1ED;"
        "  border: 1px solid rgba(255, 211, 0, 52);"
        "  border-bottom: none;"
        "}"
        "QTabBar::tab:selected {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #2C2A35, stop:1 #222126);"
        "  color: %5;"
        "  font-weight: 600;"
        "  border: 1px solid rgba(255, 211, 0, 72);"
        "  border-bottom: none;"
        "}"
        "QToolButton#newTabButton {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #272530, stop:1 #1C1B22);"
        "  color: %6;"
        "  border: 1px solid #3F3C37;"
        "  border-right: none;"
        "  border-top-left-radius: 7px;"
        "  border-bottom-left-radius: 7px;"
        "  border-top-right-radius: 0px;"
        "  border-bottom-right-radius: 0px;"
        "  font-size: 15px;"
        "  font-weight: 700;"
        "  margin: 0px;"
        "  padding: 0px;"
        "}"
        "QToolButton#newTabButton:hover {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #35323F, stop:1 #26242E);"
        "  border: 1px solid %6;"
        "  color: #FFFFFF;"
        "}"
        "QToolButton#newTabButton:pressed {"
        "  background: #1C1B22;"
        "}"
        "QToolButton#shellProfileMenuButton {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #272530, stop:1 #1C1B22);"
        "  color: %6;"
        "  border: 1px solid #3F3C37;"
        "  border-top-left-radius: 0px;"
        "  border-bottom-left-radius: 0px;"
        "  border-top-right-radius: 7px;"
        "  border-bottom-right-radius: 7px;"
        "  font-size: 13px;"
        "  font-weight: 700;"
        "  margin: 0px;"
        "  padding: 0px;"
        "}"
        "QToolButton#shellProfileMenuButton:hover {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #35323F, stop:1 #26242E);"
        "  border: 1px solid %6;"
        "  color: #FFFFFF;"
        "}"
        "QToolButton#shellProfileMenuButton:pressed {"
        "  background: #1C1B22;"
        "}"
        "QToolButton#workspaceSetupButton {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #272530, stop:1 #1C1B22);"
        "  color: %6;"
        "  border: 1px solid #3F3C37;"
        "  border-radius: 7px;"
        "  margin: 0px;"
        "  padding: 0px;"
        "}"
        "QToolButton#workspaceSetupButton:hover {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #35323F, stop:1 #26242E);"
        "  border: 1px solid %6;"
        "}"
        "QToolButton#workspaceSetupButton:pressed {"
        "  background: #1C1B22;"
        "}"
    )
        .arg(QString::fromLatin1(GhosttyUnionTheme::kDividerHex),
             QString::fromLatin1(GhosttyUnionTheme::kChromeDeepHex),
             QString::fromLatin1(GhosttyUnionTheme::kChromeDeepHex),
             QString::fromLatin1(GhosttyUnionTheme::kDimTextHex),
             QString::fromLatin1(GhosttyUnionTheme::kChromeTextHex),
             QString::fromLatin1(GhosttyUnionTheme::kGoldHex)));

    auto *cornerWrap = new QWidget(m_tabs);
    cornerWrap->setObjectName(QStringLiteral("tabBarCornerWidget"));
    cornerWrap->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    auto *cornerLayout = new QHBoxLayout(cornerWrap);
    cornerLayout->setContentsMargins(4, 3, 6, 3);
    cornerLayout->setSpacing(0);

    m_newTabButton = new QToolButton(cornerWrap);
    m_newTabButton->setObjectName(QStringLiteral("newTabButton"));
    m_newTabButton->setText(QStringLiteral("+"));
    m_newTabButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    m_newTabButton->setFixedWidth(28);
    m_newTabButton->setMinimumHeight(27);
    m_newTabButton->setAutoRaise(false);
    m_newTabButton->setCursor(Qt::PointingHandCursor);
    m_newTabButton->setFocusPolicy(Qt::NoFocus);
    connect(m_newTabButton, &QToolButton::clicked, this, [this]() {
        if (!isAnyModalVisible()) {
            addNewTab();
        }
    });

    m_shellProfileButton = new QToolButton(cornerWrap);
    m_shellProfileButton->setObjectName(QStringLiteral("shellProfileMenuButton"));
    m_shellProfileButton->setText(QStringLiteral("\u25BE"));
    m_shellProfileButton->setToolTip(QStringLiteral("Shell Profiles (New Tab / Switch Pane Shell)…"));
    m_shellProfileButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    m_shellProfileButton->setFixedWidth(28);
    m_shellProfileButton->setMinimumHeight(27);
    m_shellProfileButton->setAutoRaise(false);
    m_shellProfileButton->setCursor(Qt::PointingHandCursor);
    m_shellProfileButton->setFocusPolicy(Qt::NoFocus);
    connect(m_shellProfileButton, &QToolButton::clicked, this, [this]() {
        if (!isAnyModalVisible()) {
            showShellProfileMenu();
        }
    });

    m_setupButton = new QToolButton(cornerWrap);
    m_setupButton->setObjectName(QStringLiteral("workspaceSetupButton"));
    m_setupButton->setIcon(GhosttyUnionTheme::makeSolarForgeMenuIcon(
        GhosttyUnionTheme::MenuIcon::WorkspaceSetup, QColor(GhosttyUnionTheme::kGoldHex)));
    m_setupButton->setIconSize(QSize(14, 14));
    m_setupButton->setToolTip(QStringLiteral("Workspace Setup…"));
    m_setupButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    m_setupButton->setFixedWidth(28);
    m_setupButton->setMinimumHeight(27);
    m_setupButton->setAutoRaise(false);
    m_setupButton->setCursor(Qt::PointingHandCursor);
    m_setupButton->setFocusPolicy(Qt::NoFocus);
    connect(m_setupButton, &QToolButton::clicked, this, [this]() {
        if (!isAnyModalVisible()) {
            showWorkspaceSetupMenu();
        }
    });

    cornerLayout->addWidget(m_newTabButton);
    cornerLayout->addWidget(m_shellProfileButton);
    cornerLayout->addSpacing(4);
    cornerLayout->addWidget(m_setupButton);
    m_tabs->setCornerWidget(cornerWrap, Qt::TopRightCorner);
    refreshDefaultProfileUi();

    if (m_workspaceRegistry) {
        connect(m_workspaceRegistry, &GhosttyUnionWorkspace::WorkspaceRegistry::diagnosticRaised,
                this, [this](const QString &msg) {
                    if (m_configBanner) m_configBanner->showInfoNotice(msg);
                });
        if (m_workspaceRegistry->hasCorruptFileOnDisk() && !m_workspaceRegistry->lastDiagnostic().isEmpty() &&
            m_configBanner) {
            m_configBanner->showInfoNotice(m_workspaceRegistry->lastDiagnostic());
        }
    }

    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &MainWindow::requestCloseTabAt);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int) {
        if (auto *p = currentPane()) {
            recordTabVisit(p);
            if (!isAnyModalVisible()) {
                p->focusActive();
            }
        }
        updateWindowTitle();
    });
    connect(m_tabs->tabBar(), &QTabBar::tabMoved, this, [this](int, int) {
        scheduleWorkspaceLayoutSync();
    });
    initWorkspaceLayoutSync();

    m_helpDockContainer = new QWidget(m_workspaceSplitter);
    m_helpDockContainer->setObjectName(QStringLiteral("helpDockContainer"));
    m_helpDockContainer->setMinimumWidth(120);
    auto *dockLayout = new QVBoxLayout(m_helpDockContainer);
    dockLayout->setContentsMargins(0, 0, 0, 0);
    dockLayout->setSpacing(0);
    m_helpDockContainer->hide();

    m_workspaceSplitter->addWidget(m_tabs);
    m_workspaceSplitter->addWidget(m_helpDockContainer);
    m_workspaceSplitter->setStretchFactor(0, 1);
    m_workspaceSplitter->setStretchFactor(1, 0);
    connect(m_workspaceSplitter, &QSplitter::splitterMoved, this, [this](int, int) {
        if (!m_helpDocked || !m_helpDockContainer || !m_helpDockContainer->isVisible()) {
            return;
        }
        const int totalW = m_workspaceSplitter->width();
        if (totalW < GhosttyUnionHelp::kMinWorkspaceWidth + GhosttyUnionHelp::kMinHelpDockWidth) {
            return;
        }
        const QList<int> sizes = m_workspaceSplitter->sizes();
        if (sizes.size() >= 2 && sizes[1] > 0) {
            m_helpDockWidth = std::clamp(sizes[1],
                                         GhosttyUnionHelp::kMinHelpDockWidth,
                                         GhosttyUnionHelp::kMaxHelpDockWidth);
            GhosttyUnionHelp::saveHelpDockPreferences({true, m_helpDockWidth});
        }
    });

    vbox->addWidget(m_workspaceSplitter, 1);
    setCentralWidget(central);

    m_closeModal = new TabCloseModalOverlay(this);
    m_closeModal->setGeometry(rect());

    m_renameModal = new TabRenameModalOverlay(this);
    m_renameModal->setGeometry(rect());

    m_sessionSaveModal = new SessionSaveModalOverlay(this);
    m_sessionSaveModal->setGeometry(rect());

    m_updateModal = new UpdatePromptModalOverlay(this);
    m_updateModal->setGeometry(rect());

    m_leasedCloseModal = new GhosttyUnionHandoff::LeasedCloseModal(this);
    m_leasedCloseModal->setGeometry(rect());

    wireShortcuts();
}

void MainWindow::restoreSessionWindowState(const GhosttyUnionSession::SessionWindowState &sessionState) {
    if (!sessionState.geometry.isEmpty()) {
        restoreGeometry(sessionState.geometry);
    }

    if (sessionState.tabs.isEmpty()) {
        addNewTab(QDir::currentPath());
        return;
    }

    {
        const QSignalBlocker blocker(m_tabs);
        for (const GhosttyUnionSession::SessionTabState &tabState : sessionState.tabs) {
            if (!tabState.isValid()) {
                continue;
            }
            auto *pane = new TerminalTabPane(tabState, m_themeId, m_tabs, m_config,
                                             m_workspaceRegistry.data(), {}, {}, nullptr,
                                             m_handoffController.data());
            wirePaneSignals(pane);
            const int idx = m_tabs->addTab(pane, pane->title());
            m_tabs->setTabToolTip(idx, pane->title());
        }
    }

    if (m_tabs->count() == 0) {
        addNewTab(QDir::currentPath());
        return;
    }

    const int activeIdx = std::clamp(sessionState.activeTabIndex, 0, m_tabs->count() - 1);
    m_tabs->setCurrentIndex(activeIdx);
    if (auto *active = currentPane()) {
        recordTabVisit(active);
        active->focusActive();
    }
    updateWindowTitle();
    scheduleWorkspaceLayoutSync();
}

GhosttyUnionSession::SessionWindowState MainWindow::captureSessionState() const {
    GhosttyUnionSession::SessionWindowState winState;
    winState.geometry = saveGeometry();
    winState.maximized = isMaximized();
    winState.activeTabIndex = m_tabs ? std::max(0, m_tabs->currentIndex()) : 0;

    if (m_tabs) {
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (const auto *pane = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
                winState.tabs.append(pane->captureSessionState());
            }
        }
    }
    return winState;
}

void MainWindow::setGlobalTrayController(SystemTrayController *tray) {
    g_trayController = tray;
}

QList<MainWindow *> MainWindow::openWindows() {
    QList<MainWindow *> result;
    const QWidgetList topLevels = QApplication::topLevelWidgets();
    for (QWidget *w : topLevels) {
        auto *mw = qobject_cast<MainWindow *>(w);
        if (mw && !mw->m_isClosing && mw->m_tabs && mw->m_tabs->count() > 0) {
            result.append(mw);
        }
    }
    return result;
}

void MainWindow::resetMultiWindowSessionSavedFlagForTesting() {
    g_multiWindowLayoutSavedThisSession = false;
}

bool MainWindow::saveSessionLayout(bool includeAllWindows, const QString &filePath) const {
    const QSet<QString> prevSavedIds =
        filePath.isEmpty() ? GhosttyUnionSession::savedSessionPaneIds() : QSet<QString>{};

    GhosttyUnionSession::SessionState session;
    session.version = 1;
    QList<MainWindow *> savedWindows;

    if (includeAllWindows) {
        const QList<MainWindow *> wins = openWindows();
        for (MainWindow *mw : wins) {
            const auto state = mw->captureSessionState();
            if (state.isValid()) {
                session.windows.append(state);
                savedWindows.append(mw);
            }
        }
    }
    if (session.windows.isEmpty()) {
        const auto selfState = captureSessionState();
        if (selfState.isValid()) {
            session.windows.append(selfState);
            savedWindows.append(const_cast<MainWindow *>(this));
        }
    }

    const bool ok = GhosttyUnionSession::saveToFile(session, filePath);
    if (ok) {
        g_multiWindowLayoutSavedThisSession = (session.windows.size() > 1);
        for (MainWindow *mw : savedWindows) {
            if (mw) {
                mw->setPreserveHistoryOnDestroy(true);
            }
        }
        if (filePath.isEmpty()) {
            QSet<QString> keepIds = GhosttyUnionSession::collectPaneIds(session);
            for (const MainWindow *mw : openWindows()) {
                if (mw) {
                    keepIds.unite(mw->livePaneIds());
                }
            }
            GhosttyUnionHistory::removeSpecificPaneHistories(prevSavedIds, keepIds);
        }
    }
    return ok;
}

QSet<QString> MainWindow::livePaneIds() const {
    QSet<QString> ids;
    if (!m_tabs) {
        return ids;
    }
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (const auto *p = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
            ids.unite(p->livePaneIds());
        }
    }
    return ids;
}

void MainWindow::setPreserveHistoryOnDestroy(bool preserve) {
    if (!m_tabs) {
        return;
    }
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto *p = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
            p->setPreserveHistoryOnDestroy(preserve);
        }
    }
}

TerminalTabPane *MainWindow::currentPane() const {
    return qobject_cast<TerminalTabPane *>(m_tabs->currentWidget());
}

bool MainWindow::isTabCloseModalVisible() const {
    return m_closeModal != nullptr && m_closeModal->isVisible();
}

bool MainWindow::isTabRenameModalVisible() const {
    return m_renameModal != nullptr && m_renameModal->isVisible();
}

bool MainWindow::isSessionSaveModalVisible() const {
    return m_sessionSaveModal != nullptr && m_sessionSaveModal->isVisible();
}

bool MainWindow::isUpdateModalVisible() const {
    return m_updateModal != nullptr && m_updateModal->isVisible();
}

bool MainWindow::isCommandPaletteVisible() const {
    return m_commandPalette != nullptr && m_commandPalette->isVisible();
}

void MainWindow::dismissCommandPalette(bool restoreFocus) {
    if (m_commandPalette) {
        m_commandPalette->dismiss();
    }
    if (restoreFocus && !isAnyModalVisible()) {
        if (auto *p = currentPane()) {
            p->focusActive();
        }
    }
}

void MainWindow::openCommandPalette() {
    if (isAnyModalVisible()) {
        if (isCommandPaletteVisible()) {
            dismissCommandPalette(true);
        }
        return;
    }
    if (!m_commandPalette) {
        m_commandPalette = new CommandPaletteOverlay(this);
        connect(m_commandPalette, &CommandPaletteOverlay::closed, this, [this]() {
            if (!isAnyModalVisible()) {
                if (auto *p = currentPane()) {
                    p->focusActive();
                }
            }
        });
    }

    using A = GhosttyUnionKeybinds::ActionId;
    const QPointer<MainWindow> self(this);
    auto hint = [this](A id) -> QString {
        return m_config ? m_config->keybinds.primaryDisplayString(id) : QString();
    };

    QList<CommandPaletteItem> items;
    items.append(CommandPaletteItem{QStringLiteral("act:new_tab"), QStringLiteral("Action"),
                  QStringLiteral("New Tab"), {}, hint(A::NewTab), {QStringLiteral("tab")},
                  [self]() { if (self) self->addNewTab(); }});
    items.append(CommandPaletteItem{QStringLiteral("act:new_window"), QStringLiteral("Action"),
                  QStringLiteral("New Window"), {}, hint(A::NewWindow), {QStringLiteral("window")},
                  [self]() { if (self) self->dispatchAction(A::NewWindow); }});
    items.append(CommandPaletteItem{QStringLiteral("act:split_right"), QStringLiteral("Pane"),
                  QStringLiteral("Split Right"), {}, hint(A::SplitRight), {QStringLiteral("horizontal")},
                  [self]() { if (self) self->dispatchAction(A::SplitRight); }});
    items.append(CommandPaletteItem{QStringLiteral("act:split_down"), QStringLiteral("Pane"),
                  QStringLiteral("Split Down"), {}, hint(A::SplitDown), {QStringLiteral("vertical")},
                  [self]() { if (self) self->dispatchAction(A::SplitDown); }});
    items.append(CommandPaletteItem{QStringLiteral("act:toggle_zoom"), QStringLiteral("Pane"),
                  QStringLiteral("Toggle Split Zoom"), {}, hint(A::ToggleSplitZoom), {QStringLiteral("maximize")},
                  [self]() { if (self) self->dispatchAction(A::ToggleSplitZoom); }});
    const bool bcastOn = currentPane() && currentPane()->isBroadcastInputEnabled();
    items.append(CommandPaletteItem{QStringLiteral("act:broadcast"), QStringLiteral("Pane"),
                  bcastOn ? QStringLiteral("Disable Broadcast Input") : QStringLiteral("Enable Broadcast Input"),
                  QStringLiteral("Mirror keystrokes to all split panes in active tab"),
                  hint(A::ToggleBroadcastInput),
                  {QStringLiteral("broadcast"), QStringLiteral("mirror"), QStringLiteral("sync")},
                  [self]() { if (self) self->dispatchAction(A::ToggleBroadcastInput); }});
    items.append(CommandPaletteItem{QStringLiteral("act:find"), QStringLiteral("Search"),
                  QStringLiteral("Find in Scrollback"), {}, hint(A::Find),
                  {QStringLiteral("search"), QStringLiteral("grep")},
                  [self]() { if (self) self->dispatchAction(A::Find); }});
    items.append(CommandPaletteItem{QStringLiteral("act:save_session"), QStringLiteral("Session"),
                  QStringLiteral("Save Session Layout"), {}, hint(A::SaveSession), {QStringLiteral("layout")},
                  [self]() { if (self) self->dispatchAction(A::SaveSession); }});
    items.append(CommandPaletteItem{QStringLiteral("act:open_config"), QStringLiteral("Config"),
                  QStringLiteral("Open config.toml"), {}, hint(A::OpenConfig), {QStringLiteral("settings")},
                  [self]() { if (self) self->openConfigFile(); }});
    items.append(CommandPaletteItem{QStringLiteral("act:reload_config"), QStringLiteral("Config"),
                  QStringLiteral("Reload config.toml"), {}, hint(A::ReloadConfig), {QStringLiteral("refresh")},
                  [self]() { if (self) self->reloadConfig(); }});
    items.append(CommandPaletteItem{QStringLiteral("act:help"), QStringLiteral("Help"),
                  QStringLiteral("Config & Keymap Guide"), {}, {}, {QStringLiteral("shortcuts"), QStringLiteral("keys")},
                  [self]() { if (self) self->openHelpGuide(); }});
    items.append(CommandPaletteItem{QStringLiteral("act:telemetry"), QStringLiteral("View"),
                  QStringLiteral("Toggle Telemetry Bar"), {}, hint(A::ToggleTelemetryBar), {QStringLiteral("stats")},
                  [self]() { if (self) self->toggleTelemetryBar(); }});
    items.append(CommandPaletteItem{QStringLiteral("act:updates"), QStringLiteral("App"),
                  QStringLiteral("Check for Updates"), {}, {}, {QStringLiteral("upgrade")},
                  [self]() { if (self) self->checkForUpdatesNow(); }});
    items.append(CommandPaletteItem{QStringLiteral("act:manage_ws"), QStringLiteral("Workspace"),
                  QStringLiteral("Manage Workspace Presets\u2026"), {}, {}, {QStringLiteral("preset")},
                  [self]() { if (self) self->openWorkspaceSetupDialog(false); }});

#if GHOSTTY_UNION_HAS_HANDOFF
    if (m_handoffController) {
        if (m_handoffController->isHandoffActive() || hasAnyMobileLeasedPane()) {
            items.append(CommandPaletteItem{QStringLiteral("mob:pull"), QStringLiteral("Mobile"),
                          QStringLiteral("Pull Back All from Mobile"), {}, {}, {QStringLiteral("handoff")},
                          [self]() { if (self) self->pullBackAllFromMobile(); }});
        } else {
            items.append(CommandPaletteItem{QStringLiteral("mob:send"), QStringLiteral("Mobile"),
                          QStringLiteral("Send Workspace to Mobile"), {}, {}, {QStringLiteral("handoff")},
                          [self]() { if (self) self->sendWorkspaceToMobile(); }});
        }
        items.append(CommandPaletteItem{QStringLiteral("mob:pair"), QStringLiteral("Mobile"),
                      QStringLiteral("Pair Mobile\u2026"), {}, {}, {QStringLiteral("qr")},
                      [self]() { if (self) self->openMobilePairDialog(); }});
    }
#endif

    if (m_tabs) {
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (auto *p = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
                items.append(CommandPaletteItem{QStringLiteral("tab:%1").arg(i), QStringLiteral("Tab"),
                              p->title(),
                              QStringLiteral("Tab %1 · %2").arg(i + 1).arg(p->currentWorkingDirectory()),
                              {}, {QStringLiteral("switch")},
                              [self, i]() {
                                  if (self && self->m_tabs && i >= 0 && i < self->m_tabs->count()) {
                                      self->m_tabs->setCurrentIndex(i);
                                  }
                              }});
            }
        }
    }

    if (m_workspaceRegistry) {
        for (const auto &preset : m_workspaceRegistry->presets()) {
            const QString id = preset.id;
            items.append(CommandPaletteItem{QStringLiteral("ws:%1").arg(id), QStringLiteral("Workspace"),
                          preset.name, QStringLiteral("Launch workspace preset"), {},
                          {QStringLiteral("launch"), QStringLiteral("project")},
                          [self, id]() { if (self) self->launchWorkspacePreset(id, false); }});
        }
        for (const auto &cmd : m_workspaceRegistry->commands()) {
            const QString text = cmd.command;
            items.append(CommandPaletteItem{QStringLiteral("cmd:%1").arg(cmd.id), QStringLiteral("Command"),
                          cmd.label.isEmpty() ? cmd.command : cmd.label, text, {},
                          {QStringLiteral("run"), QStringLiteral("snippet")},
                          [self, text]() {
                              if (self) {
                                  if (auto *p = self->currentPane(); p && p->activeTerminal()) {
                                      p->activeTerminal()->insertSavedCommand(text);
                                  }
                              }
                          }});
        }
    }

    for (const auto *pal : GhosttyUnionTheme::kAllTerminalPalettes) {
        const auto targetId = pal->id;
        items.append(CommandPaletteItem{QStringLiteral("theme:%1").arg(QString::fromLatin1(pal->key)),
                      QStringLiteral("Theme"),
                      QString::fromLatin1(pal->displayName),
                      QStringLiteral("Built-in theme"), {}, {QStringLiteral("color")},
                      [self, targetId]() { if (self) self->setTerminalTheme(targetId, true); }});
    }
    for (const auto &custom : GhosttyUnionTheme::discoverCustomThemes()) {
        items.append(CommandPaletteItem{QStringLiteral("theme:custom:%1").arg(custom.name),
                      QStringLiteral("Theme"),
                      custom.name,
                      custom.isSystemTheme ? QStringLiteral("Ghostty system theme")
                                           : QStringLiteral("Custom Ghostty theme"),
                      {}, {QStringLiteral("color")},
                      [self, custom]() { if (self) self->setCustomTerminalTheme(custom.name, custom.palette, true); }});
    }

    m_commandPalette->present(items);
}

bool MainWindow::isAnyModalVisible() const {
    return isTabCloseModalVisible() || isTabRenameModalVisible() ||
           isSessionSaveModalVisible() || isUpdateModalVisible() ||
           isCommandPaletteVisible() ||
           (m_workspaceSetupModal != nullptr && m_workspaceSetupModal->isVisible()) ||
           (m_savedCommandsModal != nullptr && m_savedCommandsModal->isVisible()) ||
           (m_mobilePairModal != nullptr && m_mobilePairModal->isVisible()) ||
           (m_leasedCloseModal != nullptr && m_leasedCloseModal->isVisible());
}

void MainWindow::recordTabVisit(TerminalTabPane *pane) {
    if (!pane) {
        return;
    }
    const auto removed = std::ranges::remove_if(
        m_tabHistory,
        [pane](const QPointer<TerminalTabPane> &p) { return p.isNull() || p.data() == pane; });
    m_tabHistory.erase(removed.begin(), removed.end());
    m_tabHistory.prepend(QPointer<TerminalTabPane>(pane));
}

void MainWindow::wirePaneSignals(TerminalTabPane *pane) {
    connect(pane, &TerminalTabPane::titleChanged, this, [this, pane](const QString &t) {
        const int tabIdx = m_tabs->indexOf(pane);
        if (tabIdx >= 0) {
            m_tabs->setTabText(tabIdx, t);
            m_tabs->setTabToolTip(tabIdx, t);
        }
        if (pane == currentPane()) {
            updateWindowTitle();
        }
        scheduleWorkspaceLayoutSync();
    });
    connect(pane, &TerminalTabPane::paneLayoutChanged, this, [this]() {
        scheduleWorkspaceLayoutSync();
    });
    connect(pane, &TerminalTabPane::emptied, this, [this](const TerminalTabPane *emptyPane) {
        if (const int tabIdx = m_tabs->indexOf(emptyPane); tabIdx >= 0) {
            closeTabAt(tabIdx);
        }
    });
    connect(pane, &TerminalTabPane::detachToNewTabRequested, this, &MainWindow::adoptTerminalInNewTab);
    connect(pane, &TerminalTabPane::renameTabRequested, this, [this](const TerminalTabPane *target) {
        if (const int tabIdx = m_tabs->indexOf(target); tabIdx >= 0) {
            requestRenameTabAt(tabIdx);
        }
    });
    connect(pane, &TerminalTabPane::terminalThemeRequested, this, [this](GhosttyUnionTheme::TerminalThemeId id) {
        setTerminalTheme(id, /*persist=*/true);
    });
    connect(pane, &TerminalTabPane::customTerminalThemeRequested, this,
            [this](const QString &name, const GhosttyUnionTheme::TerminalPalette &palette) {
                setCustomTerminalTheme(name, palette, /*persist=*/true);
            });
    connect(pane, &TerminalTabPane::checkForUpdatesRequested, this, &MainWindow::checkForUpdatesNow);
    connect(pane, &TerminalTabPane::openConfigRequested, this, &MainWindow::openConfigFile);
    connect(pane, &TerminalTabPane::reloadConfigRequested, this, &MainWindow::reloadConfig);
    connect(pane, &TerminalTabPane::copyConfigPathRequested, this, &MainWindow::copyConfigPath);
    connect(pane, &TerminalTabPane::openHelpGuideRequested, this, &MainWindow::openHelpGuide);
    connect(pane, &TerminalTabPane::dockHelpGuideRequested, this, &MainWindow::dockHelpGuide);
    connect(pane, &TerminalTabPane::manageSavedCommandsRequested, this, &MainWindow::openSavedCommandsDialog);
    connect(pane, &TerminalTabPane::commandInsertionBlocked, this, [this](const QString &reason) {
        if (m_configBanner) {
            m_configBanner->showInfoNotice(reason);
        }
    });
    connect(pane, &TerminalTabPane::pairMobileRequested, this, &MainWindow::openMobilePairDialog);
    connect(pane, &TerminalTabPane::sendToMobileRequested, this, [this](TerminalWidget *) {
        if (m_handoffController) {
            m_handoffController->setHandoffOwner(this);
        }
        ensureAllDaemonPanesSpawned();
        syncWorkspaceLayout(/*force=*/true);
    });
    connect(pane, &TerminalTabPane::leasedCloseRequested, this,
            [this](TerminalTabPane *targetPane, TerminalWidget *term) {
                presentLeasedClosePrompt(targetPane, term);
            });
}

void MainWindow::setTerminalTheme(GhosttyUnionTheme::TerminalThemeId id, bool persist) {
    m_themeId = id;
    m_customThemeName.clear();
    m_customPalette.reset();
    if (persist) {
        GhosttyUnionTheme::saveTerminalTheme(id);
        GhosttyUnionTheme::saveCustomThemeName({});
        if (m_config && m_config->themePinnedInToml && m_configBanner) {
            m_configBanner->showInfoNotice(QStringLiteral(
                "Theme updated for this session; [theme].name in config.toml will re-apply on reload."));
        }
    }
    if (!m_tabs) {
        return;
    }
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto *pane = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
            pane->setTerminalTheme(id);
        }
    }
    syncHelpGuide();
}

void MainWindow::setCustomTerminalTheme(const QString &name,
                                        const GhosttyUnionTheme::TerminalPalette &palette,
                                        bool persist) {
    m_customThemeName = name;
    m_customPalette = palette;
    if (persist) {
        GhosttyUnionTheme::saveCustomThemeName(name);
        if (m_config && m_config->themePinnedInToml && m_configBanner) {
            m_configBanner->showInfoNotice(QStringLiteral(
                "Theme updated for this session; [theme].name in config.toml will re-apply on reload."));
        }
    }
    if (!m_tabs) {
        return;
    }
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto *pane = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
            pane->setCustomTerminalTheme(name, palette);
        }
    }
    syncHelpGuide();
}

void MainWindow::applyConfig(const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config,
                             const QList<GhosttyUnionConfig::ConfigDiagnostic> &diagnostics) {
    m_config = config ? config : GhosttyUnionConfig::AppConfig::defaults();
    m_diagnostics = diagnostics;
    m_sessionDefaultProfileOverride.reset();
    m_themeId = m_config->theme.name;
    m_customThemeName = m_config->theme.customThemeName;
    m_customPalette = m_config->theme.customPalette;
    m_telemetryVisible = m_config->telemetry.visible;

    if (m_statsBar) {
        m_statsBar->applyTelemetryConfig(m_config->telemetry);
        m_statsBar->setSensorsEnabled(m_telemetryVisible && isVisible() && !isMinimized());
    }
    if (m_tabs) {
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (auto *pane = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
                if (m_customPalette.has_value()) {
                    pane->setCustomTerminalTheme(m_customThemeName, *m_customPalette);
                } else {
                    pane->setTerminalTheme(m_themeId);
                }
                pane->applyConfig(m_config);
            }
        }
    }
    refreshDefaultProfileUi();
    if (m_handoffController) {
        m_handoffController->applyConfig(m_config);
    }
    showConfigDiagnostics(diagnostics);
    syncHelpGuide();
}

void MainWindow::showConfigDiagnostics(const QList<GhosttyUnionConfig::ConfigDiagnostic> &diagnostics) {
    m_diagnostics = diagnostics;
    if (m_configBanner) {
        m_configBanner->setDiagnostics(
            GhosttyUnionConfig::resolveConfigPath(m_cliOverrides.configPath), diagnostics);
    }
}

void MainWindow::reloadConfig() {
    const GhosttyUnionConfig::ConfigLoadResult res =
        GhosttyUnionConfig::loadAppConfig(m_cliOverrides, m_config);
    const QList<MainWindow *> wins = openWindows();
    if (res.fatalError) {
        uint64_t epoch = 0;
        if (m_configWatcher) {
            epoch = m_configWatcher->notifyManualReload(res.contentSha256, m_config);
        }
        for (MainWindow *mw : wins) {
            if (mw) {
                mw->showConfigDiagnostics(res.diagnostics);
            }
        }
        QTextStream(stderr) << "ghostty-union: seam_type=DELTA_AUDIT_GAP event_name=config.reload.propagated"
                            << " outcome=retained_lkg epoch=" << epoch
                            << " windows=" << wins.size()
                            << " diagnostics=" << res.diagnostics.size() << "\n";
        return;
    }

    uint64_t epoch = 0;
    if (m_configWatcher) {
        epoch = m_configWatcher->notifyManualReload(res.contentSha256, res.config);
        m_configWatcher->configure(res.resolvedPath, res.config->config.autoReload, res.contentSha256, res.config);
    }
    for (MainWindow *mw : wins) {
        if (mw) {
            mw->applyConfig(res.config, res.diagnostics);
        }
    }
    QTextStream(stderr) << "ghostty-union: seam_type=DELTA_AUDIT_GAP event_name=config.reload.propagated"
                        << " outcome=applied epoch=" << epoch
                        << " windows=" << wins.size()
                        << " diagnostics=" << res.diagnostics.size() << "\n";
}

void MainWindow::openConfigFile() {
    const QString path = GhosttyUnionConfig::resolveConfigPath(m_cliOverrides.configPath);
    QString err;
    const auto created = GhosttyUnionConfig::ensureStarterConfigExists(path, &err);
    if (created == GhosttyUnionConfig::StarterCreateResult::Failed) {
        if (m_configBanner) {
            m_configBanner->setDiagnostics(path, {GhosttyUnionConfig::ConfigDiagnostic{
                GhosttyUnionConfig::DiagnosticSeverity::Error,
                QStringLiteral("config.starter.create_failed"),
                QStringLiteral("Unable to create starter config '%1': %2").arg(path, err),
                0, 0}});
        }
        return;
    }
    if (!GhosttyUnionLink::openLocalFile(path, 0, 0, m_config->links)) {
        if (m_configBanner) {
            m_configBanner->setDiagnostics(path, {GhosttyUnionConfig::ConfigDiagnostic{
                GhosttyUnionConfig::DiagnosticSeverity::Error,
                QStringLiteral("config.open.failed"),
                QStringLiteral("Unable to open config '%1'. Open it manually or set [links] editor in config.toml.")
                    .arg(QDir::toNativeSeparators(path)),
                0, 0}});
        }
    }
}

void MainWindow::copyConfigPath() {
    const QString path = QDir::toNativeSeparators(
        GhosttyUnionConfig::resolveConfigPath(m_cliOverrides.configPath));
    if (QClipboard *cb = QApplication::clipboard()) {
        cb->setText(path, QClipboard::Clipboard);
    }
}

void MainWindow::openHelpGuide() {
    if (isAnyModalVisible()) {
        return;
    }
    if (isHelpVisible()) {
        syncHelpGuide();
        if (!m_helpDocked && m_helpDialog) {
            m_helpDialog->showNormal();
            m_helpDialog->raise();
            m_helpDialog->activateWindow();
        }
        return;
    }
    const auto prefs = GhosttyUnionHelp::loadHelpDockPreferences();
    m_helpDockWidth = prefs.dockWidth;
    if (prefs.docked) {
        dockHelpGuideInternal(/*reloadPrefs=*/false);
        return;
    }
    ensureHelpWidget();
    if (m_helpDockContainer && m_helpDockContainer->layout()) {
        m_helpDockContainer->layout()->removeWidget(m_helpWidget.data());
        m_helpDockContainer->hide();
    }
    if (m_helpDialog && m_helpDialog->layout() && m_helpWidget->parentWidget() != m_helpDialog.data()) {
        m_helpDialog->layout()->addWidget(m_helpWidget.data());
    }
    m_helpWidget->show();
    m_helpDocked = false;
    m_helpWidget->setDockedMode(false);
    if (m_helpDialog) {
        m_helpDialog->show();
        m_helpDialog->raise();
        m_helpDialog->activateWindow();
    }
}

void MainWindow::dockHelpGuide() {
    dockHelpGuideInternal(/*reloadPrefs=*/!m_helpDocked);
}

void MainWindow::dockHelpGuideInternal(bool reloadPrefs) {
    if (isAnyModalVisible() || !m_helpDockContainer || !m_workspaceSplitter) {
        return;
    }
    if (reloadPrefs) {
        m_helpDockWidth = GhosttyUnionHelp::loadHelpDockPreferences().dockWidth;
    }
    ensureHelpWidget();
    if (m_helpDialog && m_helpDialog->layout()) {
        m_helpDialog->layout()->removeWidget(m_helpWidget.data());
        m_helpDialog->hide();
    }
    if (m_helpDockContainer->layout() && m_helpWidget->parentWidget() != m_helpDockContainer) {
        m_helpDockContainer->layout()->addWidget(m_helpWidget.data());
    }
    m_helpWidget->show();
    m_helpDocked = true;
    m_helpWidget->setDockedMode(true);
    m_helpDockContainer->show();
    applyClampedHelpDockWidth();
    GhosttyUnionHelp::saveHelpDockPreferences({true, m_helpDockWidth});
    QTextStream(stderr)
        << "ghostty-union: seam_type=RULE_DIVERGENCE event_name=help.host.mode_transition"
        << " mode=docked width=" << m_helpDockContainer->width() << Qt::endl;
}

void MainWindow::popOutHelpGuide() {
    if (isAnyModalVisible()) {
        return;
    }
    ensureHelpWidget();
    if (m_helpDockContainer) {
        if (m_helpDockContainer->isVisible()) {
            const int totalW = m_workspaceSplitter ? m_workspaceSplitter->width() : width();
            if (totalW >= GhosttyUnionHelp::kMinWorkspaceWidth + GhosttyUnionHelp::kMinHelpDockWidth) {
                const int curW = m_helpDockContainer->width();
                if (curW >= GhosttyUnionHelp::kMinHelpDockWidth && curW <= GhosttyUnionHelp::kMaxHelpDockWidth) {
                    m_helpDockWidth = curW;
                }
            }
        }
        if (m_helpDockContainer->layout()) {
            m_helpDockContainer->layout()->removeWidget(m_helpWidget.data());
        }
        m_helpDockContainer->hide();
    }
    if (m_helpDialog && m_helpDialog->layout() && m_helpWidget->parentWidget() != m_helpDialog.data()) {
        m_helpDialog->layout()->addWidget(m_helpWidget.data());
    }
    m_helpWidget->show();
    m_helpDocked = false;
    m_helpWidget->setDockedMode(false);
    GhosttyUnionHelp::saveHelpDockPreferences({false, m_helpDockWidth});
    if (m_helpDialog) {
        m_helpDialog->show();
        m_helpDialog->raise();
        m_helpDialog->activateWindow();
    }
    QTextStream(stderr)
        << "ghostty-union: seam_type=RULE_DIVERGENCE event_name=help.host.mode_transition"
        << " mode=floating" << Qt::endl;
}

void MainWindow::closeHelpGuide() {
    if (m_helpDialog && m_helpDialog->isVisible()) {
        m_helpDialog->hide();
    }
    if (m_helpDockContainer && m_helpDockContainer->isVisible()) {
        m_helpDockContainer->hide();
    }
    if (!isAnyModalVisible()) {
        if (auto *p = currentPane()) {
            p->focusActive();
        }
    }
}

ConfigHelpWidget *MainWindow::helpWidget() const {
    return m_helpWidget.data();
}

bool MainWindow::isHelpVisible() const {
    if (m_helpDocked) {
        return m_helpDockContainer && m_helpDockContainer->isVisible();
    }
    return m_helpDialog && m_helpDialog->isVisible();
}

bool MainWindow::isHelpDocked() const {
    return m_helpDocked && m_helpDockContainer && m_helpDockContainer->isVisible();
}

bool MainWindow::isWidgetInsideDockedHelp(const QWidget *widget) const {
    if (!m_helpDocked || !m_helpWidget || !m_helpDockContainer || !m_helpDockContainer->isVisible() || !widget) {
        return false;
    }
    return widget == m_helpWidget.data() || m_helpWidget->isAncestorOf(widget);
}

bool MainWindow::isFocusInsideDockedHelp() const {
    return isWidgetInsideDockedHelp(focusWidget());
}

void MainWindow::ensureHelpWidget() {
    if (!m_helpWidget) {
        m_helpWidget = new ConfigHelpWidget();
        connect(m_helpWidget.data(), &ConfigHelpWidget::openConfigRequested, this, &MainWindow::openConfigFile);
        connect(m_helpWidget.data(), &ConfigHelpWidget::reloadConfigRequested, this, &MainWindow::reloadConfig);
        connect(m_helpWidget.data(), &ConfigHelpWidget::copyConfigPathRequested, this, &MainWindow::copyConfigPath);
        connect(m_helpWidget.data(), &ConfigHelpWidget::toggleDockRequested, this, [this]() {
            if (m_helpDocked) {
                popOutHelpGuide();
            } else {
                dockHelpGuide();
            }
        });
        connect(m_helpWidget.data(), &ConfigHelpWidget::closeRequested, this, &MainWindow::closeHelpGuide);
        syncHelpGuide();
    }
    if (!m_helpDialog) {
        auto *dlg = new QDialog(nullptr, Qt::Window);
        m_helpDialog = dlg;
        dlg->setObjectName(QStringLiteral("configHelpDialog"));
        dlg->setModal(false);
        dlg->setWindowTitle(QStringLiteral("Ghostty Union \u2014 Config & Keymap Guide"));
        dlg->resize(760, 620);
        dlg->setMinimumSize(520, 440);
        auto *dlgLayout = new QVBoxLayout(dlg);
        dlgLayout->setContentsMargins(0, 0, 0, 0);
        dlgLayout->setSpacing(0);
        connect(dlg, &QDialog::rejected, this, [this]() {
            if (!isAnyModalVisible()) {
                if (auto *p = currentPane()) {
                    p->focusActive();
                }
            }
        });
    }
}

void MainWindow::syncHelpGuide() {
    if (!m_helpWidget) {
        return;
    }
    const QString cfgPath = GhosttyUnionConfig::resolveConfigPath(m_cliOverrides.configPath);
    m_helpWidget->updateContent(cfgPath, m_config, m_themeId);
}

void MainWindow::applyClampedHelpDockWidth() {
    if (!m_workspaceSplitter || !m_helpDockContainer || !m_helpDockContainer->isVisible()) {
        return;
    }
    const int totalW = m_workspaceSplitter->width() > 0 ? m_workspaceSplitter->width() : width();
    const int availW = std::max(2, totalW - m_workspaceSplitter->handleWidth());
    const int clamped = GhosttyUnionHelp::clampHelpDockWidth(m_helpDockWidth, totalW);
    const int rightW = std::min(clamped, std::max(1, availW - 1));
    const int leftW = std::max(1, availW - rightW);
    m_workspaceSplitter->setSizes({leftW, rightW});
    if (totalW < GhosttyUnionHelp::kMinWorkspaceWidth + GhosttyUnionHelp::kMinHelpDockWidth && rightW != m_helpDockWidth) {
        QTextStream(stderr)
            << "ghostty-union: seam_type=RULE_DIVERGENCE event_name=help.host.mode_transition"
            << " mode=dock_width_clamped requested=" << m_helpDockWidth
            << " applied=" << rightW << Qt::endl;
    }
}

void MainWindow::teardownHelpHost() {
    const bool wasVisible = isHelpVisible();
    const char *hostKind = m_helpDocked ? "docked" : "floating";
    if (m_helpDockContainer) {
        m_helpDockContainer->hide();
    }
    if (m_helpDialog) {
        QDialog *dlg = m_helpDialog.data();
        m_helpDialog.clear();
        dlg->hide();
        delete dlg;
    }
    if (wasVisible) {
        QTextStream(stderr)
            << "ghostty-union: seam_type=DELTA_AUDIT_GAP event_name=help.host.teardown_completed"
            << " host=" << hostKind << Qt::endl;
    }
}

void MainWindow::toggleTelemetryBar() {
    m_telemetryVisible = !m_telemetryVisible;
    if (m_statsBar) {
        GhosttyUnionConfig::TelemetryConfig tcfg = m_config->telemetry;
        tcfg.visible = m_telemetryVisible;
        m_statsBar->applyTelemetryConfig(tcfg);
        m_statsBar->setSensorsEnabled(m_telemetryVisible && isVisible() && !isMinimized());
    }
}

void MainWindow::refreshDefaultProfileUi() {
    if (!m_newTabButton) {
        return;
    }
    const GhosttyUnionShell::ShellProfile def = GhosttyUnionShell::resolveDefaultProfile(
        GhosttyUnionShell::discoverProfiles(
            GhosttyUnionConfig::buildShellDiscoveryContext(*m_config, m_sessionDefaultProfileOverride)));
    const QString chord = m_config->keybinds.formatTooltipChord(GhosttyUnionKeybinds::ActionId::NewTab);
    m_newTabButton->setToolTip(QStringLiteral("New Tab — %1%2").arg(def.fallbackTitle(), chord));
}

void MainWindow::showShellProfileMenu() {
    if (isAnyModalVisible() || !m_shellProfileButton) {
        return;
    }
    const GhosttyUnionShell::ShellCatalog catalog = GhosttyUnionShell::discoverProfiles(
        GhosttyUnionConfig::buildShellDiscoveryContext(*m_config, m_sessionDefaultProfileOverride));
    auto *menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("shellProfileMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    GhosttyUnionTheme::styleSolarForgeMenu(menu);

    const QColor goldCol(GhosttyUnionTheme::kGoldHex);
    const QColor amberCol(GhosttyUnionTheme::kAmberHex);

    for (const GhosttyUnionShell::ShellProfile &prof : catalog.visibleProfiles) {
        const bool isDefault = (prof.id.compare(catalog.defaultProfileId, Qt::CaseInsensitive) == 0);
        const QString label = isDefault ? QStringLiteral("%1 (Default)").arg(prof.displayName)
                                        : prof.displayName;
        QAction *act = menu->addAction(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::NewTab,
                                                      isDefault ? goldCol : amberCol),
            label);
        act->setData(prof.id);
        connect(act, &QAction::triggered, this, [this, prof]() {
            addNewTab(QString(), prof);
        });
    }

    if (!catalog.visibleProfiles.isEmpty()) {
        menu->addSeparator();
        if (QPointer<TerminalTabPane> activePane = currentPane()) {
            const auto activeProf = activePane->activeShellProfile();
            const QColor cyanCol(QStringLiteral("#38BDF8"));
            QMenu *switchPaneMenu = menu->addMenu(
                GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Palette, cyanCol),
                QStringLiteral("Switch Current Pane Shell"));
            switchPaneMenu->setObjectName(QStringLiteral("dropdownSwitchPaneShellMenu"));
            GhosttyUnionTheme::styleSolarForgeMenu(switchPaneMenu);
            auto *switchGroup = new QActionGroup(switchPaneMenu);
            switchGroup->setExclusive(true);
            for (const GhosttyUnionShell::ShellProfile &prof : catalog.visibleProfiles) {
                QAction *swAct = switchPaneMenu->addAction(prof.displayName);
                swAct->setCheckable(true);
                swAct->setChecked(activeProf.has_value() &&
                                  prof.id.compare(activeProf->id, Qt::CaseInsensitive) == 0);
                swAct->setData(prof.id);
                switchGroup->addAction(swAct);
                connect(swAct, &QAction::triggered, this, [activePane, prof]() {
                    if (!activePane) {
                        return;
                    }
                    if (const auto cur = activePane->activeShellProfile();
                        cur.has_value() &&
                        cur->id.compare(prof.id, Qt::CaseInsensitive) == 0 &&
                        cur->program == prof.program &&
                        cur->args == prof.args) {
                        return;
                    }
                    activePane->switchActiveShellProfile(prof);
                    activePane->focusActive();
                });
            }
        }
        QMenu *defaultMenu = menu->addMenu(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Palette, goldCol),
            QStringLiteral("Set Default Profile"));
        defaultMenu->setObjectName(QStringLiteral("setDefaultProfileMenu"));
        GhosttyUnionTheme::styleSolarForgeMenu(defaultMenu);
        auto *group = new QActionGroup(defaultMenu);
        group->setExclusive(true);
        for (const GhosttyUnionShell::ShellProfile &prof : catalog.visibleProfiles) {
            QAction *defAct = defaultMenu->addAction(prof.displayName);
            defAct->setCheckable(true);
            defAct->setChecked(prof.id.compare(catalog.defaultProfileId, Qt::CaseInsensitive) == 0);
            defAct->setData(prof.id);
            group->addAction(defAct);
            const QString targetId = prof.id;
            connect(defAct, &QAction::triggered, this, [targetId]() {
                GhosttyUnionShell::saveDefaultProfileId(targetId);
                for (MainWindow *mw : openWindows()) {
                    if (mw) {
                        mw->m_sessionDefaultProfileOverride = targetId;
                        mw->refreshDefaultProfileUi();
                        if (mw->m_config && mw->m_config->defaultProfilePinnedInToml && mw->m_configBanner) {
                            mw->m_configBanner->showInfoNotice(QStringLiteral(
                                "Default shell updated for this session; [shells].default_profile in config.toml will re-apply on reload."));
                        }
                    }
                }
            });
        }
    }

    const QPoint popupPos = m_shellProfileButton->mapToGlobal(QPoint(0, m_shellProfileButton->height()));
    GhosttyUnionTheme::popupSolarForgeMenuAnimated(menu, popupPos);
}

void MainWindow::addNewTab(const QString &cwd,
                           const std::optional<GhosttyUnionShell::ShellProfile> &shellProfile) {
    const GhosttyUnionShell::ShellProfile targetProfile =
        (shellProfile.has_value() && shellProfile->isValid())
            ? *shellProfile
            : GhosttyUnionShell::resolveDefaultProfile(
                  GhosttyUnionShell::discoverProfiles(
                      GhosttyUnionConfig::buildShellDiscoveryContext(*m_config, m_sessionDefaultProfileOverride)));

    QString inheritedCwd;
    std::optional<GhosttyUnionShell::ShellKind> inheritedKind;
    if (const auto *p = currentPane()) {
        inheritedCwd = p->liveWorkingDirectory();
        if (const auto activeProf = p->activeShellProfile()) {
            inheritedKind = activeProf->kind;
        }
    }

    const QString dir = GhosttyUnionShell::resolveInitialCwd(
        targetProfile, cwd, inheritedCwd, inheritedKind);

    auto *pane = new TerminalTabPane(dir, m_tabs, targetProfile, m_config,
                                     m_workspaceRegistry.data(), m_handoffController.data());
    if (m_customPalette.has_value()) {
        pane->setCustomTerminalTheme(m_customThemeName, *m_customPalette);
    } else {
        pane->setTerminalTheme(m_themeId);
    }
    wirePaneSignals(pane);
    const int idx = m_tabs->addTab(pane, pane->title());
    m_tabs->setTabToolTip(idx, pane->title());

    m_tabs->setCurrentIndex(idx);
    recordTabVisit(pane);
    pane->focusActive();
    updateWindowTitle();
    scheduleWorkspaceLayoutSync();
}

void MainWindow::adoptTerminalInNewTab(TerminalWidget *term) {
    if (!term) {
        return;
    }
    auto *pane = new TerminalTabPane(term, m_tabs, m_config,
                                     m_workspaceRegistry.data(), m_handoffController.data());
    if (m_customPalette.has_value()) {
        pane->setCustomTerminalTheme(m_customThemeName, *m_customPalette);
    } else {
        pane->setTerminalTheme(m_themeId);
    }
    wirePaneSignals(pane);
    const int idx = m_tabs->addTab(pane, pane->title());
    m_tabs->setTabToolTip(idx, pane->title());

    m_tabs->setCurrentIndex(idx);
    recordTabVisit(pane);
    pane->focusActive();
    updateWindowTitle();
    scheduleWorkspaceLayoutSync();
}

void MainWindow::showTabContextMenu(int index, const QPoint &globalPos) {
    if (isAnyModalVisible() || index < 0 || index >= m_tabs->count()) {
        return;
    }
    const QPointer<TerminalTabPane> targetPane(qobject_cast<TerminalTabPane *>(m_tabs->widget(index)));
    if (!targetPane) {
        return;
    }

    auto *menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("tabBarContextMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    GhosttyUnionTheme::styleSolarForgeMenu(menu);

    const QColor goldCol(GhosttyUnionTheme::kGoldHex);
    const QColor cyanCol(GhosttyUnionTheme::kCyanHex);
    const QColor amberCol(GhosttyUnionTheme::kAmberHex);
    const QColor redCol(GhosttyUnionTheme::kRedOrangeHex);

    auto kbLabel = [this](const QString &base, GhosttyUnionKeybinds::ActionId act) {
        return m_config->keybinds.formatMenuLabel(base, act);
    };

    QAction *newTabAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::NewTab, amberCol),
        kbLabel(QStringLiteral("New Tab"), GhosttyUnionKeybinds::ActionId::NewTab));
    connect(newTabAct, &QAction::triggered, this, [this]() { addNewTab(); });

    QAction *dupTabAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Duplicate, amberCol),
        QStringLiteral("Duplicate Tab"));
    connect(dupTabAct, &QAction::triggered, this, [this, targetPane]() {
        if (targetPane) {
            addNewTab(targetPane->liveWorkingDirectory(), targetPane->activeShellProfile());
        }
    });

    QAction *renameAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Rename, goldCol),
        kbLabel(QStringLiteral("Rename Tab…"), GhosttyUnionKeybinds::ActionId::RenameTab));
    connect(renameAct, &QAction::triggered, this, [this, targetPane]() {
        if (targetPane) {
            if (const int idx = m_tabs->indexOf(targetPane.data()); idx >= 0) {
                requestRenameTabAt(idx);
            }
        }
    });

    QAction *resetNameAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::ResetName, cyanCol),
        QStringLiteral("Reset Tab Name"));
    resetNameAct->setEnabled(targetPane->hasCustomTitle());
    connect(resetNameAct, &QAction::triggered, this, [targetPane]() {
        if (targetPane) {
            targetPane->setCustomTitle(QString());
        }
    });

    menu->addSeparator();

    const GhosttyUnionShell::ShellCatalog shellCatalog = GhosttyUnionShell::discoverProfiles(
        GhosttyUnionConfig::buildShellDiscoveryContext(*m_config, m_sessionDefaultProfileOverride));
    if (!shellCatalog.visibleProfiles.isEmpty()) {
        QMenu *shellSubMenu = menu->addMenu(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::NewTab, goldCol),
            QStringLiteral("Shell"));
        shellSubMenu->setObjectName(QStringLiteral("tabShellSubMenu"));
        GhosttyUnionTheme::styleSolarForgeMenu(shellSubMenu);

        QMenu *newWithShellMenu = shellSubMenu->addMenu(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::NewTab, goldCol),
            QStringLiteral("New Tab With Shell"));
        newWithShellMenu->setObjectName(QStringLiteral("newTabWithShellMenu"));
        GhosttyUnionTheme::styleSolarForgeMenu(newWithShellMenu);
        for (const GhosttyUnionShell::ShellProfile &prof : shellCatalog.visibleProfiles) {
            QAction *act = newWithShellMenu->addAction(prof.displayName);
            act->setData(prof.id);
            connect(act, &QAction::triggered, this, [this, prof]() {
                addNewTab(QString(), prof);
            });
        }

        const auto activeProf = targetPane->activeShellProfile();
        QMenu *switchTabShellMenu = shellSubMenu->addMenu(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Palette, cyanCol),
            QStringLiteral("Switch Active Pane Shell"));
        switchTabShellMenu->setObjectName(QStringLiteral("switchTabShellMenu"));
        GhosttyUnionTheme::styleSolarForgeMenu(switchTabShellMenu);
        auto *switchGroup = new QActionGroup(switchTabShellMenu);
        switchGroup->setExclusive(true);
        for (const GhosttyUnionShell::ShellProfile &prof : shellCatalog.visibleProfiles) {
            QAction *act = switchTabShellMenu->addAction(prof.displayName);
            act->setCheckable(true);
            act->setChecked(activeProf.has_value() &&
                            prof.id.compare(activeProf->id, Qt::CaseInsensitive) == 0);
            act->setData(prof.id);
            switchGroup->addAction(act);
            connect(act, &QAction::triggered, this, [targetPane, prof]() {
                if (!targetPane) {
                    return;
                }
                if (const auto cur = targetPane->activeShellProfile();
                    cur.has_value() &&
                    cur->id.compare(prof.id, Qt::CaseInsensitive) == 0 &&
                    cur->program == prof.program &&
                    cur->args == prof.args) {
                    return;
                }
                targetPane->switchActiveShellProfile(prof);
                targetPane->focusActive();
            });
        }
    }

    QMenu *layoutMenu = menu->addMenu(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Rearrange, amberCol),
        QStringLiteral("Layout & Session"));
    layoutMenu->setObjectName(QStringLiteral("layoutSessionSubMenu"));
    GhosttyUnionTheme::styleSolarForgeMenu(layoutMenu);

    QAction *saveLayoutAct = layoutMenu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Duplicate, goldCol),
        kbLabel(QStringLiteral("Save Layout Now"), GhosttyUnionKeybinds::ActionId::SaveSession));
    connect(saveLayoutAct, &QAction::triggered, this, [this]() {
        saveSessionLayout(/*includeAllWindows=*/openWindows().size() > 1);
    });

    QAction *clearLayoutAct = layoutMenu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::ResetName, cyanCol),
        QStringLiteral("Clear Saved Layout"));
    connect(clearLayoutAct, &QAction::triggered, this, []() {
        const QSet<QString> prevSavedIds = GhosttyUnionSession::savedSessionPaneIds();
        GhosttyUnionSession::clearSessionFile();
        g_multiWindowLayoutSavedThisSession = false;
        QSet<QString> liveIds;
        for (MainWindow *mw : openWindows()) {
            if (mw) {
                mw->setPreserveHistoryOnDestroy(false);
                liveIds.unite(mw->livePaneIds());
            }
        }
        GhosttyUnionHistory::removeSpecificPaneHistories(prevSavedIds, liveIds);
    });

    const QPointer<MainWindow> selfGuard(this);
    GhosttyUnionMenus::SharedMenuCallbacks sharedCbs;
    sharedCbs.onOpenConfig = [selfGuard]() { if (selfGuard) selfGuard->openConfigFile(); };
    sharedCbs.onReloadConfig = [selfGuard]() { if (selfGuard) selfGuard->reloadConfig(); };
    sharedCbs.onCopyConfigPath = [selfGuard]() { if (selfGuard) selfGuard->copyConfigPath(); };
    sharedCbs.onOpenHelpGuide = [selfGuard]() { if (selfGuard) selfGuard->openHelpGuide(); };
    sharedCbs.onDockHelpGuide = [selfGuard]() { if (selfGuard) selfGuard->dockHelpGuide(); };
    sharedCbs.onCheckForUpdates = [selfGuard]() { if (selfGuard) selfGuard->checkForUpdatesNow(); };

    GhosttyUnionMenus::addConfigSubmenu(menu, &m_config->keybinds, sharedCbs);
    GhosttyUnionMenus::addHelpSubmenu(menu, sharedCbs);

    menu->addSeparator();
    if (TerminalWidget *active = targetPane->activeTerminal()) {
        if (active->isMobileLeased()) {
            QAction *pullAct = menu->addAction(QStringLiteral("Pull Back from Mobile"));
            connect(pullAct, &QAction::triggered, active, &TerminalWidget::requestPullBack);
        } else {
            QAction *sendAct = menu->addAction(QStringLiteral("Send to Mobile\u2026"));
            connect(sendAct, &QAction::triggered, active, &TerminalWidget::requestSendToMobile);
        }
    }
    QAction *pairAct = menu->addAction(QStringLiteral("Pair Mobile\u2026"));
    connect(pairAct, &QAction::triggered, this, &MainWindow::openMobilePairDialog);

    menu->addSeparator();

    QAction *closeAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::CloseTab, redCol),
        kbLabel(QStringLiteral("Close Tab"), GhosttyUnionKeybinds::ActionId::ClosePaneOrTab));
    connect(closeAct, &QAction::triggered, this, [this, targetPane]() {
        if (targetPane) {
            if (const int idx = m_tabs->indexOf(targetPane.data()); idx >= 0) {
                requestCloseTabAt(idx);
            }
        }
    });

    GhosttyUnionTheme::popupSolarForgeMenuAnimated(menu, globalPos);
}

void MainWindow::requestRenameTabAt(int index) {
    if (isAnyModalVisible() || index < 0 || index >= m_tabs->count()) {
        return;
    }
    auto *targetPane = qobject_cast<TerminalTabPane *>(m_tabs->widget(index));
    if (!targetPane || !m_renameModal) {
        return;
    }

    m_pendingRenamePane = targetPane;
    const QString initialText = targetPane->hasCustomTitle() ? targetPane->customTitle() : m_tabs->tabText(index);
    m_renameModal->present(
        initialText,
        targetPane->hasCustomTitle(),
        [this](const QString &newName) { applyPendingTabRename(newName); },
        [this]() { dismissTabRenameModal(/*restoreFocus=*/true); });
}

void MainWindow::dismissTabRenameModal(bool restoreFocus) {
    m_pendingRenamePane = nullptr;
    if (m_renameModal && m_renameModal->isVisible()) {
        m_renameModal->dismiss();
    }
    if (restoreFocus) {
        if (auto *active = currentPane()) {
            active->focusActive();
        }
    }
}

void MainWindow::applyPendingTabRename(const QString &newName) {
    const QPointer<TerminalTabPane> targetPane = m_pendingRenamePane;
    m_pendingRenamePane = nullptr;
    if (targetPane) {
        targetPane->setCustomTitle(newName);
    }
    if (auto *active = currentPane()) {
        active->focusActive();
    }
}

void MainWindow::requestCloseTabAt(int index) {
    if (isAnyModalVisible() || index < 0 || index >= m_tabs->count()) {
        return;
    }
    auto *targetPane = qobject_cast<TerminalTabPane *>(m_tabs->widget(index));
    if (!targetPane) {
        return;
    }
    if (targetPane->hasMobileLeasedTerminal()) {
        presentLeasedClosePrompt(targetPane, nullptr);
        return;
    }
    if (m_config && !m_config->window.confirmTabClose) {
        closeTabAt(index);
        return;
    }
    if (!m_closeModal) {
        return;
    }

    m_pendingClosePane = targetPane;
    const QString tabTitle = m_tabs->tabText(index);
    const int paneCount = targetPane->terminalCount();
    const bool isLastTab = (m_tabs->count() <= 1);

    m_closeModal->present(
        tabTitle,
        paneCount,
        isLastTab,
        [this]() { confirmPendingTabClose(); },
        [this]() { dismissTabCloseModal(/*restoreFocus=*/true); });
}

void MainWindow::dismissTabCloseModal(bool restoreFocus) {
    m_pendingClosePane = nullptr;
    if (m_closeModal && m_closeModal->isVisible()) {
        m_closeModal->dismiss();
    }
    if (restoreFocus) {
        if (auto *active = currentPane()) {
            active->focusActive();
        }
    }
}

void MainWindow::confirmPendingTabClose() {
    const QPointer<TerminalTabPane> targetPane = m_pendingClosePane;
    m_pendingClosePane = nullptr;
    if (!targetPane) {
        if (auto *active = currentPane()) {
            active->focusActive();
        }
        return;
    }
    if (const int currentIdx = m_tabs->indexOf(targetPane.data()); currentIdx >= 0) {
        closeTabAt(currentIdx);
    } else if (auto *active = currentPane()) {
        active->focusActive();
    }
}

void MainWindow::requestCloseWithSessionPrompt() {
    if (!m_tabs || m_tabs->count() == 0 || !m_sessionSaveModal) {
        m_bypassSavePrompt = true;
        close();
        return;
    }
    if (isSessionSaveModalVisible()) {
        return;
    }
    if (isTabCloseModalVisible()) {
        dismissTabCloseModal(/*restoreFocus=*/false);
    }
    if (isTabRenameModalVisible()) {
        dismissTabRenameModal(/*restoreFocus=*/false);
    }

    const QList<MainWindow *> wins = openWindows();
    const int winCount = std::max(1, static_cast<int>(wins.size()));
    const bool includeAll = (winCount > 1);
    int totalTabs = 0;
    int totalPanes = 0;
    if (includeAll) {
        for (const MainWindow *mw : wins) {
            if (!mw || !mw->m_tabs) {
                continue;
            }
            totalTabs += mw->m_tabs->count();
            for (int i = 0; i < mw->m_tabs->count(); ++i) {
                if (const auto *p = qobject_cast<TerminalTabPane *>(mw->m_tabs->widget(i))) {
                    totalPanes += p->terminalCount();
                }
            }
        }
    } else {
        totalTabs = m_tabs->count();
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (const auto *p = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
                totalPanes += p->terminalCount();
            }
        }
    }

    m_sessionSaveModal->present(
        winCount,
        std::max(1, totalTabs),
        std::max(1, totalPanes),
        g_multiWindowLayoutSavedThisSession,
        [this, includeAll]() { finishCloseAfterPrompt(/*saveLayout=*/true, includeAll); },
        [this]() { finishCloseAfterPrompt(/*saveLayout=*/false, /*includeAllWindows=*/false); },
        [this]() { dismissSessionSaveModal(/*restoreFocus=*/true); });
}

void MainWindow::dismissSessionSaveModal(bool restoreFocus) {
    if (m_sessionSaveModal && m_sessionSaveModal->isVisible()) {
        m_sessionSaveModal->dismiss();
    }
    if (restoreFocus) {
        if (auto *active = currentPane()) {
            active->focusActive();
        }
    }
}

void MainWindow::dismissUpdateModal(bool restoreFocus) {
    m_manualUpdateCheckPending = false;
    if (m_updateChecker) {
        m_updateChecker->cancel();
    }
    if (m_updateModal && m_updateModal->isVisible()) {
        m_updateModal->dismiss();
    }
    if (restoreFocus) {
        if (auto *active = currentPane()) {
            active->focusActive();
        }
    }
}

void MainWindow::showUpdatePrompt(const GhosttyUnionUpdate::ReleaseInfo &info) {
    if (!m_updateModal || !info.valid) {
        return;
    }
    m_updateModal->present(info, this);
}

void MainWindow::ensureUpdateChecker() {
    if (m_updateChecker) {
        return;
    }
    m_updateChecker = new GhosttyUnionUpdate::UpdateCheckClient(this);
    connect(m_updateChecker, &GhosttyUnionUpdate::UpdateCheckClient::updateAvailable,
            this, [this](const GhosttyUnionUpdate::ReleaseInfo &info) {
                m_manualUpdateCheckPending = false;
                if (!isAnyModalVisible() || isUpdateModalVisible()) {
                    showUpdatePrompt(info);
                }
            });
    connect(m_updateChecker, &GhosttyUnionUpdate::UpdateCheckClient::upToDate,
            this, [this](const QString &latestTag) {
                if (!m_manualUpdateCheckPending) {
                    return;
                }
                m_manualUpdateCheckPending = false;
                if (m_updateModal && (!isAnyModalVisible() || isUpdateModalVisible())) {
                    m_updateModal->presentUpToDate(latestTag, this);
                }
            });
    connect(m_updateChecker, &GhosttyUnionUpdate::UpdateCheckClient::checkFailed,
            this, [this](const QString &reason) {
                if (!m_manualUpdateCheckPending) {
                    return;
                }
                m_manualUpdateCheckPending = false;
                if (m_updateModal && (!isAnyModalVisible() || isUpdateModalVisible())) {
                    m_updateModal->presentCheckFailed(reason, this);
                }
            });
}

void MainWindow::checkForUpdatesNow() {
    if ((isAnyModalVisible() && !isUpdateModalVisible()) || !m_updateModal ||
        m_updateModal->isInstalling()) {
        return;
    }
    ensureUpdateChecker();
    m_manualUpdateCheckPending = true;
    m_updateModal->presentChecking(this);
    m_updateChecker->checkForUpdate(/*ignoreThrottle=*/true, /*ignoreSkipped=*/true);
}

void MainWindow::scheduleStartupUpdateCheck() {
    if (qEnvironmentVariableIntValue("GHOSTTY_UNION_NO_UPDATE_CHECK") != 0 ||
        QGuiApplication::platformName() == QLatin1String("offscreen") ||
        (m_config && !m_config->updates.checkOnStartup)) {
        return;
    }
    QPointer<MainWindow> self(this);
    QTimer::singleShot(1500, this, [self]() {
        if (!self || self->isUpdateModalVisible()) {
            return;
        }
        self->ensureUpdateChecker();
        const int hours = self->m_config ? self->m_config->updates.minIntervalHours : 0;
        const bool ignoreThrottle = (hours <= 0);
        const qint64 minIntervalSec = static_cast<qint64>(std::max(0, hours)) * 3600LL;
        self->m_updateChecker->checkForUpdate(ignoreThrottle, /*ignoreSkipped=*/false, minIntervalSec);
    });
}

void MainWindow::finishCloseAfterPrompt(bool saveLayout, bool includeAllWindows) {
    if (saveLayout) {
        saveSessionLayout(includeAllWindows);
    }
    m_bypassSavePrompt = true;
    close();
}

void MainWindow::closeTabAt(int index) {
    if (index < 0 || index >= m_tabs->count()) {
        return;
    }
    const bool wasCurrent = (index == m_tabs->currentIndex());
    QWidget *w = m_tabs->widget(index);
    auto *closingPane = qobject_cast<TerminalTabPane *>(w);

    if (m_pendingClosePane && m_pendingClosePane.data() == closingPane) {
        dismissTabCloseModal(/*restoreFocus=*/false);
    }
    if (m_pendingRenamePane && m_pendingRenamePane.data() == closingPane) {
        dismissTabRenameModal(/*restoreFocus=*/false);
    }

    const auto removed = std::ranges::remove_if(
        m_tabHistory,
        [closingPane](const QPointer<TerminalTabPane> &p) {
            return p.isNull() || p.data() == closingPane;
        });
    m_tabHistory.erase(removed.begin(), removed.end());

    TerminalTabPane *nextMru = nullptr;
    if (wasCurrent) {
        for (const QPointer<TerminalTabPane> &candidate : m_tabHistory) {
            if (candidate && candidate.data() != closingPane && m_tabs->indexOf(candidate.data()) >= 0) {
                nextMru = candidate.data();
                break;
            }
        }
    }

    {
        const QSignalBlocker blocker(m_tabs);
        m_tabs->removeTab(index);
    }
    if (w) {
        w->deleteLater();
    }
    if (m_tabs->count() == 0) {
        close();
        return;
    }

    if (isTabCloseModalVisible() && m_closeModal) {
        m_closeModal->setLastTabState(m_tabs->count() <= 1);
    }

    if (wasCurrent && nextMru && m_tabs->indexOf(nextMru) >= 0) {
        const QSignalBlocker blocker(m_tabs);
        m_tabs->setCurrentWidget(nextMru);
    }
    if (auto *active = currentPane()) {
        recordTabVisit(active);
        if (!isAnyModalVisible()) {
            active->focusActive();
            const QPointer<TerminalTabPane> guard(active);
            QTimer::singleShot(0, this, [this, guard]() {
                if (!isAnyModalVisible() && guard && guard->isVisible()) {
                    guard->focusActive();
                }
            });
        }
    }
    updateWindowTitle();
    scheduleWorkspaceLayoutSync();
}

void MainWindow::updateWindowTitle() {
    if (const auto *p = currentPane()) {
        setWindowTitle(QStringLiteral("%1 — ghostty-union").arg(p->title()));
    } else {
        setWindowTitle(QStringLiteral("ghostty-union"));
    }
}

void MainWindow::wireShortcuts() {
    if (qApp) {
        qApp->installEventFilter(this);
    }
}

bool MainWindow::shouldYieldShortcutDispatch() const {
    if (isAnyModalVisible() || isFocusInsideDockedHelp()) {
        return true;
    }
    if (QWidget *fw = focusWidget()) {
        if (qobject_cast<QLineEdit *>(fw)
            || qobject_cast<QTextEdit *>(fw)
            || qobject_cast<QPlainTextEdit *>(fw)) {
            return true;
        }
    }
    if (auto *lb = findChild<QWidget *>(QStringLiteral("imagePreviewLightbox")); lb && lb->isVisible()) {
        return true;
    }
    if (auto *p = currentPane()) {
        if (auto *term = p->activeTerminal(); term && term->isSplitDragging()) {
            return true;
        }
    }
    return false;
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
    if (!event || (event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress)) {
        return QMainWindow::eventFilter(watched, event);
    }
    auto *w = qobject_cast<QWidget *>(watched);
    if (!w) {
        return false;
    }
    if (m_helpDialog && w->window() == m_helpDialog.data()) {
        if (!m_config || isAnyModalVisible()) {
            return false;
        }
        const auto *keyEv = static_cast<const QKeyEvent *>(event);
        if (m_config->keybinds.matchKeyEvent(keyEv) == GhosttyUnionKeybinds::ActionId::ReloadConfig) {
            if (event->type() == QEvent::ShortcutOverride) {
                event->accept();
                return true;
            }
            reloadConfig();
            event->accept();
            return true;
        }
        return false;
    }
    if (w->window() != this) {
        return false;
    }
    if (!m_config) {
        return false;
    }
    const bool insideDockedHelp = isFocusInsideDockedHelp() || isWidgetInsideDockedHelp(w);
    if (insideDockedHelp || shouldYieldShortcutDispatch()) {
        if (insideDockedHelp && event->type() == QEvent::KeyPress) {
            const QWidget *fw = focusWidget();
            const bool isPrimaryTarget = (fw && w == fw) || (!isFocusInsideDockedHelp() && isWidgetInsideDockedHelp(w));
            const auto *keyEv = static_cast<const QKeyEvent *>(event);
            if (isPrimaryTarget && m_config->keybinds.matchKeyEvent(keyEv).has_value()) {
                QTextStream(stderr)
                    << "ghostty-union: seam_type=BOUNDARY_FAULT event_name=help.shortcut.yielded_while_docked"
                    << Qt::endl;
            }
        }
        return false;
    }
    const auto *keyEv = static_cast<const QKeyEvent *>(event);
    const auto actionOpt = m_config->keybinds.matchKeyEvent(keyEv);
    if (!actionOpt.has_value()) {
        return false;
    }
    if (event->type() == QEvent::ShortcutOverride) {
        event->accept();
        return true;
    }
    dispatchAction(*actionOpt);
    event->accept();
    return true;
}

void MainWindow::dispatchAction(GhosttyUnionKeybinds::ActionId action) {
    using A = GhosttyUnionKeybinds::ActionId;
    switch (action) {
    case A::NewWindow: {
        g_multiWindowLayoutSavedThisSession = false;
        const QString cwd = currentPane() ? currentPane()->liveWorkingDirectory() : QDir::homePath();
        const auto prof = currentPane() ? currentPane()->activeShellProfile() : std::nullopt;
        auto *win = new MainWindow(cwd, nullptr, m_cliOverrides.themeOverride, prof, m_config, m_cliOverrides,
                                   m_diagnostics, m_configWatcher.data(), m_workspaceRegistry.data(),
                                   m_handoffController.data());
        if (m_themeId != win->terminalTheme()) {
            win->setTerminalTheme(m_themeId, /*persist=*/false);
        }
        win->setAttribute(Qt::WA_DeleteOnClose);
        win->show();
        return;
    }
    case A::SaveSession:
        saveSessionLayout(/*includeAllWindows=*/openWindows().size() > 1);
        return;
    case A::ReloadConfig:
        reloadConfig();
        return;
    case A::OpenConfig:
        openConfigFile();
        return;
    case A::ToggleTelemetryBar:
        toggleTelemetryBar();
        return;
    case A::NewTab:
        addNewTab();
        return;
    case A::RenameTab:
        requestRenameTabAt(m_tabs->currentIndex());
        return;
    case A::ClosePaneOrTab:
        if (auto *p = currentPane()) {
            if (!p->closeActive()) {
                requestCloseTabAt(m_tabs->currentIndex());
            }
        }
        return;
    case A::NextTab:
        if (m_tabs->count() > 1) {
            m_tabs->setCurrentIndex((m_tabs->currentIndex() + 1) % m_tabs->count());
        }
        return;
    case A::PrevTab:
        if (m_tabs->count() > 1) {
            m_tabs->setCurrentIndex((m_tabs->currentIndex() - 1 + m_tabs->count()) % m_tabs->count());
        }
        return;
    case A::SelectTab1:
    case A::SelectTab2:
    case A::SelectTab3:
    case A::SelectTab4:
    case A::SelectTab5:
    case A::SelectTab6:
    case A::SelectTab7:
    case A::SelectTab8: {
        const int idx = static_cast<int>(action) - static_cast<int>(A::SelectTab1);
        if (idx >= 0 && idx < m_tabs->count()) {
            m_tabs->setCurrentIndex(idx);
        }
        return;
    }
    case A::SelectTabLast:
        if (m_tabs->count() > 0) {
            m_tabs->setCurrentIndex(m_tabs->count() - 1);
        }
        return;
    case A::SplitRight:
        if (auto *p = currentPane()) p->splitActive(Qt::Horizontal);
        return;
    case A::SplitDown:
        if (auto *p = currentPane()) p->splitActive(Qt::Vertical);
        return;
    case A::ToggleSplitZoom:
        if (auto *p = currentPane()) p->toggleZoom();
        return;
    case A::RotateSplit:
        if (auto *p = currentPane()) p->rotateSplitOrientation();
        return;
    case A::EqualizeSplits:
        if (auto *p = currentPane()) p->equalizeSplits();
        return;
    case A::NavigateSplitLeft:
        if (auto *p = currentPane()) p->navigateSplit(-1, 0);
        return;
    case A::NavigateSplitRight:
        if (auto *p = currentPane()) p->navigateSplit(1, 0);
        return;
    case A::NavigateSplitUp:
        if (auto *p = currentPane()) p->navigateSplit(0, -1);
        return;
    case A::NavigateSplitDown:
        if (auto *p = currentPane()) p->navigateSplit(0, 1);
        return;
    case A::ResizeSplitLeft:
        if (auto *p = currentPane()) p->resizeSplit(-1, 0);
        return;
    case A::ResizeSplitRight:
        if (auto *p = currentPane()) p->resizeSplit(1, 0);
        return;
    case A::ResizeSplitUp:
        if (auto *p = currentPane()) p->resizeSplit(0, -1);
        return;
    case A::ResizeSplitDown:
        if (auto *p = currentPane()) p->resizeSplit(0, 1);
        return;
    case A::MoveSplitLeft:
        if (auto *p = currentPane()) p->moveSplit(-1, 0);
        return;
    case A::MoveSplitRight:
        if (auto *p = currentPane()) p->moveSplit(1, 0);
        return;
    case A::MoveSplitUp:
        if (auto *p = currentPane()) p->moveSplit(0, -1);
        return;
    case A::MoveSplitDown:
        if (auto *p = currentPane()) p->moveSplit(0, 1);
        return;
    case A::CommandPalette:
        openCommandPalette();
        return;
    case A::ToggleBroadcastInput:
        if (auto *p = currentPane()) p->toggleBroadcastInput();
        return;
    default:
        if (auto *p = currentPane(); p && p->activeTerminal()) {
            p->activeTerminal()->executeTerminalAction(action);
        }
        return;
    }
}

void MainWindow::changeEvent(QEvent *event) {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) {
        if (m_statsBar) {
            m_statsBar->setSensorsEnabled(m_telemetryVisible && !isMinimized() && isVisible());
        }
        if (g_trayController) {
            g_trayController->notifyWindowsChanged();
        }
    }
}

void MainWindow::closeEvent(QCloseEvent *event) {
    if (!m_forceQuitFromTray && event && event->spontaneous() &&
        g_trayController && g_trayController->shouldHideWindowOnClose(this)) {
        hide();
        event->ignore();
        g_trayController->notifyWindowsChanged();
        return;
    }
    const bool confirmClose = !m_config || m_config->window.confirmWindowCloseSession;
    if (confirmClose && !m_bypassSavePrompt && event && event->spontaneous() && m_tabs && m_tabs->count() > 0) {
        requestCloseWithSessionPrompt();
        event->ignore();
        return;
    }
    m_isClosing = true;
    terminateAllDaemonPanesOnClose();
    teardownHelpHost();
    QMainWindow::closeEvent(event);
    if (g_trayController) {
        g_trayController->notifyWindowClosing(this);
    }
}

void MainWindow::hideEvent(QHideEvent *event) {
    QMainWindow::hideEvent(event);
    if (m_statsBar) {
        m_statsBar->setSensorsEnabled(false);
    }
    if (g_trayController) {
        g_trayController->notifyWindowsChanged();
    }
}

void MainWindow::showEvent(QShowEvent *event) {
    QMainWindow::showEvent(event);
    if (m_statsBar) {
        m_statsBar->setSensorsEnabled(m_telemetryVisible && !isMinimized());
    }
    if (g_trayController) {
        g_trayController->notifyWindowsChanged();
    }
}

void MainWindow::resizeEvent(QResizeEvent *event) {
    QMainWindow::resizeEvent(event);
    if (m_closeModal) {
        m_closeModal->setGeometry(rect());
    }
    if (m_renameModal) {
        m_renameModal->setGeometry(rect());
    }
    if (m_sessionSaveModal) {
        m_sessionSaveModal->setGeometry(rect());
    }
    if (m_updateModal) {
        m_updateModal->setGeometry(rect());
    }
    if (m_workspaceSetupModal) {
        m_workspaceSetupModal->setGeometry(rect());
    }
    if (m_savedCommandsModal) {
        m_savedCommandsModal->setGeometry(rect());
    }
    if (m_commandPalette) {
        m_commandPalette->setGeometry(rect());
    }
    if (m_mobilePairModal) {
        m_mobilePairModal->setGeometry(rect());
    }
    if (m_leasedCloseModal) {
        m_leasedCloseModal->setGeometry(rect());
    }
    if (m_helpDocked && m_helpDockContainer && m_helpDockContainer->isVisible()) {
        applyClampedHelpDockWidth();
    }
}

GhosttyUnionWorkspace::WorkspaceRegistry *MainWindow::workspaceRegistry() const {
    return m_workspaceRegistry.data();
}

void MainWindow::showWorkspaceSetupMenu() {
    if (isAnyModalVisible() || !m_setupButton || m_workspaceSetupMenu) {
        return;
    }
    auto *menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("workspaceSetupMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    m_workspaceSetupMenu = menu;
    GhosttyUnionTheme::styleSolarForgeMenu(menu);

    const QColor gold(GhosttyUnionTheme::kGoldHex);
    const QColor cyan(GhosttyUnionTheme::kCyanHex);
    const QList<GhosttyUnionWorkspace::WorkspacePreset> presets =
        m_workspaceRegistry ? m_workspaceRegistry->presets()
                            : QList<GhosttyUnionWorkspace::WorkspacePreset>{};

    if (presets.isEmpty()) {
        QAction *emptyAct = menu->addAction(QStringLiteral("No saved workspace presets"));
        emptyAct->setObjectName(QStringLiteral("workspaceSetupEmptyAction"));
        emptyAct->setEnabled(false);
    } else {
        for (const auto &preset : presets) {
            QString safeLabel = preset.name;
            safeLabel.replace(QLatin1Char('&'), QStringLiteral("&&"));
            QAction *act = menu->addAction(
                GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Launch, gold),
                safeLabel);
            act->setData(preset.id);
            connect(act, &QAction::triggered, this, [this, id = preset.id]() {
                launchWorkspacePreset(id, false);
            });
        }
        QMenu *newWinMenu = menu->addMenu(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Duplicate, cyan),
            QStringLiteral("Launch in New Window"));
        newWinMenu->setObjectName(QStringLiteral("workspaceLaunchNewWindowMenu"));
        GhosttyUnionTheme::styleSolarForgeMenu(newWinMenu);
        for (const auto &preset : presets) {
            QString safeLabel = preset.name;
            safeLabel.replace(QLatin1Char('&'), QStringLiteral("&&"));
            QAction *act = newWinMenu->addAction(safeLabel);
            act->setData(preset.id);
            connect(act, &QAction::triggered, this, [this, id = preset.id]() {
                launchWorkspacePreset(id, true);
            });
        }
    }

    menu->addSeparator();
    QAction *capAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Bookmark, gold),
        QStringLiteral("Capture Current Window Layout…"));
    capAct->setObjectName(QStringLiteral("workspaceCaptureAction"));
    connect(capAct, &QAction::triggered, this, [this]() { openWorkspaceSetupDialog(true); });

    QAction *managePresetsAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::WorkspaceSetup, cyan),
        QStringLiteral("Manage Workspace Presets…"));
    managePresetsAct->setObjectName(QStringLiteral("workspaceManagePresetsAction"));
    connect(managePresetsAct, &QAction::triggered, this, [this]() { openWorkspaceSetupDialog(false); });

    QAction *manageCmdsAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::SavedCommands, gold),
        QStringLiteral("Manage Common Commands…"));
    manageCmdsAct->setObjectName(QStringLiteral("workspaceManageCommandsAction"));
    connect(manageCmdsAct, &QAction::triggered, this, &MainWindow::openSavedCommandsDialog);

    menu->addSeparator();
    QAction *pairMobileAct = menu->addAction(QStringLiteral("Pair Mobile…"));
    pairMobileAct->setObjectName(QStringLiteral("mobilePairAction"));
    connect(pairMobileAct, &QAction::triggered, this, &MainWindow::openMobilePairDialog);
    const bool handoffActive =
        m_handoffController && m_handoffController->isHandoffActive() &&
        (m_handoffController->handoffOwner() == nullptr ||
         m_handoffController->handoffOwner() == this);
    if (hasAnyMobileLeasedPane() || handoffActive) {
        QAction *pullAct = menu->addAction(QStringLiteral("Pull Back All from Mobile"));
        pullAct->setObjectName(QStringLiteral("mobilePullBackAction"));
        connect(pullAct, &QAction::triggered, this, &MainWindow::pullBackAllFromMobile);
    } else {
        QAction *sendAct = menu->addAction(QStringLiteral("Send Workspace to Mobile"));
        sendAct->setObjectName(QStringLiteral("mobileSendAction"));
        connect(sendAct, &QAction::triggered, this, &MainWindow::sendWorkspaceToMobile);
    }

    const QPoint pos = m_setupButton->mapToGlobal(QPoint(0, m_setupButton->height() + 2));
    GhosttyUnionTheme::popupSolarForgeMenuAnimated(menu, pos);
}

void MainWindow::openWorkspaceSetupDialog(bool captureCurrent) {
    if (isAnyModalVisible()) {
        return;
    }
    auto captureSnapshot = [this]() -> GhosttyUnionWorkspace::WorkspaceCaptureSnapshot {
        GhosttyUnionWorkspace::WorkspaceCaptureSnapshot snap;
        snap.preset.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        snap.preset.name = QStringLiteral("Captured Workspace");
        if (m_tabs) {
            for (int i = 0; i < m_tabs->count(); ++i) {
                if (const auto *pane = qobject_cast<TerminalTabPane *>(m_tabs->widget(i))) {
                    auto cap = pane->captureWorkspaceTabSpec();
                    if (cap.spec.isValid()) {
                        snap.preset.tabs.append(std::move(cap.spec));
                        snap.liveTabTitleHints.append(std::move(cap.liveTitleHint));
                    }
                }
            }
            if (!snap.preset.tabs.isEmpty()) {
                snap.preset.activeTabIndex =
                    std::clamp(m_tabs->currentIndex(), 0, static_cast<int>(snap.preset.tabs.size()) - 1);
            }
        }
        return snap;
    };
    if (!m_workspaceSetupModal) {
        m_workspaceSetupModal = new WorkspaceSetupDialog(m_workspaceRegistry.data(), this);
        m_workspaceSetupModal->setCaptureProvider(captureSnapshot);
        connect(m_workspaceSetupModal, &WorkspaceSetupDialog::launchPresetRequested,
                this, &MainWindow::launchWorkspacePreset);
        connect(m_workspaceSetupModal, &WorkspaceSetupDialog::manageCommandsRequested,
                this, &MainWindow::openSavedCommandsDialog);
        connect(m_workspaceSetupModal, &WorkspaceSetupDialog::closed, this, [this]() {
            if (!isAnyModalVisible()) {
                if (auto *p = currentPane()) p->focusActive();
            }
        });
    }
    m_workspaceSetupModal->setGeometry(rect());
    const auto catalog = GhosttyUnionShell::discoverProfiles(
        GhosttyUnionConfig::buildShellDiscoveryContext(*m_config, m_sessionDefaultProfileOverride));
    if (captureCurrent) {
        const auto snap = captureSnapshot();
        m_workspaceSetupModal->open(catalog, snap.preset, snap.liveTabTitleHints);
    } else {
        m_workspaceSetupModal->open(catalog);
    }
}

void MainWindow::openSavedCommandsDialog() {
    if (isAnyModalVisible()) {
        return;
    }
    if (!m_savedCommandsModal) {
        m_savedCommandsModal = new SavedCommandsDialog(m_workspaceRegistry.data(), this);
        connect(m_savedCommandsModal, &SavedCommandsDialog::closed, this, [this]() {
            if (!isAnyModalVisible()) {
                if (auto *p = currentPane()) p->focusActive();
            }
        });
    }
    m_savedCommandsModal->setGeometry(rect());
    m_savedCommandsModal->open();
}

bool MainWindow::appendWorkspacePresetTabs(const GhosttyUnionWorkspace::WorkspacePreset &preset) {
    const int firstAddedIdx = m_tabs->count();
    QStringList fallbacks;
    int addedCount = 0;
    {
        const QSignalBlocker blocker(m_tabs);
        for (const auto &tabSpec : preset.tabs) {
            if (!tabSpec.isValid()) {
                continue;
            }
            QList<QString> leafLabels;
            const auto sessionTab = GhosttyUnionWorkspace::toSessionTabState(tabSpec, &leafLabels);
            auto *pane = new TerminalTabPane(sessionTab,
                                             m_themeId,
                                             m_tabs,
                                             m_config,
                                             m_workspaceRegistry.data(),
                                             preset.id,
                                             leafLabels,
                                             &fallbacks,
                                             m_handoffController.data());
            wirePaneSignals(pane);
            const int idx = m_tabs->addTab(pane, pane->title());
            m_tabs->setTabToolTip(idx, Qt::convertFromPlainText(pane->title()));
            ++addedCount;
        }
    }
    if (addedCount == 0) {
        return false;
    }
    const int targetIdx = firstAddedIdx + std::clamp(preset.activeTabIndex, 0, addedCount - 1);
    m_tabs->setCurrentIndex(targetIdx);
    if (auto *active = currentPane()) {
        recordTabVisit(active);
        if (!isAnyModalVisible()) {
            active->focusActive();
        }
    }
    updateWindowTitle();
    scheduleWorkspaceLayoutSync();

    if (!fallbacks.isEmpty()) {
        QTextStream(stderr) << "ghostty-union: seam_type=BOUNDARY_FAULT"
                            << " event_name=workspace.preset.launch_fallback"
                            << " id=" << preset.id << " count=" << fallbacks.size() << "\n";
        if (m_configBanner) {
            m_configBanner->showInfoNotice(
                QStringLiteral("Workspace \"%1\" launched with fallbacks: %2")
                    .arg(preset.name, fallbacks.join(QStringLiteral("; "))));
        }
    }
    return true;
}

bool MainWindow::launchWorkspacePreset(const QString &presetId, bool openInNewWindow) {
    const auto preset = m_workspaceRegistry ? m_workspaceRegistry->presetById(presetId) : std::nullopt;
    if (!preset.has_value() || !preset->isValid()) {
        QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION"
                            << " event_name=workspace.preset.launch_rejected"
                            << " id=" << presetId << " reason=not_found_or_invalid\n";
        if (m_configBanner) {
            m_configBanner->showInfoNotice(
                QStringLiteral("Workspace preset \"%1\" was not found or has no valid tabs.").arg(presetId));
        }
        return false;
    }

    if (openInNewWindow) {
        auto *win = new MainWindow(*preset,
                                   m_cliOverrides.themeOverride,
                                   m_config,
                                   m_cliOverrides,
                                   m_diagnostics,
                                   m_configWatcher.data(),
                                   m_workspaceRegistry.data(),
                                   m_handoffController.data());
        win->setAttribute(Qt::WA_DeleteOnClose);
        win->show();
        return true;
    }

    return appendWorkspacePresetTabs(*preset);
}

GhosttyUnionHandoff::MobileHandoffController *MainWindow::handoffController() const {
    return m_handoffController.data();
}

void MainWindow::openMobilePairDialog() {
    if (isAnyModalVisible()) {
        return;
    }
    if (!m_mobilePairModal) {
        m_mobilePairModal = new GhosttyUnionHandoff::MobilePairDialog(m_handoffController.data(), this);
        connect(m_mobilePairModal, &GhosttyUnionHandoff::MobilePairDialog::closed, this, [this]() {
            if (!isAnyModalVisible()) {
                if (auto *p = currentPane()) p->focusActive();
            }
        });
    }
    m_mobilePairModal->setGeometry(rect());
    m_mobilePairModal->open();
}

void MainWindow::presentLeasedClosePrompt(TerminalTabPane *targetPane, TerminalWidget *singleTerm) {
    if (!targetPane || !m_leasedCloseModal) {
        return;
    }
    const QPointer<TerminalTabPane> paneGuard(targetPane);
    const QPointer<TerminalWidget> termGuard(singleTerm);
    const QString title = termGuard ? termGuard->title() : targetPane->title();
    m_leasedCloseModal->setGeometry(rect());
    m_leasedCloseModal->present(
        title,
        [this, paneGuard, termGuard]() {
            if (!paneGuard) return;
            if (termGuard) {
                paneGuard->detachActiveDaemonTerminal();
            } else {
                paneGuard->detachAllDaemonTerminals();
                if (const int idx = m_tabs->indexOf(paneGuard.data()); idx >= 0) closeTabAt(idx);
            }
        },
        [this, paneGuard, termGuard]() {
            if (!paneGuard) return;
            if (termGuard) {
                paneGuard->terminateActiveDaemonTerminal();
            } else {
                paneGuard->terminateAllLeasedTerminals();
                if (const int idx = m_tabs->indexOf(paneGuard.data()); idx >= 0) closeTabAt(idx);
            }
        },
        [this]() {
            if (auto *active = currentPane()) active->focusActive();
        });
}
