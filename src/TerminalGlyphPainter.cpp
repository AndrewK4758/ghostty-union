#include "TerminalGlyphPainter.h"
#include "ThemePalette.h"

#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>

#include <algorithm>
#include <cmath>

namespace GhosttyUnionGlyphPainter {

QColor resolveCellColor(bool hasExplicit, const GhosttyColorRgb &rgb,
                        const GhosttyColorRgb &fallback, bool faint) {
    QColor col = hasExplicit ? GhosttyUnionTheme::toQColor(rgb)
                             : GhosttyUnionTheme::toQColor(fallback);
    if (faint) {
        col.setAlphaF(col.alphaF() * 0.65f);
    }
    return col;
}

QColor resolveStyleColor(const GhosttyStyleColor &sc, const GhosttyColorRgb *palette,
                         const QColor &fallback) {
    switch (sc.tag) {
    case GHOSTTY_STYLE_COLOR_PALETTE:
        return GhosttyUnionTheme::toQColor(palette[sc.value.palette]);
    case GHOSTTY_STYLE_COLOR_RGB:
        return GhosttyUnionTheme::toQColor(sc.value.rgb);
    case GHOSTTY_STYLE_COLOR_NONE:
    default:
        return fallback;
    }
}

void drawUnderlineStyle(QPainter &p, int x, int baselineY, int width, int cellH,
                        int style, const QColor &color) {
    const int y = std::min(baselineY + 2, cellH - 2);
    QPen pen(color, 1.0);
    switch (style) {
    case GHOSTTY_SGR_UNDERLINE_DOUBLE:
        p.setPen(pen);
        p.drawLine(x, y - 1, x + width - 1, y - 1);
        p.drawLine(x, std::min(y + 1, cellH - 1), x + width - 1, std::min(y + 1, cellH - 1));
        break;
    case GHOSTTY_SGR_UNDERLINE_DOTTED:
        pen.setStyle(Qt::DotLine);
        p.setPen(pen);
        p.drawLine(x, y, x + width - 1, y);
        break;
    case GHOSTTY_SGR_UNDERLINE_DASHED:
        pen.setStyle(Qt::DashLine);
        p.setPen(pen);
        p.drawLine(x, y, x + width - 1, y);
        break;
    case GHOSTTY_SGR_UNDERLINE_CURLY: {
        p.setPen(pen);
        for (int cx = x; cx < x + width - 1; cx += 2) {
            constexpr int amp = 1;
            const int y0 = y + (((cx - x) / 2) % 2 == 0 ? 0 : amp);
            const int y1 = y + (((cx - x) / 2) % 2 == 0 ? amp : 0);
            p.drawLine(cx, y0, std::min(cx + 2, x + width - 1), y1);
        }
        break;
    }
    case GHOSTTY_SGR_UNDERLINE_SINGLE:
    default:
        p.setPen(pen);
        p.drawLine(x, y, x + width - 1, y);
        break;
    }
}

bool isBlockOrShade(uint32_t cp) {
    return cp >= 0x2580U && cp <= 0x259FU;
}

bool isBoxDrawing(uint32_t cp) {
    return cp >= 0x2500U && cp <= 0x257FU;
}


bool isPowerlineSymbol(uint32_t cp) {
    return cp >= 0xE0B0U && cp <= 0xE0BFU;
}

bool isNerdFontPua(uint32_t cp) {
    if (isPowerlineSymbol(cp) || cp == kKittyUnicodePlaceholder) {
        return false;
    }
    return (cp >= 0xE000U && cp <= 0xF8FFU) ||
           (cp >= 0xF0000U && cp <= 0xFFFFDU) ||
           (cp >= 0x100000U && cp <= 0x10FFFDU);
}

void drawBlockElement(QPainter &p, uint32_t cp, int x, int w, int h, const QColor &fg) {
    p.setRenderHint(QPainter::Antialiasing, false);
    if (cp == 0x2580U) {
        p.fillRect(QRectF(x, 0.0, w, h * 0.5), fg);
        return;
    }
    if (cp >= 0x2581U && cp <= 0x2587U) {
        const qreal frac = static_cast<qreal>(cp - 0x2580U) / 8.0;
        const qreal yTop = h * (1.0 - frac);
        p.fillRect(QRectF(x, yTop, w, h - yTop), fg);
        return;
    }
    if (cp == 0x2588U) {
        p.fillRect(x, 0, w, h, fg);
        return;
    }
    if (cp >= 0x2589U && cp <= 0x258FU) {
        const qreal frac = static_cast<qreal>(0x2590U - cp) / 8.0;
        p.fillRect(QRectF(x, 0.0, w * frac, h), fg);
        return;
    }
    if (cp == 0x2590U) {
        p.fillRect(QRectF(x + w * 0.5, 0.0, w - w * 0.5, h), fg);
        return;
    }
    if (cp >= 0x2591U && cp <= 0x2593U) {
        const float alphaFactor = (cp == 0x2591U) ? 0.25f : ((cp == 0x2592U) ? 0.50f : 0.75f);
        QColor shade = fg;
        shade.setAlphaF(fg.alphaF() * alphaFactor);
        p.fillRect(x, 0, w, h, shade);
        return;
    }
    if (cp == 0x2594U) {
        p.fillRect(QRectF(x, 0.0, w, std::max(1.0, h / 8.0)), fg);
        return;
    }
    if (cp == 0x2595U) {
        const qreal barW = std::max(1.0, w / 8.0);
        p.fillRect(QRectF(x + w - barW, 0.0, barW, h), fg);
        return;
    }
    // Quadrants U+2596..U+259F: bitmask LL=1, LR=2, UL=4, UR=8
    static constexpr std::array<uint8_t, 10> kQuadMasks = {
        1,  // 2596 ▖ LL
        2,  // 2597 ▗ LR
        4,  // 2598 ▘ UL
        7,  // 2599 ▙ UL|LL|LR
        6,  // 259A ▚ UL|LR
        13, // 259B ▛ UL|UR|LL
        14, // 259C ▜ UL|UR|LR
        8,  // 259D ▝ UR
        9,  // 259E ▞ UR|LL
        11, // 259F ▟ UR|LL|LR
    };
    const uint8_t mask = kQuadMasks[cp - 0x2596U];
    const qreal halfW = w * 0.5;
    const qreal halfH = h * 0.5;
    if (mask & 4U) {
        p.fillRect(QRectF(x, 0.0, halfW, halfH), fg);
    }
    if (mask & 8U) {
        p.fillRect(QRectF(x + halfW, 0.0, w - halfW, halfH), fg);
    }
    if (mask & 1U) {
        p.fillRect(QRectF(x, halfH, halfW, h - halfH), fg);
    }
    if (mask & 2U) {
        p.fillRect(QRectF(x + halfW, halfH, w - halfW, h - halfH), fg);
    }
}

bool drawBoxDrawing(QPainter &p, uint32_t cp, int x, int w, int h, const QColor &fg) {
    const int midXi = x + w / 2;
    const int midYi = h / 2;

    // Rounded arcs U+256D..U+2570
    if (cp >= 0x256DU && cp <= 0x2570U) {
        p.save();
        p.setClipRect(QRect(x, 0, w, h));
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(fg, 1.0, Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);

        const qreal cx = midXi + 0.5;
        const qreal cy = midYi + 0.5;
        const qreal x0 = x;
        const qreal x1 = x + w;
        constexpr qreal y0 = 0.0;
        const qreal y1 = h;
        const qreal r = std::max(0.5, std::min<qreal>({4.0, (w - 1) * 0.5, (h - 1) * 0.5}));
        const qreal k = 0.55228475 * r;

        QPainterPath path;
        if (cp == 0x256DU) { // ╭ down + right
            path.moveTo(cx, y1);
            path.lineTo(cx, cy + r);
            path.cubicTo(cx, cy + r - k, cx + r - k, cy, cx + r, cy);
            path.lineTo(x1, cy);
        } else if (cp == 0x256EU) { // ╮ down + left
            path.moveTo(cx, y1);
            path.lineTo(cx, cy + r);
            path.cubicTo(cx, cy + r - k, cx - r + k, cy, cx - r, cy);
            path.lineTo(x0, cy);
        } else if (cp == 0x256FU) { // ╯ up + left
            path.moveTo(cx, y0);
            path.lineTo(cx, cy - r);
            path.cubicTo(cx, cy - r + k, cx - r + k, cy, cx - r, cy);
            path.lineTo(x0, cy);
        } else { // 0x2570 ╰ up + right
            path.moveTo(cx, y0);
            path.lineTo(cx, cy - r);
            path.cubicTo(cx, cy - r + k, cx + r - k, cy, cx + r, cy);
            path.lineTo(x1, cy);
        }
        p.drawPath(path);
        p.restore();
        return true;
    }

    // Diagonals U+2571..U+2573
    if (cp >= 0x2571U && cp <= 0x2573U) {
        p.save();
        p.setClipRect(QRect(x, 0, w, h));
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(fg, 1.0, Qt::SolidLine, Qt::SquareCap));
        if (cp == 0x2571U || cp == 0x2573U) {
            p.drawLine(QPointF(x, h), QPointF(x + w, 0.0));
        }
        if (cp == 0x2572U || cp == 0x2573U) {
            p.drawLine(QPointF(x, 0.0), QPointF(x + w, h));
        }
        p.restore();
        return true;
    }

