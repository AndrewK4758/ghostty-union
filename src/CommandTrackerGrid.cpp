#include "CommandTrackerGrid.h"

#include "CommandFilter.h"

#include <algorithm>
#include <vector>

namespace GhosttyUnionWorkspace {

namespace {

constexpr uint32_t kMaxScrapedRows = 32;

bool appendCellGraphemes(const GhosttyGridRef &ref, QString &out) {
    uint32_t stackBuf[8]{};
    size_t count = 0;
    GhosttyResult res = ghostty_grid_ref_graphemes(&ref, stackBuf, 8, &count);
    if (res == GHOSTTY_SUCCESS && count > 0) {
        for (size_t i = 0; i < count; ++i) {
            out.append(QString::fromUcs4(reinterpret_cast<const char32_t *>(&stackBuf[i]), 1));
        }
        return true;
    }
    if (res == GHOSTTY_OUT_OF_SPACE && count > 0 && count <= 64) {
        std::vector<uint32_t> heapBuf(count);
        if (ghostty_grid_ref_graphemes(&ref, heapBuf.data(), heapBuf.size(), &count) == GHOSTTY_SUCCESS) {
            for (size_t i = 0; i < count; ++i) {
                out.append(QString::fromUcs4(reinterpret_cast<const char32_t *>(&heapBuf[i]), 1));
            }
            return true;
        }
    }
    return false;
}

bool resolveCursorScreenState(GhosttyTerminal terminal,
                              uint16_t &colsOut,
                              uint16_t &curXOut,
                              GhosttyPointCoordinate &endCoordOut) {
    uint16_t curY = 0;
    if (!terminal ||
        ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_COLS, &colsOut) != GHOSTTY_SUCCESS ||
        colsOut == 0 ||
        ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_CURSOR_X, &curXOut) != GHOSTTY_SUCCESS ||
        ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_CURSOR_Y, &curY) != GHOSTTY_SUCCESS) {
        return false;
    }

    const GhosttyPoint curActive{.tag = GHOSTTY_POINT_TAG_ACTIVE,
                                 .value = {.coordinate = {.x = curXOut, .y = curY}}};
    GhosttyGridRef curRef{};
    endCoordOut = GhosttyPointCoordinate{curXOut, curY};
    if (ghostty_terminal_grid_ref(terminal, curActive, &curRef) == GHOSTTY_SUCCESS) {
        ghostty_terminal_point_from_grid_ref(terminal, &curRef, GHOSTTY_POINT_TAG_SCREEN, &endCoordOut);
    }
    return true;
}

QString scrapeInputRow(GhosttyTerminal terminal,
                       uint32_t screenY,
                       uint16_t startCol,
                       uint16_t cols,
                       bool &outFoundInput,
                       bool &outRowWrapped,
                       bool &outIsContinuation) {
    outFoundInput = false;
    outRowWrapped = false;
    outIsContinuation = false;

    const GhosttyPoint rowPt{.tag = GHOSTTY_POINT_TAG_SCREEN,
                             .value = {.coordinate = {.x = 0, .y = screenY}}};
    GhosttyGridRef rowRef{};
    if (ghostty_terminal_grid_ref(terminal, rowPt, &rowRef) != GHOSTTY_SUCCESS) {
        return {};
    }
    GhosttyRow grow{};
    if (ghostty_grid_ref_row(&rowRef, &grow) == GHOSTTY_SUCCESS) {
        bool wrap = false;
        bool wrapCont = false;
        GhosttyRowSemanticPrompt promptKind = GHOSTTY_ROW_SEMANTIC_NONE;
        ghostty_row_get(grow, GHOSTTY_ROW_DATA_WRAP, &wrap);
        ghostty_row_get(grow, GHOSTTY_ROW_DATA_WRAP_CONTINUATION, &wrapCont);
        ghostty_row_get(grow, GHOSTTY_ROW_DATA_SEMANTIC_PROMPT, &promptKind);
        outRowWrapped = wrap;
        outIsContinuation = wrapCont || (promptKind == GHOSTTY_ROW_SEMANTIC_PROMPT_CONTINUATION);
    }

    QString rowText;
    for (uint16_t col = startCol; col < cols; ++col) {
        const GhosttyPoint pt{.tag = GHOSTTY_POINT_TAG_SCREEN,
                              .value = {.coordinate = {.x = col, .y = screenY}}};
        GhosttyGridRef cellRef{};
        if (ghostty_terminal_grid_ref(terminal, pt, &cellRef) != GHOSTTY_SUCCESS) {
            break;
        }
        GhosttyCell cell{};
        if (ghostty_grid_ref_cell(&cellRef, &cell) != GHOSTTY_SUCCESS) {
            continue;
        }
        GhosttyCellSemanticContent sem = GHOSTTY_CELL_SEMANTIC_OUTPUT;
        if (ghostty_cell_get(cell, GHOSTTY_CELL_DATA_SEMANTIC_CONTENT, &sem) != GHOSTTY_SUCCESS ||
            sem != GHOSTTY_CELL_SEMANTIC_INPUT) {
            continue;
        }
        GhosttyCellWide wide = GHOSTTY_CELL_WIDE_NARROW;
        if (ghostty_cell_get(cell, GHOSTTY_CELL_DATA_WIDE, &wide) == GHOSTTY_SUCCESS &&
            (wide == GHOSTTY_CELL_WIDE_SPACER_TAIL || wide == GHOSTTY_CELL_WIDE_SPACER_HEAD)) {
            continue;
        }

        outFoundInput = true;
        bool hasText = false;
        ghostty_cell_get(cell, GHOSTTY_CELL_DATA_HAS_TEXT, &hasText);
        if (hasText) {
            if (!appendCellGraphemes(cellRef, rowText)) {
                uint32_t cp = 0;
                if (ghostty_cell_get(cell, GHOSTTY_CELL_DATA_CODEPOINT, &cp) == GHOSTTY_SUCCESS &&
                    cp != 0) {
                    rowText.append(QString::fromUcs4(reinterpret_cast<const char32_t *>(&cp), 1));
                }
            }
        } else {
            rowText.append(QLatin1Char(' '));
        }

        if (rowText.size() > kMaxCapturedCommandBytes) {
            break;
        }
    }
    if (!outRowWrapped) {
        while (rowText.endsWith(QLatin1Char(' '))) {
            rowText.chop(1);
        }
    }
    return rowText;
}

