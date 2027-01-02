#include "ghostty_union_daemon/DaemonSessionStore.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

#include "ghostty_union_proto/ByteBuffer.h"

namespace ghostty_union::daemon {

namespace {

int hexVal(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

std::string parseOsc7Path(std::string_view raw) {
    std::string_view path_part = raw;
    if (raw.starts_with("file://")) {
        const size_t slash = raw.find('/', 7);
        if (slash == std::string_view::npos) return {};
        path_part = raw.substr(slash);
    }
    std::string decoded;
    decoded.reserve(path_part.size());
    for (size_t i = 0; i < path_part.size(); ++i) {
        if (path_part[i] == '%' && i + 2 < path_part.size()) {
            const int hi = hexVal(path_part[i + 1]);
            const int lo = hexVal(path_part[i + 2]);
            if (hi >= 0 && lo >= 0) {
                const char ch = static_cast<char>((hi << 4) | lo);
                if (ch == '\0') return {};
                decoded.push_back(ch);
                i += 2;
                continue;
            }
        }
        decoded.push_back(path_part[i]);
    }
    if (decoded.size() > proto::kMaxPathBytes) decoded.resize(proto::kMaxPathBytes);
    if (!proto::isValidUtf8(decoded) || proto::hasAsciiControlChar(decoded)) return {};
    return decoded;
}

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char ch : s) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

bool looksSensitiveCommand(std::string_view cmd) {
    if (cmd.empty()) return false;
    const std::string lower = toLowerAscii(cmd);
    static constexpr std::string_view kSecretMarkers[] = {
        "token=", "secret=", "key=", "password=", "passwd=",
        "authorization:", "bearer ", "sshpass", "sudo -s",
        "--password", "--token", "--secret", "api_key", "apikey",
        "ghp_", "github_pat_", "sk-",
    };
    for (const auto marker : kSecretMarkers) {
        if (lower.find(marker) != std::string::npos) return true;
    }
    return false;
}

std::string sanitizeAndScrubCommand(const GhosttyString &gs) {
    if (gs.ptr == nullptr || gs.len == 0) return {};
    const std::string_view raw(reinterpret_cast<const char *>(gs.ptr), gs.len);
    std::string clean = proto::sanitizeReasonText(raw, proto::kMaxNotificationBodyBytes);
    if (looksSensitiveCommand(clean)) return {};
    return clean;
}

} // namespace

void DaemonPane::enqueueNotificationLocked(proto::PaneNotificationKind kind,
                                           bool has_exit_code,
                                           int32_t exit_code,
                                           std::string_view title,
                                           std::string_view body) {
    static constexpr size_t kMaxPendingNotificationsPerPane = 16u;
    std::string clean_title =
        proto::sanitizeReasonText(title, proto::kMaxNotificationTitleBytes);
    std::string clean_body =
        proto::sanitizeReasonText(body, proto::kMaxNotificationBodyBytes);
    if (clean_title.empty() && clean_body.empty()) return;
    if (pending_notifications_.size() >= kMaxPendingNotificationsPerPane) {
        pending_notifications_.erase(pending_notifications_.begin());
    }
    pending_notifications_.push_back(proto::PaneNotificationFrame{
        pane_id_,
        kind,
        has_exit_code,
        exit_code,
        std::move(clean_title),
        std::move(clean_body),
        0u,
    });
}

std::string DaemonPane::fallbackNotificationBodyLocked() const {
    if (!title_.empty()) {
        return proto::sanitizeReasonText(title_, proto::kMaxNotificationBodyBytes);
    }
    auto fg = effectiveForegroundProcessLocked();
    if (!fg.empty()) {
        return proto::sanitizeReasonText(fg, proto::kMaxNotificationBodyBytes);
    }
    return {};
}

void DaemonPane::onWritePty(GhosttyTerminal /*terminal*/, void *userdata,
                            const uint8_t *data, size_t len) {
    auto *self = static_cast<DaemonPane *>(userdata);
    if (!self || !self->pty_ || !data || len == 0) return;
    (void)self->pty_->writeBytes(std::span<const uint8_t>(data, len));
}

void DaemonPane::onTitleChanged(GhosttyTerminal terminal, void *userdata) {
    auto *self = static_cast<DaemonPane *>(userdata);
    if (!self) return;
    GhosttyString s{};
    if (ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_TITLE, &s) == GHOSTTY_SUCCESS &&
        s.ptr != nullptr && s.len > 0) {
        const std::string_view sv(reinterpret_cast<const char *>(s.ptr), s.len);
        self->title_ = proto::sanitizeReasonText(sv, proto::kMaxTitleBytes);
        self->meta_dirty_ = true;
    }
}

