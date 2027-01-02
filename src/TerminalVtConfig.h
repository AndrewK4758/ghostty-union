#pragma once

#include "AppConfig.h"
#include "ThemePalette.h"

#include <QString>
#include <ghostty/vt.h>

namespace GhosttyUnionVtConfig {

struct TerminfoDetection {
    QString name;
    QString dir;
    bool hasGhostty = false;
};

struct AppliedVtLimits {
    qint64 scrollbackMaxBytes = 0;
    int scrollbackMaxLines = 0;
    int kittyImageStorageLimitMb = 0;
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
                    bool *cursorResetEmittedOut = nullptr,
                    AppliedVtLimits *appliedLimits = nullptr);

void handleClipboardWrite(const GhosttyUnionConfig::TerminalConfig &cfg,
                          const GhosttyClipboardWrite *write);

void handleClipboardRead(const GhosttyUnionConfig::TerminalConfig &cfg,
                         const GhosttyClipboardRead *read);

} // namespace GhosttyUnionVtConfig