bool isRowWrapContinuation(GhosttyTerminal terminal, uint32_t screenY) {
    if (!terminal) {
        return false;
    }
    const GhosttyPoint rowPt{.tag = GHOSTTY_POINT_TAG_SCREEN,
                             .value = {.coordinate = {.x = 0, .y = screenY}}};
    GhosttyGridRef rowRef{};
    if (ghostty_terminal_grid_ref(terminal, rowPt, &rowRef) != GHOSTTY_SUCCESS) {
        return false;
    }
    GhosttyRow grow{};
    if (ghostty_grid_ref_row(&rowRef, &grow) != GHOSTTY_SUCCESS) {
        return false;
    }
    bool wrapCont = false;
    ghostty_row_get(grow, GHOSTTY_ROW_DATA_WRAP_CONTINUATION, &wrapCont);
    return wrapCont;
}

bool rowEndsWithSemanticInput(GhosttyTerminal terminal, uint32_t screenY, uint16_t cols) {
    if (!terminal || cols == 0) {
        return false;
    }
    for (int col = static_cast<int>(cols) - 1; col >= 0; --col) {
        const GhosttyPoint pt{.tag = GHOSTTY_POINT_TAG_SCREEN,
                              .value = {.coordinate = {.x = static_cast<uint16_t>(col), .y = screenY}}};
        GhosttyGridRef cellRef{};
        if (ghostty_terminal_grid_ref(terminal, pt, &cellRef) != GHOSTTY_SUCCESS) {
            return false;
        }
        GhosttyCell cell{};
        if (ghostty_grid_ref_cell(&cellRef, &cell) != GHOSTTY_SUCCESS) {
            return false;
        }
        GhosttyCellWide wide = GHOSTTY_CELL_WIDE_NARROW;
        if (ghostty_cell_get(cell, GHOSTTY_CELL_DATA_WIDE, &wide) == GHOSTTY_SUCCESS &&
            (wide == GHOSTTY_CELL_WIDE_SPACER_HEAD || wide == GHOSTTY_CELL_WIDE_SPACER_TAIL)) {
            continue;
        }
        GhosttyCellSemanticContent sem = GHOSTTY_CELL_SEMANTIC_OUTPUT;
        return ghostty_cell_get(cell, GHOSTTY_CELL_DATA_SEMANTIC_CONTENT, &sem) == GHOSTTY_SUCCESS &&
               sem == GHOSTTY_CELL_SEMANTIC_INPUT;
    }
    return false;
}

uint32_t walkUpWrapContinuations(GhosttyTerminal terminal, uint32_t screenY) {
    uint32_t steps = 0;
    while (screenY > 0 && steps < kMaxScrapedRows && isRowWrapContinuation(terminal, screenY)) {
        --screenY;
        ++steps;
    }
    return screenY;
}

} // namespace