    // Dashed horizontals / verticals
    auto drawDashedH = [&](int count, int weight) {
        p.setRenderHint(QPainter::Antialiasing, false);
        const qreal step = static_cast<qreal>(w) / count;
        const qreal dashLen = std::max(1.0, step * 0.6);
        for (int i = 0; i < count; ++i) {
            p.fillRect(QRectF(x + i * step, midYi, dashLen, weight), fg);
        }
    };
    auto drawDashedV = [&](int count, int weight) {
        p.setRenderHint(QPainter::Antialiasing, false);
        const qreal step = static_cast<qreal>(h) / count;
        const qreal dashLen = std::max(1.0, step * 0.6);
        for (int i = 0; i < count; ++i) {
            p.fillRect(QRectF(midXi, i * step, weight, dashLen), fg);
        }
    };
    switch (cp) {
    case 0x2504U: drawDashedH(3, 1); return true;
    case 0x2505U: drawDashedH(3, 2); return true;
    case 0x2506U: drawDashedV(3, 1); return true;
    case 0x2507U: drawDashedV(3, 2); return true;
    case 0x2508U: drawDashedH(4, 1); return true;
    case 0x2509U: drawDashedH(4, 2); return true;
    case 0x250AU: drawDashedV(4, 1); return true;
    case 0x250BU: drawDashedV(4, 2); return true;
    case 0x254CU: drawDashedH(2, 1); return true;
    case 0x254DU: drawDashedH(2, 2); return true;
    case 0x254EU: drawDashedV(2, 1); return true;
    case 0x254FU: drawDashedV(2, 2); return true;
    default: break;
    }

