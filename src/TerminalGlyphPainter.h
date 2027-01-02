#pragma once

#include <QColor>
#include <ghostty/vt.h>

#include <cstdint>

class QPainter;

namespace GhosttyUnionGlyphPainter {

inline constexpr uint32_t kKittyUnicodePlaceholder = 0x10EEEEU;

[[nodiscard]] QColor resolveCellColor(bool hasExplicit, const GhosttyColorRgb &rgb,
                                      const GhosttyColorRgb &fallback, bool faint);

[[nodiscard]] QColor resolveStyleColor(const GhosttyStyleColor &sc, const GhosttyColorRgb *palette,
                                       const QColor &fallback);

void drawUnderlineStyle(QPainter &p, int x, int baselineY, int width, int cellH,
                        int style, const QColor &color);

[[nodiscard]] bool isBlockOrShade(uint32_t cp);
[[nodiscard]] bool isBoxDrawing(uint32_t cp);
[[nodiscard]] bool isPowerlineSymbol(uint32_t cp);
[[nodiscard]] bool isNerdFontPua(uint32_t cp);

void drawBlockElement(QPainter &p, uint32_t cp, int x, int w, int h, const QColor &fg);
bool drawBoxDrawing(QPainter &p, uint32_t cp, int x, int w, int h, const QColor &fg);
void drawPowerlineSymbol(QPainter &p, uint32_t cp, int x, int w, int h, const QColor &fg);

} // namespace GhosttyUnionGlyphPainter
