#include "VpnCardPainter.h"

#include "ThemePalette.h"

#include <QFontMetrics>
#include <QLinearGradient>
#include <QPainterPath>
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <algorithm>
#include <cmath>

namespace {

constexpr double kPi = 3.14159265358979323846;

void drawChevronDown(QPainter &p, const QPointF &center, qreal halfW, const QColor &color) {
    p.save();
    p.setPen(QPen(color, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    QPainterPath chev;
    chev.moveTo(center.x() - halfW, center.y() - halfW * 0.45);
    chev.lineTo(center.x(), center.y() + halfW * 0.55);
    chev.lineTo(center.x() + halfW, center.y() - halfW * 0.45);
    p.drawPath(chev);
    p.restore();
}

void drawTrafficMicroPair(QPainter &p,
                          const QRectF &area,
                          double rxBps,
                          double txBps,
                          bool compact) {
    if (area.width() < 28.0) {
        return;
    }
    const double rxLevel = VpnCardPainter::normalizeTrafficLevel(rxBps);
    const double txLevel = VpnCardPainter::normalizeTrafficLevel(txBps);
    const qreal ledR = compact ? 1.85 : 2.15;
    const qreal barH = compact ? 2.8 : 3.4;
    const qreal gapBetweenPairs = compact ? 4.0 : 5.5;
    const qreal pairW = (area.width() - gapBetweenPairs) * 0.5;
    const qreal barW = std::max(8.0, pairW - ledR * 2.0 - 3.5);
    const qreal cy = area.center().y();

    const QColor rxCol(GhosttyUnionTheme::kGreenHex);
    const QColor txCol(GhosttyUnionTheme::kCyanHex);

    auto drawOne = [&](qreal x, double level, const QColor &col) {
        const bool active = (level > 0.0);
        const QPointF ledCenter(x + ledR, cy);
        p.setPen(Qt::NoPen);
        if (active) {
            QColor halo = col;
            halo.setAlpha(static_cast<int>(55.0 + 75.0 * level));
            p.setBrush(halo);
            p.drawEllipse(ledCenter, ledR + 1.5, ledR + 1.5);

            QColor dot = col;
            dot.setAlpha(static_cast<int>(155.0 + 100.0 * level));
            p.setBrush(dot);
            p.drawEllipse(ledCenter, ledR, ledR);
        } else {
            QColor dim = col;
            dim.setAlpha(58);
            p.setBrush(dim);
            p.drawEllipse(ledCenter, ledR * 0.85, ledR * 0.85);
        }

        const QRectF track(x + ledR * 2.0 + 3.0, cy - barH * 0.5, barW, barH);
        p.setBrush(QColor(255, 255, 255, 20));
        p.drawRoundedRect(track, barH * 0.5, barH * 0.5);

        if (active) {
            const qreal fillW = std::max(barH, track.width() * level);
            const QRectF fill(track.left(), track.top(), fillW, track.height());
            QLinearGradient grad(fill.topLeft(), fill.topRight());
            QColor g0 = col;
            g0.setAlpha(155);
            grad.setColorAt(0.0, g0);
            grad.setColorAt(1.0, col.lighter(118));
            p.setBrush(grad);
            p.drawRoundedRect(fill, barH * 0.5, barH * 0.5);
        }
    };

    drawOne(area.left(), rxLevel, rxCol);
    drawOne(area.left() + pairW + gapBetweenPairs, txLevel, txCol);
}

void drawHeaderBeacon(QPainter &p, qreal cx, qreal cy, bool online, const QColor &accent, qreal pulsePhase) {
    if (online) {
        const qreal pulse = std::sin(pulsePhase * kPi);
        const qreal haloR = 5.2 + 3.2 * pulse;
        QColor halo = accent;
        halo.setAlpha(static_cast<int>(84.0 - 52.0 * pulse));
        p.setPen(Qt::NoPen);
        p.setBrush(halo);
        p.drawEllipse(QPointF(cx, cy), haloR, haloR);

        p.setBrush(accent);
        p.drawEllipse(QPointF(cx, cy), 3.4, 3.4);
        p.setBrush(QColor(255, 255, 255, 175));
        p.drawEllipse(QPointF(cx - 0.9, cy - 0.9), 1.05, 1.05);
    } else {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(GhosttyUnionTheme::kDimTextHex), 1.35));
        p.drawEllipse(QPointF(cx, cy), 3.4, 3.4);
    }
}

void drawBottomLiveTrack(QPainter &p, int leftPad, int rightEdge, bool online, qreal pulsePhase) {
    const qreal trackW = std::max(0.0, static_cast<qreal>(rightEdge - leftPad));
    if (trackW <= 4.0) {
        return;
    }
    const QRectF trackRect(static_cast<qreal>(leftPad), 56.5, trackW, 3.5);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 255, 255, 18));
    p.drawRoundedRect(trackRect, 1.75, 1.75);

    if (online) {
        const qreal pulse = std::sin(pulsePhase * kPi);
        QLinearGradient liveGrad(trackRect.topLeft(), trackRect.topRight());
        QColor g0(GhosttyUnionTheme::kGreenHex);
        g0.setAlpha(155);
        QColor g1(GhosttyUnionTheme::kTealHex);
        g1.setAlpha(static_cast<int>(190 + 55 * pulse));
        liveGrad.setColorAt(0.0, g0);
        liveGrad.setColorAt(std::clamp(0.15 + 0.7 * pulsePhase, 0.05, 0.95), g1.lighter(120));
        liveGrad.setColorAt(1.0, g0);
        p.setBrush(liveGrad);
        p.drawRoundedRect(trackRect, 1.75, 1.75);
    }
}

} // namespace

