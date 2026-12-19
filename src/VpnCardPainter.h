#pragma once

#include "VpnTypes.h"

#include <QColor>
#include <QFont>
#include <QList>
#include <QPainter>
#include <QString>

struct VpnCardPaintParams {
    int width = 0;
    int height = 64;
    bool online = false;
    bool copiedFlash = false;
    QString copiedMessage;
    QString fallbackValueText;
    QString fallbackInterface;
    QColor accent;
    qreal pulsePhase = 0.0;
    QFont valueFont;
    QFont tagFont;
    QFont microFont;
    QList<VpnCardTunnelRow> tunnels;
};

class VpnCardPainter {
public:
    static double normalizeTrafficLevel(double bytesPerSec);
    static QString formatRateCompact(double bytesPerSec);
    static void paint(QPainter &p, const VpnCardPaintParams &params);
};