void DaemonPane::onPwdChanged(GhosttyTerminal terminal, void *userdata) {
    auto *self = static_cast<DaemonPane *>(userdata);
    if (!self) return;
    GhosttyString s{};
    if (ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_PWD, &s) == GHOSTTY_SUCCESS &&
        s.ptr != nullptr && s.len > 0) {
        const std::string_view sv(reinterpret_cast<const char *>(s.ptr), s.len);
        auto parsed = parseOsc7Path(sv);
        if (!parsed.empty()) {
            self->osc7_cwd_ = std::move(parsed);
            self->meta_dirty_ = true;
        }
    }
}

bool DaemonPane::onSizeQuery(GhosttyTerminal /*terminal*/, void *userdata,
                             GhosttySizeReportSize *out_size) {
    const auto *self = static_cast<const DaemonPane *>(userdata);
    if (!self || !out_size) return false;
    out_size->rows = self->rows_;
    out_size->columns = self->cols_;
    out_size->cell_width = 8;
    out_size->cell_height = 16;
    return true;
}

bool DaemonPane::onColorSchemeQuery(GhosttyTerminal /*terminal*/, void * /*userdata*/,
                                    GhosttyColorScheme *out_scheme) {
    if (!out_scheme) return false;
    *out_scheme = GHOSTTY_COLOR_SCHEME_DARK;
    return true;
}

bool DaemonPane::onDeviceAttributesQuery(GhosttyTerminal /*terminal*/, void * /*userdata*/,
                                         GhosttyDeviceAttributes *out_attrs) {
    if (!out_attrs) return false;
    *out_attrs = {};
    out_attrs->primary.conformance_level = GHOSTTY_DA_CONFORMANCE_VT220;
    out_attrs->primary.features[0] = GHOSTTY_DA_FEATURE_ANSI_COLOR;
    out_attrs->primary.features[1] = GHOSTTY_DA_FEATURE_ANSI_TEXT_LOCATOR;
    out_attrs->primary.num_features = 2;
    out_attrs->secondary.device_type = GHOSTTY_DA_DEVICE_TYPE_VT220;
    out_attrs->secondary.firmware_version = 100;
    out_attrs->secondary.rom_cartridge = 0;
    out_attrs->tertiary.unit_id = 0;
    return true;
}

GhosttyString DaemonPane::onXtversionQuery(GhosttyTerminal /*terminal*/, void * /*userdata*/) {
    static constexpr const char kVer[] = "ghostty-union " GHOSTTY_UNION_DAEMON_VERSION;
    return GhosttyString{reinterpret_cast<const uint8_t *>(kVer), sizeof(kVer) - 1};
}

void DaemonPane::onReset(GhosttyTerminal /*terminal*/, void *userdata) {
    auto *self = static_cast<DaemonPane *>(userdata);
    if (!self) return;
    self->prompt_state_ = proto::PromptState::Unknown;
    self->meta_dirty_ = true;
}

