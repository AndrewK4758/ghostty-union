#include "AppConfig.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QTextStream>

#ifdef Q_OS_WIN
#include <string>
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <unistd.h>
#endif

namespace GhosttyUnionConfig {

namespace {

void logCreateFailed(const QString &path, const QString &reason, QString *errorOut) {
    if (errorOut) {
        *errorOut = reason;
    }
    QTextStream(stderr) << "ghostty-union: seam_type=DELTA_AUDIT_GAP event_name=config.starter.create_failed"
                        << " path=" << path << " reason=" << reason << "\n";
}

} // namespace

QByteArray generateStarterConfigTemplate() {
    static constexpr const char kTemplate[] = R"TOML(# Ghostty Union configuration file (config.toml)
#
# Precedence (highest to lowest):
#   CLI flags > GHOSTTY_UNION_* env vars > config.toml > saved UI settings > defaults
#
# Reload changes live with Reload Config (Ctrl+Shift+, on Linux/Windows, Cmd+Shift+, on macOS)
# or enable opt-in automatic reload below.

[config]
# Opt-in debounced file watcher (200ms) for automatic reload on save.
# auto_reload = false

[font]
# family = "FiraCode Nerd Font SemBd"
# size = 10.5                 # 6.0 .. 72.0
# zoom_step = 1.0             # 0.25 .. 8.0
# zoom_min = 6.0              # 4.0 .. 24.0
# zoom_max = 28.0             # 8.0 .. 96.0
# cell_height_adjust = 0      # -4 .. 16 px

[theme]
# Built-in terminal themes: "solar-forge", "ollie"
# Also supports standard Ghostty theme files in ~/.config/ghostty-union/themes/
# name = "solar-forge"

[colors]
# Optional #RRGGBB overrides layered over the active theme.
# background = "#181716"
# foreground = "#e8e2d5"
# cursor = "#ffd300"
# cursor_text = "#121110"
# selection_bg = "#332d22"
# selection_fg = "#ffffff"
#
# Override individual ANSI palette slots (0..15) via [colors.palette] or a 16-color array:
# [colors.palette]
# 0 = "#121110"
# 1 = "#ff5370"

[terminal]
# scrollback_max_bytes = 52428800   # 0 .. 1073741824 (50 MiB)
# scrollback_max_lines = 50000      # 0 .. 1000000
# cursor_style = "block"            # "block" | "bar" | "underline" | "block_hollow"
# cursor_blink = true
# cursor_blink_interval_ms = 530    # 100 .. 5000
# bell = "beep"                     # "beep" | "none"
# clipboard_write = "allow"         # "allow" | "deny" (OSC 52 / OSC 5522)
# clipboard_read = "deny"           # "deny" | "allow" (fail-closed by default)
# clipboard_write_max_bytes = 1048576
# kitty_image_storage_limit_mb = 320
# kitty_image_mediums = ["file", "temp", "shm"]
# desktop_notifications = true
# terminfo = "auto"                 # "auto" or terminfo name (<= 128 ASCII bytes)
# confirm_unsafe_paste = true
# unfocused_split_opacity = 0.88    # 0.10 .. 1.00
# padding_x = 6                     # 0 .. 64 px
# padding_y = 4                     # 0 .. 64 px

[links]
# Custom editor for clickable file links and Open Config.
# Leave empty to use the OS default handler (on Windows, automatically falls back
# to notepad.exe when a file extension such as .toml has no registered app).
# Placeholders: {file} (canonical absolute path), {line}, {column}.
# editor = ""
# args = ["{file}"]
# args_with_line = []
# args_with_line_column = []

[window]
# width = 1220                      # Initial width for new non-restored windows
# height = 780                      # Initial height for new non-restored windows
# confirm_tab_close = true
# confirm_window_close_session = true
# tray_icon = true
# close_to_tray = false
# tray_icon_style = "auto"          # "auto" | "color" | "monochrome"

[session]
# auto_restore = true
# pane_history_retention_hours = 24 # 1 .. 8760
# daemon_enabled = false            # Opt-in persistent session daemon for mobile handoff
# Optional [mobile] table:
#   relay_url = ""                  # wss:// relay URL (GHOSTTY_UNION_RELAY_URL takes precedence)
#   idle_timeout_minutes = 30       # 1 .. 240
#   allow_remote_pane_manage = true # Allow paired phones to create tabs/splits and close exited panes
#   allow_remote_file_open = false  # Allow paired phones to pull local desktop files by tapping terminal links
#   direct_listen = ""              # Optional LAN/WireGuard Noise_IK TCP bind host:port (disabled when empty)
#   direct_advertise = ""           # Optional host:port advertised to newly paired phones as &direct=

[telemetry]
# visible = true
# public_ip = true
# public_ip_interval_sec = 300      # 30 .. 86400
# vpn_interface = ""                # GHOSTTY_UNION_VPN_INTERFACE takes precedence

[shells]
# default_profile = ""              # Overrides saved UI default and profiles.json
# profiles_path = ""                # GHOSTTY_UNION_PROFILES_PATH takes precedence

[updates]
# check_on_startup = true
# min_interval_hours = 0            # 0 = every launch, or 1 .. 720 hours

[keybinds]
# Presets: "auto" | "default" | "gnome" | "kde" | "windows" | "macos"
# preset = "auto"
#
# Use "default" inside an array to add chords alongside preset bindings, or [] / "unbind"
# to pass a chord straight through to terminal programs (vim, tmux, etc.):
# new_tab = ["default", "Ctrl+Alt+T"]
# select_tab_1 = []
# word_erase = "unbind"
# find = "Ctrl+Shift+F"
# command_palette = "Ctrl+Shift+P"
# toggle_broadcast_input = "Ctrl+Shift+I"
#
# Platform-specific overrides (merge order: preset -> [keybinds] -> OS -> active Linux DE):
# [keybinds.linux]
# [keybinds.gnome]
# [keybinds.kde]
# [keybinds.windows]
# [keybinds.macos]
#
# Optional host OS shortcut notes (Ghostty Union never modifies OS shortcut databases):
# - Ubuntu/Fedora GNOME: "gnome" preset avoids Mutter Ctrl+Alt+Arrows and IBus Ctrl+Shift+E.
#   If you prefer Ctrl+Alt+Arrows on GNOME, you can manually unbind GNOME workspace switches:
#     gsettings set org.gnome.desktop.wm.keybindings switch-to-workspace-left "[]"
#     gsettings set org.gnome.desktop.wm.keybindings switch-to-workspace-right "[]"
# - Windows 10/11: "windows" preset avoids Alt+Shift+Arrows (IME) and Ctrl+Alt+Arrows (display).
# - macOS: "macos" preset uses Cmd for app shortcuts while physical Ctrl goes directly to the PTY.
)TOML";
    return QByteArray(kTemplate);
}