double VpnCardPainter::normalizeTrafficLevel(double bytesPerSec) {
    if (!(bytesPerSec > 0.0)) {
        return 0.0;
    }
    return std::clamp(std::log10(1.0 + bytesPerSec / 1024.0) / 4.0, 0.08, 1.0);
}

QString VpnCardPainter::formatRateCompact(double bytesPerSec) {
    const double val = std::max(0.0, bytesPerSec);
    if (val < 1024.0) {
        return QStringLiteral("%1B/s").arg(qRound(val));
    }
    if (val < 1024.0 * 1024.0) {
        return QStringLiteral("%1K/s").arg(val / 1024.0, 0, 'f', val < 10.0 * 1024.0 ? 1 : 0);
    }
    if (val < 1024.0 * 1024.0 * 1024.0) {
        return QStringLiteral("%1M/s").arg(val / (1024.0 * 1024.0), 0, 'f', 1);
    }
    return QStringLiteral("%1G/s").arg(val / (1024.0 * 1024.0 * 1024.0), 0, 'f', 1);
}

void VpnCardPainter::paint(QPainter &p, const VpnCardPaintParams &params) {
    constexpr int leftPad = 10;
    const int rightEdge = params.width - 9;
    const int availW = std::max(0, rightEdge - leftPad);
    if (availW <= 12) {
        return;
    }

    QList<VpnCardTunnelRow> tunnels = params.tunnels;
    if (tunnels.isEmpty() && params.online) {
        QString ip = params.fallbackValueText;
        if (ip.startsWith(QLatin1String("VPN "))) {
            ip = ip.mid(4);
        }
        tunnels.append(VpnCardTunnelRow{
            params.fallbackInterface.isEmpty() ? QStringLiteral("ACTIVE") : params.fallbackInterface,
            params.fallbackInterface,
            ip,
            0.0,
            0.0,
        });
    }

    const int count = static_cast<int>(tunnels.size());
    const bool isOnline = (count > 0);
    const QColor dimCol(GhosttyUnionTheme::kDimTextHex);
    const QColor chevronCol = isOnline ? QColor(GhosttyUnionTheme::kGoldHex).darker(115) : dimCol;

    // Stacked multi-tunnel mode (2, 3, or 4+)
    if (count >= 2) {
        const bool threeRowMode = (count == 3);
        const int headerTop = threeRowMode ? 2 : 5;
        const int headerH = threeRowMode ? 14 : 15;
        const qreal headerCy = headerTop + headerH * 0.5;
        drawHeaderBeacon(p, 16.0, headerCy, true, params.accent, params.pulsePhase);

        QFont hdrFont = params.microFont;
        hdrFont.setBold(true);
        const QFontMetrics fmHdr(hdrFont);
        const QString badge = QStringLiteral("VPN");
        const int pillW = std::min(fmHdr.horizontalAdvance(badge) + 8, std::max(0, rightEdge - 25));
        if (pillW >= 18) {
            const QRectF pillRect(25.0, headerTop + 0.5, static_cast<qreal>(pillW), headerH - 1.0);
            QColor pillBg = params.accent;
            pillBg.setAlpha(40);
            QColor pillBorder = params.accent;
            pillBorder.setAlpha(120);
            p.setBrush(pillBg);
            p.setPen(QPen(pillBorder, 0.85));
            p.drawRoundedRect(pillRect, 3.8, 3.8);
            p.setFont(hdrFont);
            p.setPen(params.accent.lighter(118));
            p.drawText(pillRect, Qt::AlignCenter, badge);
        }

        const int chevX = rightEdge - 4;
        drawChevronDown(p, QPointF(chevX, headerCy), 3.0, chevronCol);

        int rightCursor = chevX - 8;
        if (count >= 4) {
            const QString overflow = QStringLiteral("+%1").arg(count - 2);
            const int ovW = fmHdr.horizontalAdvance(overflow) + 8;
            if (rightCursor - ovW > 28 + pillW) {
                const QRectF ovRect(rightCursor - ovW, headerTop + 0.5, ovW, headerH - 1.0);
                QColor gold(GhosttyUnionTheme::kGoldHex);
                QColor ovBg = gold;
                ovBg.setAlpha(38);
                QColor ovBd = gold;
                ovBd.setAlpha(140);
                p.setBrush(ovBg);
                p.setPen(QPen(ovBd, 0.85));
                p.drawRoundedRect(ovRect, 3.5, 3.5);
                p.setFont(hdrFont);
                p.setPen(gold);
                p.drawText(ovRect, Qt::AlignCenter, overflow);
                rightCursor -= (ovW + 4);
            }
        }

        const int statusLeft = 25 + pillW + 5;
        const int statusAvail = rightCursor - statusLeft;
        if (statusAvail >= 24) {
            p.setFont(params.microFont);
            p.setPen(QColor(GhosttyUnionTheme::kGreenHex));
            const QString countLabel = QStringLiteral("%1 UP").arg(count);
            p.drawText(QRect(statusLeft, headerTop, statusAvail, headerH),
                       Qt::AlignVCenter | Qt::AlignRight,
                       QFontMetrics(params.microFont).elidedText(countLabel, Qt::ElideRight, statusAvail));
        }

        const int visibleRows = threeRowMode ? 3 : 2;
        const int rowStartY = threeRowMode ? 18 : 22;
        const int rowH = threeRowMode ? 14 : 18;
        const int rowGap = threeRowMode ? 1 : 2;
        const int indicatorW = std::clamp(static_cast<int>(availW * 0.34), 38, 60);
        const int nameAvailW = std::max(16, availW - indicatorW - 6);

        QFont rowFont = params.microFont;
        if (!threeRowMode) {
            rowFont.setPointSizeF(7.2);
        }
        const QFontMetrics fmRow(rowFont);

        for (int i = 0; i < visibleRows; ++i) {
            const VpnCardTunnelRow &row = tunnels[i];
            const int ry = rowStartY + i * (rowH + rowGap);
            const QRectF rowBg(static_cast<qreal>(leftPad - 2), static_cast<qreal>(ry),
                               static_cast<qreal>(availW + 4), static_cast<qreal>(rowH));
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 255, 255, (i % 2 == 0) ? 14 : 9));
            p.drawRoundedRect(rowBg, 3.2, 3.2);

            const QString label = !row.name.isEmpty()
                                      ? row.name
                                      : (!row.interfaceName.isEmpty() ? row.interfaceName : row.ipv4);
            p.setFont(rowFont);
            p.setPen(QColor(GhosttyUnionTheme::kChromeTextHex));
            p.drawText(QRect(leftPad + 3, ry, nameAvailW, rowH),
                       Qt::AlignVCenter | Qt::AlignLeft,
                       fmRow.elidedText(label, Qt::ElideRight, nameAvailW));

            const QRectF indRect(static_cast<qreal>(rightEdge - indicatorW),
                                 static_cast<qreal>(ry),
                                 static_cast<qreal>(indicatorW),
                                 static_cast<qreal>(rowH));
            drawTrafficMicroPair(p, indRect, row.rxBps, row.txBps, true);
        }
        return;
    }

    // 0 or 1 active tunnel layout (preserves classic cockpit silhouette + chevron + per-path LEDs)
    constexpr qreal cy = 15.0;
    constexpr qreal cx = 17.0;
    drawHeaderBeacon(p, cx, cy, isOnline, params.accent, params.pulsePhase);

    const QFontMetrics fmTag(params.tagFont);
    const QString vpnLabel = QStringLiteral("VPN");
    const int pillW = std::min(fmTag.horizontalAdvance(vpnLabel) + 10, std::max(0, rightEdge - 26));
    if (pillW >= 18) {
        const QRectF pillRect(26.0, 7.0, static_cast<qreal>(pillW), 16.0);
        QColor pillBg = params.accent;
        pillBg.setAlpha(isOnline ? 38 : 22);
        QColor pillBorder = params.accent;
        pillBorder.setAlpha(isOnline ? 115 : 65);
        p.setBrush(pillBg);
        p.setPen(QPen(pillBorder, 0.9));
        p.drawRoundedRect(pillRect, 4.5, 4.5);

        p.setFont(params.tagFont);
        p.setPen(isOnline ? params.accent.lighter(118) : dimCol);
        p.drawText(pillRect, Qt::AlignCenter, vpnLabel);
    }

    const int chevX = rightEdge - 4;
    drawChevronDown(p, QPointF(chevX, cy), 3.1, chevronCol);

    const int stateLeft = 26 + pillW + 6;
    const int availStateW = (chevX - 8) - stateLeft;
    if (availStateW >= 24) {
        p.setFont(params.microFont);
        p.setPen(isOnline ? QColor(GhosttyUnionTheme::kGreenHex) : dimCol);
        const QString rawState = isOnline
                                     ? (!tunnels[0].interfaceName.isEmpty() ? tunnels[0].interfaceName
                                                                            : tunnels[0].name)
                                     : QStringLiteral("IDLE");
        const QString stateText = QFontMetrics(params.microFont).elidedText(rawState, Qt::ElideRight, availStateW);
        p.drawText(QRect(stateLeft, 7, availStateW, 16), Qt::AlignVCenter | Qt::AlignRight, stateText);
    }

    const int indW = (isOnline && availW >= 120) ? 48 : 0;
    const int textW = std::max(0, availW - (indW > 0 ? (indW + 6) : 0));
    if (textW > 0) {
        QString display;
        if (params.copiedFlash) {
            display = params.copiedMessage;
        } else if (isOnline) {
            display = !tunnels[0].ipv4.isEmpty() ? tunnels[0].ipv4 : tunnels[0].name;
        } else {
            display = QStringLiteral("No tunnel");
        }
        p.setFont(params.valueFont);
        p.setPen(params.copiedFlash
                     ? QColor(GhosttyUnionTheme::kGoldHex)
                     : (isOnline ? QColor(GhosttyUnionTheme::kChromeTextHex) : dimCol));
        const QFontMetrics fmVal(params.valueFont);
        p.drawText(QRect(leftPad, 28, textW, 22), Qt::AlignVCenter | Qt::AlignLeft,
                   fmVal.elidedText(display, Qt::ElideRight, textW));
    }
    if (indW > 0) {
        const QRectF indRect(static_cast<qreal>(rightEdge - indW), 31.0,
                             static_cast<qreal>(indW), 16.0);
        drawTrafficMicroPair(p, indRect, tunnels[0].rxBps, tunnels[0].txBps, false);
    }

    drawBottomLiveTrack(p, leftPad, rightEdge, isOnline, params.pulsePhase);
}
