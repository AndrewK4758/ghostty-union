#include "StatsBarCards.h"
#include "StatsBarTelemetry.h"
#include "ThemePalette.h"
#include "VpnCardPainter.h"

#include <QAbstractAnimation>
#include <QApplication>
#include <QEasingCurve>
#include <QEnterEvent>
#include <QFontMetrics>
#include <QLinearGradient>
#include <QMargins>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QSizePolicy>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace GhosttyUnionStatsUi;
using GhosttyUnionTelemetry::formatNetBytesPerSec;

namespace GhosttyUnionStatsUi {

void pushBoundedSample(std::deque<double> &buf, double value) {
    buf.push_back(std::isfinite(value) ? std::max(0.0, value) : 0.0);
    while (buf.size() > kMaxSamples) {
        buf.pop_front();
    }
}

} // namespace GhosttyUnionStatsUi

EvenDeltaRowLayout::EvenDeltaRowLayout(QWidget *parent)
    : QLayout(parent) {}

EvenDeltaRowLayout::~EvenDeltaRowLayout()  {
    qDeleteAll(m_items);
}

void EvenDeltaRowLayout::addItem(QLayoutItem *item)  {
    m_items.append(item);
}

int EvenDeltaRowLayout::count() const  {
    return static_cast<int>(m_items.size());
}

QLayoutItem *EvenDeltaRowLayout::itemAt(int index) const  {
    return m_items.value(index, nullptr);
}

QLayoutItem *EvenDeltaRowLayout::takeAt(int index)  {
    if (index < 0 || index >= m_items.size()) {
        return nullptr;
    }
    return m_items.takeAt(index);
}

void EvenDeltaRowLayout::insertWidget(int index, QWidget *w) {
    if (!w) {
        return;
    }
    addChildWidget(w);
    const int clamped = std::clamp(index, 0, static_cast<int>(m_items.size()));
    m_items.insert(clamped, new QWidgetItem(w));
    invalidate();
}

QSize EvenDeltaRowLayout::sizeHint() const  {
    int totalW = 0;
    int active = 0;
    for (const QLayoutItem *it : m_items) {
        if (it && !it->isEmpty()) {
            totalW += std::max(0, it->sizeHint().width());
            ++active;
        }
    }
    const QMargins m = contentsMargins();
    const int gap = std::max(0, spacing());
    const int gapsW = active > 1 ? gap * (active - 1) : 0;
    return {m.left() + m.right() + totalW + gapsW, kBarHeightPx};
}

QSize EvenDeltaRowLayout::minimumSize() const  {
    int active = 0;
    for (int i = 0; i < count(); ++i) {
        if (const QLayoutItem *it = itemAt(i); it && !it->isEmpty()) {
            ++active;
        }
    }
    const QMargins m = contentsMargins();
    const int gap = std::max(0, spacing());
    const int minW = m.left() + m.right() + (active > 0 ? gap * (active - 1) + active * 24 : 0);
    return {minW, kBarHeightPx};
}

void EvenDeltaRowLayout::setGeometry(const QRect &rect)  {
    QLayout::setGeometry(rect);

    std::vector<QLayoutItem *> items;
    items.reserve(static_cast<size_t>(count()));
    for (int i = 0; i < count(); ++i) {
        QLayoutItem *it = itemAt(i);
        if (it && !it->isEmpty()) {
            items.push_back(it);
        }
    }
    const int n = static_cast<int>(items.size());
    if (n == 0) {
        return;
    }

    const QMargins m = contentsMargins();
    const int gap = std::max(0, spacing());
    const int availW = std::max(0, rect.width() - m.left() - m.right() - gap * (n - 1));

    std::vector<int> base(n, 0);
    std::vector<int> rawFloor(n, 0);
    int sumBase = 0;
    int sumFloor = 0;
    for (int i = 0; i < n; ++i) {
        base[i] = std::max(0, items[i]->sizeHint().width());
        rawFloor[i] = std::clamp(items[i]->minimumSize().width(), 0, base[i]);
        sumBase += base[i];
        sumFloor += rawFloor[i];
    }

    std::vector<int> w(n, 0);
    if (availW < sumFloor) {
        const int q = availW / n;
        const int r = availW % n;
        for (int i = 0; i < n; ++i) {
            w[i] = q + (i < r ? 1 : 0);
        }
    } else {
        w = base;
        int diff = availW - sumBase;
        if (diff > 0) {
            const int q = diff / n;
            int r = diff % n;
            for (int i = 0; i < n; ++i) {
                w[i] += q + (r-- > 0 ? 1 : 0);
            }
        } else if (diff < 0) {
            std::vector<bool> frozen(n, false);
            int active = n;
            while (diff < 0 && active > 0) {
                const int deficit = -diff;
                const int q = deficit / active;
                int r = deficit % active;
                bool anyClamped = false;
                int totalClampedCut = 0;
                std::vector<int> stepCut(n, 0);
                for (int i = 0; i < n; ++i) {
                    if (frozen[i]) {
                        continue;
                    }
                    const int cut = q + (r-- > 0 ? 1 : 0);
                    stepCut[i] = cut;
                    if (w[i] - cut <= rawFloor[i]) {
                        const int actualCut = w[i] - rawFloor[i];
                        w[i] = rawFloor[i];
                        frozen[i] = true;
                        --active;
                        anyClamped = true;
                        totalClampedCut += actualCut;
                    }
                }
                if (anyClamped) {
                    diff += totalClampedCut;
                } else {
                    for (int i = 0; i < n; ++i) {
                        if (!frozen[i]) {
                            w[i] -= stepCut[i];
                        }
                    }
                    diff = 0;
                }
            }
        }
    }

    int x = rect.left() + m.left();
    const int contentTop = rect.top() + m.top();
    const int contentH = std::max(0, rect.height() - m.top() - m.bottom());
    for (int i = 0; i < n; ++i) {
        const int itemH = std::min(contentH, items[i]->maximumSize().height());
        const int y = contentTop + (contentH - itemH) / 2;
        items[i]->setGeometry(QRect(x, y, w[i], itemH));
        x += w[i] + gap;
    }
}

