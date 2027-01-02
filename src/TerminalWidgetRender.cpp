#include "TerminalWidget.h"
#include "HandoffBannerWidget.h"
#include "PaneCommandOverlay.h"
#include "TerminalBackend.h"
#include "TerminalGlyphPainter.h"
#include "TerminalSearchBar.h"
#include "ThemePalette.h"

#include <QApplication>
#include <QDir>
#include <QFontMetricsF>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QTextStream>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>
#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <sys/ioctl.h>
#endif

using namespace GhosttyUnionGlyphPainter;

void TerminalWidget::updateFontMetrics() {
    const QString family = (m_config && !m_config->font.family.isEmpty())
                               ? m_config->font.family
                               : QStringLiteral("FiraCode Nerd Font SemBd");
    m_font = QFont(family);
    m_font.setPointSizeF(m_basePointSize);
    m_font.setStyleHint(QFont::Monospace);

    m_boldFont = m_font;
    m_boldFont.setBold(true);

    m_italicFont = m_font;
    m_italicFont.setItalic(true);

    m_boldItalicFont = m_boldFont;
    m_boldItalicFont.setItalic(true);

    const QFontMetricsF fm(m_font);
    m_cellWidth = std::max(1, static_cast<int>(std::ceil(fm.horizontalAdvance(QLatin1Char('M')))));
    const int baseCellH = std::max(1, static_cast<int>(std::ceil(fm.height())));
    const int baseAscent = static_cast<int>(std::ceil(fm.ascent()));
    m_capHeight = (fm.capHeight() > 0.0) ? fm.capHeight() : (fm.ascent() * 0.75);

    const qreal dpr = std::max(1.0, devicePixelRatioF());
    m_metricsDpr = dpr;
    int snappedH = baseCellH;
    for (int delta = 0; delta <= 3; ++delta) {
        const int candidate = baseCellH + delta;
        const qreal devPx = candidate * dpr;
        if (std::abs(devPx - std::round(devPx)) < 0.01) {
            snappedH = candidate;
            break;
        }
    }
    const int heightAdj = m_config ? m_config->font.cellHeightAdjust : 0;
    m_cellHeight = std::max(1, snappedH + heightAdj);
    m_ascent = std::clamp(baseAscent + (m_cellHeight - baseCellH) / 2, 1, m_cellHeight);
    m_puaPathCache.clear();
    m_rowCache.clear();
}

QRectF TerminalWidget::viewportGridRect() const {
    return {
        static_cast<qreal>(m_padX),
        static_cast<qreal>(m_padY),
        static_cast<qreal>(m_cols) * static_cast<qreal>(m_cellWidth),
        static_cast<qreal>(m_rows) * static_cast<qreal>(m_cellHeight),
    };
}

int TerminalWidget::deviceCellWidth() const {
    const qreal dpr = std::max(1.0, m_metricsDpr > 0.0 ? m_metricsDpr : devicePixelRatioF());
    return std::max(1, static_cast<int>(std::lround(static_cast<qreal>(m_cellWidth) * dpr)));
}

int TerminalWidget::deviceCellHeight() const {
    const qreal dpr = std::max(1.0, m_metricsDpr > 0.0 ? m_metricsDpr : devicePixelRatioF());
    return std::max(1, static_cast<int>(std::lround(static_cast<qreal>(m_cellHeight) * dpr)));
}

void TerminalWidget::ensureSearchHandle() {
    if (!m_search && m_terminal) {
        ghostty_search_new(nullptr, &m_search, m_terminal);
    }
}

void TerminalWidget::positionSearchBar() {
    if (!m_searchBar) {
        return;
    }
    m_searchBar->adjustSize();
    const int x = std::max(8, width() - m_searchBar->width() - activeRightPad() - 6);
    const int y = std::max(8, m_padY + 4);
    m_searchBar->move(x, y);
}

void TerminalWidget::openSearchBar() {
    if (!m_searchBar) {
        m_searchBar = new TerminalSearchBar(this);
        connect(m_searchBar, &TerminalSearchBar::queryChanged,
                this, [this](const QString &q, bool cs, bool rx) {
                    setSearchQuery(q, cs, rx);
                });
        connect(m_searchBar, &TerminalSearchBar::findOlderRequested,
                this, [this]() { findNextMatch(true); });
        connect(m_searchBar, &TerminalSearchBar::findNewerRequested,
                this, [this]() { findNextMatch(false); });
        connect(m_searchBar, &TerminalSearchBar::closed,
                this, &TerminalWidget::closeSearchBar);
    }
    positionSearchBar();
    m_searchBar->raise();
    m_searchBar->show();
    m_searchBar->focusInputAndSelectAll();
    if (!m_searchQuery.isEmpty()) {
        refreshSearchResults(false);
    }
}

void TerminalWidget::closeSearchBar() {
    if (m_searchBar) {
        m_searchBar->hide();
    }
    m_searchQuery.clear();
    m_searchInvalidRegex = false;
    m_searchTotalMatches = 0;
    m_searchSelectedIndex = -1;
    m_customSearchMatches.clear();
    m_searchHighlights.clear();
    if (m_search) {
        const GhosttyString empty{nullptr, 0};
        ghostty_search_set(m_search, GHOSTTY_SEARCH_OPT_NEEDLE, &empty);
    }
    setFocus(Qt::OtherFocusReason);
    update();
}

bool TerminalWidget::isSearchBarVisible() const {
    return m_searchBar && m_searchBar->isVisible();
}

void TerminalWidget::setSearchQuery(const QString &query, bool caseSensitive, bool regex) {
    m_searchQuery = query;
    m_searchCaseSensitive = caseSensitive;
    m_searchRegex = regex;
    if (m_searchBar) {
        m_searchBar->setQueryText(query, false);
        m_searchBar->setOptions(caseSensitive, regex, false);
    }
    refreshSearchResults(true);
}

void TerminalWidget::scrollToCustomSearchMatch(int idx) {
    if (!m_terminal || idx < 0 || idx >= static_cast<int>(m_customSearchMatches.size())) {
        return;
    }
    const int targetRow = m_customSearchMatches.at(static_cast<size_t>(idx)).screenRow;
    const uint64_t vpTop = m_scrollbar.offset;
    const uint64_t vpBot = vpTop + std::max<uint16_t>(1, m_rows);
    if (static_cast<uint64_t>(targetRow) < vpTop || static_cast<uint64_t>(targetRow) >= vpBot) {
        const size_t centered = static_cast<size_t>(std::max(0, targetRow - static_cast<int>(m_rows) / 2));
        const GhosttyTerminalScrollViewport sb{
            .tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_ROW,
            .value = {.row = centered},
        };
        ghostty_terminal_scroll_viewport(m_terminal, sb);
        updateRenderState(false);
    }
}

