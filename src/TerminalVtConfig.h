#pragma once

#include "AppConfig.h"
#include "Theme.h"

#include <QString>
#include <ghostty/vt.h>

namespace GhosttyUnionVtConfig {

struct TerminfoDetection {
    QString name;
    QString dir;
    bool hasGhostty = false;
};

[[nodiscard]] TerminfoDetection detectGhosttyTerminfo();

[[nodiscard]] GhosttyCursorStyle toGhosttyCursorStyle(GhosttyUnionConfig::CursorStyle style);

[[nodiscard]] bool shouldAdvertiseClipboardFeature(const GhosttyUnionConfig::TerminalConfig &cfg);

void applyVtPalette(GhosttyTerminal terminal, const GhosttyUnionTheme::TerminalPalette &pal);

void applyVtOptions(GhosttyTerminal terminal,
                    const GhosttyUnionConfig::TerminalConfig &cfg,
                    const GhosttyUnionConfig::TerminalConfig *prevCfg,
                    void *userdata,
                    GhosttyTerminalClipboardWriteFn writeFn,
                    GhosttyTerminalClipboardReadFn readFn,
                    GhosttyTerminalDesktopNotificationFn notifyFn,
                    bool *cursorResetEmittedOut = nullptr);

void handleClipboardWrite(const GhosttyUnionConfig::TerminalConfig &cfg,
                          const GhosttyClipboardWrite *write);

void handleClipboardRead(const GhosttyUnionConfig::TerminalConfig &cfg,
                         const GhosttyClipboardRead *read);

} // namespace GhosttyUnionVtConfig
