#pragma once

#include <QString>

#include <cstdint>
#include <optional>

#include <ghostty/vt.h>

namespace GhosttyUnionWorkspace {

struct AnchorResolution {
    GhosttyPointCoordinate anchorCoord{0, 0};
    bool collapsedUpward = false;
    uint32_t pendingStartY = 0;
    uint32_t cursorEndY = 0;
};

[[nodiscard]] bool isScreenRowBlank(GhosttyTerminal terminal, uint32_t screenY, uint16_t cols);
[[nodiscard]] std::optional<uint64_t> computePromptPrefixHash(GhosttyTerminal terminal,
                                                              GhosttyTrackedGridRef promptStartRef,
                                                              GhosttyTrackedGridRef pendingRef);
[[nodiscard]] AnchorResolution resolveAnchorForOutputStart(
    GhosttyTerminal terminal,
    GhosttyTrackedGridRef promptStartRef,
    GhosttyTrackedGridRef pendingRef,
    std::optional<uint64_t> pendingPromptHash = std::nullopt);
[[nodiscard]] QString scrapeSemanticInputCluster(GhosttyTerminal terminal,
                                                 GhosttyTrackedGridRef pendingRef,
                                                 const AnchorResolution &resolution,
                                                 GhosttyPointCoordinate &anchorOut);

} // namespace GhosttyUnionWorkspace
