#include "CommandTracker.h"

#include "CommandFilter.h"

#include <QTextStream>

#include <algorithm>
#include <utility>
#include <vector>

namespace GhosttyUnionWorkspace {

namespace {

constexpr uint32_t kMaxScrapedRows = 32;

struct ScopedTrackedRef {
    GhosttyTrackedGridRef ref = nullptr;
    ~ScopedTrackedRef() {
        if (ref) {
            ghostty_tracked_grid_ref_free(ref);
        }
    }
    GhosttyTrackedGridRef release() { return std::exchange(ref, nullptr); }
};

void logCaptureDecision(CaptureRejectReason reason) {
    QTextStream(stderr) << "ghostty-union: seam_type=RULE_DIVERGENCE"
                        << " event_name=workspace.capture.decision"
                        << " branch_taken=" << captureRejectReasonToken(reason) << "\n";
}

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

QString scrapeSemanticInputCluster(GhosttyTerminal terminal,
                                   GhosttyTrackedGridRef pendingRef,
                                   GhosttyPointCoordinate &anchorOut) {
    uint16_t cols = 0;
    uint16_t curX = 0;
    uint16_t curY = 0;
    if (ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_COLS, &cols) != GHOSTTY_SUCCESS ||
        cols == 0 ||
        ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_CURSOR_X, &curX) != GHOSTTY_SUCCESS ||
        ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_CURSOR_Y, &curY) != GHOSTTY_SUCCESS) {
        return {};
    }

    const GhosttyPoint curActive{.tag = GHOSTTY_POINT_TAG_ACTIVE,
                                 .value = {.coordinate = {.x = curX, .y = curY}}};
    GhosttyGridRef curRef{};
    GhosttyPointCoordinate endCoord{curX, curY};
    if (ghostty_terminal_grid_ref(terminal, curActive, &curRef) == GHOSTTY_SUCCESS) {
        ghostty_terminal_point_from_grid_ref(terminal, &curRef, GHOSTTY_POINT_TAG_SCREEN, &endCoord);
    }

    GhosttyPointCoordinate startCoord{0, endCoord.y};
    bool hasPending = false;
    if (pendingRef &&
        ghostty_tracked_grid_ref_point(pendingRef, GHOSTTY_POINT_TAG_SCREEN, &startCoord) ==
            GHOSTTY_SUCCESS) {
        hasPending = true;
    }

    anchorOut = startCoord;

    auto scrapeRange = [&](GhosttyPointCoordinate start, uint32_t limitY) -> QString {
        QString combined;
        const uint32_t maxY = std::min<uint32_t>(limitY, start.y + kMaxScrapedRows);
        bool prevWrapped = false;
        for (uint32_t y = start.y; y <= maxY; ++y) {
            const uint16_t col0 = (y == start.y && hasPending) ? start.x : 0;
            bool foundInput = false;
            bool wrapped = false;
            bool isCont = false;
            const QString rowText = scrapeInputRow(terminal, y, col0, cols, foundInput, wrapped, isCont);
            if (y > start.y && !prevWrapped && !isCont && !foundInput) {
                break;
            }
            if (foundInput) {
                if (y > start.y && !prevWrapped && !combined.isEmpty() && !rowText.isEmpty()) {
                    combined.append(QLatin1Char(' '));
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
    QString raw = scrapeRange(startCoord, limitY);
    if (!hasPending && raw.isEmpty() && curX == 0 && endCoord.y > 0) {
        const GhosttyPointCoordinate prevRow{0, endCoord.y - 1};
        raw = scrapeRange(prevRow, prevRow.y);
        if (!raw.isEmpty()) {
            anchorOut = prevRow;
        }
    }
    return raw;
}

} // namespace

CommandTracker::~CommandTracker() {
    clearTrackedRows();
}

void CommandTracker::clearTrackedRows() {
    if (m_pendingInputRef) {
        ghostty_tracked_grid_ref_free(m_pendingInputRef);
        m_pendingInputRef = nullptr;
    }
    m_seenInputStart = false;
    m_hasContinuationPrompt = false;
    for (TrackedEntry &entry : m_trackedRows) {
        if (entry.ref) ghostty_tracked_grid_ref_free(entry.ref);
    }
    m_trackedRows.clear();
}

void CommandTracker::resetSessionTracking() {
    clearTrackedRows();
    m_repeatCounts.clear();
    m_repeatOrder.clear();
    m_dismissedCommands.clear();
    m_dismissedOrder.clear();
}

void CommandTracker::dismissSuggestion(const QString &normalizedCommand) {
    const QString trimmed = normalizedCommand.trimmed();
    if (trimmed.isEmpty() || m_dismissedCommands.contains(trimmed)) return;
    while (static_cast<int>(m_dismissedCommands.size()) >= kMaxRepeatEntries && !m_dismissedOrder.empty()) {
        m_dismissedCommands.remove(m_dismissedOrder.front());
        m_dismissedOrder.pop_front();
    }
    m_dismissedCommands.insert(trimmed);
    m_dismissedOrder.push_back(trimmed);
}

void CommandTracker::pruneDeadRows() {
    while (!m_trackedRows.empty() &&
           (!m_trackedRows.front().ref ||
            !ghostty_tracked_grid_ref_has_value(m_trackedRows.front().ref))) {
        if (m_trackedRows.front().ref) {
            ghostty_tracked_grid_ref_free(m_trackedRows.front().ref);
        }
        m_trackedRows.pop_front();
    }
}

void CommandTracker::onSemanticPrompt(GhosttyTerminal terminal,
                                      const GhosttyTerminalSemanticPrompt *event,
                                      bool isPrimaryScreen,
                                      bool isPosixEchoOffCanonical,
                                      const std::function<bool(const QString &)> &isAlreadySaved,
                                      const std::function<void(const QString &)> &onSuggest) {
    if (!terminal || !event) return;
    if (event->kind == GHOSTTY_SEMANTIC_PROMPT_COMMAND_END) {
        m_seenInputStart = false;
        m_hasContinuationPrompt = false;
        return;
    }
    if (event->kind == GHOSTTY_SEMANTIC_PROMPT_PROMPT_START) {
        if (event->prompt_kind == GHOSTTY_SEMANTIC_PROMPT_PROMPT_PRIMARY) {
            if (m_pendingInputRef) {
                ghostty_tracked_grid_ref_free(m_pendingInputRef);
                m_pendingInputRef = nullptr;
            }
            m_seenInputStart = false;
            m_hasContinuationPrompt = false;
        } else if (m_seenInputStart && event->prompt_kind != GHOSTTY_SEMANTIC_PROMPT_PROMPT_RIGHT) {
            m_hasContinuationPrompt = true;
        }
        return;
    }
    if (event->kind == GHOSTTY_SEMANTIC_PROMPT_INPUT_START) {
        if (m_hasContinuationPrompt) return;
        if (m_pendingInputRef) {
            ghostty_tracked_grid_ref_free(m_pendingInputRef);
            m_pendingInputRef = nullptr;
        }
        if (!isPrimaryScreen) return;
        m_seenInputStart = true;
        uint16_t curX = 0;
        uint16_t curY = 0;
        if (ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_CURSOR_X, &curX) == GHOSTTY_SUCCESS &&
            ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_CURSOR_Y, &curY) == GHOSTTY_SUCCESS) {
            const GhosttyPoint pt{.tag = GHOSTTY_POINT_TAG_ACTIVE,
                                  .value = {.coordinate = {.x = curX, .y = curY}}};
            ghostty_terminal_grid_ref_track(terminal, pt, &m_pendingInputRef);
        }
        return;
    }
    if (event->kind != GHOSTTY_SEMANTIC_PROMPT_OUTPUT_START) return;

    ScopedTrackedRef pending{std::exchange(m_pendingInputRef, nullptr)};
    m_seenInputStart = false;
    if (std::exchange(m_hasContinuationPrompt, false)) {
        logCaptureDecision(CaptureRejectReason::ControlChars);
        return;
    }
    const bool effectiveEchoOff = m_echoOffOverrideForTesting.value_or(isPosixEchoOffCanonical);
    if (!isPrimaryScreen) {
        logCaptureDecision(CaptureRejectReason::AlternateScreen);
        return;
    }
    if (effectiveEchoOff) {
        logCaptureDecision(CaptureRejectReason::EchoOffCanonical);
        return;
    }

    QString rawCommand;
    GhosttyPointCoordinate anchorCoord{0, 0};
    if (event->command.len > 0 && event->command.ptr != nullptr) {
        if (event->command.len > static_cast<size_t>(kMaxCapturedCommandBytes)) {
            logCaptureDecision(CaptureRejectReason::Oversized);
            return;
        }
        rawCommand = QString::fromUtf8(reinterpret_cast<const char *>(event->command.ptr),
                                       static_cast<qsizetype>(event->command.len));
        if (!pending.ref) {
            uint16_t curX = 0;
            uint16_t curY = 0;
            if (ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_CURSOR_X, &curX) == GHOSTTY_SUCCESS &&
                ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_CURSOR_Y, &curY) == GHOSTTY_SUCCESS) {
                const GhosttyPoint curPt{.tag = GHOSTTY_POINT_TAG_ACTIVE,
                                         .value = {.coordinate = {.x = curX, .y = curY}}};
                GhosttyGridRef curRef{};
                if (ghostty_terminal_grid_ref(terminal, curPt, &curRef) == GHOSTTY_SUCCESS) {
                    ghostty_terminal_point_from_grid_ref(terminal, &curRef, GHOSTTY_POINT_TAG_SCREEN, &anchorCoord);
                }
            }
        }
    } else {
        rawCommand = scrapeSemanticInputCluster(terminal, pending.ref, anchorCoord);
    }

    const CommandCaptureResult filtered =
        filterCapturedCommand(rawCommand, isPrimaryScreen, effectiveEchoOff);
    logCaptureDecision(filtered.reason);
    if (!filtered.accepted) {
        return;
    }

    GhosttyTrackedGridRef anchorRef = pending.release();
    if (!anchorRef) {
        const GhosttyPoint anchorPt{.tag = GHOSTTY_POINT_TAG_SCREEN,
                                    .value = {.coordinate = {.x = 0, .y = anchorCoord.y}}};
        ghostty_terminal_grid_ref_track(terminal, anchorPt, &anchorRef);
    }
    if (anchorRef) {
        if (static_cast<int>(m_trackedRows.size()) >= kMaxTrackedCommandRows) {
            if (m_trackedRows.front().ref) {
                ghostty_tracked_grid_ref_free(m_trackedRows.front().ref);
            }
            m_trackedRows.pop_front();
        }
        m_trackedRows.push_back(TrackedEntry{anchorRef, filtered.normalized});
    }

    if (!m_repeatCounts.contains(filtered.normalized)) {
        while (static_cast<int>(m_repeatCounts.size()) >= kMaxRepeatEntries && !m_repeatOrder.empty()) {
            m_repeatCounts.remove(m_repeatOrder.front());
            m_repeatOrder.pop_front();
        }
        m_repeatOrder.push_back(filtered.normalized);
    }
    const int count = ++m_repeatCounts[filtered.normalized];
    if (count == kRepeatSuggestThreshold && !m_dismissedCommands.contains(filtered.normalized) &&
        !(isAlreadySaved && isAlreadySaved(filtered.normalized)) && onSuggest) {
        onSuggest(filtered.normalized);
    }
}

std::optional<TrackedRowMatch> CommandTracker::trackedCommandAtViewportRow(uint16_t viewportRow) {
    pruneDeadRows();
    for (auto it = m_trackedRows.rbegin(); it != m_trackedRows.rend(); ++it) {
        if (!it->ref || !ghostty_tracked_grid_ref_has_value(it->ref)) {
            continue;
        }
        GhosttyPointCoordinate vp{};
        if (ghostty_tracked_grid_ref_point(it->ref, GHOSTTY_POINT_TAG_VIEWPORT, &vp) ==
                GHOSTTY_SUCCESS &&
            vp.y == static_cast<uint32_t>(viewportRow)) {
            return TrackedRowMatch{viewportRow, it->normalizedCommand};
        }
    }
    return std::nullopt;
}

} // namespace GhosttyUnionWorkspace
