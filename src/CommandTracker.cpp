#include "CommandTracker.h"

#include "CommandFilter.h"
#include "CommandTrackerGrid.h"

#include <QTextStream>

#include <utility>

namespace GhosttyUnionWorkspace {

namespace {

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

void logReanchorApplied(const AnchorResolution &resolution) {
    QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION"
                        << " event_name=workspace.capture.reanchor_applied"
                        << " pending_y=" << resolution.pendingStartY
                        << " cursor_y=" << resolution.cursorEndY
                        << " anchor_y=" << resolution.anchorCoord.y << "\n";
}

} // namespace

CommandTracker::~CommandTracker() {
    clearTrackedRows();
}

void CommandTracker::clearTrackedRows() {
    if (m_promptStartRef) {
        ghostty_tracked_grid_ref_free(m_promptStartRef);
        m_promptStartRef = nullptr;
    }
    if (m_pendingInputRef) {
        ghostty_tracked_grid_ref_free(m_pendingInputRef);
        m_pendingInputRef = nullptr;
    }
    m_pendingPrefixHadInput = false;
    m_seenInputStart = false;
    m_hasContinuationPrompt = false;
    m_outputActive = false;
    for (TrackedEntry &entry : m_trackedRows) {
        if (entry.ref) ghostty_tracked_grid_ref_free(entry.ref);
    }
    m_trackedRows.clear();
}

void CommandTracker::resetSessionTracking() {
    clearTrackedRows();
    m_lastTrackedCommand.clear();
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
        if (m_promptStartRef) {
            ghostty_tracked_grid_ref_free(m_promptStartRef);
            m_promptStartRef = nullptr;
        }
        m_pendingPrefixHadInput = false;
        m_seenInputStart = false;
        m_hasContinuationPrompt = false;
        m_outputActive = false;
        return;
    }
    if (event->kind == GHOSTTY_SEMANTIC_PROMPT_PROMPT_START) {
        if (event->prompt_kind == GHOSTTY_SEMANTIC_PROMPT_PROMPT_PRIMARY) {
            if (m_promptStartRef) {
                ghostty_tracked_grid_ref_free(m_promptStartRef);
                m_promptStartRef = nullptr;
            }
            if (m_pendingInputRef) {
                ghostty_tracked_grid_ref_free(m_pendingInputRef);
                m_pendingInputRef = nullptr;
            }
            m_pendingPrefixHadInput = false;
            m_seenInputStart = false;
            m_hasContinuationPrompt = false;
            m_outputActive = false;
            if (isPrimaryScreen) {
                uint16_t curX = 0;
                uint16_t curY = 0;
                if (ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_CURSOR_X, &curX) == GHOSTTY_SUCCESS &&
                    ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_CURSOR_Y, &curY) == GHOSTTY_SUCCESS) {
                    const GhosttyPoint pt{.tag = GHOSTTY_POINT_TAG_ACTIVE,
                                          .value = {.coordinate = {.x = curX, .y = curY}}};
                    ghostty_terminal_grid_ref_track(terminal, pt, &m_promptStartRef);
                }
            }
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
        m_pendingPrefixHadInput = false;
        m_outputActive = false;
        if (!isPrimaryScreen) return;
        m_seenInputStart = true;
        uint16_t curX = 0;
        uint16_t curY = 0;
        if (ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_CURSOR_X, &curX) == GHOSTTY_SUCCESS &&
            ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_CURSOR_Y, &curY) == GHOSTTY_SUCCESS) {
            const GhosttyPoint pt{.tag = GHOSTTY_POINT_TAG_ACTIVE,
                                  .value = {.coordinate = {.x = curX, .y = curY}}};
            if (ghostty_terminal_grid_ref_track(terminal, pt, &m_pendingInputRef) == GHOSTTY_SUCCESS &&
                m_pendingInputRef) {
                GhosttyPointCoordinate initCoord{0, 0};
                if (ghostty_tracked_grid_ref_point(m_pendingInputRef, GHOSTTY_POINT_TAG_SCREEN, &initCoord) ==
                        GHOSTTY_SUCCESS &&
                    initCoord.x > 0) {
                    m_pendingPrefixHadInput = rowHasSemanticInputInRange(terminal, initCoord.y, 0, initCoord.x);
                }
            }
        }
        return;
    }
    if (event->kind != GHOSTTY_SEMANTIC_PROMPT_OUTPUT_START) return;

    ScopedTrackedRef promptStart{std::exchange(m_promptStartRef, nullptr)};
    ScopedTrackedRef pending{std::exchange(m_pendingInputRef, nullptr)};
    const bool pendingPrefixHadInput = std::exchange(m_pendingPrefixHadInput, false);
    m_seenInputStart = false;
    if (m_outputActive) {
        m_hasContinuationPrompt = false;
        logCaptureDecision(CaptureRejectReason::DuplicateOutputStart);
        return;
    }
    m_outputActive = true;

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

    const AnchorResolution resolution =
        resolveAnchorForOutputStart(terminal, promptStart.ref, pending.ref, pendingPrefixHadInput);
    GhosttyPointCoordinate anchorCoord = resolution.anchorCoord;
    QString rawCommand;
    if (event->command.len > 0 && event->command.ptr != nullptr) {
        if (event->command.len > static_cast<size_t>(kMaxCapturedCommandBytes)) {
            logCaptureDecision(CaptureRejectReason::Oversized);
            return;
        }
        rawCommand = QString::fromUtf8(reinterpret_cast<const char *>(event->command.ptr),
                                       static_cast<qsizetype>(event->command.len));
    } else if (!resolution.collapsedUpward) {
        rawCommand = scrapeSemanticInputCluster(terminal, pending.ref, resolution, anchorCoord);
    }

    const CommandCaptureResult filtered =
        filterCapturedCommand(rawCommand, isPrimaryScreen, effectiveEchoOff);
    logCaptureDecision(filtered.reason);
    if (!filtered.accepted) {
        return;
    }

    GhosttyTrackedGridRef anchorRef = nullptr;
    if (!resolution.collapsedUpward && pending.ref &&
        ghostty_tracked_grid_ref_has_value(pending.ref)) {
        anchorRef = pending.release();
    } else {
        if (resolution.collapsedUpward) {
            logReanchorApplied(resolution);
        }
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

    m_lastTrackedCommand = filtered.normalized;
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