    // Arm weights: 0 = none, 1 = light, 2 = heavy, 3 = double
    struct BoxArms {
        uint8_t left;
        uint8_t right;
        uint8_t up;
        uint8_t down;
    };
    static constexpr std::array<BoxArms, 128> kTable = {{
        {1, 1, 0, 0}, // 2500 ─
        {2, 2, 0, 0}, // 2501 ━
        {0, 0, 1, 1}, // 2502 │
        {0, 0, 2, 2}, // 2503 ┃
        {0, 0, 0, 0}, // 2504 (dashed)
        {0, 0, 0, 0}, // 2505 (dashed)
        {0, 0, 0, 0}, // 2506 (dashed)
        {0, 0, 0, 0}, // 2507 (dashed)
        {0, 0, 0, 0}, // 2508 (dashed)
        {0, 0, 0, 0}, // 2509 (dashed)
        {0, 0, 0, 0}, // 250A (dashed)
        {0, 0, 0, 0}, // 250B (dashed)
        {0, 1, 0, 1}, // 250C ┌
        {0, 2, 0, 1}, // 250D ┍
        {0, 1, 0, 2}, // 250E ┎
        {0, 2, 0, 2}, // 250F ┏
        {1, 0, 0, 1}, // 2510 ┐
        {2, 0, 0, 1}, // 2511 ┑
        {1, 0, 0, 2}, // 2512 ┒
        {2, 0, 0, 2}, // 2513 ┓
        {0, 1, 1, 0}, // 2514 └
        {0, 2, 1, 0}, // 2515 ┕
        {0, 1, 2, 0}, // 2516 ┖
        {0, 2, 2, 0}, // 2517 ┗
        {1, 0, 1, 0}, // 2518 ┘
        {2, 0, 1, 0}, // 2519 ┙
        {1, 0, 2, 0}, // 251A ┚
        {2, 0, 2, 0}, // 251B ┛
        {0, 1, 1, 1}, // 251C ├
        {0, 2, 1, 1}, // 251D ┝
        {0, 1, 2, 1}, // 251E ┞
        {0, 1, 1, 2}, // 251F ┟
        {0, 1, 2, 2}, // 2520 ┠
        {0, 2, 2, 1}, // 2521 ┡
        {0, 2, 1, 2}, // 2522 ┢
        {0, 2, 2, 2}, // 2523 ┣
        {1, 0, 1, 1}, // 2524 ┤
        {2, 0, 1, 1}, // 2525 ┥
        {1, 0, 2, 1}, // 2526 ┦
        {1, 0, 1, 2}, // 2527 ┧
        {1, 0, 2, 2}, // 2528 ┨
        {2, 0, 2, 1}, // 2529 ┩
        {2, 0, 1, 2}, // 252A ┪
        {2, 0, 2, 2}, // 252B ┫
        {1, 1, 0, 1}, // 252C ┬
        {2, 1, 0, 1}, // 252D ┭
        {1, 2, 0, 1}, // 252E ┮
        {2, 2, 0, 1}, // 252F ┯
        {1, 1, 0, 2}, // 2530 ┰
        {2, 1, 0, 2}, // 2531 ┱
        {1, 2, 0, 2}, // 2532 ┲
        {2, 2, 0, 2}, // 2533 ┳
        {1, 1, 1, 0}, // 2534 ┴
        {2, 1, 1, 0}, // 2535 ┵
        {1, 2, 1, 0}, // 2536 ┶
        {2, 2, 1, 0}, // 2537 ┷
        {1, 1, 2, 0}, // 2538 ┸
        {2, 1, 2, 0}, // 2539 ┹
        {1, 2, 2, 0}, // 253A ┺
        {2, 2, 2, 0}, // 253B ┻
        {1, 1, 1, 1}, // 253C ┼
        {2, 1, 1, 1}, // 253D ┽
        {1, 2, 1, 1}, // 253E ┾
        {2, 2, 1, 1}, // 253F ┿
        {1, 1, 2, 1}, // 2540 ╀
        {1, 1, 1, 2}, // 2541 ╁
        {1, 1, 2, 2}, // 2542 ╂
        {2, 1, 2, 1}, // 2543 ╃
        {1, 2, 2, 1}, // 2544 ╄
        {2, 1, 1, 2}, // 2545 ╅
        {1, 2, 1, 2}, // 2546 ╆
        {2, 2, 2, 1}, // 2547 ╇
        {2, 2, 1, 2}, // 2548 ╈
        {2, 1, 2, 2}, // 2549 ╉
        {1, 2, 2, 2}, // 254A ╊
        {2, 2, 2, 2}, // 254B ╋
        {0, 0, 0, 0}, // 254C (dashed)
        {0, 0, 0, 0}, // 254D (dashed)
        {0, 0, 0, 0}, // 254E (dashed)
        {0, 0, 0, 0}, // 254F (dashed)
        {3, 3, 0, 0}, // 2550 ═
        {0, 0, 3, 3}, // 2551 ║
        {0, 3, 0, 1}, // 2552 ╒
        {0, 1, 0, 3}, // 2553 ╓
        {0, 3, 0, 3}, // 2554 ╔
        {3, 0, 0, 1}, // 2555 ╕
        {1, 0, 0, 3}, // 2556 ╖
        {3, 0, 0, 3}, // 2557 ╗
        {0, 3, 1, 0}, // 2558 ╘
        {0, 1, 3, 0}, // 2559 ╙
        {0, 3, 3, 0}, // 255A ╚
        {3, 0, 1, 0}, // 255B ╛
        {1, 0, 3, 0}, // 255C ╜
        {3, 0, 3, 0}, // 255D ╝
        {0, 3, 1, 1}, // 255E ╞
        {0, 1, 3, 3}, // 255F ╟
        {0, 3, 3, 3}, // 2560 ╠
        {3, 0, 1, 1}, // 2561 ╡
        {1, 0, 3, 3}, // 2562 ╢
        {3, 0, 3, 3}, // 2563 ╣
        {3, 3, 0, 1}, // 2564 ╤
        {1, 1, 0, 3}, // 2565 ╥
        {3, 3, 0, 3}, // 2566 ╦
        {3, 3, 1, 0}, // 2567 ╧
        {1, 1, 3, 0}, // 2568 ╨
        {3, 3, 3, 0}, // 2569 ╩
        {3, 3, 1, 1}, // 256A ╪
        {1, 1, 3, 3}, // 256B ╫
        {3, 3, 3, 3}, // 256C ╬
        {0, 0, 0, 0}, // 256D (arc)
        {0, 0, 0, 0}, // 256E (arc)
        {0, 0, 0, 0}, // 256F (arc)
        {0, 0, 0, 0}, // 2570 (arc)
        {0, 0, 0, 0}, // 2571 (diag)
        {0, 0, 0, 0}, // 2572 (diag)
        {0, 0, 0, 0}, // 2573 (diag)
        {1, 0, 0, 0}, // 2574 ╴
        {0, 0, 1, 0}, // 2575 ╵
        {0, 1, 0, 0}, // 2576 ╶
        {0, 0, 0, 1}, // 2577 ╷
        {2, 0, 0, 0}, // 2578 ╸
        {0, 0, 2, 0}, // 2579 ╹
        {0, 2, 0, 0}, // 257A ╺
        {0, 0, 0, 2}, // 257B ╻
        {1, 2, 0, 0}, // 257C ╼
        {0, 0, 1, 2}, // 257D ╽
        {2, 1, 0, 0}, // 257E ╾
        {0, 0, 2, 1}, // 257F ╿
    }};

