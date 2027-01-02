#include "TerminalVtConfig.h"

#include <QGuiApplication>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QTextStream>

#include <cstring>
#include <vector>

namespace GhosttyUnionVtConfig {

namespace {

void logUnsupportedOpt(const char *optName, GhosttyResult rc) {
    if (rc == GHOSTTY_SUCCESS) {
        return;
    }
    QTextStream(stderr) << "ghostty-union: terminal option " << optName
                        << " returned non-fatal status " << static_cast<int>(rc) << "\n";
}

QClipboard::Mode toQtClipboardMode(GhosttyClipboardLocation location) {
    if (location == GHOSTTY_CLIPBOARD_LOCATION_SELECTION
        || location == GHOSTTY_CLIPBOARD_LOCATION_PRIMARY) {
        return QClipboard::Selection;
    }
    return QClipboard::Clipboard;
}

} // namespace

TerminfoDetection detectGhosttyTerminfo() {
    if (QFileInfo::exists(QStringLiteral("/usr/share/terminfo/x/xterm-ghostty"))) {
        return {QStringLiteral("xterm-ghostty"), QStringLiteral("/usr/share/terminfo"), true};
    }
    if (QFileInfo::exists(QStringLiteral("/Applications/Ghostty.app/Contents/Resources/terminfo/78/xterm-ghostty"))) {
        return {QStringLiteral("xterm-ghostty"),
                QStringLiteral("/Applications/Ghostty.app/Contents/Resources/terminfo"),
                true};
    }
    return {QStringLiteral("xterm-256color"), {}, false};
}

GhosttyCursorStyle toGhosttyCursorStyle(GhosttyUnionConfig::CursorStyle style) {
    using CS = GhosttyUnionConfig::CursorStyle;
    switch (style) {
    case CS::Block:       return GHOSTTY_CURSOR_STYLE_BLOCK;
    case CS::Bar:         return GHOSTTY_CURSOR_STYLE_BAR;
    case CS::Underline:   return GHOSTTY_CURSOR_STYLE_UNDERLINE;
    case CS::BlockHollow: return GHOSTTY_CURSOR_STYLE_BLOCK_HOLLOW;
    }
    return GHOSTTY_CURSOR_STYLE_BLOCK;
}

bool shouldAdvertiseClipboardFeature(const GhosttyUnionConfig::TerminalConfig &cfg) {
    using CP = GhosttyUnionConfig::ClipboardPolicy;
    return cfg.clipboardWrite != CP::Deny || cfg.clipboardRead != CP::Deny;
}

void applyVtPalette(GhosttyTerminal terminal, const GhosttyUnionTheme::TerminalPalette &pal) {
    if (!terminal) {
        return;
    }
    const GhosttyColorRgb bg = pal.background;
    const GhosttyColorRgb fg = pal.foreground;
    const GhosttyColorRgb cur = pal.cursor;
    ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_COLOR_BACKGROUND, &bg);
    ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_COLOR_FOREGROUND, &fg);
    ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_COLOR_CURSOR, &cur);

    GhosttyColorRgb palette[256];
    ghostty_color_palette_default(palette);
    for (size_t i = 0; i < pal.ansi16.size(); ++i) {
        palette[i] = pal.ansi16[i];
    }
    ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_COLOR_PALETTE, palette);
}