void TerminalWidget::refreshSearchResults(bool autoSelectFirst) {
    m_searchInvalidRegex = false;
    m_searchTotalMatches = 0;
    m_searchSelectedIndex = -1;
    m_customSearchMatches.clear();
    m_searchHighlights.clear();

    if (!m_terminal || m_searchQuery.isEmpty()) {
        if (m_search) {
            const GhosttyString empty{nullptr, 0};
            ghostty_search_set(m_search, GHOSTTY_SEARCH_OPT_NEEDLE, &empty);
        }
        if (m_searchBar) {
            m_searchBar->setMatchStatus(-1, 0, false);
        }
        update();
        return;
    }

    if (!m_searchCaseSensitive && !m_searchRegex) {
        ensureSearchHandle();
        if (m_search) {
            const QByteArray utf8 = m_searchQuery.toUtf8();
            const GhosttyString needle{
                reinterpret_cast<const uint8_t *>(utf8.constData()),
                static_cast<size_t>(utf8.size()),
            };
            ghostty_search_set(m_search, GHOSTTY_SEARCH_OPT_NEEDLE, &needle);
            ghostty_search_run(m_search);
            size_t total = 0;
            ghostty_search_get(m_search, GHOSTTY_SEARCH_DATA_TOTAL_MATCHES, &total);
            m_searchTotalMatches = static_cast<int>(std::min<size_t>(total, static_cast<size_t>(std::numeric_limits<int>::max())));
            if (m_searchTotalMatches > 0) {
                if (autoSelectFirst) {
                    ghostty_search_select_next(m_search);
                    updateRenderState(false);
                }
                size_t selIdx = 0;
                if (ghostty_search_get(m_search, GHOSTTY_SEARCH_DATA_SELECTED_INDEX, &selIdx) == GHOSTTY_SUCCESS) {
                    m_searchSelectedIndex = static_cast<int>(selIdx);
                }
            }
        }
    } else {
        QRegularExpression re;
        if (m_searchRegex) {
            QRegularExpression::PatternOptions opts = QRegularExpression::NoPatternOption;
            if (!m_searchCaseSensitive) {
                opts |= QRegularExpression::CaseInsensitiveOption;
            }
            re = QRegularExpression(m_searchQuery, opts);
            if (!re.isValid()) {
                m_searchInvalidRegex = true;
                if (m_searchBar) {
                    m_searchBar->setMatchStatus(-1, 0, true);
                }
                update();
                return;
            }
        }
        const QStringList lines = plainTextSnapshot().split(QLatin1Char('\n'));
        constexpr size_t kMaxMatches = 10000;
        for (int r = lines.size() - 1; r >= 0 && m_customSearchMatches.size() < kMaxMatches; --r) {
            const QString &line = lines.at(r);
            std::vector<CustomSearchMatch> rowHits;
            if (m_searchRegex) {
                auto it = re.globalMatch(line);
                while (it.hasNext() && m_customSearchMatches.size() + rowHits.size() < kMaxMatches) {
                    const auto m = it.next();
                    if (m.capturedLength() > 0) {
                        rowHits.push_back(CustomSearchMatch{
                            r,
                            static_cast<int>(m.capturedStart()),
                            static_cast<int>(m.capturedEnd()),
                        });
                    }
                }
            } else {
                const Qt::CaseSensitivity cs = m_searchCaseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
                qsizetype pos = 0;
                while (pos < line.size() && m_customSearchMatches.size() + rowHits.size() < kMaxMatches) {
                    const qsizetype hit = line.indexOf(m_searchQuery, pos, cs);
                    if (hit < 0) break;
                    rowHits.push_back(CustomSearchMatch{
                        r,
                        static_cast<int>(hit),
                        static_cast<int>(hit + m_searchQuery.size()),
                    });
                    pos = hit + std::max<qsizetype>(1, m_searchQuery.size());
                }
            }
            for (auto rit = rowHits.rbegin(); rit != rowHits.rend(); ++rit) {
                m_customSearchMatches.push_back(*rit);
            }
        }
        m_searchTotalMatches = static_cast<int>(m_customSearchMatches.size());
        if (m_searchTotalMatches > 0) {
            m_searchSelectedIndex = 0;
            if (autoSelectFirst) {
                scrollToCustomSearchMatch(0);
            }
        }
    }

    refreshSearchHighlightRects();
    if (m_searchBar) {
        m_searchBar->setMatchStatus(m_searchSelectedIndex, m_searchTotalMatches, false);
    }
    update();
}

void TerminalWidget::refreshSearchHighlightRects() {
    m_searchHighlights.clear();
    if (!m_terminal || m_cellWidth <= 0 || m_cellHeight <= 0 || m_searchQuery.isEmpty() || m_searchInvalidRegex) {
        return;
    }

    auto pushSelectionRects = [&](const GhosttySelection &sel, bool selected) {
        GhosttyPointCoordinate startPt{};
        GhosttyPointCoordinate endPt{};
        if (ghostty_terminal_point_from_grid_ref(m_terminal, &sel.start, GHOSTTY_POINT_TAG_VIEWPORT, &startPt) != GHOSTTY_SUCCESS ||
            ghostty_terminal_point_from_grid_ref(m_terminal, &sel.end, GHOSTTY_POINT_TAG_VIEWPORT, &endPt) != GHOSTTY_SUCCESS) {
            return;
        }
        if (startPt.y > endPt.y || (startPt.y == endPt.y && startPt.x > endPt.x)) {
            std::swap(startPt, endPt);
        }
        for (uint32_t ry = startPt.y; ry <= endPt.y && ry < m_rows; ++ry) {
            const int c0 = (ry == startPt.y) ? static_cast<int>(startPt.x) : 0;
            const int c1 = (ry == endPt.y) ? static_cast<int>(endPt.x) : (static_cast<int>(m_cols) - 1);
            if (c1 < c0) continue;
            const QRectF r(m_padX + c0 * m_cellWidth, m_padY + static_cast<int>(ry) * m_cellHeight,
                           (c1 - c0 + 1) * m_cellWidth, m_cellHeight);
            m_searchHighlights.push_back(ViewportHighlightRect{r, selected});
        }
    };

    if (!m_searchCaseSensitive && !m_searchRegex) {
        if (!m_search) return;
        GhosttySelectionBuffer buf{nullptr, 0, 0};
        if (ghostty_search_get(m_search, GHOSTTY_SEARCH_DATA_VIEWPORT_MATCHES, &buf) == GHOSTTY_OUT_OF_SPACE && buf.len > 0) {
            std::vector<GhosttySelection> sels(buf.len);
            buf.ptr = sels.data();
            buf.cap = sels.size();
            buf.len = 0;
            if (ghostty_search_get(m_search, GHOSTTY_SEARCH_DATA_VIEWPORT_MATCHES, &buf) == GHOSTTY_SUCCESS) {
                for (size_t i = 0; i < buf.len; ++i) {
                    pushSelectionRects(sels[i], false);
                }
            }
        }
        GhosttySelection sel{};
        if (ghostty_search_get(m_search, GHOSTTY_SEARCH_DATA_SELECTED_MATCH, &sel) == GHOSTTY_SUCCESS) {
            pushSelectionRects(sel, true);
        }
    } else {
        const int vpTop = static_cast<int>(m_scrollbar.offset);
        const int vpBot = vpTop + static_cast<int>(m_rows);
        for (int i = 0; i < static_cast<int>(m_customSearchMatches.size()); ++i) {
            const auto &m = m_customSearchMatches.at(static_cast<size_t>(i));
            if (m.screenRow < vpTop || m.screenRow >= vpBot) continue;
            const int vy = m.screenRow - vpTop;
            const int c0 = std::clamp(m.startCol, 0, std::max(0, static_cast<int>(m_cols) - 1));
            const int c1 = std::clamp(m.endCol - 1, c0, std::max(0, static_cast<int>(m_cols) - 1));
            const QRectF r(m_padX + c0 * m_cellWidth, m_padY + vy * m_cellHeight,
                           (c1 - c0 + 1) * m_cellWidth, m_cellHeight);
            m_searchHighlights.push_back(ViewportHighlightRect{r, i == m_searchSelectedIndex});
        }
    }
}