    const BoxArms arms = kTable[cp - 0x2500U];
    if (arms.left == 0 && arms.right == 0 && arms.up == 0 && arms.down == 0) {
        return false;
    }

    p.setRenderHint(QPainter::Antialiasing, false);

    // Light / heavy arms (weights 1 or 2)
    if (arms.left == 1 || arms.left == 2) {
        int stopX = midXi + (arms.up == 2 || arms.down == 2 ? 2 : 1);
        if (arms.up == 3 || arms.down == 3) {
            stopX = midXi + (arms.right == 0 ? 2 : 1);
        }
        stopX = std::min(x + w, stopX);
        p.fillRect(x, midYi, stopX - x, arms.left, fg);
    }
    if (arms.right == 1 || arms.right == 2) {
        int startX = midXi;
        if ((arms.up == 3 || arms.down == 3) && arms.left == 0) {
            startX = std::max(x, midXi - 1);
        }
        p.fillRect(startX, midYi, (x + w) - startX, arms.right, fg);
    }
    if (arms.up == 1 || arms.up == 2) {
        int stopY = midYi + (arms.left == 2 || arms.right == 2 ? 2 : 1);
        if (arms.left == 3 || arms.right == 3) {
            stopY = midYi + (arms.down == 0 ? 2 : 1);
        }
        stopY = std::min(h, stopY);
        p.fillRect(midXi, 0, arms.up, stopY, fg);
    }
    if (arms.down == 1 || arms.down == 2) {
        int startY = midYi;
        if ((arms.left == 3 || arms.right == 3) && arms.up == 0) {
            startY = std::max(0, midYi - 1);
        }
        p.fillRect(midXi, startY, arms.down, h - startY, fg);
    }