StarterCreateResult ensureStarterConfigExists(const QString &configPath, QString *errorOut) {
    if (errorOut) {
        errorOut->clear();
    }
    const QString trimmed = configPath.trimmed();
    if (trimmed.isEmpty()) {
        logCreateFailed(configPath, QStringLiteral("empty config path"), errorOut);
        return StarterCreateResult::Failed;
    }

    const QFileInfo fi(trimmed);
    if (fi.exists() || fi.isSymLink()) {
        return StarterCreateResult::AlreadyExists;
    }

    const QDir parentDir = fi.dir();
    if (!parentDir.exists() && !parentDir.mkpath(QStringLiteral("."))) {
        logCreateFailed(trimmed, QStringLiteral("failed to create config directory"), errorOut);
        return StarterCreateResult::Failed;
    }

    const QByteArray body = generateStarterConfigTemplate();
    QString tmpPath;
    {
        QTemporaryFile tmp(parentDir.filePath(QStringLiteral(".config.toml.XXXXXX.tmp")));
        if (!tmp.open()) {
            logCreateFailed(trimmed, tmp.errorString(), errorOut);
            return StarterCreateResult::Failed;
        }
        tmpPath = tmp.fileName();
        if (tmp.write(body) != body.size() || !tmp.flush()) {
            const QString err = tmp.errorString();
            logCreateFailed(trimmed, err, errorOut);
            return StarterCreateResult::Failed;
        }
#ifndef Q_OS_WIN
        tmp.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        (void)::fsync(tmp.handle());
#endif
        tmp.setAutoRemove(false);
        // Let ~QTemporaryFile() run at block exit so Qt closes the underlying Win32
        // handle (QTemporaryFile::close() alone keeps it open and triggers ERROR_SHARING_VIOLATION).
    }

#ifdef Q_OS_WIN
    const std::wstring srcW = QDir::toNativeSeparators(tmpPath).toStdWString();
    const std::wstring dstW = QDir::toNativeSeparators(trimmed).toStdWString();
    DWORD winErr = ERROR_SUCCESS;
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (::MoveFileExW(srcW.c_str(), dstW.c_str(), 0) != 0) {
            return StarterCreateResult::Created;
        }
        winErr = ::GetLastError();
        if (winErr == ERROR_ALREADY_EXISTS || winErr == ERROR_FILE_EXISTS) {
            QFile::remove(tmpPath);
            return StarterCreateResult::AlreadyExists;
        }
        if ((winErr == ERROR_SHARING_VIOLATION || winErr == ERROR_ACCESS_DENIED) && attempt < 4) {
            ::Sleep(25);
            continue;
        }
        break;
    }
    QFile::remove(tmpPath);
    logCreateFailed(trimmed, QStringLiteral("MoveFileExW failed (%1)").arg(winErr), errorOut);
    return StarterCreateResult::Failed;
#else
    const QByteArray srcEnc = QFile::encodeName(tmpPath);
    const QByteArray dstEnc = QFile::encodeName(trimmed);
    if (::link(srcEnc.constData(), dstEnc.constData()) == 0) {
        ::unlink(srcEnc.constData());
        return StarterCreateResult::Created;
    }
    const int errNo = errno;
    ::unlink(srcEnc.constData());
    if (errNo == EEXIST) {
        return StarterCreateResult::AlreadyExists;
    }
    if (errNo == EPERM || errNo == ENOTSUP || errNo == EOPNOTSUPP || errNo == EXDEV) {
        QFile out(trimmed);
        if (!out.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            if (QFileInfo::exists(trimmed) || QFileInfo(trimmed).isSymLink()) {
                return StarterCreateResult::AlreadyExists;
            }
            logCreateFailed(trimmed, out.errorString(), errorOut);
            return StarterCreateResult::Failed;
        }
        out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        if (out.write(body) != body.size() || !out.flush()) {
            const QString err = out.errorString();
            out.close();
            QFile::remove(trimmed);
            logCreateFailed(trimmed, err, errorOut);
            return StarterCreateResult::Failed;
        }
        out.close();
        return StarterCreateResult::Created;
    }
    logCreateFailed(trimmed, QString::fromLocal8Bit(std::strerror(errNo)), errorOut);
    return StarterCreateResult::Failed;
#endif
}

} // namespace GhosttyUnionConfig