bool TerminalWidget::findNextMatch(bool older) {
    if (!m_terminal || m_searchQuery.isEmpty() || m_searchInvalidRegex) {
        return false;
    }
    if (!m_searchCaseSensitive && !m_searchRegex) {
        ensureSearchHandle();
        if (!m_search) return false;
        const GhosttyResult res = older ? ghostty_search_select_next(m_search)
                                        : ghostty_search_select_prev(m_search);
        if (res != GHOSTTY_SUCCESS) {
            m_searchTotalMatches = 0;
            m_searchSelectedIndex = -1;
            m_searchHighlights.clear();
            if (m_searchBar) m_searchBar->setMatchStatus(-1, 0, false);
            update();
            return false;
        }
        size_t total = 0;
        size_t selIdx = 0;
        ghostty_search_get(m_search, GHOSTTY_SEARCH_DATA_TOTAL_MATCHES, &total);
        ghostty_search_get(m_search, GHOSTTY_SEARCH_DATA_SELECTED_INDEX, &selIdx);
        m_searchTotalMatches = static_cast<int>(total);
        m_searchSelectedIndex = static_cast<int>(selIdx);
        updateRenderState(false);
        refreshSearchHighlightRects();
        if (m_searchBar) m_searchBar->setMatchStatus(m_searchSelectedIndex, m_searchTotalMatches, false);
        update();
        return true;
    }

    if (m_customSearchMatches.empty()) {
        return false;
    }
    const int n = static_cast<int>(m_customSearchMatches.size());
    if (m_searchSelectedIndex < 0) {
        m_searchSelectedIndex = older ? 0 : (n - 1);
    } else if (older) {
        m_searchSelectedIndex = (m_searchSelectedIndex + 1) % n;
    } else {
        m_searchSelectedIndex = (m_searchSelectedIndex - 1 + n) % n;
    }
    scrollToCustomSearchMatch(m_searchSelectedIndex);
    refreshSearchHighlightRects();
    if (m_searchBar) m_searchBar->setMatchStatus(m_searchSelectedIndex, m_searchTotalMatches, false);
    update();
    return true;
}

int TerminalWidget::searchMatchCount() const {
    return m_searchTotalMatches;
}

int TerminalWidget::searchSelectedIndex() const {
    return m_searchSelectedIndex;
}

void TerminalWidget::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    if (m_commandOverlay) {
        m_commandOverlay->syncGeometry();
    }
    if (m_handoffBanner) {
        m_handoffBanner->syncGeometry();
    }
    positionSearchBar();
    if (hasActivePty()) {
        // Coalesce transient reparent/layout geometries so zsh ZLE doesn't receive a SIGWINCH storm.
        m_resizeCoalesceTimer.start();
    } else {
        resizeTerminalToWidget();
    }
}

void TerminalWidget::resizeTerminalToWidget() {
    if (!m_terminal) {
        return;
    }
    const qreal dpr = std::max(1.0, devicePixelRatioF());
    if (std::abs(dpr - m_metricsDpr) > 0.001) {
        updateFontMetrics();
    }
    if (hasActivePty()) {
        if (!isVisible() ||
            width() < m_padX + activeRightPad() + 8 * std::max(1, m_cellWidth) ||
            height() < 2 * m_padY + 3 * std::max(1, m_cellHeight)) {
            return;
        }
    }
    const int availW = std::max(m_cellWidth, width() - m_padX - activeRightPad());
    const int availH = std::max(m_cellHeight, height() - 2 * m_padY);
    const int minCols = hasActivePty() ? 8 : 2;
    const int minRows = hasActivePty() ? 3 : 1;
    const uint16_t newCols = static_cast<uint16_t>(std::clamp(availW / m_cellWidth, minCols, 1000));
    const uint16_t newRows = static_cast<uint16_t>(std::clamp(availH / m_cellHeight, minRows, 1000));

    if (newCols != m_cols || newRows != m_rows) {
        m_cols = newCols;
        m_rows = newRows;
        m_rowCache.clear();
    }

    const int devCw = deviceCellWidth();
    const int devCh = deviceCellHeight();
    const bool cellMetricsChanged =
        (m_cellWidth != m_appliedCellWidth ||
         m_cellHeight != m_appliedCellHeight ||
         devCw != m_appliedVtCellWidth ||
         devCh != m_appliedVtCellHeight);
    if (m_cols != m_appliedVtCols || m_rows != m_appliedVtRows || cellMetricsChanged) {
        ghostty_terminal_resize(m_terminal, m_cols, m_rows,
                                static_cast<uint32_t>(devCw),
                                static_cast<uint32_t>(devCh));
        m_appliedVtCols = m_cols;
        m_appliedVtRows = m_rows;
        m_appliedVtCellWidth = devCw;
        m_appliedVtCellHeight = devCh;
    }

    if (isMobileLeased()) {
        const QSize mobileDims = leasedMobileDimensions();
        if (mobileDims.width() > 0 && mobileDims.height() > 0) {
            const auto mc = static_cast<uint16_t>(mobileDims.width());
            const auto mr = static_cast<uint16_t>(mobileDims.height());
            if (mc != m_cols || mr != m_rows) {
                m_cols = mc;
                m_rows = mr;
                m_rowCache.clear();
            }
            const int devCw = deviceCellWidth();
            const int devCh = deviceCellHeight();
            if (mc != m_appliedVtCols || mr != m_appliedVtRows) {
                ghostty_terminal_resize(m_terminal, mc, mr, static_cast<uint32_t>(devCw), static_cast<uint32_t>(devCh));
                m_appliedVtCols = mc;
                m_appliedVtRows = mr;
                m_appliedVtCellWidth = devCw;
                m_appliedVtCellHeight = devCh;
            }
        }
        return;
    }

    if (hasActivePty() &&
        (m_cols != m_appliedPtyCols || m_rows != m_appliedPtyRows || cellMetricsChanged)) {
        if (isDaemonBacked() && m_backend) {
            m_backend->resize(m_cols, m_rows,
                              static_cast<uint32_t>(std::min<int>(65535, static_cast<int>(m_cols) * devCw)),
                              static_cast<uint32_t>(std::min<int>(65535, static_cast<int>(m_rows) * devCh)));
        } else {
#ifdef Q_OS_WIN
        COORD conSize{};
        conSize.X = static_cast<SHORT>(std::clamp<int>(m_cols, 1, 32767));
        conSize.Y = static_cast<SHORT>(std::clamp<int>(m_rows, 1, 32767));
        ::ResizePseudoConsole(static_cast<HPCON>(m_conpty), conSize);
#else
        winsize ws{
            .ws_row = m_rows,
            .ws_col = m_cols,
            .ws_xpixel = static_cast<unsigned short>(std::min<int>(65535, static_cast<int>(m_cols) * devCw)),
            .ws_ypixel = static_cast<unsigned short>(std::min<int>(65535, static_cast<int>(m_rows) * devCh)),
        };
        ::ioctl(m_ptyMasterFd, TIOCSWINSZ, &ws);
#endif
        }
        m_appliedPtyCols = m_cols;
        m_appliedPtyRows = m_rows;
    }
    m_appliedCellWidth = m_cellWidth;
    m_appliedCellHeight = m_cellHeight;

    const GhosttyMouseEncoderSize msize{
        .size = sizeof(GhosttyMouseEncoderSize),
        .screen_width = static_cast<uint32_t>(std::max(1, width())),
        .screen_height = static_cast<uint32_t>(std::max(1, height())),
        .cell_width = static_cast<uint32_t>(m_cellWidth),
        .cell_height = static_cast<uint32_t>(m_cellHeight),
        .padding_top = static_cast<uint32_t>(m_padY),
        .padding_bottom = static_cast<uint32_t>(m_padY),
        .padding_right = static_cast<uint32_t>(activeRightPad()),
        .padding_left = static_cast<uint32_t>(m_padX),
    };
    ghostty_mouse_encoder_set(m_mouseEncoder, GHOSTTY_MOUSE_ENCODER_OPT_SIZE, &msize);

    updateRenderState(true);
    update();
}

