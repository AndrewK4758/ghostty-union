#include "ghostty_union_daemon/DaemonSessionStore.h"

#include <algorithm>
#include <cctype>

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

} // namespace

DaemonPane::DaemonPane(std::string pane_id,
                       std::string initial_cwd,
                       std::string history_path,
                       uint16_t cols,
                       uint16_t rows,
                       size_t ring_capacity_bytes,
                       std::unique_ptr<IPtyHost> pty)
    : pane_id_(std::move(pane_id)),
      initial_cwd_(std::move(initial_cwd)),
      history_path_(std::move(history_path)),
      cols_(cols),
      rows_(rows),
      ring_(ring_capacity_bytes),
      pty_(std::move(pty)) {}

DaemonPane::~DaemonPane() {
    std::lock_guard<std::mutex> lock(vt_mutex_);
    if (terminal_) {
        ghostty_terminal_set(terminal_.get(), GHOSTTY_TERMINAL_OPT_USERDATA, nullptr);
        ghostty_terminal_set(terminal_.get(), GHOSTTY_TERMINAL_OPT_WRITE_PTY, nullptr);
    }
}

proto::Result<void> DaemonPane::initializeTerminal() {
    std::lock_guard<std::mutex> lock(vt_mutex_);
    auto term = proto::createSnapshotReadyTerminal(cols_, rows_, proto::kContinuationMaxBytes);
    if (!term) return term.error();
    terminal_ = std::move(term.value());
    GhosttyTerminal t = terminal_.get();
    ghostty_terminal_resize(t, cols_, rows_,
                            static_cast<uint32_t>(cols_) * 8u,
                            static_cast<uint32_t>(rows_) * 16u);
    ghostty_terminal_set(t, GHOSTTY_TERMINAL_OPT_USERDATA, this);
    ghostty_terminal_set(t, GHOSTTY_TERMINAL_OPT_WRITE_PTY,
                         reinterpret_cast<const void *>(&DaemonPane::onWritePty));
    ghostty_terminal_set(t, GHOSTTY_TERMINAL_OPT_TITLE_CHANGED,
                         reinterpret_cast<const void *>(&DaemonPane::onTitleChanged));
    ghostty_terminal_set(t, GHOSTTY_TERMINAL_OPT_PWD_CHANGED,
                         reinterpret_cast<const void *>(&DaemonPane::onPwdChanged));
    ghostty_terminal_set(t, GHOSTTY_TERMINAL_OPT_SIZE,
                         reinterpret_cast<const void *>(&DaemonPane::onSizeQuery));
    ghostty_terminal_set(t, GHOSTTY_TERMINAL_OPT_COLOR_SCHEME,
                         reinterpret_cast<const void *>(&DaemonPane::onColorSchemeQuery));
    ghostty_terminal_set(t, GHOSTTY_TERMINAL_OPT_DEVICE_ATTRIBUTES,
                         reinterpret_cast<const void *>(&DaemonPane::onDeviceAttributesQuery));
    ghostty_terminal_set(t, GHOSTTY_TERMINAL_OPT_XTVERSION,
                         reinterpret_cast<const void *>(&DaemonPane::onXtversionQuery));
    ghostty_terminal_set(t, GHOSTTY_TERMINAL_OPT_RESET,
                         reinterpret_cast<const void *>(&DaemonPane::onReset));
    ghostty_terminal_set(t, GHOSTTY_TERMINAL_OPT_SEMANTIC_PROMPT,
                         reinterpret_cast<const void *>(&DaemonPane::onSemanticPrompt));
    return {};
}

proto::Result<void> DaemonPane::spawn(const PtyLaunchSpec &spec) {
    if (!pty_) {
        return proto::Result<void>(proto::ErrorCode::InternalError, "null PTY host");
    }
    return pty_->spawn(spec);
}

PaneOutputEvent DaemonPane::onPtyBytes(std::span<const uint8_t> bytes) {
    std::lock_guard<std::mutex> lock(vt_mutex_);
    PaneOutputEvent ev;
    ev.pane_id = pane_id_;
    if (bytes.empty()) return ev;
    meta_dirty_ = false;
    if (terminal_) {
        ghostty_terminal_vt_write(terminal_.get(), bytes.data(), bytes.size());
    }
    ev.seq = ring_.append(bytes);
    ev.raw_bytes.assign(bytes.begin(), bytes.end());
    ev.meta_changed = meta_dirty_;
    return ev;
}

std::optional<PaneOutputEvent> DaemonPane::pollPtyRead() {
    if (!pty_ || pty_->isPtyEof()) return std::nullopt;
    uint8_t buf[32768];
    const PtyReadResult r = pty_->readNonBlocking(buf, sizeof(buf));
    if (r.bytes_read > 0) {
        return onPtyBytes(std::span<const uint8_t>(buf, r.bytes_read));
    }
    if (r.eof) pollProcessExit();
    return std::nullopt;
}

proto::LocalPaneMetaFrame DaemonPane::buildMetaFrame() const {
    std::lock_guard<std::mutex> lock(vt_mutex_);
    proto::LocalPaneMetaFrame f;
    f.pane_id = pane_id_;
    f.foreground_cwd = effectiveCwdLocked();
    f.echo_off_canonical = pty_ ? pty_->isEchoOffCanonical() : true;
    f.prompt_state = effectivePromptStateLocked();
    f.exit_code = exit_code_;
    f.exited = exited_;
    return f;
}