    // Double horizontal rails (y = midYi - 1 and midYi + 1)
    if (arms.left == 3) {
        const int topEnd = (arms.up == 3)
                               ? midXi
                               : ((arms.down == 3 && arms.right == 0) ? (midXi + 2) : (midXi + 1));
        const int botEnd = (arms.down == 3)
                               ? midXi
                               : ((arms.up == 3 && arms.right == 0) ? (midXi + 2) : (midXi + 1));
        p.fillRect(x, midYi - 1, std::min(x + w, topEnd) - x, 1, fg);
        p.fillRect(x, midYi + 1, std::min(x + w, botEnd) - x, 1, fg);
    }
    if (arms.right == 3) {
        const int topStart = (arms.up == 3)
                                 ? (midXi + 1)
                                 : ((arms.down == 3 && arms.left == 0) ? (midXi - 1) : midXi);
        const int botStart = (arms.down == 3)
                                 ? (midXi + 1)
                                 : ((arms.up == 3 && arms.left == 0) ? (midXi - 1) : midXi);
        p.fillRect(topStart, midYi - 1, (x + w) - topStart, 1, fg);
        p.fillRect(botStart, midYi + 1, (x + w) - botStart, 1, fg);
    }

    // Double vertical rails (x = midXi - 1 and midXi + 1)
    if (arms.up == 3) {
        const int leftEnd = (arms.left == 3)
                                ? midYi
                                : ((arms.right == 3 && arms.down == 0) ? (midYi + 2) : (midYi + 1));
        const int rightEnd = (arms.right == 3)
                                 ? midYi
                                 : ((arms.left == 3 && arms.down == 0) ? (midYi + 2) : (midYi + 1));
        p.fillRect(midXi - 1, 0, 1, std::min(h, leftEnd), fg);
        p.fillRect(midXi + 1, 0, 1, std::min(h, rightEnd), fg);
    }
    if (arms.down == 3) {
        const int leftStart = (arms.left == 3)
                                  ? (midYi + 1)
                                  : ((arms.right == 3 && arms.up == 0) ? (midYi - 1) : midYi);
        const int rightStart = (arms.right == 3)
                                   ? (midYi + 1)
                                   : ((arms.left == 3 && arms.up == 0) ? (midYi - 1) : midYi);
        p.fillRect(midXi - 1, leftStart, 1, h - leftStart, fg);
        p.fillRect(midXi + 1, rightStart, 1, h - rightStart, fg);
    }