bool rowHasSemanticInputInRange(GhosttyTerminal terminal,
                                uint32_t screenY,
                                uint16_t startCol,
                                uint16_t endColExclusive) {
    if (!terminal || startCol >= endColExclusive) return false;
    uint16_t cols = 0;
    if (ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_COLS, &cols) != GHOSTTY_SUCCESS || cols == 0) {
        return false;
    }
    const uint16_t limit = std::min(endColExclusive, cols);
    for (uint16_t col = startCol; col < limit; ++col) {
        const GhosttyPoint pt{.tag = GHOSTTY_POINT_TAG_SCREEN,
                              .value = {.coordinate = {.x = col, .y = screenY}}};
        GhosttyGridRef cellRef{};
        if (ghostty_terminal_grid_ref(terminal, pt, &cellRef) != GHOSTTY_SUCCESS) break;
        GhosttyCell cell{};
        if (ghostty_grid_ref_cell(&cellRef, &cell) != GHOSTTY_SUCCESS) continue;
        GhosttyCellWide wide = GHOSTTY_CELL_WIDE_NARROW;
        if (ghostty_cell_get(cell, GHOSTTY_CELL_DATA_WIDE, &wide) == GHOSTTY_SUCCESS &&
            (wide == GHOSTTY_CELL_WIDE_SPACER_HEAD || wide == GHOSTTY_CELL_WIDE_SPACER_TAIL)) {
            continue;
        }
        GhosttyCellSemanticContent sem = GHOSTTY_CELL_SEMANTIC_OUTPUT;
        if (ghostty_cell_get(cell, GHOSTTY_CELL_DATA_SEMANTIC_CONTENT, &sem) == GHOSTTY_SUCCESS &&
            sem == GHOSTTY_CELL_SEMANTIC_INPUT) {
            return true;
        }
    }
    return false;
}

bool isScreenRowBlank(GhosttyTerminal terminal, uint32_t screenY, uint16_t cols) {
    if (!terminal || cols == 0) {
        return false;
    }
    for (uint16_t col = 0; col < cols; ++col) {
        const GhosttyPoint pt{.tag = GHOSTTY_POINT_TAG_SCREEN,
                              .value = {.coordinate = {.x = col, .y = screenY}}};
        GhosttyGridRef cellRef{};
        if (ghostty_terminal_grid_ref(terminal, pt, &cellRef) != GHOSTTY_SUCCESS) {
            return false;
        }
        GhosttyCell cell{};
        if (ghostty_grid_ref_cell(&cellRef, &cell) != GHOSTTY_SUCCESS) {
            continue;
        }
        bool hasText = false;
        ghostty_cell_get(cell, GHOSTTY_CELL_DATA_HAS_TEXT, &hasText);
        if (!hasText) {
            continue;
        }
        uint32_t cp = 0;
        if (ghostty_cell_get(cell, GHOSTTY_CELL_DATA_CODEPOINT, &cp) == GHOSTTY_SUCCESS) {
            if (cp != 0 && cp != 0x20U) {
                return false;
            }
        } else {
            return false;
        }
    }
    return true;
}

