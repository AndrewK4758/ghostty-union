#pragma once

#include <QHash>
#include <QSet>
#include <QString>

#include <cstdint>
#include <deque>
#include <functional>
#include <optional>

#include <ghostty/vt.h>

namespace GhosttyUnionWorkspace {

struct TrackedRowMatch {
    uint16_t viewportRow = 0;
    QString normalizedCommand;
};

class CommandTracker final {
public:
    static constexpr int kMaxTrackedCommandRows = 256;
    static constexpr int kMaxRepeatEntries = 512;
    static constexpr int kRepeatSuggestThreshold = 3;

    CommandTracker() = default;
    ~CommandTracker();

    CommandTracker(const CommandTracker &) = delete;
    CommandTracker &operator=(const CommandTracker &) = delete;

    void onSemanticPrompt(GhosttyTerminal terminal,
                          const GhosttyTerminalSemanticPrompt *event,
                          bool isPrimaryScreen,
                          bool isPosixEchoOffCanonical,
                          const std::function<bool(const QString &)> &isAlreadySaved,
                          const std::function<void(const QString &)> &onSuggest);

    [[nodiscard]] std::optional<TrackedRowMatch> trackedCommandAtViewportRow(uint16_t viewportRow);

    void dismissSuggestion(const QString &normalizedCommand);
    void clearTrackedRows();
    void resetSessionTracking();

    void setEchoOffOverrideForTesting(std::optional<bool> overrideEchoOff) {
        m_echoOffOverrideForTesting = overrideEchoOff;
    }
    [[nodiscard]] std::optional<bool> echoOffOverrideForTesting() const {
        return m_echoOffOverrideForTesting;
    }

    [[nodiscard]] int trackedRowCount() const { return static_cast<int>(m_trackedRows.size()); }
    [[nodiscard]] int repeatEntryCount() const { return static_cast<int>(m_repeatCounts.size()); }
    [[nodiscard]] int repeatCountFor(const QString &normalizedCommand) const {
        return m_repeatCounts.value(normalizedCommand, 0);
    }
    [[nodiscard]] QString lastTrackedCommand() const { return m_lastTrackedCommand; }

private:
    struct TrackedEntry {
        GhosttyTrackedGridRef ref = nullptr;
        QString normalizedCommand;
    };

    void pruneDeadRows();

    std::deque<TrackedEntry> m_trackedRows;
    GhosttyTrackedGridRef m_promptStartRef = nullptr;
    GhosttyTrackedGridRef m_pendingInputRef = nullptr;
    std::optional<uint64_t> m_pendingPromptHash;
    bool m_seenInputStart = false;
    bool m_hasContinuationPrompt = false;
    bool m_outputActive = false;
    QString m_lastTrackedCommand;
    QHash<QString, int> m_repeatCounts;
    std::deque<QString> m_repeatOrder;
    QSet<QString> m_dismissedCommands;
    std::deque<QString> m_dismissedOrder;
    std::optional<bool> m_echoOffOverrideForTesting;
};

} // namespace GhosttyUnionWorkspace