void TerminalWidget::updateRenderState(bool forceAllDirty) {
    if (!m_terminal || !m_renderState) {
        return;
    }

    const qreal dpr = std::max(1.0, devicePixelRatioF());
    if (std::abs(dpr - m_metricsDpr) > 0.001) {
        updateFontMetrics();
        const int devCw = deviceCellWidth();
        const int devCh = deviceCellHeight();
        if (devCw != m_appliedVtCellWidth || devCh != m_appliedVtCellHeight) {
            ghostty_terminal_resize(m_terminal, m_cols, m_rows,
                                    static_cast<uint32_t>(devCw),
                                    static_cast<uint32_t>(devCh));
            m_appliedVtCellWidth = devCw;
            m_appliedVtCellHeight = devCh;
        }
        forceAllDirty = true;
    }

    bool hasActiveAnim = false;
    uint64_t animNowMs = 0;
    uint64_t nextAnimMs = 0;
    {
        GhosttyKittyGraphics kg = nullptr;
        if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_KITTY_GRAPHICS, &kg) == GHOSTTY_SUCCESS && kg) {
            animNowMs = static_cast<uint64_t>(std::max<qint64>(0, m_clock.elapsed()));
            hasActiveAnim = (ghostty_kitty_graphics_animation_tick(kg, animNowMs, &nextAnimMs) == GHOSTTY_SUCCESS);
        }
    }

    if (ghostty_render_state_update(m_renderState, m_terminal) != GHOSTTY_SUCCESS) {
        return;
    }

    m_cursor = GHOSTTY_INIT_SIZED(GhosttyRenderStateCursor);
    ghostty_render_state_get(m_renderState, GHOSTTY_RENDER_STATE_DATA_CURSOR, &m_cursor);

    if (m_commandOverlay) {
        GhosttyTerminalScreen screen = GHOSTTY_TERMINAL_SCREEN_ALTERNATE;
        bool mouseTracking = false;
        const bool isPrimary =
            ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &screen) == GHOSTTY_SUCCESS &&
            screen == GHOSTTY_TERMINAL_SCREEN_PRIMARY;
        ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING, &mouseTracking);
        if (!isPrimary || mouseTracking) {
            m_commandOverlay->hideRowSaveButton();
        }
        if (m_commandOverlay->suggestionToast() && m_commandOverlay->suggestionToast()->isVisible()) {
            m_commandOverlay->syncGeometry();
        }
    }
    if (isSearchBarVisible() && !m_searchQuery.isEmpty() && !m_searchInvalidRegex) {
        refreshSearchHighlightRects();
    }

    m_colors = GHOSTTY_INIT_SIZED(GhosttyRenderStateColors);
    ghostty_render_state_get(m_renderState, GHOSTTY_RENDER_STATE_DATA_COLORS, &m_colors);

    ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_SCROLLBAR, &m_scrollbar);
    if (!hasScrollbar() && (m_scrollbarHovered || m_scrollbarDragging)) {
        m_scrollbarHovered = false;
        m_scrollbarDragging = false;
    }

    uint16_t rsRows = 0;
    ghostty_render_state_get(m_renderState, GHOSTTY_RENDER_STATE_DATA_ROWS, &rsRows);
    if (m_rowCache.size() != rsRows) {
        m_rowCache.resize(rsRows);
        forceAllDirty = true;
    }

    GhosttyRenderStateDirty dirtyState = GHOSTTY_RENDER_STATE_DIRTY_FALSE;
    ghostty_render_state_get(m_renderState, GHOSTTY_RENDER_STATE_DATA_DIRTY, &dirtyState);
    if (forceAllDirty) {
        dirtyState = GHOSTTY_RENDER_STATE_DIRTY_FULL;
    }

    if (dirtyState != GHOSTTY_RENDER_STATE_DIRTY_FALSE) {
        ghostty_render_state_get(m_renderState, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &m_rowIter);
        int y = 0;
        while (ghostty_render_state_row_iterator_next(m_rowIter)) {
            if (y >= m_rowCache.size()) {
                break;
            }
            bool rowDirty = false;
            ghostty_render_state_row_get(m_rowIter, GHOSTTY_RENDER_STATE_ROW_DATA_DIRTY, &rowDirty);

            GhosttyRenderStateRowId rowId{};
            ghostty_render_state_row_get(m_rowIter, GHOSTTY_RENDER_STATE_ROW_DATA_ID, &rowId);

            GhosttyRenderStateRowSelection rowSel = GHOSTTY_INIT_SIZED(GhosttyRenderStateRowSelection);
            int selStart = -1;
            int selEnd = -1;
            if (ghostty_render_state_row_get(m_rowIter, GHOSTTY_RENDER_STATE_ROW_DATA_SELECTION, &rowSel) == GHOSTTY_SUCCESS) {
                selStart = rowSel.start_x;
                selEnd = rowSel.end_x;
            }

            const CachedRow &cached = m_rowCache[y];
            const bool needRedraw = forceAllDirty ||
                                    dirtyState == GHOSTTY_RENDER_STATE_DIRTY_FULL ||
                                    rowDirty ||
                                    !cached.valid ||
                                    cached.dpr != dpr ||
                                    cached.idBits0 != rowId.bits[0] ||
                                    cached.idBits1 != rowId.bits[1] ||
                                    cached.selStart != selStart ||
                                    cached.selEnd != selEnd;
            if (needRedraw) {
                renderRowToCache(y, m_rowIter, m_colors, selStart, selEnd, dpr);
                m_rowCache[y].idBits0 = rowId.bits[0];
                m_rowCache[y].idBits1 = rowId.bits[1];
                m_rowCache[y].selStart = selStart;
                m_rowCache[y].selEnd = selEnd;
                m_rowCache[y].dpr = dpr;
                m_rowCache[y].valid = true;
            }
            ++y;
        }
    }

    const uint64_t prevPlacementsGen = m_lastPlacementsGen;
    refreshImagePlacements(forceAllDirty);
    const bool placementsChanged = (m_lastPlacementsGen != prevPlacementsGen);
    scheduleKittyAnimationTick(hasActiveAnim, animNowMs, nextAnimMs);

    ghostty_render_state_clean(m_renderState);
    if ((dirtyState != GHOSTTY_RENDER_STATE_DIRTY_FALSE || placementsChanged) &&
        (m_hoveredLink.isValid() || m_hoveredImage.isValid() || m_mouseInside)) {
        if (m_mouseInside) {
            updateHoveredLink(m_lastMousePos, QApplication::keyboardModifiers());
        } else {
            clearHoveredLink();
        }
    }
    refreshMouseCursor();
}