ClockPillWidget::ClockPillWidget(QFont dateFont, QFont timeFont, QWidget *parent)
    : QWidget(parent)
    , m_dateFont(std::move(dateFont))
    , m_timeFont(std::move(timeFont)) {
    setObjectName(QStringLiteral("ClockPill"));
    setFixedHeight(kCardHeightPx);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFocusPolicy(Qt::NoFocus);
    setMouseTracking(true);

    const QFontMetrics fmDate(m_dateFont);
    const QFontMetrics fmTime(m_timeFont);
    const int contentW = std::max(
        fmDate.horizontalAdvance(QStringLiteral("Wed Sep 30")) + 24,
        fmTime.horizontalAdvance(QStringLiteral("23:59:59")) + 8);
    m_preferredWidth = std::max(kMinClockPreferredWidthPx, 14 + contentW + 14);

    m_hoverAnim = new QVariantAnimation(this);
    m_hoverAnim->setDuration(150);
    m_hoverAnim->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(m_hoverAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_hoverProgress = v.toReal();
        update();
    });

    m_tickAnim = new QVariantAnimation(this);
    m_tickAnim->setDuration(360);
    m_tickAnim->setEasingCurve(QEasingCurve::OutQuad);
    QObject::connect(m_tickAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_tickGlow = v.toReal();
        update();
    });
}

void ClockPillWidget::setDateTimeText(const QString &dateText, const QString &timeText) {
    if (m_dateText == dateText && m_timeText == timeText) {
        return;
    }
    const bool hadPrevious = !m_timeText.isEmpty();
    m_dateText = dateText;
    m_timeText = timeText;
    if (hadPrevious && isVisible()) {
        m_tickAnim->stop();
        m_tickAnim->setStartValue(1.0);
        m_tickAnim->setEndValue(0.0);
        m_tickAnim->start();
    }
    update();
}

QSize ClockPillWidget::sizeHint() const  {
    return {m_preferredWidth, kCardHeightPx};
}

QSize ClockPillWidget::minimumSizeHint() const  {
    return {std::min(kMinItemWidthPx, m_preferredWidth), kCardHeightPx};
}

void ClockPillWidget::enterEvent(QEnterEvent *event)  {
    m_hoverAnim->stop();
    m_hoverAnim->setStartValue(m_hoverProgress);
    m_hoverAnim->setEndValue(1.0);
    m_hoverAnim->start();
    QWidget::enterEvent(event);
}

void ClockPillWidget::leaveEvent(QEvent *event)  {
    m_hoverAnim->stop();
    m_hoverAnim->setStartValue(m_hoverProgress);
    m_hoverAnim->setEndValue(0.0);
    m_hoverAnim->start();
    QWidget::leaveEvent(event);
}

void ClockPillWidget::paintEvent(QPaintEvent * /*event*/)  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF cardRect = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    constexpr qreal radius = 9.0;
    QPainterPath clip;
    clip.addRoundedRect(cardRect, radius, radius);

    p.save();
    p.setClipPath(clip);

    // Obsidian glass surface gradient
    QLinearGradient bg(cardRect.topLeft(), cardRect.bottomLeft());
    bg.setColorAt(0.0, QColor(0x2B, 0x29, 0x35, 232));
    bg.setColorAt(0.55, QColor(0x21, 0x1F, 0x29, 238));
    bg.setColorAt(1.0, QColor(0x18, 0x17, 0x1F, 244));
    p.fillRect(cardRect, bg);

    // Warm Solar Forge radial bloom behind the time readout (pulses gently on every second tick)
    QRadialGradient timeGlow(QPointF(cardRect.center().x(), cardRect.top() + 22.0),
                             std::max(cardRect.width() * 0.55, 42.0));
    timeGlow.setColorAt(0.0, QColor(255, 211, 0, static_cast<int>(18 + 26 * m_tickGlow + 24 * m_hoverProgress)));
    timeGlow.setColorAt(0.65, QColor(255, 152, 0, static_cast<int>(6 + 10 * m_tickGlow + 10 * m_hoverProgress)));
    timeGlow.setColorAt(1.0, QColor(0, 0, 0, 0));
    p.fillRect(cardRect, timeGlow);

    // Right-side Solar Forge gold -> amber -> red-orange vertical accent bar
    QLinearGradient barGrad(QPointF(0.0, cardRect.top() + 7.0), QPointF(0.0, cardRect.bottom() - 7.0));
    barGrad.setColorAt(0.0, QColor(GhosttyUnionTheme::kGoldHex));
    barGrad.setColorAt(0.55, QColor(GhosttyUnionTheme::kAmberHex));
    barGrad.setColorAt(1.0, QColor(GhosttyUnionTheme::kRedOrangeHex));
    p.setPen(Qt::NoPen);
    p.setBrush(barGrad);
    p.drawRoundedRect(QRectF(cardRect.right() - 4.8, cardRect.top() + 7.0, 3.0, cardRect.height() - 14.0), 1.5, 1.5);

    // Top glass specular rim
    p.fillRect(QRectF(cardRect.left() + 8.0, cardRect.top() + 0.5, cardRect.width() - 16.0, 1.0),
               QColor(255, 255, 255, static_cast<int>(26 + 30 * m_hoverProgress)));
    p.restore();

    QColor borderCol = QColor(GhosttyUnionTheme::kChromeBorderHex);
    if (m_hoverProgress > 0.01) {
        borderCol = QColor(
            static_cast<int>(borderCol.red() + (255 - borderCol.red()) * m_hoverProgress * 0.65),
            static_cast<int>(borderCol.green() + (211 - borderCol.green()) * m_hoverProgress * 0.65),
            static_cast<int>(borderCol.blue() + (0 - borderCol.blue()) * m_hoverProgress * 0.65),
            static_cast<int>(185 + 65 * m_hoverProgress));
    }
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(borderCol, 1.0));
    p.drawPath(clip);

    const int avail = std::max(0, width() - 18);
    if (avail <= 0) {
        return;
    }

    const QFontMetrics fmDate(m_dateFont);
    const QFontMetrics fmTime(m_timeFont);

    // Stacked bold gold time on top
    p.setFont(m_timeFont);
    p.setPen(QColor(GhosttyUnionTheme::kGoldHex));
    const QString drawnTime = fmTime.elidedText(m_timeText, Qt::ElideRight, avail);
    p.drawText(QRect(7, 7, avail, 28), Qt::AlignCenter, drawnTime);

    // Subtle luminous Solar Forge divider between time and date
    const qreal divW = std::min(static_cast<qreal>(avail) - 10.0, 74.0);
    if (divW > 12.0) {
        const qreal divX = 7.0 + (static_cast<qreal>(avail) - divW) * 0.5;
        QLinearGradient divGrad(QPointF(divX, 37.0), QPointF(divX + divW, 37.0));
        divGrad.setColorAt(0.0, QColor(255, 211, 0, 0));
        divGrad.setColorAt(0.5, QColor(255, 211, 0, static_cast<int>(56 + 44 * m_tickGlow)));
        divGrad.setColorAt(1.0, QColor(255, 211, 0, 0));
        p.fillRect(QRectF(divX, 37.0, divW, 1.0), divGrad);
    }

    // Date on bottom flanked by subtle pulsing amber micro-dots
    p.setFont(m_dateFont);
    const QString drawnDate = fmDate.elidedText(m_dateText, Qt::ElideRight, avail);
    const int dateW = fmDate.horizontalAdvance(drawnDate);
    const QRect dateRect(7, 40, avail, 18);
    p.setPen(QColor(0xB4, 0xB8, 0xCA));
    p.drawText(dateRect, Qt::AlignCenter, drawnDate);

    if (avail >= dateW + 18) {
        const qreal centerX = 7.0 + static_cast<qreal>(avail) * 0.5;
        const qreal halfDate = static_cast<qreal>(dateW) * 0.5 + 7.5;
        const qreal cy = 49.0;
        auto drawPulseDot = [&](qreal cx) {
            if (m_tickGlow > 0.02) {
                QColor halo(GhosttyUnionTheme::kGoldHex);
                halo.setAlpha(static_cast<int>(78.0 * m_tickGlow));
                p.setPen(Qt::NoPen);
                p.setBrush(halo);
                p.drawEllipse(QPointF(cx, cy), 2.8 + 1.8 * m_tickGlow, 2.8 + 1.8 * m_tickGlow);
            }
            QColor dotCol(GhosttyUnionTheme::kAmberHex);
            dotCol.setAlpha(static_cast<int>(150 + 100 * m_tickGlow));
            p.setPen(Qt::NoPen);
            p.setBrush(dotCol);
            p.drawEllipse(QPointF(cx, cy), 1.5, 1.5);
        };
        drawPulseDot(centerX - halfDate);
        drawPulseDot(centerX + halfDate);
    }
}