AnchorResolution resolveAnchorForOutputStart(GhosttyTerminal terminal,
                                             GhosttyTrackedGridRef promptStartRef,
                                             GhosttyTrackedGridRef pendingRef,
                                             bool pendingPrefixHadInput) {
    AnchorResolution res;
    uint16_t cols = 0;
    uint16_t curX = 0;
    GhosttyPointCoordinate endCoord{0, 0};
    if (!resolveCursorScreenState(terminal, cols, curX, endCoord)) {
        return res;
    }
    res.cursorEndY = endCoord.y;

    GhosttyPointCoordinate startCoord{0, endCoord.y};
    const bool hasPending =
        pendingRef &&
        ghostty_tracked_grid_ref_point(pendingRef, GHOSTTY_POINT_TAG_SCREEN, &startCoord) == GHOSTTY_SUCCESS;
    res.pendingStartY = startCoord.y;

    if (hasPending) {
        GhosttyPointCoordinate promptStartCoord{0, 0};
        const bool hasPromptStart =
            promptStartRef &&
            ghostty_tracked_grid_ref_point(promptStartRef, GHOSTTY_POINT_TAG_SCREEN, &promptStartCoord) ==
                GHOSTTY_SUCCESS;
        if (hasPromptStart && promptStartCoord.y < startCoord.y) {
            const uint32_t scanStartY = (startCoord.y - promptStartCoord.y > kMaxScrapedRows)
                                            ? (startCoord.y - kMaxScrapedRows)
                                            : promptStartCoord.y;
            for (uint32_t y = scanStartY; y < startCoord.y; ++y) {
                if (rowHasSemanticInputInRange(terminal, y, 0, cols)) {
                    res.anchorCoord = GhosttyPointCoordinate{0, walkUpWrapContinuations(terminal, y)};
                    res.collapsedUpward = true;
                    return res;
                }
            }
        }
        if (startCoord.x > 0 && !pendingPrefixHadInput &&
            rowHasSemanticInputInRange(terminal, startCoord.y, 0, startCoord.x)) {
            res.anchorCoord = GhosttyPointCoordinate{0, walkUpWrapContinuations(terminal, startCoord.y)};
            res.collapsedUpward = true;
            return res;
        }

        const bool collapsedMultiRow = (startCoord.y > endCoord.y);
        const bool collapsedSingleRow =
            (startCoord.y == endCoord.y && curX == 0 && endCoord.y > 0 &&
             isScreenRowBlank(terminal, endCoord.y, cols));
        const bool collapsedWrapCont =
            isRowWrapContinuation(terminal, startCoord.y) && startCoord.y > 0 &&
            rowEndsWithSemanticInput(terminal, startCoord.y - 1, cols);
        if (collapsedMultiRow || collapsedSingleRow || collapsedWrapCont) {
            uint32_t collapsedY = (curX == 0 && endCoord.y > 0) ? (endCoord.y - 1) : endCoord.y;
            collapsedY = walkUpWrapContinuations(terminal, collapsedY);
            res.anchorCoord = GhosttyPointCoordinate{0, collapsedY};
            res.collapsedUpward = true;
            return res;
        }
        res.anchorCoord = startCoord;
        return res;
    }

    uint32_t fallbackY =
        (curX == 0 && endCoord.y > 0 && isScreenRowBlank(terminal, endCoord.y, cols))
            ? (endCoord.y - 1)
            : endCoord.y;
    fallbackY = walkUpWrapContinuations(terminal, fallbackY);
    res.anchorCoord = GhosttyPointCoordinate{0, fallbackY};
    return res;
}

QString scrapeSemanticInputCluster(GhosttyTerminal terminal,
                                   GhosttyTrackedGridRef pendingRef,
                                   const AnchorResolution &resolution,
                                   GhosttyPointCoordinate &anchorOut) {
    uint16_t cols = 0;
    uint16_t curX = 0;
    GhosttyPointCoordinate endCoord{0, 0};
    if (!resolveCursorScreenState(terminal, cols, curX, endCoord)) {
        return {};
    }

    GhosttyPointCoordinate startCoord = resolution.anchorCoord;
    bool useStartCol = false;
    if (!resolution.collapsedUpward && pendingRef &&
        ghostty_tracked_grid_ref_point(pendingRef, GHOSTTY_POINT_TAG_SCREEN, &startCoord) ==
            GHOSTTY_SUCCESS) {
        useStartCol = true;
    }

    anchorOut = startCoord;

    auto scrapeRange = [&](GhosttyPointCoordinate start, uint32_t limitY, bool honorStartX) -> QString {
        QString combined;
        const uint32_t maxY = std::min<uint32_t>(limitY, start.y + kMaxScrapedRows);
        bool prevWrapped = false;
        for (uint32_t y = start.y; y <= maxY; ++y) {
            const uint16_t col0 = (y == start.y && honorStartX) ? start.x : 0;
            bool foundInput = false;
            bool wrapped = false;
            bool isCont = false;
            const QString rowText = scrapeInputRow(terminal, y, col0, cols, foundInput, wrapped, isCont);
            if (y > start.y && !prevWrapped && !isCont && !foundInput) {
                break;
            }
            if (foundInput) {
                if (y > start.y && !prevWrapped && !rowText.isEmpty()) {
                    combined.append(QLatin1Char('\n'));
                }
                combined.append(rowText);
            }
            prevWrapped = wrapped;
            if (combined.size() > kMaxCapturedCommandBytes) {
                break;
            }
        }
        return combined;
    };

    const uint32_t limitY = std::max(startCoord.y, endCoord.y);
    QString raw = scrapeRange(startCoord, limitY, useStartCol);
    if (!useStartCol && !resolution.collapsedUpward && raw.isEmpty() && curX == 0 && endCoord.y > 0 &&
        startCoord.y == endCoord.y) {
        const GhosttyPointCoordinate prevRow{0, endCoord.y - 1};
        raw = scrapeRange(prevRow, prevRow.y, false);
        if (!raw.isEmpty()) {
            anchorOut = prevRow;
        }
    }
    return raw;
}

} // namespace GhosttyUnionWorkspace