void applyVtOptions(GhosttyTerminal terminal,
                    const GhosttyUnionConfig::TerminalConfig &cfg,
                    const GhosttyUnionConfig::TerminalConfig *prevCfg,
                    void * /*userdata*/,
                    GhosttyTerminalClipboardWriteFn writeFn,
                    GhosttyTerminalClipboardReadFn readFn,
                    GhosttyTerminalDesktopNotificationFn notifyFn,
                    bool *cursorResetEmittedOut,
                    AppliedVtLimits *appliedLimits) {
    if (cursorResetEmittedOut) {
        *cursorResetEmittedOut = false;
    }
    if (!terminal) {
        return;
    }

    const bool isInitial = (prevCfg == nullptr);

    // Scrollback & Kitty storage limits: apply unconditionally at creation; on live reload,
    // apply increases above the pane's applied high-water mark immediately and defer lowered limits.
    const qint64 curMaxBytes = appliedLimits ? appliedLimits->scrollbackMaxBytes
                                             : (prevCfg ? prevCfg->scrollbackMaxBytes : 0);
    if (isInitial || cfg.scrollbackMaxBytes > curMaxBytes) {
        const auto maxBytes = static_cast<size_t>(std::max<qint64>(0, cfg.scrollbackMaxBytes));
        logUnsupportedOpt("SCROLLBACK_MAX_BYTES",
                          ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_SCROLLBACK_MAX_BYTES, &maxBytes));
        if (appliedLimits) {
            appliedLimits->scrollbackMaxBytes = cfg.scrollbackMaxBytes;
        }
    }
    const int curMaxLines = appliedLimits ? appliedLimits->scrollbackMaxLines
                                          : (prevCfg ? prevCfg->scrollbackMaxLines : 0);
    if (isInitial || cfg.scrollbackMaxLines > curMaxLines) {
        const auto maxLines = static_cast<size_t>(std::max(0, cfg.scrollbackMaxLines));
        logUnsupportedOpt("SCROLLBACK_MAX_LINES",
                          ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_SCROLLBACK_MAX_LINES, &maxLines));
        if (appliedLimits) {
            appliedLimits->scrollbackMaxLines = cfg.scrollbackMaxLines;
        }
    }
    const int curKittyMb = appliedLimits ? appliedLimits->kittyImageStorageLimitMb
                                         : (prevCfg ? prevCfg->kittyImageStorageLimitMb : 0);
    if (isInitial || cfg.kittyImageStorageLimitMb > curKittyMb) {
        const uint64_t limitBytes = static_cast<uint64_t>(std::max(0, cfg.kittyImageStorageLimitMb)) * 1000000ULL;
        logUnsupportedOpt("KITTY_IMAGE_STORAGE_LIMIT",
                          ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_KITTY_IMAGE_STORAGE_LIMIT, &limitBytes));
        if (appliedLimits) {
            appliedLimits->kittyImageStorageLimitMb = cfg.kittyImageStorageLimitMb;
        }
    }

    // Kitty image external mediums
    const bool enableFile = cfg.kittyImageMediumFile;
    logUnsupportedOpt("KITTY_IMAGE_MEDIUM_FILE",
                      ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_KITTY_IMAGE_MEDIUM_FILE, &enableFile));

    const QByteArray tempDirBytes = QDir::tempPath().toUtf8();
    if (cfg.kittyImageMediumTemp && !tempDirBytes.isEmpty()) {
        const GhosttyString tempDirStr{
            reinterpret_cast<const uint8_t *>(tempDirBytes.constData()),
            static_cast<size_t>(tempDirBytes.size()),
        };
        logUnsupportedOpt("KITTY_IMAGE_MEDIUM_TEMP_FILE",
                          ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_KITTY_IMAGE_MEDIUM_TEMP_FILE, &tempDirStr));
    } else {
        logUnsupportedOpt("KITTY_IMAGE_MEDIUM_TEMP_FILE",
                          ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_KITTY_IMAGE_MEDIUM_TEMP_FILE, nullptr));
    }

#ifndef Q_OS_WIN
    const bool enableShm = cfg.kittyImageMediumShm;
    logUnsupportedOpt("KITTY_IMAGE_MEDIUM_SHARED_MEM",
                      ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_KITTY_IMAGE_MEDIUM_SHARED_MEM, &enableShm));