StatsCardWidget::StatsCardWidget(Mode mode, QString tag, const QFont &valueFont,
                QFont tagFont, QWidget *parent)
    : QWidget(parent)
    , m_mode(mode)
    , m_tag(std::move(tag))
    , m_valueFont(valueFont)
    , m_compactFont(valueFont)
    , m_microFont(valueFont)
    , m_tagFont(std::move(tagFont)) {
    m_compactFont.setPointSizeF(7.8);
    m_microFont.setPointSizeF(6.7);
    setFixedHeight(kCardHeightPx);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);

    m_hoverAnim = new QVariantAnimation(this);
    m_hoverAnim->setDuration(150);
    m_hoverAnim->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(m_hoverAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_hoverProgress = v.toReal();
        update();
    });

    m_gaugeAnim = new QVariantAnimation(this);
    m_gaugeAnim->setDuration(360);
    m_gaugeAnim->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(m_gaugeAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_displayPercent = v.toReal();
        update();
    });

    m_copiedAnim = new QVariantAnimation(this);
    m_copiedAnim->setDuration(260);
    m_copiedAnim->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(m_copiedAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_copiedGlow = v.toReal();
        update();
    });

    m_vpnPulseAnim = new QVariantAnimation(this);
    m_vpnPulseAnim->setDuration(1800);
    m_vpnPulseAnim->setStartValue(0.0);
    m_vpnPulseAnim->setEndValue(1.0);
    m_vpnPulseAnim->setLoopCount(-1);
    m_vpnPulseAnim->setEasingCurve(QEasingCurve::InOutSine);
    QObject::connect(m_vpnPulseAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_vpnPulsePhase = v.toReal();
        update();
    });

    m_copiedTimer.setSingleShot(true);
    m_copiedTimer.setInterval(950);
    QObject::connect(&m_copiedTimer, &QTimer::timeout, this, [this]() {
        m_copiedFlash = false;
        m_copiedAnim->stop();
        m_copiedAnim->setStartValue(m_copiedGlow);
        m_copiedAnim->setEndValue(0.0);
        m_copiedAnim->start();
        update();
    });
}