void TerminalWidget::renderRowToCache(int y, GhosttyRenderStateRowIterator rowIter,
                                      const GhosttyRenderStateColors &colors,
                                      int selStart, int selEnd, qreal dpr) {
    const int rowPxW = std::max(1, static_cast<int>(m_cols) * m_cellWidth);
    const int rowPxH = m_cellHeight;

    m_rowCache[y].bgRuns.clear();
    QPixmap &pm = m_rowCache[y].pixmap;
    const QSize targetSize(static_cast<int>(std::ceil(rowPxW * dpr)),
                           static_cast<int>(std::ceil(rowPxH * dpr)));
    if (pm.size() != targetSize || pm.devicePixelRatio() != dpr) {
        pm = QPixmap(targetSize);
        pm.setDevicePixelRatio(dpr);
    }

    const QColor defaultBg = GhosttyUnionTheme::toQColor(colors.background);
    const auto pal = effectivePalette();
    const QColor selBg = GhosttyUnionTheme::toQColor(pal.selectionBg);
    const QColor selFg = GhosttyUnionTheme::toQColor(pal.selectionFg);

    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    if (ghostty_render_state_row_get(rowIter, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &m_cellsIter) != GHOSTTY_SUCCESS) {
        return;
    }

    struct CellDrawItem {
        int col = 0;
        int spanCols = 1;
        uint32_t cp = 0;
        bool hasCluster = false;
        GhosttyStyle style{};
        QColor fg;
        QString glyph;
    };

    std::vector<QColor> colBgs(m_cols, defaultBg);
    std::vector<CellDrawItem> fgItems;
    fgItems.reserve(m_cols);

    std::vector<char> utf8Heap;
    int col = 0;

    while (ghostty_render_state_row_cells_next(m_cellsIter) && col < m_cols) {
        GhosttyCell rawCell{};
        ghostty_render_state_row_cells_get(m_cellsIter, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_RAW, &rawCell);

        GhosttyCellWide wide = GHOSTTY_CELL_WIDE_NARROW;
        ghostty_cell_get(rawCell, GHOSTTY_CELL_DATA_WIDE, &wide);
        if (wide == GHOSTTY_CELL_WIDE_SPACER_TAIL) {
            ++col;
            continue;
        }

        bool hasStyling = false;
        ghostty_render_state_row_cells_get(m_cellsIter, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_HAS_STYLING, &hasStyling);

        GhosttyStyle style{};
        if (hasStyling) {
            ghostty_render_state_row_cells_get(m_cellsIter, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_STYLE, &style);
        } else {
            ghostty_style_default(&style);
        }

        GhosttyColorRgb bgRgb{};
        const bool hasBg = ghostty_render_state_row_cells_get(
                               m_cellsIter, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_BG_COLOR, &bgRgb) == GHOSTTY_SUCCESS;
        GhosttyColorRgb fgRgb{};
        const bool hasFg = ghostty_render_state_row_cells_get(
                               m_cellsIter, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_FG_COLOR, &fgRgb) == GHOSTTY_SUCCESS;

        QColor cellBg = hasBg ? GhosttyUnionTheme::toQColor(bgRgb) : defaultBg;
        const bool faint = (style.flags & GHOSTTY_STYLE_FLAG_FAINT) != 0;
        const bool inverse = (style.flags & GHOSTTY_STYLE_FLAG_INVERSE) != 0;
        QColor cellFg = resolveCellColor(hasFg, fgRgb, colors.foreground, faint);
        if (inverse) {
            std::swap(cellBg, cellFg);
        }

        if (wide == GHOSTTY_CELL_WIDE_SPACER_HEAD) {
            const bool isSel = (selStart >= 0 && col >= selStart && col <= selEnd);
            colBgs[col] = isSel ? selBg : cellBg;
            ++col;
            continue;
        }

        const int spanCols = (wide == GHOSTTY_CELL_WIDE_WIDE) ? 2 : 1;
        for (int s = 0; s < spanCols && (col + s) < m_cols; ++s) {
            const bool isSelCol = (selStart >= 0 && (col + s) >= selStart && (col + s) <= selEnd);
            colBgs[col + s] = isSelCol ? selBg : cellBg;
        }
        if (selStart >= 0 && col >= selStart && col <= selEnd) {
            cellFg = selFg;
        }

        GhosttyCellContentTag contentTag = GHOSTTY_CELL_CONTENT_CODEPOINT;
        ghostty_cell_get(rawCell, GHOSTTY_CELL_DATA_CONTENT_TAG, &contentTag);

        uint32_t cp = 0;
        const bool hasCluster = (contentTag == GHOSTTY_CELL_CONTENT_CODEPOINT_GRAPHEME);
        if (contentTag == GHOSTTY_CELL_CONTENT_CODEPOINT || hasCluster) {
            ghostty_cell_get(rawCell, GHOSTTY_CELL_DATA_CODEPOINT, &cp);
        }

        // Suppress glyph & underline metadata on Kitty Graphics virtual placeholder cells (U+10EEEE).
        // Their foreground/underline RGB and combining diacritics encode (image_id, placement_id, row, col)
        // for GhosttyRenderStateImageIterator and must never be rasterized as visible text.
        if (cp == kKittyUnicodePlaceholder) {
            ++col;
            continue;
        }

        const bool hasDecorations = (GHOSTTY_STYLE_UNDERLINE(style) != GHOSTTY_SGR_UNDERLINE_NONE) ||
                                    (style.flags & GHOSTTY_STYLE_FLAG_STRIKETHROUGH) != 0 ||
                                    (style.flags & GHOSTTY_STYLE_FLAG_OVERLINE) != 0;
        const bool hasText = (style.flags & GHOSTTY_STYLE_FLAG_INVISIBLE) == 0 &&
                             (hasCluster || (contentTag == GHOSTTY_CELL_CONTENT_CODEPOINT && cp != 0U && cp != 0x20U));
        if (!hasText && !hasDecorations) {
            ++col;
            continue;
        }

        QString glyph;
        const bool procedural = !hasCluster && hasText &&
                                (isBlockOrShade(cp) || isBoxDrawing(cp) || isPowerlineSymbol(cp));
        if (hasText && !procedural) {
            if (!hasCluster) {
                const char32_t ucs4 = cp;
                glyph = QString::fromUcs4(&ucs4, 1);
            } else {
                char utf8Stack[128];
                GhosttyBuffer buf{reinterpret_cast<uint8_t *>(utf8Stack), sizeof(utf8Stack), 0};
                GhosttyResult cellResult = ghostty_render_state_row_cells_get(
                    m_cellsIter, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_UTF8, &buf);
                if (cellResult == GHOSTTY_OUT_OF_SPACE && buf.len > 0) {
                    utf8Heap.resize(buf.len);
                    buf.ptr = reinterpret_cast<uint8_t *>(utf8Heap.data());
                    buf.cap = utf8Heap.size();
                    buf.len = 0;
                    cellResult = ghostty_render_state_row_cells_get(
                        m_cellsIter, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_UTF8, &buf);
                }
                if (cellResult == GHOSTTY_SUCCESS && buf.len > 0) {
                    glyph = QString::fromUtf8(reinterpret_cast<const char *>(buf.ptr),
                                              static_cast<qsizetype>(buf.len));
                }
            }
        }

        CellDrawItem item;
        item.col = col;
        item.spanCols = spanCols;
        item.cp = cp;
        item.hasCluster = hasCluster;
        item.style = style;
        item.fg = cellFg;
        item.glyph = std::move(glyph);
        fgItems.push_back(std::move(item));

        ++col;
    }

    // Pass 1: record merged contiguous non-default background runs for 5-layer compositing in paintEvent()
    int c = 0;
    while (c < m_cols) {
        if (colBgs[c] == defaultBg) {
            ++c;
            continue;
        }
        const QColor &runBg = colBgs[c];
        int end = c + 1;
        while (end < m_cols && colBgs[end] == runBg) {
            ++end;
        }
        m_rowCache[y].bgRuns.push_back(BgRun{c, end, runBg});
        c = end;
    }

    // Pass 2: procedural box/shade/Powerline geometry, constrained Nerd Font PUA icons, text, decorations
    auto buildFittedPath = [&](const QFont &f, const QString &glyph, int cellSpanW) -> QPainterPath {
        QPainterPath raw;
        raw.addText(0.0, 0.0, f, glyph);
        const QRectF br = raw.boundingRect();
        if (br.isEmpty()) {
            return {};
        }
        const qreal maxW = std::max(1.0, static_cast<qreal>(cellSpanW) - 0.5);
        const qreal maxH = std::max(1.0, static_cast<qreal>(rowPxH) - 2.0);
        const qreal scale = std::min({1.0, maxW / br.width(), maxH / br.height()});
        const qreal scaledW = br.width() * scale;
        const qreal scaledH = br.height() * scale;
        const qreal targetX = (cellSpanW - scaledW) * 0.5 - br.left() * scale;
        const qreal visualMidY = std::clamp(static_cast<qreal>(m_ascent) - m_capHeight * 0.5,
                                            rowPxH * 0.35, rowPxH * 0.65);
        const qreal clampedTop = std::clamp(visualMidY - scaledH * 0.5,
                                            0.5,
                                            std::max(0.5, rowPxH - scaledH - 0.5));
        const qreal targetY = clampedTop - br.top() * scale;

        QTransform xf;
        xf.translate(targetX, targetY);
        xf.scale(scale, scale);
        return xf.map(raw);
    };

    for (const CellDrawItem &item : fgItems) {
        const int cellX = item.col * m_cellWidth;
        const int cellSpanW = item.spanCols * m_cellWidth;
        const bool itemInvisible = (item.style.flags & GHOSTTY_STYLE_FLAG_INVISIBLE) != 0;
        const bool itemBold = (item.style.flags & GHOSTTY_STYLE_FLAG_BOLD) != 0;
        const bool itemItalic = (item.style.flags & GHOSTTY_STYLE_FLAG_ITALIC) != 0;

        if (!itemInvisible && item.cp != 0U && item.cp != 0x20U) {
            if (!item.hasCluster && isBlockOrShade(item.cp)) {
                drawBlockElement(p, item.cp, cellX, cellSpanW, rowPxH, item.fg);
            } else if (!item.hasCluster && isBoxDrawing(item.cp) &&
                       drawBoxDrawing(p, item.cp, cellX, cellSpanW, rowPxH, item.fg)) {
                // Handled procedurally
            } else if (!item.hasCluster && isPowerlineSymbol(item.cp)) {
                drawPowerlineSymbol(p, item.cp, cellX, cellSpanW, rowPxH, item.fg);
            } else if (!item.glyph.isEmpty()) {
                const QFont &f = (itemBold && itemItalic)
                                     ? m_boldItalicFont
                                     : (itemBold ? m_boldFont : (itemItalic ? m_italicFont : m_font));
                const QFontMetricsF fm(f);
                const qreal adv = fm.horizontalAdvance(item.glyph);

                bool useFittedPath = isNerdFontPua(item.cp);
                if (!useFittedPath && item.cp >= 0x2000U) {
                    const QRectF br = fm.boundingRect(item.glyph);
                    const qreal shift = (cellSpanW - adv) * 0.5;
                    const qreal leftEdge = br.left() + shift;
                    const qreal rightEdge = br.right() + shift;
                    useFittedPath = (br.width() > cellSpanW - 0.5) ||
                                    (leftEdge < -0.5) ||
                                    (rightEdge > cellSpanW + 0.5) ||
                                    (br.height() > rowPxH - 1.0);
                }

                if (useFittedPath) {
                    QPainterPath norm;
                    if (!item.hasCluster) {
                        const uint64_t key = (static_cast<uint64_t>(item.cp) << 4) |
                                             (static_cast<uint64_t>(item.spanCols & 0x3) << 2) |
                                             (itemBold ? 2ULL : 0ULL) |
                                             (itemItalic ? 1ULL : 0ULL);
                        auto it = m_puaPathCache.constFind(key);
                        if (it != m_puaPathCache.constEnd()) {
                            norm = it.value();
                        } else {
                            norm = buildFittedPath(f, item.glyph, cellSpanW);
                            m_puaPathCache.insert(key, norm);
                        }
                    } else {
                        norm = buildFittedPath(f, item.glyph, cellSpanW);
                    }
                    if (!norm.isEmpty()) {
                        p.setRenderHint(QPainter::Antialiasing, true);
                        p.translate(cellX, 0.0);
                        p.fillPath(norm, item.fg);
                        p.translate(-cellX, 0.0);
                    }
                } else {
                    p.setFont(f);
                    p.setPen(item.fg);
                    const qreal gx = cellX + (cellSpanW - adv) * 0.5;
                    p.drawText(QPointF(gx, m_ascent), item.glyph);
                }
            }
        }

        p.setRenderHint(QPainter::Antialiasing, false);
        const int itemUnderline = GHOSTTY_STYLE_UNDERLINE(item.style);
        if (itemUnderline != GHOSTTY_SGR_UNDERLINE_NONE) {
            const QColor uCol = resolveStyleColor(item.style.underline_color, colors.palette, item.fg);
            drawUnderlineStyle(p, cellX, m_ascent, cellSpanW, rowPxH, itemUnderline, uCol);
        }
        if ((item.style.flags & GHOSTTY_STYLE_FLAG_STRIKETHROUGH) != 0) {
            p.setPen(item.fg);
            const int midY = rowPxH / 2;
            p.drawLine(cellX, midY, cellX + cellSpanW - 1, midY);
        }
        if ((item.style.flags & GHOSTTY_STYLE_FLAG_OVERLINE) != 0) {
            p.setPen(item.fg);
            p.drawLine(cellX, 1, cellX + cellSpanW - 1, 1);
        }
    }
}