#endif

    // Clipboard policy callbacks and OSC 5522 max-byte limit
    using CP = GhosttyUnionConfig::ClipboardPolicy;
    const void *writeCb = (cfg.clipboardWrite == CP::Allow) ? reinterpret_cast<const void *>(writeFn) : nullptr;
    const void *readCb = (cfg.clipboardRead == CP::Allow) ? reinterpret_cast<const void *>(readFn) : nullptr;
    ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_CLIPBOARD_WRITE, writeCb);
    ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_CLIPBOARD_READ, readCb);

    const auto clipCap = static_cast<size_t>(std::max<qint64>(0, cfg.clipboardWriteMaxBytes));
    logUnsupportedOpt("CLIPBOARD_WRITE_MAX_BYTES",
                      ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_CLIPBOARD_WRITE_MAX_BYTES, &clipCap));

    // Desktop notifications
    const void *notifyCb = cfg.desktopNotifications ? reinterpret_cast<const void *>(notifyFn) : nullptr;
    ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_DESKTOP_NOTIFICATION, notifyCb);

    // Terminfo TN query response
    const QString effectiveTerminfo =
        (cfg.terminfo.trimmed().isEmpty() || cfg.terminfo.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0)
            ? detectGhosttyTerminfo().name
            : cfg.terminfo.trimmed();
    const QByteArray tiBytes = effectiveTerminfo.toUtf8();
    if (!tiBytes.isEmpty() && tiBytes.size() <= 128) {
        const GhosttyString tiStr{
            reinterpret_cast<const uint8_t *>(tiBytes.constData()),
            static_cast<size_t>(tiBytes.size()),
        };
        logUnsupportedOpt("TERMINFO_NAME",
                          ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_TERMINFO_NAME, &tiStr));
    }

    // Default cursor style & blink mode
    const GhosttyCursorStyle targetStyle = toGhosttyCursorStyle(cfg.cursorStyle);
    logUnsupportedOpt("DEFAULT_CURSOR_STYLE",
                      ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_DEFAULT_CURSOR_STYLE, &targetStyle));

    const bool blink = cfg.cursorBlink;
    logUnsupportedOpt("DEFAULT_CURSOR_BLINK",
                      ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_DEFAULT_CURSOR_BLINK, &blink));

    GhosttyTerminalScreen activeScreen = GHOSTTY_TERMINAL_SCREEN_PRIMARY;
    const bool gotActiveScreen =
        (ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &activeScreen) == GHOSTTY_SUCCESS);

    const bool blinkNeedsApply =
        isInitial || (prevCfg->cursorBlink != cfg.cursorBlink && gotActiveScreen
                      && activeScreen == GHOSTTY_TERMINAL_SCREEN_PRIMARY);
    if (blinkNeedsApply) {
        const GhosttyTerminalModeConfig blinkModeCfg{
            .mode = GHOSTTY_MODE_CURSOR_BLINKING,
            .value = blink,
        };
        const GhosttyResult blinkModeRc =
            ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_MODE_DEFAULT, &blinkModeCfg);
        if (blinkModeRc != GHOSTTY_SUCCESS) {
            logUnsupportedOpt("MODE(CURSOR_BLINKING)",
                              ghostty_terminal_set(terminal, GHOSTTY_TERMINAL_OPT_MODE, &blinkModeCfg));
        }
    }

    // Emit DECSCUSR reset (CSI 0 q) on primary-screen panes only when cursor_style changes or starts non-block,
    // leaving alternate-screen full-screen TUI cursors untouched.
    const bool styleNeedsApply =
        (isInitial && cfg.cursorStyle != GhosttyUnionConfig::CursorStyle::Block)
        || (!isInitial && prevCfg->cursorStyle != cfg.cursorStyle);
    if (styleNeedsApply && gotActiveScreen && activeScreen == GHOSTTY_TERMINAL_SCREEN_PRIMARY) {
        static constexpr uint8_t kCsiResetCursor[] = {'\x1b', '[', '0', ' ', 'q'};
        ghostty_terminal_vt_write(terminal, kCsiResetCursor, sizeof(kCsiResetCursor));
        if (cursorResetEmittedOut) {
            *cursorResetEmittedOut = true;
        }
    }
}