void StatsCardWidget::setOnClick(std::function<QString(const QPoint &)> cb) {
    m_onClick = std::move(cb);
    setCursor(m_onClick ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

void StatsCardWidget::setWidthSample(const QString &sampleValueText) {
    m_sampleValueText = sampleValueText;
    const QFontMetrics fmVal(m_valueFont);
    const QFontMetrics fmTag(m_tagFont);
    m_sampleValWidth = fmVal.horizontalAdvance(sampleValueText);
    if (m_mode == Mode::VpnStatus) {
        m_preferredWidth = std::max(kMinCardPreferredWidthPx, 12 + m_sampleValWidth + 14);
    } else {
        const int tagW = m_tag.isEmpty() ? 0 : (fmTag.horizontalAdvance(m_tag) + 12);
        m_preferredWidth = std::max(kMinCardPreferredWidthPx, 10 + tagW + 8 + m_sampleValWidth + 10);
    }
    updateGeometry();
}

void StatsCardWidget::setTag(const QString &tag) {
    if (m_tag == tag) {
        return;
    }
    m_tag = tag;
    setWidthSample(m_sampleValueText);
    update();
}

void StatsCardWidget::setNetWidthSample(const QString &ipSample, const QString &rateSample) {
    const QFontMetrics fmCompact(m_compactFont);
    m_ipColWidth = fmCompact.horizontalAdvance(ipSample);
    m_rateColWidth = fmCompact.horizontalAdvance(rateSample);
    m_preferredWidth = std::max(kMinCardPreferredWidthPx, 11 + m_ipColWidth + 10 + m_rateColWidth + 10);
    updateGeometry();
}

QSize StatsCardWidget::sizeHint() const  {
    return {m_preferredWidth, kCardHeightPx};
}

QSize StatsCardWidget::minimumSizeHint() const  {
    return {std::min(kMinItemWidthPx, m_preferredWidth), kCardHeightPx};
}

void StatsCardWidget::setGaugeData(const QString &valueText, double percent, const QColor &accent) {
    m_valueText = valueText;
    const double clamped = std::clamp(percent, 0.0, 100.0);
    m_accent = accent;
    if (std::abs(clamped - m_percent) > 0.25 && isVisible()) {
        m_percent = clamped;
        m_gaugeAnim->stop();
        m_gaugeAnim->setStartValue(m_displayPercent);
        m_gaugeAnim->setEndValue(m_percent);
        m_gaugeAnim->start();
    } else {
        m_percent = clamped;
        m_displayPercent = clamped;
    }
    update();
}

void StatsCardWidget::setNetData(const QString &privateIpText, const QString &publicIpText,
                const QString &downText, const QString &upText) {
    m_privateIpText = privateIpText;
    m_publicIpText = publicIpText;
    m_downText = downText;
    m_upText = upText;
    m_accent = (privateIpText == QLatin1String("offline"))
                   ? QColor(GhosttyUnionTheme::kDimTextHex)
                   : QColor(GhosttyUnionTheme::kCyanHex);
    m_valueText = QStringLiteral("PRI %1 | PUB %2  %3 %4")
                      .arg(privateIpText, publicIpText, downText, upText);
    update();
}

void StatsCardWidget::setVpnData(const QString &valueText, bool online, const QColor &accent,
                const QString &interfaceName) {
    m_valueText = valueText;
    m_online = online;
    m_accent = accent;
    m_vpnInterface = interfaceName;
    syncVpnPulseState();
    update();
}

void StatsCardWidget::setVpnTunnels(const QList<VpnCardTunnelRow> &tunnels) {
    m_vpnTunnels = tunnels;
    syncVpnPulseState();
    update();
}

void StatsCardWidget::pushGaugeSample(double pct) {
    pushBoundedSample(m_primaryHistory, std::clamp(pct, 0.0, 100.0));
    update();
}

void StatsCardWidget::pushNetSamples(double downBytesPerSec, double upBytesPerSec) {
    pushBoundedSample(m_primaryHistory, downBytesPerSec);
    pushBoundedSample(m_secondaryHistory, upBytesPerSec);
    update();
}

QString StatsCardWidget::summaryText() const {
    if (m_mode == Mode::NetDualSpark) {
        return m_valueText;
    }
    if (m_tag.isEmpty()) {
        return m_valueText;
    }
    return QStringLiteral("%1 %2").arg(m_tag, m_valueText);
}

int StatsCardWidget::sampleCount() const {
    return static_cast<int>(m_primaryHistory.size());
}

void StatsCardWidget::showEvent(QShowEvent *event)  {
    QWidget::showEvent(event);
    syncVpnPulseState();
}

void StatsCardWidget::hideEvent(QHideEvent *event)  {
    QWidget::hideEvent(event);
    if (m_vpnPulseAnim && m_vpnPulseAnim->state() == QAbstractAnimation::Running) {
        m_vpnPulseAnim->stop();
    }
}

void StatsCardWidget::enterEvent(QEnterEvent *event)  {
    m_hovered = true;
    m_hoverPos = event->position().toPoint();
    m_hoverAnim->stop();
    m_hoverAnim->setStartValue(m_hoverProgress);
    m_hoverAnim->setEndValue(1.0);
    m_hoverAnim->start();
    QWidget::enterEvent(event);
}

void StatsCardWidget::leaveEvent(QEvent *event)  {
    m_hovered = false;
    m_hoverAnim->stop();
    m_hoverAnim->setStartValue(m_hoverProgress);
    m_hoverAnim->setEndValue(0.0);
    m_hoverAnim->start();
    QWidget::leaveEvent(event);
}

void StatsCardWidget::mouseMoveEvent(QMouseEvent *event)  {
    m_hoverPos = event->pos();
    if (m_mode == Mode::NetDualSpark && m_hovered) {
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void StatsCardWidget::mouseReleaseEvent(QMouseEvent *event)  {
    if (event->button() == Qt::LeftButton && rect().contains(event->pos()) && m_onClick) {
        const QString flashMsg = m_onClick(event->pos());
        if (!flashMsg.isEmpty()) {
            m_copiedMessage = flashMsg;
            m_copiedFlash = true;
            m_copiedAnim->stop();
            m_copiedAnim->setStartValue(0.0);
            m_copiedAnim->setEndValue(1.0);
            m_copiedAnim->start();
            m_copiedTimer.start();
            update();
        }
    }
    QWidget::mouseReleaseEvent(event);
}

void StatsCardWidget::paintEvent(QPaintEvent * /*event*/)  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF cardRect = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    constexpr qreal radius = 9.0;
    QPainterPath clip;
    clip.addRoundedRect(cardRect, radius, radius);

    p.save();
    p.setClipPath(clip);

    // Layered obsidian glass surface gradient
    QLinearGradient bgGrad(cardRect.topLeft(), cardRect.bottomLeft());
    bgGrad.setColorAt(0.0, QColor(0x2B, 0x29, 0x35, 236));
    bgGrad.setColorAt(0.45, QColor(0x21, 0x20, 0x29, 240));
    bgGrad.setColorAt(1.0, QColor(0x18, 0x17, 0x1F, 246));
    p.fillRect(cardRect, bgGrad);

    // Subtle left-side semantic ambient glow
    QRadialGradient accentBloom(QPointF(cardRect.left() + 8.0, cardRect.top() + 14.0), 64.0);
    QColor bloomCol = m_accent;
    bloomCol.setAlpha(static_cast<int>(28 + 26 * m_hoverProgress));
    accentBloom.setColorAt(0.0, bloomCol);
    accentBloom.setColorAt(1.0, QColor(0, 0, 0, 0));
    p.fillRect(cardRect, accentBloom);

    // Smooth animated Solar Forge hover / copy shimmer wash
    const qreal highlight = std::max(m_hoverProgress, m_copiedGlow);
    if (highlight > 0.01) {
        QRadialGradient topSheen(QPointF(cardRect.center().x(), cardRect.top()), cardRect.width() * 0.65);
        topSheen.setColorAt(0.0, QColor(255, 211, 0, static_cast<int>((m_copiedFlash ? 64.0 : 36.0) * highlight)));
        topSheen.setColorAt(1.0, QColor(0, 0, 0, 0));
        p.fillRect(cardRect, topSheen);
    }

    // Luminous 2.8px left vertical accent pill
    const QColor barCol = m_copiedFlash ? QColor(GhosttyUnionTheme::kGoldHex) : m_accent;
    QLinearGradient leftBarGrad(QPointF(0.0, cardRect.top() + 7.0), QPointF(0.0, cardRect.bottom() - 7.0));
    leftBarGrad.setColorAt(0.0, barCol.lighter(125));
    leftBarGrad.setColorAt(1.0, barCol);
    p.setPen(Qt::NoPen);
    p.setBrush(leftBarGrad);
    p.drawRoundedRect(QRectF(cardRect.left() + 2.2, cardRect.top() + 7.0, 2.8, cardRect.height() - 14.0),
                      1.4, 1.4);

    // Crisp glassmorphic top highlight hairline
    p.fillRect(QRectF(cardRect.left() + 8.0, cardRect.top() + 0.5, cardRect.width() - 16.0, 1.0),
               QColor(255, 255, 255, static_cast<int>(26 + 32 * highlight)));
    p.restore();

    // Border shifts smoothly toward Solar Forge gold on hover/copy
    QColor borderCol(GhosttyUnionTheme::kChromeBorderHex);
    if (highlight > 0.01) {
        const QColor targetBorder = m_copiedFlash ? QColor(GhosttyUnionTheme::kGoldHex)
                                                  : QColor(255, 211, 0, 170);
        borderCol = QColor(
            static_cast<int>(borderCol.red() + (targetBorder.red() - borderCol.red()) * highlight),
            static_cast<int>(borderCol.green() + (targetBorder.green() - borderCol.green()) * highlight),
            static_cast<int>(borderCol.blue() + (targetBorder.blue() - borderCol.blue()) * highlight),
            static_cast<int>(188 + 67 * highlight));
    }
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(borderCol, 1.0));
    p.drawPath(clip);

    if (m_mode == Mode::GaugeSpark) {
        paintGaugeSpark(p);
    } else if (m_mode == Mode::NetDualSpark) {
        paintNetDualSpark(p);
    } else {
        paintVpnStatus(p);
    }
}

void StatsCardWidget::syncVpnPulseState() {
    if (!m_vpnPulseAnim) {
        return;
    }
    if (m_mode == Mode::VpnStatus && m_online && isVisible()) {
        if (m_vpnPulseAnim->state() != QAbstractAnimation::Running) {
            m_vpnPulseAnim->start();
        }
    } else if (m_vpnPulseAnim->state() == QAbstractAnimation::Running) {
        m_vpnPulseAnim->stop();
    }
}

void StatsCardWidget::drawChartWell(QPainter &p, const QRectF &well, const QColor &accent) {
    if (well.width() < kMinSparkWidthPx || well.height() <= 6.0) {
        return;
    }
    constexpr qreal r = 5.0;
    QPainterPath wellClip;
    wellClip.addRoundedRect(well, r, r);

    p.save();
    p.setClipPath(wellClip);

    // Deep recessed obsidian oscilloscope cavity
    QLinearGradient cavityBg(well.topLeft(), well.bottomLeft());
    cavityBg.setColorAt(0.0, QColor(0x0D, 0x0C, 0x12, 230));
    cavityBg.setColorAt(1.0, QColor(0x15, 0x14, 0x1D, 215));
    p.fillRect(well, cavityBg);

    // Faint semantic ambient wash along the bottom floor of the well
    QLinearGradient floorWash(well.bottomLeft(), QPointF(well.left(), well.top() + well.height() * 0.35));
    QColor washCol = accent;
    washCol.setAlpha(20);
    floorWash.setColorAt(0.0, washCol);
    floorWash.setColorAt(1.0, QColor(0, 0, 0, 0));
    p.fillRect(well, floorWash);

    // Subtle oscilloscope horizontal reference lines (25%, 50%, 75%)
    const qreal y25 = well.top() + well.height() * 0.25;
    const qreal y50 = well.top() + well.height() * 0.50;
    const qreal y75 = well.top() + well.height() * 0.75;
    p.setPen(QPen(QColor(255, 255, 255, 13), 0.75));
    p.drawLine(QPointF(well.left() + 2.0, y25), QPointF(well.right() - 2.0, y25));
    p.drawLine(QPointF(well.left() + 2.0, y75), QPointF(well.right() - 2.0, y75));

    QPen midPen(QColor(255, 255, 255, 24), 0.8, Qt::CustomDashLine);
    midPen.setDashPattern({2.5, 3.5});
    p.setPen(midPen);
    p.drawLine(QPointF(well.left() + 2.0, y50), QPointF(well.right() - 2.0, y50));

    // Vertical time-division reticle ticks moving left from live right edge
    p.setPen(QPen(QColor(255, 255, 255, 11), 0.75));
    for (qreal gx = well.right() - 22.0; gx > well.left() + 6.0; gx -= 22.0) {
        p.drawLine(QPointF(gx, well.top() + 2.0), QPointF(gx, well.bottom() - 2.0));
    }

    // Top inset shadow groove
    p.fillRect(QRectF(well.left(), well.top(), well.width(), 1.2), QColor(0, 0, 0, 125));
    p.restore();

    // Subtle recessed rim border
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(255, 255, 255, 22), 0.9));
    p.drawPath(wellClip);
}