void DaemonPane::onSemanticPrompt(GhosttyTerminal terminal, void *userdata,
                                  const GhosttyTerminalSemanticPrompt *event) {
    auto *self = static_cast<DaemonPane *>(userdata);
    if (!self || !event) return;
    GhosttyTerminalScreen screen = GHOSTTY_TERMINAL_SCREEN_PRIMARY;
    const bool primary =
        ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &screen) ==
            GHOSTTY_SUCCESS &&
        screen == GHOSTTY_TERMINAL_SCREEN_PRIMARY;
    if (!primary) {
        self->prompt_state_ = proto::PromptState::Unknown;
        self->meta_dirty_ = true;
        return;
    }
    switch (event->kind) {
        case GHOSTTY_SEMANTIC_PROMPT_PROMPT_START:
        case GHOSTTY_SEMANTIC_PROMPT_INPUT_START: {
            const auto now = std::chrono::steady_clock::now();
            if (self->was_running_) {
                const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    now - self->running_since_).count();
                if (elapsed_ms >= static_cast<int64_t>(self->min_command_notify_ms_)) {
                    const std::string body = !self->active_command_.empty()
                        ? self->active_command_
                        : self->fallbackNotificationBodyLocked();
                    self->enqueueNotificationLocked(
                        proto::PaneNotificationKind::CommandFinished,
                        false,
                        0,
                        "Action finished",
                        body);
                }
                self->was_running_ = false;
                self->active_command_.clear();
            }
            self->prompt_state_ = proto::PromptState::WaitingForInput;
            self->meta_dirty_ = true;
            break;
        }
        case GHOSTTY_SEMANTIC_PROMPT_OUTPUT_START:
            self->was_running_ = true;
            self->running_since_ = std::chrono::steady_clock::now();
            self->active_command_ = sanitizeAndScrubCommand(event->command);
            self->prompt_state_ = proto::PromptState::Running;
            self->meta_dirty_ = true;
            break;
        case GHOSTTY_SEMANTIC_PROMPT_COMMAND_END: {
            const auto now = std::chrono::steady_clock::now();
            if (self->was_running_) {
                const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    now - self->running_since_).count();
                const bool failed = event->has_exit_code && event->exit_code != 0;
                if (failed || elapsed_ms >= static_cast<int64_t>(self->min_command_notify_ms_)) {
                    const std::string body = !self->active_command_.empty()
                        ? self->active_command_
                        : self->fallbackNotificationBodyLocked();
                    self->enqueueNotificationLocked(
                        proto::PaneNotificationKind::CommandFinished,
                        event->has_exit_code,
                        event->exit_code,
                        failed ? "Command failed" : "Command finished",
                        body);
                }
                self->was_running_ = false;
                self->active_command_.clear();
            }
            self->prompt_state_ = proto::PromptState::Unknown;
            self->meta_dirty_ = true;
            break;
        }
        default:
            break;
    }
}

void DaemonPane::onDesktopNotification(GhosttyTerminal /*terminal*/, void *userdata,
                                       const GhosttyTerminalDesktopNotification *notification) {
    auto *self = static_cast<DaemonPane *>(userdata);
    if (!self || !notification) return;
    std::string title = notification->title.len > 0 && notification->title.ptr
        ? proto::sanitizeReasonText(
              std::string_view(reinterpret_cast<const char *>(notification->title.ptr),
                               notification->title.len),
              proto::kMaxNotificationTitleBytes)
        : std::string();
    std::string body = notification->body.len > 0 && notification->body.ptr
        ? proto::sanitizeReasonText(
              std::string_view(reinterpret_cast<const char *>(notification->body.ptr),
                               notification->body.len),
              proto::kMaxNotificationBodyBytes)
        : std::string();
    if (title.empty() && body.empty()) return;
    if (title.empty()) title = "Terminal notification";
    const auto now = std::chrono::steady_clock::now();
    const std::string sig = title + "\x1f" + body;
    if (self->has_osc_notify_at_ && sig == self->last_osc_sig_ &&
        std::chrono::duration_cast<std::chrono::milliseconds>(now - self->last_osc_notify_at_)
                .count() < 3000) {
        return;
    }
    self->has_osc_notify_at_ = true;
    self->last_osc_notify_at_ = now;
    self->last_osc_sig_ = sig;
    self->enqueueNotificationLocked(
        proto::PaneNotificationKind::TerminalNotification,
        false,
        0,
        title,
        body);
}

void DaemonPane::onBell(GhosttyTerminal /*terminal*/, void *userdata) {
    auto *self = static_cast<DaemonPane *>(userdata);
    if (!self) return;
    const auto now = std::chrono::steady_clock::now();
    if (self->has_bell_at_ &&
        std::chrono::duration_cast<std::chrono::milliseconds>(now - self->last_bell_at_)
                .count() < 5000) {
        return;
    }
    self->has_bell_at_ = true;
    self->last_bell_at_ = now;
    const std::string fb = self->fallbackNotificationBodyLocked();
    self->enqueueNotificationLocked(
        proto::PaneNotificationKind::NeedsAttention,
        false,
        0,
        "Pane needs attention",
        fb.empty() ? "Terminal bell" : fb);
}

} // namespace ghostty_union::daemon