void handleClipboardWrite(const GhosttyUnionConfig::TerminalConfig &cfg,
                          const GhosttyClipboardWrite *write) {
    if (!write) {
        return;
    }
    GhosttyClipboardWriteReply reply = GHOSTTY_INIT_SIZED(GhosttyClipboardWriteReply);
    reply.result = GHOSTTY_CLIPBOARD_WRITE_RESULT_UNSUPPORTED;

    if (cfg.clipboardWrite == GhosttyUnionConfig::ClipboardPolicy::Deny) {
        reply.result = GHOSTTY_CLIPBOARD_WRITE_RESULT_DENIED;
        QTextStream(stderr) << "ghostty-union: seam_type=BOUNDARY_FAULT event_name=terminal.clipboard.write_denied"
                            << " reason=policy_deny\n";
        if (write->reply) {
            write->reply(write, &reply);
        }
        return;
    }

    const auto maxBytes = static_cast<size_t>(std::max<qint64>(0, cfg.clipboardWriteMaxBytes));
    size_t totalBytes = 0;
    for (size_t i = 0; i < write->contents_len; ++i) {
        if (write->contents[i].data.len > maxBytes || totalBytes > maxBytes - write->contents[i].data.len) {
            reply.result = GHOSTTY_CLIPBOARD_WRITE_RESULT_DENIED;
            QTextStream(stderr) << "ghostty-union: seam_type=BOUNDARY_FAULT event_name=terminal.clipboard.write_denied"
                                << " reason=oversize bytes=" << write->contents[i].data.len
                                << " cap=" << maxBytes << "\n";
            if (write->reply) {
                write->reply(write, &reply);
            }
            return;
        }
        totalBytes += write->contents[i].data.len;
    }

    if (QClipboard *cb = QGuiApplication::clipboard()) {
        const QClipboard::Mode mode = toQtClipboardMode(write->location);
        if (write->contents_len == 0) {
            cb->clear(mode);
            reply.result = GHOSTTY_CLIPBOARD_WRITE_RESULT_SUCCESS;
        } else {
            for (size_t i = 0; i < write->contents_len; ++i) {
                const QByteArray mime = QByteArray::fromRawData(
                    reinterpret_cast<const char *>(write->contents[i].mime.ptr),
                    static_cast<qsizetype>(write->contents[i].mime.len));
                if (mime.startsWith("text/")) {
                    const QString text = QString::fromUtf8(
                        reinterpret_cast<const char *>(write->contents[i].data.ptr),
                        static_cast<qsizetype>(write->contents[i].data.len));
                    cb->setText(text, mode);
                    reply.result = GHOSTTY_CLIPBOARD_WRITE_RESULT_SUCCESS;
                    break;
                }
            }
        }
    }
    if (write->reply) {
        write->reply(write, &reply);
    }
}

void handleClipboardRead(const GhosttyUnionConfig::TerminalConfig &cfg,
                         const GhosttyClipboardRead *read) {
    if (!read || !read->reply) {
        return;
    }
    GhosttyClipboardReadReply reply = GHOSTTY_INIT_SIZED(GhosttyClipboardReadReply);
    if (cfg.clipboardRead != GhosttyUnionConfig::ClipboardPolicy::Allow) {
        reply.result = GHOSTTY_CLIPBOARD_READ_RESULT_DENIED;
        read->reply(read, &reply);
        return;
    }

    QClipboard *cb = QGuiApplication::clipboard();
    if (!cb) {
        reply.result = GHOSTTY_CLIPBOARD_READ_RESULT_UNSUPPORTED;
        read->reply(read, &reply);
        return;
    }

    const QByteArray textUtf8 = cb->text(toQtClipboardMode(read->location)).toUtf8();
    static constexpr const char kTextPlain[] = "text/plain";
    const GhosttyString plainMime{
        reinterpret_cast<const uint8_t *>(kTextPlain),
        sizeof(kTextPlain) - 1,
    };
    const GhosttyString textData{
        reinterpret_cast<const uint8_t *>(textUtf8.constData()),
        static_cast<size_t>(textUtf8.size()),
    };

    std::vector<GhosttyClipboardContent> contents;
    if (read->mimes_len == 0) {
        contents.push_back(GhosttyClipboardContent{plainMime, textData});
    } else {
        for (size_t i = 0; i < read->mimes_len; ++i) {
            const QByteArray reqMime = QByteArray::fromRawData(
                reinterpret_cast<const char *>(read->mimes[i].ptr),
                static_cast<qsizetype>(read->mimes[i].len));
            if (reqMime == "text/plain" || reqMime.startsWith("text/plain;")) {
                contents.push_back(GhosttyClipboardContent{read->mimes[i], textData});
            }
        }
    }

    reply.result = GHOSTTY_CLIPBOARD_READ_RESULT_SUCCESS;
    reply.contents = contents.empty() ? nullptr : contents.data();
    reply.contents_len = contents.size();
    if (read->list) {
        reply.available = &plainMime;
        reply.available_len = 1;
    }
    read->reply(read, &reply);
}

} // namespace GhosttyUnionVtConfig
