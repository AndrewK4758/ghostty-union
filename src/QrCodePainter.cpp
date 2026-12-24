#include "QrCodeEncoder.h"

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace GhosttyUnionHandoff {

uint16_t qrFormatInfoBits(QrEccLevel ecc, int mask) noexcept {
    const uint16_t eccBits = (ecc == QrEccLevel::Low) ? 0b01u : 0b00u;
    const uint16_t data = static_cast<uint16_t>((eccBits << 3) | (mask & 0x7));
    uint16_t rem = data;
    for (int i = 0; i < 10; ++i) {
        rem = static_cast<uint16_t>((rem << 1) ^ (((rem >> 9) & 1u) ? 0x537u : 0u));
    }
    return static_cast<uint16_t>(((data << 10) | rem) ^ 0x5412u);
}

uint32_t qrVersionInfoBits(int version) noexcept {
    uint32_t rem = static_cast<uint32_t>(version);
    for (int i = 0; i < 12; ++i) {
        rem = (rem << 1) ^ (((rem >> 11) & 1u) ? 0x1F25u : 0u);
    }
    return (static_cast<uint32_t>(version) << 12) | rem;
}

void paintQrCode(QPainter &painter,
                 const QRectF &bounds,
                 const QrMatrix &matrix,
                 const QColor &darkColor,
                 const QColor &lightColor) {
    if (!matrix.isValid() || bounds.width() <= 0.0 || bounds.height() <= 0.0) {
        return;
    }
    constexpr int kQuietModules = 4;
    const int totalModules = matrix.size + 2 * kQuietModules;
    const qreal side = std::min(bounds.width(), bounds.height());
    const qreal modSize = std::max(1.0, std::floor(side / static_cast<qreal>(totalModules)));
    const qreal drawnSide = modSize * static_cast<qreal>(totalModules);
    const qreal ox = bounds.x() + (bounds.width() - drawnSide) * 0.5;
    const qreal oy = bounds.y() + (bounds.height() - drawnSide) * 0.5;

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.fillRect(QRectF(ox, oy, drawnSide, drawnSide), lightColor);
    painter.setBrush(darkColor);
    painter.setPen(Qt::NoPen);
    for (int y = 0; y < matrix.size; ++y) {
        for (int x = 0; x < matrix.size; ++x) {
            if (matrix.at(x, y)) {
                painter.drawRect(QRectF(
                    ox + static_cast<qreal>(x + kQuietModules) * modSize,
                    oy + static_cast<qreal>(y + kQuietModules) * modSize,
                    modSize,
                    modSize));
            }
        }
    }
    painter.restore();
}

} // namespace GhosttyUnionHandoff
