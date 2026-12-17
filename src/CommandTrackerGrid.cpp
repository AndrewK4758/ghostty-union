#include "CommandTrackerGrid.h"

#include "CommandFilter.h"

#include <algorithm>
#include <vector>

namespace GhosttyUnionWorkspace {

namespace {

constexpr uint32_t kMaxScrapedRows = 32;
constexpr uint64_t kFnv1aOffsetBasis = 14695981039346656037ULL;
constexpr uint64_t kFnv1aPrime = 1099511628211ULL;

GhosttyPoint makeScreenPoint(uint16_t x, uint32_t y) {
    return GhosttyPoint{.tag = GHOSTTY_POINT_TAG_SCREEN, .value = {.coordinate = {.x = x, .y = y}}};
}

bool resolveTrackedScreenPoint(GhosttyTrackedGridRef ref, GhosttyPointCoordinate &out) {
    return ref && ghostty_tracked_grid_ref_point(ref, GHOSTTY_POINT_TAG_SCREEN, &out) == GHOSTTY_SUCCESS;
}

bool getCellAt(GhosttyTerminal terminal,
               uint16_t x,
               uint32_t y,
               GhosttyGridRef &refOut,
               GhosttyCell &cellOut) {
    return ghostty_terminal_grid_ref(terminal, makeScreenPoint(x, y), &refOut) == GHOSTTY_SUCCESS &&
           ghostty_grid_ref_cell(&refOut, &cellOut) == GHOSTTY_SUCCESS;
}

void mixFnv1aCodepoint(uint64_t &hash, uint32_t cp) {
    for (int shift = 0; shift < 32; shift += 8) {
        hash ^= static_cast<uint64_t>((cp >> shift) & 0xFFU);
        hash *= kFnv1aPrime;
    }
}

bool isWideSpacer(GhosttyCell cell) {
    GhosttyCellWide wide = GHOSTTY_CELL_WIDE_NARROW;
    return ghostty_cell_get(cell, GHOSTTY_CELL_DATA_WIDE, &wide) == GHOSTTY_SUCCESS &&
           (wide == GHOSTTY_CELL_WIDE_SPACER_HEAD || wide == GHOSTTY_CELL_WIDE_SPACER_TAIL);
}

template <typename Fn>
void visitCellTextCodepoints(const GhosttyGridRef &ref, GhosttyCell cell, Fn &&fn) {
    uint32_t stackBuf[8]{};
    size_t count = 0;
    const GhosttyResult res = ghostty_grid_ref_graphemes(&ref, stackBuf, 8, &count);
    if (res == GHOSTTY_SUCCESS && count > 0) {
        for (size_t i = 0; i < count; ++i) fn(stackBuf[i]);
        return;
    }
    if (res == GHOSTTY_OUT_OF_SPACE && count > 0 && count <= 64) {
        std::vector<uint32_t> heapBuf(count);
        if (ghostty_grid_ref_graphemes(&ref, heapBuf.data(), heapBuf.size(), &count) == GHOSTTY_SUCCESS) {
            for (size_t i = 0; i < count; ++i) fn(heapBuf[i]);
            return;
        }
    }
    uint32_t cp = 0;
    if (ghostty_cell_get(cell, GHOSTTY_CELL_DATA_CODEPOINT, &cp) == GHOSTTY_SUCCESS && cp != 0) fn(cp);
}

bool getRowBool(GhosttyTerminal terminal, uint32_t screenY, GhosttyRowData field) {
    if (!terminal) return false;
    GhosttyGridRef rowRef{};
    GhosttyRow grow{};
    if (ghostty_terminal_grid_ref(terminal, makeScreenPoint(0, screenY), &rowRef) != GHOSTTY_SUCCESS ||
        ghostty_grid_ref_row(&rowRef, &grow) != GHOSTTY_SUCCESS) {
        return false;
    }
    bool value = false;
    ghostty_row_get(grow, field, &value);
    return value;
}

uint32_t walkUpWrapContinuations(GhosttyTerminal terminal, uint32_t screenY) {
    uint32_t steps = 0;
    while (screenY > 0 && steps < kMaxScrapedRows &&
           getRowBool(terminal, screenY, GHOSTTY_ROW_DATA_WRAP_CONTINUATION)) {
        --screenY;
        ++steps;
    }
    return screenY;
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

    GhosttyGridRef rowRef{};
    if (ghostty_terminal_grid_ref(terminal, makeScreenPoint(0, screenY), &rowRef) != GHOSTTY_SUCCESS) {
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
        GhosttyGridRef cellRef{};
        if (ghostty_terminal_grid_ref(terminal, makeScreenPoint(col, screenY), &cellRef) != GHOSTTY_SUCCESS) {
            break;
        }
        GhosttyCell cell{};
        if (ghostty_grid_ref_cell(&cellRef, &cell) != GHOSTTY_SUCCESS) continue;
        GhosttyCellSemanticContent sem = GHOSTTY_CELL_SEMANTIC_OUTPUT;
        if (ghostty_cell_get(cell, GHOSTTY_CELL_DATA_SEMANTIC_CONTENT, &sem) != GHOSTTY_SUCCESS ||
            sem != GHOSTTY_CELL_SEMANTIC_INPUT || isWideSpacer(cell)) {
            continue;
        }
        outFoundInput = true;
        bool hasText = false;
        ghostty_cell_get(cell, GHOSTTY_CELL_DATA_HAS_TEXT, &hasText);
        if (hasText) {
            visitCellTextCodepoints(cellRef, cell, [&](uint32_t cp) {
                rowText.append(QString::fromUcs4(reinterpret_cast<const char32_t *>(&cp), 1));
            });
        } else {
            rowText.append(QLatin1Char(' '));
        }
        if (rowText.size() > kMaxCapturedCommandBytes) break;
    }
    if (!outRowWrapped) {
        while (rowText.endsWith(QLatin1Char(' '))) rowText.chop(1);
    }
    return rowText;
}

bool rowEndsWithSemanticInput(GhosttyTerminal terminal, uint32_t screenY, uint16_t cols) {
    if (!terminal || cols == 0) return false;
    for (int col = static_cast<int>(cols) - 1; col >= 0; --col) {
        GhosttyGridRef cellRef{};
        GhosttyCell cell{};
        if (!getCellAt(terminal, static_cast<uint16_t>(col), screenY, cellRef, cell)) return false;
        if (isWideSpacer(cell)) continue;
        GhosttyCellSemanticContent sem = GHOSTTY_CELL_SEMANTIC_OUTPUT;
        return ghostty_cell_get(cell, GHOSTTY_CELL_DATA_SEMANTIC_CONTENT, &sem) == GHOSTTY_SUCCESS &&
               sem == GHOSTTY_CELL_SEMANTIC_INPUT;
    }
    return false;
}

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
        GhosttyGridRef cellRef{};
        if (ghostty_terminal_grid_ref(terminal, makeScreenPoint(col, screenY), &cellRef) != GHOSTTY_SUCCESS) {
            break;
        }
        GhosttyCell cell{};
        if (ghostty_grid_ref_cell(&cellRef, &cell) != GHOSTTY_SUCCESS || isWideSpacer(cell)) continue;
        GhosttyCellSemanticContent sem = GHOSTTY_CELL_SEMANTIC_OUTPUT;
        if (ghostty_cell_get(cell, GHOSTTY_CELL_DATA_SEMANTIC_CONTENT, &sem) == GHOSTTY_SUCCESS &&
            sem == GHOSTTY_CELL_SEMANTIC_INPUT) {
            return true;
        }
    }
    return false;
}

} // namespace