void TerminalWidget::paintEvent(QPaintEvent * /*event*/) {
    QPainter p(this);
    const QColor bg = GhosttyUnionTheme::toQColor(m_colors.background);
    p.fillRect(rect(), bg);

    // Layer 1: Kitty images below cell backgrounds (z < -1,073,741,824)
    drawImagePlacementsLayer(p, GHOSTTY_IMAGE_LAYER_BELOW_BACKGROUND);

    // Layer 2: Non-default cell backgrounds & selection spans
    p.setRenderHint(QPainter::Antialiasing, false);
    for (int y = 0; y < m_rowCache.size(); ++y) {
        if (!m_rowCache[y].valid || m_rowCache[y].bgRuns.empty()) {
            continue;
        }
        const int rowY = m_padY + y * m_cellHeight;
        for (const BgRun &run : m_rowCache[y].bgRuns) {
            p.fillRect(m_padX + run.startCol * m_cellWidth,
                       rowY,
                       (run.endCol - run.startCol) * m_cellWidth,
                       m_cellHeight,
                       run.color);
        }
    }

    // Layer 3: Kitty images above cell backgrounds & below text (-1,073,741,824 <= z <= -1, incl. U+10EEEE virtual placements)
    drawImagePlacementsLayer(p, GHOSTTY_IMAGE_LAYER_BELOW_TEXT);

    // Layer 4: Foreground text, procedural box/block/Powerline, Nerd Font icons, underlines
    const qreal dpr = std::max(1.0, devicePixelRatioF());
    const bool exactRowHeight = std::abs(m_cellHeight * dpr - std::round(m_cellHeight * dpr)) < 0.01;
    for (int y = 0; y < m_rowCache.size(); ++y) {
        if (m_rowCache[y].valid) {
            if (exactRowHeight) {
                p.drawPixmap(m_padX, m_padY + y * m_cellHeight, m_rowCache[y].pixmap);
            } else {
                p.drawPixmap(QRect(m_padX, m_padY + y * m_cellHeight, m_cols * m_cellWidth, m_cellHeight),
                             m_rowCache[y].pixmap);
            }
        }
    }

    // Layer 5: Kitty images above text (z >= 0)
    drawImagePlacementsLayer(p, GHOSTTY_IMAGE_LAYER_ABOVE_TEXT);

    // Ctrl+Hover link underline overlay (or Solar Forge inline image highlight frame)
    if (m_hoveredLink.isValid()) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setPen(QPen(QColor(GhosttyUnionTheme::kCyanHex), 1.0));
        const int underlineOffset = std::min(m_ascent + 2, m_cellHeight - 2);
        for (const auto &span : m_hoveredLink.spans) {
            if (span.row >= m_rows) {
                continue;
            }
            const int ux0 = m_padX + static_cast<int>(span.startCol) * m_cellWidth;
            const int ux1 = m_padX + static_cast<int>(span.endCol + 1) * m_cellWidth - 1;
            const int uy = m_padY + static_cast<int>(span.row) * m_cellHeight + underlineOffset;
            p.drawLine(ux0, uy, ux1, uy);
        }
        p.restore();
    } else if (m_hoveredImage.isValid()) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF frameRect = m_hoveredImage.unionRect.adjusted(0.5, 0.5, -0.5, -0.5);
        p.setPen(QPen(QColor(GhosttyUnionTheme::kGoldHex), 1.4));
        p.setBrush(QColor(255, 211, 0, 18));
        p.drawRoundedRect(frameRect, 4.0, 4.0);
        p.restore();
    }

    // Scrollback search match highlight overlays (drawn beneath cursor)
    if (!m_searchHighlights.empty()) {
        p.save();
        for (const auto &hl : m_searchHighlights) {
            if (hl.selected) {
                p.setPen(QPen(QColor(GhosttyUnionTheme::kGoldHex), 1.0));
                p.setBrush(QColor(255, 211, 0, 165));
            } else {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(255, 193, 7, 88));
            }
            p.drawRect(hl.rect);
        }
        p.restore();
    }

    // Draw cursor over rendered rows (blink applies only when focused)
    const bool showCursor = m_cursor.visible && m_cursor.viewport_has_value &&
                            (!hasFocus() || !m_cursor.blinking || m_blinkVisible);
    if (showCursor) {
        const int cx = m_padX + static_cast<int>(m_cursor.viewport_x) * m_cellWidth;
        const int cy = m_padY + static_cast<int>(m_cursor.viewport_y) * m_cellHeight;
        const auto effPal = effectivePalette();
        const QColor curCol = m_colors.cursor_has_value
                                  ? GhosttyUnionTheme::toQColor(m_colors.cursor)
                                  : GhosttyUnionTheme::toQColor(effPal.cursor);

        if (!hasFocus() || m_cursor.visual_style == GHOSTTY_CURSOR_STYLE_BLOCK_HOLLOW) {
            p.setPen(curCol);
            p.setBrush(Qt::NoBrush);
            p.drawRect(cx, cy, m_cellWidth - 1, m_cellHeight - 1);
        } else if (m_cursor.visual_style == GHOSTTY_CURSOR_STYLE_BAR) {
            p.fillRect(cx, cy, 2, m_cellHeight, curCol);
        } else if (m_cursor.visual_style == GHOSTTY_CURSOR_STYLE_UNDERLINE) {
            p.fillRect(cx, cy + m_cellHeight - 2, m_cellWidth, 2, curCol);
        } else if (m_config && m_config->theme.colors.cursorText.has_value()) {
            p.fillRect(cx, cy, m_cellWidth, m_cellHeight, curCol);
            if (m_renderState && m_rowIter && m_cellsIter
                && ghostty_render_state_get(m_renderState, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &m_rowIter) == GHOSTTY_SUCCESS) {
                int ry = 0;
                while (ghostty_render_state_row_iterator_next(m_rowIter)) {
                    if (ry == static_cast<int>(m_cursor.viewport_y)) {
                        if (ghostty_render_state_row_get(m_rowIter, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &m_cellsIter) == GHOSTTY_SUCCESS) {
                            int rx = 0;
                            while (ghostty_render_state_row_cells_next(m_cellsIter)) {
                                if (rx == static_cast<int>(m_cursor.viewport_x)) {
                                    GhosttyCell rawCell{};
                                    ghostty_render_state_row_cells_get(m_cellsIter, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_RAW, &rawCell);
                                    uint32_t cp = 0;
                                    if (ghostty_cell_get(rawCell, GHOSTTY_CELL_DATA_CODEPOINT, &cp) == GHOSTTY_SUCCESS
                                        && cp >= 0x20 && cp != 0x7F && cp != kKittyUnicodePlaceholder) {
                                        p.setFont(m_font);
                                        p.setPen(GhosttyUnionTheme::toQColor(*m_config->theme.colors.cursorText));
                                        const char32_t u32 = static_cast<char32_t>(cp);
                                        p.drawText(cx, cy + m_ascent, QString::fromUcs4(&u32, 1));
                                    }
                                    break;
                                }
                                ++rx;
                            }
                        }
                        break;
                    }
                    ++ry;
                }
            }
        } else {
            QColor blockCol = curCol;
            blockCol.setAlpha(185);
            p.fillRect(cx, cy, m_cellWidth, m_cellHeight, blockCol);
        }
    }

    // Configured unfocused split dimming wash
    if (m_unfocusedSplitDimmed) {
        const double opacity = m_config ? m_config->terminal.unfocusedSplitOpacity : 0.88;
        const int washAlpha = std::clamp(static_cast<int>(std::lround((1.0 - opacity) * 255.0)), 0, 255);
        p.fillRect(rect(), GhosttyUnionTheme::withAlpha(m_colors.background, washAlpha));
    }

    // Subtle Solar Forge top luminous focus ribbon on the active pane when 2+ splits are visible
    if (m_activeSplitAccent && !m_unfocusedSplitDimmed) {
        QLinearGradient activeBar(0.0, 0.0, static_cast<qreal>(width()), 0.0);
        activeBar.setColorAt(0.0, QColor(255, 211, 0, 20));
        activeBar.setColorAt(0.3, QColor(255, 211, 0, 190));
        activeBar.setColorAt(0.7, QColor(255, 152, 0, 165));
        activeBar.setColorAt(1.0, QColor(255, 61, 0, 20));
        p.fillRect(0, 0, width(), 2, activeBar);
    }

    // Animated Solar Forge interactive scrollbar gutter when scrollback exists
    QRectF trackRect;
    QRectF thumbRect;
    if (computeScrollbarGeometry(trackRect, thumbRect)) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        const qreal hoverT = m_scrollbarDragging ? 1.0 : m_scrollbarHoverProgress;
        if (hoverT > 0.02) {
            p.setBrush(QColor(255, 255, 255, static_cast<int>(24.0 * hoverT)));
            p.drawRoundedRect(trackRect, 4.0, 4.0);

            // Soft Solar Forge halo behind active thumb
            QColor haloCol(GhosttyUnionTheme::kGoldHex);
            haloCol.setAlpha(static_cast<int>((m_scrollbarDragging ? 64.0 : 42.0) * hoverT));
            p.setBrush(haloCol);
            const QRectF haloRect = thumbRect.adjusted(-1.5, -1.0, 1.5, 1.0);
            p.drawRoundedRect(haloRect, haloRect.width() * 0.5, haloRect.width() * 0.5);
        }

        const int alpha = m_scrollbarDragging
                              ? 248
                              : static_cast<int>(125.0 + 100.0 * hoverT);
        QLinearGradient thumbGrad(thumbRect.topLeft(), thumbRect.bottomLeft());
        QColor topC(GhosttyUnionTheme::kGoldHex);
        topC.setAlpha(alpha);
        QColor botC(GhosttyUnionTheme::kAmberHex);
        botC.setAlpha(alpha);
        thumbGrad.setColorAt(0.0, topC);
        thumbGrad.setColorAt(1.0, botC);
        p.setBrush(thumbGrad);
        const qreal radius = thumbRect.width() * 0.5;
        p.drawRoundedRect(thumbRect, radius, radius);
        p.restore();
    }

    // Solar Forge glassmorphic `link-previews = true` pill overlay (links & inline images)
    if (m_hoveredLink.isValid() || m_hoveredImage.isValid()) {
        const bool isImgPill = !m_hoveredLink.isValid();
        const QString rawPreview = isImgPill
                                       ? QStringLiteral("Image #%1 · %2×%3 px · Ctrl+Click to inspect")
                                             .arg(m_hoveredImage.imageId)
                                             .arg(m_hoveredImage.sourcePixelWidth)
                                             .arg(m_hoveredImage.sourcePixelHeight)
                                       : m_hoveredLink.previewText();
        if (!rawPreview.isEmpty()) {
            p.save();
            QFont uiFont = QApplication::font();
            uiFont.setPointSizeF(std::max(8.5, uiFont.pointSizeF() - 0.5));
            p.setFont(uiFont);
            const QFontMetrics fm(uiFont);

            const int maxPillW = std::max(80, width() - 28);
            constexpr int hPad = 10;
            constexpr int vPad = 5;
            const QString badgePrefix = isImgPill ? QStringLiteral("◈ ") : QStringLiteral("↗ ");
            const int prefixW = fm.horizontalAdvance(badgePrefix);
            const QString elided = fm.elidedText(rawPreview, Qt::ElideMiddle,
                                                 std::max(24, maxPillW - 2 * hPad - prefixW));
            const int pillW = std::min(maxPillW, prefixW + fm.horizontalAdvance(elided) + 2 * hPad);
            const int pillH = fm.height() + 2 * vPad;

            bool bottomBlocked = false;
            if (isImgPill) {
                bottomBlocked = m_hoveredImage.unionRect.bottom() >= static_cast<qreal>(height() - pillH - 16);
            } else {
                const uint16_t bottomThreshold = (m_rows >= 2) ? static_cast<uint16_t>(m_rows - 2) : 0;
                for (const auto &span : m_hoveredLink.spans) {
                    if (span.row >= bottomThreshold) {
                        bottomBlocked = true;
                        break;
                    }
                }
            }
            const int pillY = bottomBlocked ? 8 : std::max(8, height() - pillH - 8);
            const QRectF pillRect(8.0, static_cast<qreal>(pillY),
                                  static_cast<qreal>(pillW), static_cast<qreal>(pillH));

            p.setRenderHint(QPainter::Antialiasing, true);
            QLinearGradient pillBg(pillRect.topLeft(), pillRect.bottomLeft());
            pillBg.setColorAt(0.0, QColor(0x2A, 0x28, 0x33, 245));
            pillBg.setColorAt(1.0, QColor(0x1B, 0x1A, 0x21, 248));
            p.setPen(QPen(QColor(255, 211, 0, 105), 1.0));
            p.setBrush(pillBg);
            p.drawRoundedRect(pillRect, 7.0, 7.0);

            p.setPen(QColor(GhosttyUnionTheme::kGoldHex));
            p.drawText(QRectF(pillRect.left() + hPad, pillRect.top(), prefixW, pillRect.height()),
                       Qt::AlignVCenter | Qt::AlignLeft, badgePrefix);

            p.setPen(QColor(isImgPill ? GhosttyUnionTheme::kAmberHex : GhosttyUnionTheme::kCyanHex));
            p.drawText(pillRect.adjusted(hPad + prefixW, 0, -hPad, 0), Qt::AlignVCenter | Qt::AlignLeft, elided);
            p.restore();
        }
    }

    // Animated Solar Forge borderless hover drag grip pill when 2+ splits are visible
    if (m_splitRearrangeable && (m_splitDragging || m_splitGripProgress > 0.01)) {
        const QRectF grip = splitGripRect();
        const qreal t = m_splitDragging ? 1.0 : m_splitGripProgress;
        const bool activeGrip = m_splitDragging || m_splitGripHovered;
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setOpacity(std::clamp(t, 0.0, 1.0));

        QLinearGradient gripBg(grip.topLeft(), grip.bottomLeft());
        gripBg.setColorAt(0.0, QColor(0x31, 0x2F, 0x3B, activeGrip ? 248 : 225));
        gripBg.setColorAt(1.0, QColor(0x21, 0x20, 0x27, activeGrip ? 248 : 225));
        const QColor borderCol = activeGrip ? QColor(GhosttyUnionTheme::kGoldHex)
                                            : QColor(GhosttyUnionTheme::kChromeBorderHex);
        p.setPen(QPen(borderCol, 1.0));
        p.setBrush(gripBg);
        p.drawRoundedRect(grip, 4.0, 4.0);

        const QColor dotCol(activeGrip ? GhosttyUnionTheme::kGoldHex : GhosttyUnionTheme::kDimTextHex);
        p.setPen(Qt::NoPen);
        p.setBrush(dotCol);
        const qreal cy = grip.center().y();
        const qreal cx = grip.center().x();
        for (int i = -1; i <= 1; ++i) {
            p.drawEllipse(QPointF(cx + i * 6.0, cy), activeGrip ? 1.3 : 1.1, activeGrip ? 1.3 : 1.1);
        }
        p.restore();
    }

    // Unmistakable border + badge when Broadcast Input is active across split panes.
    if (m_broadcastActive) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        const QColor alertCol(GhosttyUnionTheme::kRedOrangeHex);
        p.setPen(QPen(alertCol, 2.0));
        p.setBrush(Qt::NoBrush);
        p.drawRect(rect().adjusted(1, 1, -1, -1));

        QFont badgeFont = p.font();
        badgeFont.setPixelSize(10);
        badgeFont.setBold(true);
        p.setFont(badgeFont);
        const QString badgeText = QStringLiteral("BROADCAST");
        const int bw = QFontMetrics(badgeFont).horizontalAdvance(badgeText) + 14;
        const QRectF br(8.0, 6.0, static_cast<qreal>(bw), 18.0);
        p.setPen(QPen(alertCol, 1.0));
        p.setBrush(QColor(40, 16, 12, 232));
        p.drawRoundedRect(br, 4.0, 4.0);
        p.setPen(QColor(GhosttyUnionTheme::kGoldHex));
        p.drawText(br, Qt::AlignCenter, badgeText);
        p.restore();
    }
}