void StatsCardWidget::drawSparkSeries(QPainter &p, const QRectF &well, const std::deque<double> &samples,
                            double maxScale, const QColor &lineColor, bool fillUnder,
                            bool secondarySeries) {
    if (well.width() < kMinSparkWidthPx || well.height() <= 6.0) {
        return;
    }
    const QRectF plot = well.adjusted(2.0, 3.0, -2.5, -2.0);
    if (plot.width() <= 2.0 || plot.height() <= 2.0) {
        return;
    }

    QPainterPath clipPath;
    clipPath.addRoundedRect(well.adjusted(0.6, 0.6, -0.6, -0.6), 4.5, 4.5);

    p.save();
    p.setClipPath(clipPath);

    if (samples.empty()) {
        // Subtle idle baseline trace before live samples arrive
        QColor idleCol = lineColor;
        idleCol.setAlpha(secondarySeries ? 36 : 58);
        p.setPen(QPen(idleCol, 1.1, Qt::DashLine));
        p.drawLine(QPointF(plot.left(), plot.bottom() - 1.0), QPointF(plot.right(), plot.bottom() - 1.0));
        p.restore();
        return;
    }

    const double denom = std::max(1e-6, maxScale);
    const size_t n = samples.size();
    const qreal stepX = plot.width() / static_cast<qreal>(kMaxSamples - 1);
    const qreal startX = plot.right() - static_cast<qreal>(n - 1) * stepX;

    std::vector<QPointF> pts;
    pts.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        const double norm = std::clamp(samples[i] / denom, 0.0, 1.0);
        const qreal x = (n == 1) ? plot.left() : (startX + static_cast<qreal>(i) * stepX);
        const qreal y = plot.bottom() - norm * (plot.height() - 2.0) - 1.0;
        pts.emplace_back(x, y);
    }

    QPainterPath linePath;
    linePath.moveTo(pts.front());
    if (n == 1) {
        linePath.lineTo(plot.right(), pts.front().y());
    } else {
        for (size_t i = 1; i < n; ++i) {
            const QPointF &prev = pts[i - 1];
            const QPointF &cur = pts[i];
            const qreal midX = (prev.x() + cur.x()) * 0.5;
            linePath.cubicTo(QPointF(midX, prev.y()), QPointF(midX, cur.y()), cur);
        }
    }

    if (fillUnder) {
        QPainterPath fillPath = linePath;
        const qreal firstX = pts.front().x();
        fillPath.lineTo(plot.right(), well.bottom());
        fillPath.lineTo(firstX, well.bottom());
        fillPath.closeSubpath();

        QLinearGradient grad(plot.topLeft(), QPointF(plot.left(), well.bottom()));
        QColor topC = lineColor;
        topC.setAlpha(secondarySeries ? 64 : 132);
        QColor midC = lineColor;
        midC.setAlpha(secondarySeries ? 22 : 48);
        QColor botC = lineColor;
        botC.setAlpha(secondarySeries ? 2 : 8);
        grad.setColorAt(0.0, topC);
        grad.setColorAt(0.58, midC);
        grad.setColorAt(1.0, botC);
        p.fillPath(fillPath, grad);

        // Subtle vertical spectrum micro-scanlines clipped strictly under the primary waveform
        if (!secondarySeries) {
            p.save();
            p.setClipPath(fillPath, Qt::IntersectClip);
            QLinearGradient scanGrad(plot.topLeft(), QPointF(plot.left(), well.bottom()));
            QColor scanTop = lineColor.lighter(135);
            scanTop.setAlpha(46);
            QColor scanBot = lineColor;
            scanBot.setAlpha(0);
            scanGrad.setColorAt(0.0, scanTop);
            scanGrad.setColorAt(1.0, scanBot);
            p.setPen(QPen(scanGrad, 1.0));
            const qreal firstGrid = std::ceil(firstX / 5.0) * 5.0;
            for (qreal sx = firstGrid; sx <= plot.right(); sx += 5.0) {
                p.drawLine(QPointF(sx, plot.top()), QPointF(sx, well.bottom()));
            }
            p.restore();
        }
    }

    // Triple-pass neon bloom stroke: outer halo -> inner glow -> bright filament core
    p.setBrush(Qt::NoBrush);
    QColor outerGlow = lineColor;
    outerGlow.setAlpha(secondarySeries ? 36 : 48);
    p.setPen(QPen(outerGlow, secondarySeries ? 4.0 : 5.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(linePath);

    QColor midGlow = lineColor;
    midGlow.setAlpha(secondarySeries ? 96 : 122);
    p.setPen(QPen(midGlow, secondarySeries ? 2.1 : 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(linePath);

    QColor filament = lineColor.lighter(132);
    filament.setAlpha(255);
    p.setPen(QPen(filament, secondarySeries ? 1.25 : 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(linePath);

    // Luminous right-edge live sample beacon
    const QPointF tip = (n == 1) ? QPointF(plot.right(), pts.front().y()) : pts.back();
    QColor haloOuter = lineColor;
    haloOuter.setAlpha(secondarySeries ? 48 : 64);
    p.setPen(Qt::NoPen);
    p.setBrush(haloOuter);
    p.drawEllipse(tip, secondarySeries ? 4.0 : 4.8, secondarySeries ? 4.0 : 4.8);

    QColor haloMid = lineColor;
    haloMid.setAlpha(185);
    p.setBrush(haloMid);
    p.drawEllipse(tip, secondarySeries ? 2.2 : 2.6, secondarySeries ? 2.2 : 2.6);

    p.setBrush(QColor(255, 255, 255, 235));
    p.drawEllipse(tip, secondarySeries ? 1.05 : 1.25, secondarySeries ? 1.05 : 1.25);

    p.restore();
}

void StatsCardWidget::paintGaugeSpark(QPainter &p) const {
    constexpr int leftPad = 10;
    const int rightEdge = width() - 9;
    constexpr int headerTop = 4;
    constexpr int headerH = 19;

    const QFontMetrics fmTag(m_tagFont);
    const QFontMetrics fmVal(m_valueFont);
    const int pillTagW = fmTag.horizontalAdvance(m_tag) + 10;

    int x = leftPad;
    if (rightEdge > x && !m_tag.isEmpty()) {
        const int availTagW = std::max(0, rightEdge - x);
        const int drawnPillW = std::min(pillTagW, availTagW);
        if (drawnPillW >= 14) {
            const QRectF pillRect(x, headerTop + 1.5, drawnPillW, headerH - 3.0);
            QLinearGradient pillBg(pillRect.topLeft(), pillRect.bottomLeft());
            QColor pillTop = m_accent;
            pillTop.setAlpha(44);
            QColor pillBot = m_accent;
            pillBot.setAlpha(18);
            pillBg.setColorAt(0.0, pillTop);
            pillBg.setColorAt(1.0, pillBot);

            QColor pillBorder = m_accent;
            pillBorder.setAlpha(115);
            p.setBrush(pillBg);
            p.setPen(QPen(pillBorder, 0.9));
            p.drawRoundedRect(pillRect, 4.5, 4.5);

            p.setFont(m_tagFont);
            p.setPen(m_accent.lighter(118));
            const QString tagText = fmTag.elidedText(m_tag, Qt::ElideRight, std::max(4, drawnPillW - 6));
            p.drawText(pillRect, Qt::AlignCenter, tagText);
            x += drawnPillW + 6;
        }
    }

    if (rightEdge > x) {
        p.setFont(m_valueFont);
        p.setPen(QColor(GhosttyUnionTheme::kChromeTextHex));
        const int availValW = rightEdge - x;
        const QString valText = fmVal.elidedText(m_valueText, Qt::ElideRight, availValW);
        p.drawText(QRect(x, headerTop, availValW, headerH), Qt::AlignVCenter | Qt::AlignRight, valText);
    }

    // Full-width recessed Solar Forge oscilloscope chart well
    const qreal wellW = static_cast<qreal>(rightEdge - leftPad);
    const QRectF wellRect(static_cast<qreal>(leftPad), 25.0, wellW, 29.0);
    if (wellRect.width() >= kMinSparkWidthPx) {
        drawChartWell(p, wellRect, m_accent);
        drawSparkSeries(p, wellRect, m_primaryHistory, 100.0, m_accent, true);

        if (wellRect.width() >= 96.0 && !m_primaryHistory.empty()) {
            const double peak = *std::ranges::max_element(m_primaryHistory);
            const QString peakStr = QStringLiteral("PK %1%").arg(qRound(peak));
            const QFontMetrics fmMicro(m_microFont);
            const QRectF badgeRect(wellRect.left() + 4.0, wellRect.top() + 2.5,
                                   fmMicro.horizontalAdvance(peakStr) + 6.0, fmMicro.height() + 1.0);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0x0D, 0x0C, 0x12, 185));
            p.drawRoundedRect(badgeRect, 3.0, 3.0);
            p.setFont(m_microFont);
            p.setPen(QColor(222, 226, 240, 155));
            p.drawText(badgeRect, Qt::AlignCenter, peakStr);
        }
    }

    // Smooth animated bottom inset Solar Forge gradient gauge with specular tip
    const qreal trackW = std::max(0.0, static_cast<qreal>(rightEdge - leftPad));
    if (trackW > 4.0) {
        const QRectF trackRect(static_cast<qreal>(leftPad), 57.0, trackW, 3.6);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 20));
        p.drawRoundedRect(trackRect, 1.8, 1.8);

        // Subtle 25/50/75% scale ticks on gauge track
        p.setPen(QPen(QColor(0, 0, 0, 95), 0.8));
        for (const qreal frac : {0.25, 0.50, 0.75}) {
            const qreal tx = trackRect.left() + trackRect.width() * frac;
            p.drawLine(QPointF(tx, trackRect.top() + 0.4), QPointF(tx, trackRect.bottom() - 0.4));
        }

        if (m_displayPercent > 0.1) {
            const qreal fillW = std::min(trackRect.width(),
                                         std::max(4.0, trackRect.width() * (m_displayPercent / 100.0)));
            const QRectF fillRect(trackRect.left(), trackRect.top(), fillW, trackRect.height());
            QLinearGradient gaugeGrad(fillRect.topLeft(), fillRect.topRight());
            QColor startC = m_accent;
            startC.setAlpha(165);
            gaugeGrad.setColorAt(0.0, startC);
            gaugeGrad.setColorAt(0.82, m_accent);
            gaugeGrad.setColorAt(1.0, m_accent.lighter(145));
            p.setPen(Qt::NoPen);
            p.setBrush(gaugeGrad);
            p.drawRoundedRect(fillRect, 1.8, 1.8);

            // Tiny luminous specular tip at the gauge head
            p.setBrush(QColor(255, 255, 255, 195));
            p.drawEllipse(QPointF(fillRect.right() - 1.6, fillRect.center().y()), 1.15, 1.15);
        }
    }
}

void StatsCardWidget::paintNetDualSpark(QPainter &p) const {
    constexpr int leftPad = 10;
    const int rightEdge = width() - 9;
    const int contentW = std::max(0, rightEdge - leftPad);

    const QFontMetrics fm(m_compactFont);

    if (m_copiedFlash) {
        const QFontMetrics fmVal(m_valueFont);
        p.setFont(m_valueFont);
        p.setPen(QColor(GhosttyUnionTheme::kGoldHex));
        const QString flashText = fmVal.elidedText(m_copiedMessage, Qt::ElideRight, contentW);
        p.drawText(QRect(leftPad, 3, contentW, 26), Qt::AlignVCenter | Qt::AlignLeft, flashText);
    } else {
        const int actualRateW = std::max(fm.horizontalAdvance(m_downText), fm.horizontalAdvance(m_upText));
        const int minRateW = fm.horizontalAdvance(QStringLiteral("↓0B"));
        const bool showRates = (contentW >= minRateW + 46);
        const int rateW = showRates ? std::min(std::max(m_rateColWidth, actualRateW), contentW / 2) : 0;
        const int colGap = showRates ? 8 : 0;
        const int ipW = std::max(0, contentW - rateW - colGap);
        const int rateX = leftPad + ipW + colGap;

        const QRect topIpRect(leftPad, 3, ipW, 13);
        const QRect botIpRect(leftPad, 16, ipW, 13);

        if (m_hoverProgress > 0.02 && ipW > 0 && m_hoverPos.y() < 31) {
            const bool hoverTop = (m_hoverPos.y() < kNetRowSplitY);
            const QRectF hlRect = QRectF(hoverTop ? topIpRect : botIpRect).adjusted(-2.5, 0.0, 2.5, 0.0);
            p.save();
            p.setPen(QPen(QColor(255, 211, 0, static_cast<int>(78.0 * m_hoverProgress)), 0.8));
            p.setBrush(QColor(255, 211, 0, static_cast<int>(30.0 * m_hoverProgress)));
            p.drawRoundedRect(hlRect, 3.5, 3.5);
            p.restore();
        }

        p.setFont(m_compactFont);

        auto drawLabeledIpRow = [&](const QRect &rowRect, const QString &label,
                                    const QString &ipVal, const QColor &valColor) {
            if (rowRect.width() <= 0) {
                return;
            }
            const int labelW = fm.horizontalAdvance(label);
            const int drawnLabelW = std::min(labelW, rowRect.width());
            p.setPen(QColor(GhosttyUnionTheme::kDimTextHex));
            p.drawText(QRect(rowRect.left(), rowRect.top(), drawnLabelW, rowRect.height()),
                       Qt::AlignVCenter | Qt::AlignLeft,
                       (drawnLabelW < labelW)
                           ? fm.elidedText(label, Qt::ElideRight, drawnLabelW)
                           : label);
            const int valX = rowRect.left() + drawnLabelW;
            const int valW = rowRect.right() - valX + 1;
            if (valW > 0) {
                p.setPen(valColor);
                p.drawText(QRect(valX, rowRect.top(), valW, rowRect.height()),
                           Qt::AlignVCenter | Qt::AlignLeft,
                           fm.elidedText(ipVal, Qt::ElideRight, valW));
            }
        };

        const QColor priCol = (m_privateIpText == QLatin1String("offline"))
                                  ? QColor(GhosttyUnionTheme::kDimTextHex)
                                  : QColor(GhosttyUnionTheme::kCyanHex);
        const QColor pubCol = (m_publicIpText == QLatin1String("--"))
                                  ? QColor(GhosttyUnionTheme::kDimTextHex)
                                  : QColor(GhosttyUnionTheme::kTealHex);

        drawLabeledIpRow(topIpRect, QStringLiteral("PRI "), m_privateIpText, priCol);
        drawLabeledIpRow(botIpRect, QStringLiteral("PUB "), m_publicIpText, pubCol);

        if (showRates && rateW > 0) {
            p.setPen(QColor(GhosttyUnionTheme::kGreenHex));
            p.drawText(QRect(rateX, 3, rateW, 13), Qt::AlignVCenter | Qt::AlignRight,
                       fm.elidedText(m_downText, Qt::ElideRight, rateW));
            p.setPen(QColor(GhosttyUnionTheme::kGoldHex));
            p.drawText(QRect(rateX, 16, rateW, 13), Qt::AlignVCenter | Qt::AlignRight,
                       fm.elidedText(m_upText, Qt::ElideRight, rateW));
        }
    }

    // Full-width recessed dual oscilloscope chart well (DL green + UL cyan)
    const QRectF wellRect(static_cast<qreal>(leftPad), 31.0, static_cast<qreal>(contentW), 29.0);
    if (wellRect.width() >= kMinSparkWidthPx) {
        double peak = 65536.0;
        for (double v : m_primaryHistory) {
            peak = std::max(peak, v);
        }
        for (double v : m_secondaryHistory) {
            peak = std::max(peak, v);
        }
        drawChartWell(p, wellRect, QColor(GhosttyUnionTheme::kCyanHex));
        drawSparkSeries(p, wellRect, m_primaryHistory, peak, QColor(GhosttyUnionTheme::kGreenHex), true, false);
        drawSparkSeries(p, wellRect, m_secondaryHistory, peak, QColor(GhosttyUnionTheme::kCyanHex), true, true);

        if (wellRect.width() >= 96.0) {
            const QString scaleStr = formatNetBytesPerSec(peak);
            const QFontMetrics fmMicro(m_microFont);
            const QRectF badgeRect(wellRect.left() + 4.0, wellRect.top() + 2.5,
                                   fmMicro.horizontalAdvance(scaleStr) + 6.0, fmMicro.height() + 1.0);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0x0D, 0x0C, 0x12, 185));
            p.drawRoundedRect(badgeRect, 3.0, 3.0);
            p.setFont(m_microFont);
            p.setPen(QColor(222, 226, 240, 155));
            p.drawText(badgeRect, Qt::AlignCenter, scaleStr);
        }
    }
}

void StatsCardWidget::paintVpnStatus(QPainter &p) const {
    VpnCardPaintParams params;
    params.width = width();
    params.height = height();
    params.online = m_online;
    params.copiedFlash = m_copiedFlash;
    params.copiedMessage = m_copiedMessage;
    params.fallbackValueText = m_valueText;
    params.fallbackInterface = m_vpnInterface;
    params.accent = m_accent;
    params.pulsePhase = m_vpnPulsePhase;
    params.valueFont = m_valueFont;
    params.tagFont = m_tagFont;
    params.microFont = m_microFont;
    params.tunnels = m_vpnTunnels;
    VpnCardPainter::paint(p, params);
}