proto::PaneSummary DaemonPane::buildSummary() const {
    std::lock_guard<std::mutex> lock(vt_mutex_);
    proto::PaneSummary s;
    s.pane_id = pane_id_;
    s.title = title_;
    s.cwd = effectiveCwdLocked();
    s.cols = cols_;
    s.rows = rows_;
    s.prompt_state = effectivePromptStateLocked();
    s.lease_holder = lease_holder_;
    s.lease_epoch = lease_epoch_;
    s.alive = !exited_ && pty_ && pty_->isAlive();
    return s;
}

proto::LeaseStateFrame DaemonPane::buildLeaseState() const {
    return proto::LeaseStateFrame{
        pane_id_,
        lease_epoch_,
        lease_holder_,
        holder_device_id_,
        cols_,
        rows_,
    };
}

proto::Result<void> DaemonPane::resizeAuthoritative(uint16_t cols, uint16_t rows) {
    if (!isValidTerminalDimensions(cols, rows)) {
        return proto::Result<void>(proto::ErrorCode::InvalidArgument,
                                   "invalid terminal dimensions");
    }
    std::lock_guard<std::mutex> lock(vt_mutex_);
    if (pty_ && pty_->isAlive()) {
        if (auto r = pty_->resize(cols, rows); !r) return r.error();
    }
    cols_ = cols;
    rows_ = rows;
    if (terminal_) {
        ghostty_terminal_resize(terminal_.get(), cols_, rows_,
                                static_cast<uint32_t>(cols_) * 8u,
                                static_cast<uint32_t>(rows_) * 16u);
    }
    return {};
}

proto::Result<size_t> DaemonPane::writeToPty(std::span<const uint8_t> data) {
    if (!pty_) {
        return proto::Result<size_t>(proto::ErrorCode::InvalidState, "null PTY host");
    }
    return pty_->writeBytes(data);
}

proto::Result<DaemonPane::EncodedSnapshotBundle> DaemonPane::captureSnapshot(
    std::string_view peer_vt_version,
    bool force_formatter) {
    std::lock_guard<std::mutex> lock(vt_mutex_);
    if (!terminal_) {
        return proto::Result<EncodedSnapshotBundle>(proto::ErrorCode::InvalidState,
                                                    "terminal uninitialized");
    }
    auto enc = proto::encodeResyncPayload(terminal_.get(), peer_vt_version, force_formatter);
    if (!enc) return enc.error();
    return EncodedSnapshotBundle{
        ring_.latestSeq(),
        enc.value().format,
        std::move(enc.value().payload),
    };
}

proto::ResyncPath DaemonPane::chooseResyncPath(
    uint64_t last_seen_seq,
    std::string_view peer_vt_version,
    bool force_formatter,
    proto::ProtocolEventCallback cb) const {
    std::lock_guard<std::mutex> lock(vt_mutex_);
    return proto::selectResyncPath(ring_, last_seen_seq, peer_vt_version,
                                   force_formatter, std::move(cb));
}

proto::ReplayResult DaemonPane::replaySince(uint64_t last_seen_seq) const {
    std::lock_guard<std::mutex> lock(vt_mutex_);
    return ring_.replaySince(last_seen_seq);
}

bool DaemonPane::pollProcessExit() {
    if (exited_ || !pty_) return false;
    const PtyExitStatus st = pty_->pollExit();
    if (st.exited) {
        exited_ = true;
        exit_code_ = st.exit_code;
        return true;
    }
    return false;
}

void DaemonPane::terminateProcess(int signal_num) {
    if (pty_) {
        pty_->terminate(signal_num);
        pollProcessExit();
    }
}

uint64_t DaemonPane::latestSeq() const noexcept {
    std::lock_guard<std::mutex> lock(vt_mutex_);
    return ring_.latestSeq();
}

proto::PromptState DaemonPane::effectivePromptStateLocked() const noexcept {
    if (!terminal_) return proto::PromptState::Unknown;
    GhosttyTerminalScreen screen = GHOSTTY_TERMINAL_SCREEN_PRIMARY;
    if (ghostty_terminal_get(terminal_.get(), GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &screen) ==
            GHOSTTY_SUCCESS &&
        screen == GHOSTTY_TERMINAL_SCREEN_ALTERNATE) {
        return proto::PromptState::Unknown;
    }
    return prompt_state_;
}

std::string DaemonPane::effectiveCwdLocked() const {
    std::string cwd;
    if (pty_) cwd = pty_->foregroundCwd();
    if (cwd.empty()) cwd = osc7_cwd_;
    if (cwd.empty()) cwd = initial_cwd_;
    if (cwd.size() > proto::kMaxPathBytes) cwd.resize(proto::kMaxPathBytes);
    if (!proto::isValidUtf8(cwd)) return {};
    return cwd;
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
        case GHOSTTY_SEMANTIC_PROMPT_INPUT_START:
            self->prompt_state_ = proto::PromptState::WaitingForInput;
            self->meta_dirty_ = true;
            break;
        case GHOSTTY_SEMANTIC_PROMPT_OUTPUT_START:
            self->prompt_state_ = proto::PromptState::Running;
            self->meta_dirty_ = true;
            break;
        case GHOSTTY_SEMANTIC_PROMPT_COMMAND_END:
            self->prompt_state_ = proto::PromptState::Unknown;
            self->meta_dirty_ = true;
            break;
        default:
            break;
    }
}

} // namespace ghostty_union::daemon