bool isScreenRowBlank(GhosttyTerminal terminal, uint32_t screenY, uint16_t cols) {
    if (!terminal || cols == 0) return false;
    for (uint16_t col = 0; col < cols; ++col) {
        GhosttyGridRef cellRef{};
        if (ghostty_terminal_grid_ref(terminal, makeScreenPoint(col, screenY), &cellRef) != GHOSTTY_SUCCESS) {
            return false;
        }
        GhosttyCell cell{};
        if (ghostty_grid_ref_cell(&cellRef, &cell) != GHOSTTY_SUCCESS) continue;
        bool hasText = false;
        ghostty_cell_get(cell, GHOSTTY_CELL_DATA_HAS_TEXT, &hasText);
        if (!hasText) continue;
        uint32_t cp = 0;
        if (ghostty_cell_get(cell, GHOSTTY_CELL_DATA_CODEPOINT, &cp) != GHOSTTY_SUCCESS ||
            (cp != 0 && cp != 0x20U)) {
            return false;
        }
    }
    return true;
}

std::optional<uint64_t> computePromptPrefixHash(GhosttyTerminal terminal,
                                                GhosttyTrackedGridRef promptStartRef,
                                                GhosttyTrackedGridRef pendingRef) {
    uint16_t cols = 0;
    GhosttyPointCoordinate pendingCoord{0, 0};
    if (!terminal ||
        ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_COLS, &cols) != GHOSTTY_SUCCESS ||
        cols == 0 || !resolveTrackedScreenPoint(pendingRef, pendingCoord)) {
        return std::nullopt;
    }
    GhosttyPointCoordinate promptStartCoord{0, 0};
    const bool hasPromptStart = resolveTrackedScreenPoint(promptStartRef, promptStartCoord);
    uint32_t baseStartY =
        (hasPromptStart && promptStartCoord.y <= pendingCoord.y) ? promptStartCoord.y : pendingCoord.y;
    baseStartY = walkUpWrapContinuations(terminal, baseStartY);
    const uint32_t scanStartY = (pendingCoord.y - baseStartY > kMaxScrapedRows)
                                    ? (pendingCoord.y - kMaxScrapedRows)
                                    : baseStartY;

    uint64_t hash = kFnv1aOffsetBasis;
    for (uint32_t y = scanStartY; y <= pendingCoord.y; ++y) {
        const uint16_t rowEndCol = (y == pendingCoord.y) ? std::min(pendingCoord.x, cols) : cols;
        for (uint16_t col = 0; col < rowEndCol; ++col) {
            GhosttyGridRef cellRef{};
            GhosttyCell cell{};
            if (!getCellAt(terminal, col, y, cellRef, cell) || isWideSpacer(cell)) continue;
            bool hasText = false;
            ghostty_cell_get(cell, GHOSTTY_CELL_DATA_HAS_TEXT, &hasText);
            if (!hasText) continue;
            visitCellTextCodepoints(cellRef, cell, [&](uint32_t cp) {
                if (cp != 0 && cp != 0x20U) mixFnv1aCodepoint(hash, cp);
            });
        }
        if (y < pendingCoord.y && !getRowBool(terminal, y, GHOSTTY_ROW_DATA_WRAP)) {
            mixFnv1aCodepoint(hash, 0x0AU);
        }
    }
    return hash;
}

