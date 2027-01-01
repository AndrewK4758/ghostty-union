#include "AppConfig.h"
#include "AppConfigMobileParser.h"
#include "AppConfigMobileToml.h"
#include "GhosttyThemeLoader.h"

#include <QSet>
#include <QTextStream>
#include <toml.hpp>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string_view>
#include <utility>

namespace GhosttyUnionConfig::Detail {

namespace {

struct ParseCtx {
    const QString &path;
    QList<ConfigDiagnostic> &diags;

    void warn(const QString &code, const QString &msg, const toml::node &n) const {
        emitFieldWarning(diags, path, code, msg,
                         static_cast<int>(n.source().begin.line),
                         static_cast<int>(n.source().begin.column));
    }
    void invalid(const QString &msg, const toml::node &n) const {
        warn(QStringLiteral("config.field.invalid"), msg, n);
    }
};

QString toQStr(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

void warnUnknown(const ParseCtx &ctx, const toml::table &tbl, const QString &sec,
                 std::initializer_list<const char *> allowed) {
    QSet<QString> ok;
    for (const char *k : allowed) ok.insert(QLatin1String(k));
    for (const auto &[k, v] : tbl) {
        const QString key = toQStr(k.str());
        if (!ok.contains(key)) {
            const QString qual = sec.isEmpty() ? key : (sec + QLatin1Char('.') + key);
            ctx.warn(QStringLiteral("config.key.unknown"),
                     QStringLiteral("Unknown configuration key '%1'").arg(qual), v);
        }
    }
}

void readBool(const ParseCtx &ctx, const toml::table &tbl, const char *key, bool &out, const char *sec) {
    if (const toml::node *n = tbl.get(key)) {
        if (const auto *b = n->as_boolean()) out = b->get();
        else ctx.invalid(QStringLiteral("Expected boolean for [%1].%2").arg(QLatin1String(sec), QLatin1String(key)), *n);
    }
}

template <typename IntT>
void readInt(const ParseCtx &ctx, const toml::table &tbl, const char *key, IntT &out,
             qint64 lo, qint64 hi, const char *sec) {
    const toml::node *n = tbl.get(key);
    if (!n) return;
    const auto *iv = n->as_integer();
    if (!iv || iv->get() < lo || iv->get() > hi) {
        ctx.invalid(QStringLiteral("[%1].%2 must be an integer in [%3, %4]")
                        .arg(QLatin1String(sec), QLatin1String(key)).arg(lo).arg(hi), *n);
        return;
    }
    out = static_cast<IntT>(iv->get());
}

void readNum(const ParseCtx &ctx, const toml::table &tbl, const char *key, double &out,
             double lo, double hi, const char *sec) {
    const toml::node *n = tbl.get(key);
    if (!n) return;
    std::optional<double> v;
    if (const auto *fv = n->as_floating_point()) v = fv->get();
    else if (const auto *iv = n->as_integer()) v = static_cast<double>(iv->get());
    if (!v.has_value() || !std::isfinite(*v) || *v < lo || *v > hi) {
        ctx.invalid(QStringLiteral("[%1].%2 must be a finite number in [%3, %4]")
                        .arg(QLatin1String(sec), QLatin1String(key)).arg(lo).arg(hi), *n);
        return;
    }
    out = *v;
}

bool readStr(const ParseCtx &ctx, const toml::table &tbl, const char *key, QString &out,
             bool allowEmpty, const char *sec) {
    const toml::node *n = tbl.get(key);
    if (!n) return false;
    const auto *sv = n->as_string();
    const QString s = sv ? toQStr(sv->get()) : QString();
    if (!sv || (!allowEmpty && s.trimmed().isEmpty()) || GhosttyUnionShell::hasInvalidControlChars(s)) {
        ctx.invalid(QStringLiteral("Invalid string for [%1].%2").arg(QLatin1String(sec), QLatin1String(key)), *n);
        return false;
    }
    out = s;
    return true;
}

void readStrList(const ParseCtx &ctx, const toml::table &tbl, const char *key, QStringList &out, const char *sec) {
    const toml::node *n = tbl.get(key);
    if (!n) return;
    const auto *arr = n->as_array();
    if (!arr) {
        ctx.invalid(QStringLiteral("Expected string array for [%1].%2").arg(QLatin1String(sec), QLatin1String(key)), *n);
        return;
    }
    QStringList parsed;
    for (const toml::node &el : *arr) {
        const auto *sv = el.as_string();
        const QString s = sv ? toQStr(sv->get()) : QString();
        if (!sv || GhosttyUnionShell::hasInvalidControlChars(s)) {
            ctx.invalid(QStringLiteral("Invalid entry in [%1].%2").arg(QLatin1String(sec), QLatin1String(key)), el);
            return;
        }
        parsed.append(s);
    }
    out = std::move(parsed);
}

template <typename EnumT, typename ParserFn>
bool readEnum(const ParseCtx &ctx, const toml::table &tbl, const char *key, EnumT &out,
              ParserFn parser, const char *sec, const char *expected) {
    const toml::node *n = tbl.get(key);
    if (!n) return false;
    const auto *sv = n->as_string();
    if (const auto parsed = sv ? parser(toQStr(sv->get())) : std::nullopt) {
        out = *parsed;
        return true;
    }
    ctx.invalid(QStringLiteral("Invalid [%1].%2 (expected %3)")
                    .arg(QLatin1String(sec), QLatin1String(key), QLatin1String(expected)), *n);
    return false;
}

void readHex(const ParseCtx &ctx, const toml::table &tbl, const char *key, std::optional<GhosttyColorRgb> &out) {
    if (const toml::node *n = tbl.get(key)) {
        const auto *sv = n->as_string();
        if (const auto rgb = sv ? parseStrictHexRgb(toQStr(sv->get())) : std::nullopt) out = *rgb;
        else ctx.invalid(QStringLiteral("Expected #RRGGBB hex color for [colors].%1").arg(QLatin1String(key)), *n);
    }
}

void parseColors(const ParseCtx &ctx, const toml::table &tbl, ColorOverrides &out) {
    warnUnknown(ctx, tbl, QStringLiteral("colors"),
                {"background", "foreground", "cursor", "cursor_text", "selection_bg", "selection_fg", "palette"});
    readHex(ctx, tbl, "background", out.background);
    readHex(ctx, tbl, "foreground", out.foreground);
    readHex(ctx, tbl, "cursor", out.cursor);
    readHex(ctx, tbl, "cursor_text", out.cursorText);
    readHex(ctx, tbl, "selection_bg", out.selectionBg);
    readHex(ctx, tbl, "selection_fg", out.selectionFg);

    const toml::node *pn = tbl.get("palette");
    if (!pn) return;
    auto readSlot = [&](const toml::node &node, size_t idx, const QString &label) {
        const auto *sv = node.as_string();
        if (const auto rgb = sv ? parseStrictHexRgb(toQStr(sv->get())) : std::nullopt) out.palette[idx] = *rgb;
        else ctx.invalid(QStringLiteral("Invalid #RRGGBB color at %1").arg(label), node);
    };
    if (const auto *arr = pn->as_array()) {
        if (arr->size() != 16) ctx.invalid(QStringLiteral("[colors].palette array expected 16 entries (got %1)").arg(arr->size()), *pn);
        for (size_t i = 0, n = std::min<size_t>(arr->size(), 16); i < n; ++i) {
            readSlot((*arr)[i], i, QStringLiteral("[colors].palette[%1]").arg(i));
        }
    } else if (const auto *pt = pn->as_table()) {
        for (const auto &[k, v] : *pt) {
            const QString ks = toQStr(k.str());
            bool ok = false;
            const int idx = ks.toInt(&ok);
            if (!ok || idx < 0 || idx >= 16 || ks != QString::number(idx)) {
                ctx.warn(QStringLiteral("config.key.unknown"), QStringLiteral("Invalid palette slot '[colors.palette].%1'").arg(ks), v);
                continue;
            }
            readSlot(v, static_cast<size_t>(idx), QStringLiteral("[colors.palette].%1").arg(ks));
        }
    } else {
        ctx.invalid(QStringLiteral("[colors].palette must be a 16-color array or table"), *pn);
    }
}

void parseTerminal(const ParseCtx &ctx, const toml::table &tbl, TerminalConfig &out) {
    warnUnknown(ctx, tbl, QStringLiteral("terminal"), {
        "scrollback_max_bytes", "scrollback_max_lines", "cursor_style", "cursor_blink",
        "cursor_blink_interval_ms", "bell", "clipboard_write", "clipboard_read",
        "clipboard_write_max_bytes", "kitty_image_storage_limit_mb", "kitty_image_mediums",
        "desktop_notifications", "terminfo", "confirm_unsafe_paste",
        "unfocused_split_opacity", "padding_x", "padding_y",
    });
    readInt(ctx, tbl, "scrollback_max_bytes", out.scrollbackMaxBytes, 0, 1073741824, "terminal");
    readInt(ctx, tbl, "scrollback_max_lines", out.scrollbackMaxLines, 0, 1000000, "terminal");
    readEnum(ctx, tbl, "cursor_style", out.cursorStyle, parseCursorStyle, "terminal", "block|bar|underline|block_hollow");
    readBool(ctx, tbl, "cursor_blink", out.cursorBlink, "terminal");
    readInt(ctx, tbl, "cursor_blink_interval_ms", out.cursorBlinkIntervalMs, 100, 5000, "terminal");
    readEnum(ctx, tbl, "bell", out.bell, parseBellMode, "terminal", "beep|none");
    readEnum(ctx, tbl, "clipboard_write", out.clipboardWrite, parseClipboardPolicy, "terminal", "allow|deny");
    readEnum(ctx, tbl, "clipboard_read", out.clipboardRead, parseClipboardPolicy, "terminal", "deny|allow");
    readInt(ctx, tbl, "clipboard_write_max_bytes", out.clipboardWriteMaxBytes, 0, 67108864, "terminal");
    readInt(ctx, tbl, "kitty_image_storage_limit_mb", out.kittyImageStorageLimitMb, 0, 2048, "terminal");
    readBool(ctx, tbl, "desktop_notifications", out.desktopNotifications, "terminal");
    readBool(ctx, tbl, "confirm_unsafe_paste", out.confirmUnsafePaste, "terminal");
    readNum(ctx, tbl, "unfocused_split_opacity", out.unfocusedSplitOpacity, 0.10, 1.00, "terminal");
    readInt(ctx, tbl, "padding_x", out.paddingX, 0, 64, "terminal");
    readInt(ctx, tbl, "padding_y", out.paddingY, 0, 64, "terminal");

    if (const toml::node *n = tbl.get("kitty_image_mediums")) {
        if (const auto *arr = n->as_array()) {
            bool f = false, t = false, s = false;
            int valid = 0;
            for (const toml::node &el : *arr) {
                const auto *sv = el.as_string();
                const QString v = sv ? toQStr(sv->get()) : QString();
                if (sv && parseKittyMediumToken(v, f, t, s)) ++valid;
                else ctx.invalid(QStringLiteral("Unknown [terminal].kitty_image_mediums entry '%1'").arg(v), el);
            }
            if (arr->empty() || valid > 0) {
                out.kittyImageMediumFile = f;
                out.kittyImageMediumTemp = t;
                out.kittyImageMediumShm = s;
            }
        } else {
            ctx.invalid(QStringLiteral("Expected string array for [terminal].kitty_image_mediums"), *n);
        }
    }
    if (const toml::node *n = tbl.get("terminfo")) {
        const auto *sv = n->as_string();
        const QString val = sv ? toQStr(sv->get()).trimmed() : QString();
        if (sv && isValidTerminfoName(val)) out.terminfo = val;
        else ctx.invalid(QStringLiteral("Invalid [terminal].terminfo (printable ASCII, <= 128 bytes)"), *n);
    }
}

void parseKbEntries(const ParseCtx &ctx, const toml::table &tbl,
                    QList<GhosttyUnionKeybinds::KeybindOverrideEntry> &out, bool skipSubtables) {
    static const QSet<QString> kSubs = {
        QStringLiteral("linux"), QStringLiteral("windows"), QStringLiteral("macos"),
        QStringLiteral("gnome"), QStringLiteral("kde"),
    };
    for (const auto &[k, v] : tbl) {
        const QString key = toQStr(k.str());
        if (skipSubtables && (key == QLatin1String("preset") || kSubs.contains(key))) continue;
        if (v.is_table()) {
            ctx.warn(QStringLiteral("config.key.unknown"),
                     QStringLiteral("Unknown keybinds subtable '[keybinds.%1]'").arg(key), v);
            continue;
        }
        GhosttyUnionKeybinds::KeybindOverrideEntry entry;
        entry.actionName = key;
        entry.line = static_cast<int>(v.source().begin.line);
        entry.column = static_cast<int>(v.source().begin.column);
        if (const auto *sv = v.as_string()) {
            entry.rawChords.append(toQStr(sv->get()));
            out.append(std::move(entry));
        } else if (const auto *arr = v.as_array()) {
            entry.explicitUnbind = arr->empty();
            for (const toml::node &el : *arr) {
                if (const auto *es = el.as_string()) entry.rawChords.append(toQStr(es->get()));
                else ctx.invalid(QStringLiteral("Non-string chord in keybind '%1'").arg(key), el);
            }
            if (entry.explicitUnbind || !entry.rawChords.isEmpty()) out.append(std::move(entry));
        } else {
            ctx.invalid(QStringLiteral("Keybind '%1' must be a string or string array").arg(key), v);
        }
    }
}

void parseKeybinds(const ParseCtx &ctx, const toml::table &tbl, GhosttyUnionKeybinds::KeybindOverrides &out) {
    if (const toml::node *pn = tbl.get("preset")) {
        if (const auto *sv = pn->as_string()) {
            out.presetName = toQStr(sv->get());
            out.presetLine = static_cast<int>(pn->source().begin.line);
            out.presetColumn = static_cast<int>(pn->source().begin.column);
        } else ctx.invalid(QStringLiteral("Expected string for [keybinds].preset"), *pn);
    }
    parseKbEntries(ctx, tbl, out.base, true);
    const std::pair<const char *, QList<GhosttyUnionKeybinds::KeybindOverrideEntry> *> subs[] = {
        {"linux", &out.linuxOs}, {"windows", &out.windowsOs}, {"macos", &out.macOs},
        {"gnome", &out.gnomeDe}, {"kde", &out.kdeDe},
    };
    for (const auto &[name, dst] : subs) {
        if (const toml::node *n = tbl.get(name)) {
            if (const auto *st = n->as_table()) parseKbEntries(ctx, *st, *dst, false);
            else ctx.invalid(QStringLiteral("Expected table for [keybinds.%1]").arg(QLatin1String(name)), *n);
        }
    }
}

} // namespace

bool parseTomlConfigBytes(const QByteArray &rawBytes,
                          const QString &sourcePath,
                          AppConfig &ioConfig,
                          GhosttyUnionKeybinds::KeybindOverrides &outKeybindOverrides,
                          bool &outThemeInToml,
                          bool &outDefaultProfileInToml,
                          QList<ConfigDiagnostic> &ioDiagnostics) {
    toml::table root;
    try {
        root = toml::parse(std::string_view(rawBytes.constData(), static_cast<size_t>(rawBytes.size())));
    } catch (const toml::parse_error &err) {
        const int line = static_cast<int>(err.source().begin.line);
        const int col = static_cast<int>(err.source().begin.column);
        const QString desc = toQStr(err.description());
        ioDiagnostics.append(ConfigDiagnostic{
            DiagnosticSeverity::Error, QStringLiteral("config.toml.parse_error"),
            QStringLiteral("%1:%2:%3: %4").arg(sourcePath).arg(line).arg(col).arg(desc), line, col});
        QTextStream(stderr) << "ghostty-union: seam_type=BOUNDARY_FAULT event_name=config.toml.parse_or_field_invalid"
                            << " path=" << sourcePath << " line=" << line << " col=" << col
                            << " message=" << desc << "\n";
        return false;
    }

    const ParseCtx ctx{sourcePath, ioDiagnostics};
    warnUnknown(ctx, root, {}, {"config", "keybinds", "font", "theme", "colors", "terminal",
                                "links", "window", "session", "mobile", "telemetry", "shells", "updates"});

    auto sec = [&](const char *name) -> const toml::table * {
        const toml::node *n = root.get(name);
        if (!n) return nullptr;
        if (const auto *t = n->as_table()) return t;
        ctx.invalid(QStringLiteral("Expected table for [%1]").arg(QLatin1String(name)), *n);
        return nullptr;
    };

    if (const auto *t = sec("config")) {
        warnUnknown(ctx, *t, QStringLiteral("config"), {"auto_reload"});
        readBool(ctx, *t, "auto_reload", ioConfig.config.autoReload, "config");
    }
    if (const auto *t = sec("font")) {
        warnUnknown(ctx, *t, QStringLiteral("font"),
                    {"family", "size", "zoom_step", "zoom_min", "zoom_max", "cell_height_adjust"});
        readStr(ctx, *t, "family", ioConfig.font.family, false, "font");
        readNum(ctx, *t, "size", ioConfig.font.size, 6.0, 72.0, "font");
        readNum(ctx, *t, "zoom_step", ioConfig.font.zoomStep, 0.25, 8.0, "font");
        readNum(ctx, *t, "zoom_min", ioConfig.font.zoomMin, 4.0, 24.0, "font");
        readNum(ctx, *t, "zoom_max", ioConfig.font.zoomMax, 8.0, 96.0, "font");
        if (ioConfig.font.zoomMin > ioConfig.font.zoomMax) {
            ctx.invalid(QStringLiteral("[font].zoom_min exceeds [font].zoom_max; resetting to defaults"), *t);
            ioConfig.font.zoomMin = 6.0;
            ioConfig.font.zoomMax = 28.0;
        }
        readInt(ctx, *t, "cell_height_adjust", ioConfig.font.cellHeightAdjust, -4, 16, "font");
    }
    if (const auto *t = sec("theme")) {
        warnUnknown(ctx, *t, QStringLiteral("theme"), {"name"});
        if (const toml::node *n = t->get("name")) {
            const auto *sv = n->as_string();
            const QString rawName = sv ? toQStr(sv->get()) : QString();
            if (sv && !GhosttyUnionShell::hasInvalidControlChars(rawName)) {
                if (const auto builtin = parseStrictThemeName(rawName)) {
                    ioConfig.theme.name = *builtin;
                    ioConfig.theme.customThemeName.clear();
                    ioConfig.theme.customPalette.reset();
                    outThemeInToml = true;
                } else if (const auto custom = GhosttyUnionTheme::loadCustomThemeByName(rawName)) {
                    ioConfig.theme.customThemeName = custom->name;
                    ioConfig.theme.customPalette = custom->palette;
                    outThemeInToml = true;
                } else {
                    ctx.invalid(QStringLiteral("Invalid [theme].name (expected solar-forge|ollie or a Ghostty theme file)"), *n);
                }
            } else {
                ctx.invalid(QStringLiteral("Invalid [theme].name (expected solar-forge|ollie or a Ghostty theme file)"), *n);
            }
        }
    }
    if (const auto *t = sec("colors")) parseColors(ctx, *t, ioConfig.theme.colors);
    if (const auto *t = sec("terminal")) parseTerminal(ctx, *t, ioConfig.terminal);
    if (const auto *t = sec("links")) {
        warnUnknown(ctx, *t, QStringLiteral("links"), {"editor", "args", "args_with_line", "args_with_line_column"});
        readStr(ctx, *t, "editor", ioConfig.links.editor, true, "links");
        readStrList(ctx, *t, "args", ioConfig.links.args, "links");
        readStrList(ctx, *t, "args_with_line", ioConfig.links.argsWithLine, "links");
        readStrList(ctx, *t, "args_with_line_column", ioConfig.links.argsWithLineColumn, "links");
    }
    if (const auto *t = sec("window")) {
        warnUnknown(ctx, *t, QStringLiteral("window"),
                    {"width", "height", "confirm_tab_close", "confirm_window_close_session",
                     "tray_icon", "close_to_tray", "tray_icon_style"});
        readInt(ctx, *t, "width", ioConfig.window.width, 320, 7680, "window");
        readInt(ctx, *t, "height", ioConfig.window.height, 240, 4320, "window");
        readBool(ctx, *t, "confirm_tab_close", ioConfig.window.confirmTabClose, "window");
        readBool(ctx, *t, "confirm_window_close_session", ioConfig.window.confirmWindowCloseSession, "window");
        readBool(ctx, *t, "tray_icon", ioConfig.window.trayIcon, "window");
        readBool(ctx, *t, "close_to_tray", ioConfig.window.closeToTray, "window");
        readEnum(ctx, *t, "tray_icon_style", ioConfig.window.trayIconStyle,
                 parseTrayIconStyle, "window", "auto|color|monochrome");
    }
    if (const auto *t = sec("session")) parseSessionSection(*t, sourcePath, ioConfig.session, ioDiagnostics);
    if (const auto *t = sec("mobile")) parseMobileSection(*t, sourcePath, ioConfig.mobile, ioDiagnostics);
    if (const auto *t = sec("telemetry")) {
        warnUnknown(ctx, *t, QStringLiteral("telemetry"),
                    {"visible", "public_ip", "public_ip_interval_sec", "vpn_interface"});
        readBool(ctx, *t, "visible", ioConfig.telemetry.visible, "telemetry");
        readBool(ctx, *t, "public_ip", ioConfig.telemetry.publicIp, "telemetry");
        readInt(ctx, *t, "public_ip_interval_sec", ioConfig.telemetry.publicIpIntervalSec, 30, 86400, "telemetry");
        readStr(ctx, *t, "vpn_interface", ioConfig.telemetry.vpnInterface, true, "telemetry");
    }
    if (const auto *t = sec("shells")) {
        warnUnknown(ctx, *t, QStringLiteral("shells"), {"default_profile", "profiles_path"});
        if (readStr(ctx, *t, "default_profile", ioConfig.shells.defaultProfile, true, "shells")) {
            ioConfig.shells.defaultProfile = ioConfig.shells.defaultProfile.trimmed();
            outDefaultProfileInToml = !ioConfig.shells.defaultProfile.isEmpty();
        }
        if (readStr(ctx, *t, "profiles_path", ioConfig.shells.profilesPath, true, "shells")) {
            ioConfig.shells.profilesPath = ioConfig.shells.profilesPath.trimmed();
        }
    }
    if (const auto *t = sec("updates")) {
        warnUnknown(ctx, *t, QStringLiteral("updates"), {"check_on_startup", "min_interval_hours"});
        readBool(ctx, *t, "check_on_startup", ioConfig.updates.checkOnStartup, "updates");
        readInt(ctx, *t, "min_interval_hours", ioConfig.updates.minIntervalHours, 0, 720, "updates");
    }
    if (const auto *t = sec("keybinds")) parseKeybinds(ctx, *t, outKeybindOverrides);
    return true;
}

} // namespace GhosttyUnionConfig::Detail