    return true;
}

void drawPowerlineSymbol(QPainter &p, uint32_t cp, int x, int w, int h, const QColor &fg) {
    p.save();
    p.setClipRect(QRect(x, 0, w, h));
    p.setRenderHint(QPainter::Antialiasing, true);

    const qreal x0 = x;
    const qreal x1 = x + w;
    constexpr qreal y0 = 0.0;
    const qreal y1 = h;
    const qreal ym = h * 0.5;

    auto fillPoly = [&](std::initializer_list<QPointF> pts) {
        QPainterPath path;
        auto it = pts.begin();
        if (it != pts.end()) {
            path.moveTo(*it++);
            while (it != pts.end()) {
                path.lineTo(*it++);
            }
            path.closeSubpath();
        }
        p.fillPath(path, fg);
    };

    const QPen thinPen(fg, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::MiterJoin);

    switch (cp) {
    case 0xE0B0U: //  solid right triangle
        fillPoly({{x0 - 1.0, y0}, {x0, y0}, {x1, ym}, {x0, y1}, {x0 - 1.0, y1}});
        break;
    case 0xE0B1U: { //  thin right chevron
        p.setPen(thinPen);
        p.setBrush(Qt::NoBrush);
        QPainterPath path;
        path.moveTo(x0 + 0.5, y0);
        path.lineTo(x1 - 0.5, ym);
        path.lineTo(x0 + 0.5, y1);
        p.drawPath(path);
        break;
    }
    case 0xE0B2U: //  solid left triangle
        fillPoly({{x1 + 1.0, y0}, {x1, y0}, {x0, ym}, {x1, y1}, {x1 + 1.0, y1}});
        break;
    case 0xE0B3U: { //  thin left chevron
        p.setPen(thinPen);
        p.setBrush(Qt::NoBrush);
        QPainterPath path;
        path.moveTo(x1 - 0.5, y0);
        path.lineTo(x0 + 0.5, ym);
        path.lineTo(x1 - 0.5, y1);
        p.drawPath(path);
        break;
    }
    case 0xE0B4U: { //  solid right pill cap
        QPainterPath path;
        path.moveTo(x0 - 1.0, y0);
        path.lineTo(x0, y0);
        path.arcTo(QRectF(x0 - w, y0, 2.0 * w, h), 90.0, -180.0);
        path.lineTo(x0 - 1.0, y1);
        path.closeSubpath();
        p.fillPath(path, fg);
        break;
    }
    case 0xE0B5U: { //  thin right arc
        p.setPen(thinPen);
        p.setBrush(Qt::NoBrush);
        const QRectF oval(x0 - w + 0.5, 0.5, 2.0 * w - 1.25, h - 1.0);
        QPainterPath path;
        path.arcMoveTo(oval, 90.0);
        path.arcTo(oval, 90.0, -180.0);
        p.drawPath(path);
        break;
    }
    case 0xE0B6U: { //  solid left pill cap
        QPainterPath path;
        path.moveTo(x1 + 1.0, y0);
        path.lineTo(x1, y0);
        path.arcTo(QRectF(x0, y0, 2.0 * w, h), 90.0, 180.0);
        path.lineTo(x1 + 1.0, y1);
        path.closeSubpath();
        p.fillPath(path, fg);
        break;
    }
    case 0xE0B7U: { //  thin left arc
        p.setPen(thinPen);
        p.setBrush(Qt::NoBrush);
        const QRectF oval(x0 + 0.75, 0.5, 2.0 * w - 1.25, h - 1.0);
        QPainterPath path;
        path.arcMoveTo(oval, 90.0);
        path.arcTo(oval, 90.0, 180.0);
        p.drawPath(path);
        break;
    }
    case 0xE0B8U: //  lower-left triangle
        fillPoly({{x0 - 1.0, y0}, {x0, y0}, {x1, y1}, {x0 - 1.0, y1}});
        break;
    case 0xE0B9U: //  backslash separator
    case 0xE0BFU: //  backslash separator
        p.setPen(thinPen);
        p.drawLine(QPointF(x0, y0), QPointF(x1, y1));
        break;
    case 0xE0BAU: //  lower-right triangle
        fillPoly({{x1 + 1.0, y0}, {x1, y0}, {x0, y1}, {x1 + 1.0, y1}});
        break;
    case 0xE0BBU: //  forward-slash separator
    case 0xE0BDU: //  forward-slash separator
        p.setPen(thinPen);
        p.drawLine(QPointF(x1, y0), QPointF(x0, y1));
        break;
    case 0xE0BCU: //  upper-left triangle
        fillPoly({{x0 - 1.0, y0}, {x1, y0}, {x0, y1}, {x0 - 1.0, y1}});
        break;
    case 0xE0BEU: //  upper-right triangle
        fillPoly({{x0, y0}, {x1 + 1.0, y0}, {x1 + 1.0, y1}, {x1, y1}});
        break;
    default:
        break;
    }

    p.restore();
}

} // namespace GhosttyUnionGlyphPainter