AnchorResolution resolveAnchorForOutputStart(GhosttyTerminal terminal,
                                             GhosttyTrackedGridRef promptStartRef,
                                             GhosttyTrackedGridRef pendingRef,
                                             std::optional<uint64_t> pendingPromptHash) {
    AnchorResolution res;
    uint16_t cols = 0;
    uint16_t curX = 0;
    GhosttyPointCoordinate endCoord{0, 0};
    if (!resolveCursorScreenState(terminal, cols, curX, endCoord)) return res;
    res.cursorEndY = endCoord.y;

    GhosttyPointCoordinate startCoord{0, endCoord.y};
    const bool hasPending = resolveTrackedScreenPoint(pendingRef, startCoord);
    res.pendingStartY = startCoord.y;

    if (hasPending) {
        const bool collapsedMultiRow = (startCoord.y > endCoord.y);
        const bool collapsedSingleRow =
            (startCoord.y == endCoord.y && curX == 0 && endCoord.y > 0 &&
             isScreenRowBlank(terminal, endCoord.y, cols));
        const std::optional<uint64_t> currentPromptHash =
            pendingPromptHash.has_value()
                ? computePromptPrefixHash(terminal, promptStartRef, pendingRef)
                : std::nullopt;
        const bool promptContentChanged =
            pendingPromptHash.has_value() &&
            (!currentPromptHash.has_value() || *currentPromptHash != *pendingPromptHash);
        const bool collapsedWrapCont =
            !pendingPromptHash.has_value() &&
            getRowBool(terminal, startCoord.y, GHOSTTY_ROW_DATA_WRAP_CONTINUATION) &&
            startCoord.y > 0 && rowEndsWithSemanticInput(terminal, startCoord.y - 1, cols);
        if (promptContentChanged || collapsedMultiRow || collapsedSingleRow || collapsedWrapCont) {
            GhosttyPointCoordinate promptStartCoord{0, 0};
            const bool hasPromptStart = resolveTrackedScreenPoint(promptStartRef, promptStartCoord);
            uint32_t anchorY = startCoord.y;
            bool resolvedAnchor = false;
            if (hasPromptStart && promptStartCoord.y < startCoord.y) {
                const uint32_t scanStartY = (startCoord.y - promptStartCoord.y > kMaxScrapedRows)
                                                ? (startCoord.y - kMaxScrapedRows)
                                                : promptStartCoord.y;
                for (uint32_t y = scanStartY; y < startCoord.y; ++y) {
                    if (rowHasSemanticInputInRange(terminal, y, 0, cols)) {
                        anchorY = walkUpWrapContinuations(terminal, y);
                        resolvedAnchor = true;
                        break;
                    }
                }
            }
            if (!resolvedAnchor) {
                if (collapsedMultiRow || collapsedSingleRow || collapsedWrapCont) {
                    const uint32_t collapsedY = (curX == 0 && endCoord.y > 0) ? (endCoord.y - 1) : endCoord.y;
                    anchorY = walkUpWrapContinuations(terminal, collapsedY);
                } else {
                    anchorY = walkUpWrapContinuations(terminal, startCoord.y);
                }
            }
            res.anchorCoord = GhosttyPointCoordinate{0, anchorY};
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
    if (!resolveCursorScreenState(terminal, cols, curX, endCoord)) return {};

    GhosttyPointCoordinate startCoord = resolution.anchorCoord;
    const bool useStartCol =
        !resolution.collapsedUpward && resolveTrackedScreenPoint(pendingRef, startCoord);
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
            if (y > start.y && !prevWrapped && !isCont && !foundInput) break;
            if (foundInput) {
                if (y > start.y && !prevWrapped && !rowText.isEmpty()) combined.append(QLatin1Char('\n'));
                combined.append(rowText);
            }
            prevWrapped = wrapped;
            if (combined.size() > kMaxCapturedCommandBytes) break;
        }
        return combined;
    };

    const uint32_t limitY = std::max(startCoord.y, endCoord.y);
    QString raw = scrapeRange(startCoord, limitY, useStartCol);
    if (!useStartCol && !resolution.collapsedUpward && raw.isEmpty() && curX == 0 && endCoord.y > 0 &&
        startCoord.y == endCoord.y) {
        const GhosttyPointCoordinate prevRow{0, endCoord.y - 1};
        raw = scrapeRange(prevRow, prevRow.y, false);
        if (!raw.isEmpty()) anchorOut = prevRow;
    }
    return raw;
}

} // namespace GhosttyUnionWorkspace