void TerminalWidget::zoomIn() {
    const qreal step = m_config ? m_config->font.zoomStep : 1.0;
    const qreal zMin = m_config ? m_config->font.zoomMin : 6.0;
    const qreal zMax = m_config ? m_config->font.zoomMax : 28.0;
    m_basePointSize = std::clamp(m_configPointSize + m_zoomDelta + step, zMin, zMax);
    m_zoomDelta = m_basePointSize - m_configPointSize;
    updateFontMetrics();
    m_resizeCoalesceTimer.stop();
    resizeTerminalToWidget();
}

void TerminalWidget::zoomOut() {
    const qreal step = m_config ? m_config->font.zoomStep : 1.0;
    const qreal zMin = m_config ? m_config->font.zoomMin : 6.0;
    const qreal zMax = m_config ? m_config->font.zoomMax : 28.0;
    m_basePointSize = std::clamp(m_configPointSize + m_zoomDelta - step, zMin, zMax);
    m_zoomDelta = m_basePointSize - m_configPointSize;
    updateFontMetrics();
    m_resizeCoalesceTimer.stop();
    resizeTerminalToWidget();
}

void TerminalWidget::zoomReset() {
    const qreal zMin = m_config ? m_config->font.zoomMin : 6.0;
    const qreal zMax = m_config ? m_config->font.zoomMax : 28.0;
    m_zoomDelta = 0.0;
    m_basePointSize = std::clamp(m_configPointSize, zMin, zMax);
    updateFontMetrics();
    m_resizeCoalesceTimer.stop();
    resizeTerminalToWidget();
}

void TerminalWidget::onRenderHoldTimeout() {
    if (!m_renderHeld || !m_terminal) {
        return;
    }
    GhosttyTerminalModeConfig mode{
        .mode = GHOSTTY_MODE_SYNCHRONIZED_OUTPUT,
        .value = false,
    };
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_MODE, &mode);
    m_renderHeld = false;
    updateRenderState(false);
    update();
}

void TerminalWidget::onCursorBlink() {
    if (hasFocus() && m_cursor.visible && m_cursor.blinking) {
        m_blinkVisible = !m_blinkVisible;
        update();
    }
}

