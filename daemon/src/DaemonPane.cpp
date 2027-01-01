#include "ghostty_union_daemon/DaemonSessionStore.h"

#include "ghostty_union_proto/ByteBuffer.h"

namespace ghostty_union::daemon {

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
    ghostty_terminal_set(t, GHOSTTY_TERMINAL_OPT_DESKTOP_NOTIFICATION,
                         reinterpret_cast<const void *>(&DaemonPane::onDesktopNotification));
    ghostty_terminal_set(t, GHOSTTY_TERMINAL_OPT_BELL,
                         reinterpret_cast<const void *>(&DaemonPane::onBell));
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

PaneMetaSnapshot DaemonPane::snapshotMeta() const {
    std::lock_guard<std::mutex> lock(vt_mutex_);
    PaneMetaSnapshot snap;
    snap.meta.pane_id = pane_id_;
    snap.meta.foreground_cwd = effectiveCwdLocked();
    snap.meta.echo_off_canonical = pty_ ? pty_->isEchoOffCanonical() : true;
    snap.meta.prompt_state = effectivePromptStateLocked();
    snap.meta.exit_code = exit_code_;
    snap.meta.exited = exited_;
    snap.meta.foreground_process = effectiveForegroundProcessLocked();
    snap.title = title_;
    snap.alive = !exited_ && pty_ && pty_->isAlive();
    return snap;
}

proto::LocalPaneMetaFrame DaemonPane::buildMetaFrame() const {
    return snapshotMeta().meta;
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
    s.tab_id = std::string(proto::kDefaultTabId);
    s.tab_title = std::string(proto::kDefaultTabTitle);
    s.tab_index = 0;
    s.foreground_process = effectiveForegroundProcessLocked();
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
    if (cols == cols_ && rows == rows_) {
        return {};
    }
    if (pty_ && pty_->isAlive()) {
        if (auto r = pty_->resize(cols, rows); !r) return r.error();
    }
    cols_ = cols;
    rows_ = rows;
    has_resized_ = true;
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
    if (last_seen_seq == 0 && has_resized_) {
        const proto::ResyncPath chosen =
            (!force_formatter && peer_vt_version == GHOSTTY_VT_VERSION)
                ? proto::ResyncPath::SnapshotBinary
                : proto::ResyncPath::FormatterFallback;
        if (cb) {
            cb(proto::ProtocolEvent{proto::EventCategory::ResyncPathSelected,
                                    "handoff.resync.path",
                                    std::string(proto::resyncPathName(chosen))});
        }
        return chosen;
    }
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
        std::lock_guard<std::mutex> lock(vt_mutex_);
        exited_ = true;
        exit_code_ = st.exit_code;
        enqueueNotificationLocked(
            proto::PaneNotificationKind::CommandFinished,
            true,
            exit_code_,
            "Pane exited",
            fallbackNotificationBodyLocked());
        return true;
    }
    return false;
}

std::vector<proto::PaneNotificationFrame> DaemonPane::drainNotifications() {
    std::lock_guard<std::mutex> lock(vt_mutex_);
    std::vector<proto::PaneNotificationFrame> out;
    out.swap(pending_notifications_);
    return out;
}

void DaemonPane::setMinCommandNotifyMs(uint32_t ms) noexcept {
    std::lock_guard<std::mutex> lock(vt_mutex_);
    min_command_notify_ms_ = ms;
}

void DaemonPane::terminateProcess(int signal_num) {
    if (pty_) {
        pty_->terminate(signal_num);
        pollProcessExit();
    }
}

bool DaemonPane::hasResized() const noexcept {
    std::lock_guard<std::mutex> lock(vt_mutex_);
    return has_resized_;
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

std::string DaemonPane::effectiveForegroundProcessLocked() const {
    if (exited_ || !pty_ || !pty_->isAlive()) return {};
    return proto::sanitizeReasonText(pty_->foregroundProcessName(),
                                     proto::kMaxForegroundProcessBytes);
}

} // namespace ghostty_union::daemon
