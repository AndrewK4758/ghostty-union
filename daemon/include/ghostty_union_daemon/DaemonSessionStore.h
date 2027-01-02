#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <ghostty/vt.h>

#include "ghostty_union_daemon/DaemonLog.h"
#include "ghostty_union_daemon/PtyHost.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/Error.h"
#include "ghostty_union_proto/ResyncState.h"
#include "ghostty_union_proto/SnapshotCodec.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::daemon {

struct PaneOutputEvent {
    std::string pane_id;
    uint64_t seq{0};
    std::vector<uint8_t> raw_bytes;
    bool meta_changed{false};
};

struct PaneMetaSnapshot {
    proto::LocalPaneMetaFrame meta;
    std::string title;
    bool alive{true};
};

struct PaneTabMetadata {
    std::string tab_id{std::string(proto::kDefaultTabId)};
    std::string tab_title{std::string(proto::kDefaultTabTitle)};
    uint32_t tab_index{0};

    bool operator==(const PaneTabMetadata &) const = default;
};

struct PaneWsTrack {
    std::string title;
    std::string foreground_process;
    bool alive{true};

    bool operator==(const PaneWsTrack &) const = default;
};

struct MetaPollResult {
    std::vector<proto::LocalPaneMetaFrame> meta_updates;
    std::vector<proto::PaneNotificationFrame> notifications;
    bool workspace_state_changed{false};
    bool remote_workspace_state_changed{false};
};

class DaemonPane {
public:
    DaemonPane(std::string pane_id,
               std::string initial_cwd,
               std::string history_path,
               uint16_t cols,
               uint16_t rows,
               size_t ring_capacity_bytes,
               std::unique_ptr<IPtyHost> pty);
    ~DaemonPane();

    DaemonPane(const DaemonPane &) = delete;
    DaemonPane &operator=(const DaemonPane &) = delete;

    proto::Result<void> initializeTerminal();
    proto::Result<void> spawn(const PtyLaunchSpec &spec);

    // Feeds raw PTY output through authoritative GhosttyTerminal + SeqRingBuffer.
    PaneOutputEvent onPtyBytes(std::span<const uint8_t> bytes);
    std::optional<PaneOutputEvent> pollPtyRead();
    PaneMetaSnapshot snapshotMeta() const;
    proto::LocalPaneMetaFrame buildMetaFrame() const;
    proto::PaneSummary buildSummary() const;
    proto::LeaseStateFrame buildLeaseState() const;

    proto::Result<void> resizeAuthoritative(uint16_t cols, uint16_t rows);
    proto::Result<size_t> writeToPty(std::span<const uint8_t> data);

    struct EncodedSnapshotBundle {
        uint64_t snapshot_seq{0};
        proto::SnapshotFormat format{proto::SnapshotFormat::GhosttySnapshot};
        std::vector<uint8_t> raw_payload;
    };
    proto::Result<EncodedSnapshotBundle> captureSnapshot(
        std::string_view peer_vt_version,
        bool force_formatter);

    proto::ResyncPath chooseResyncPath(uint64_t last_seen_seq,
                                       std::string_view peer_vt_version,
                                       bool force_formatter,
                                       proto::ProtocolEventCallback cb = {}) const;
    proto::ReplayResult replaySince(uint64_t last_seen_seq) const;

    bool pollProcessExit();
    void terminateProcess(int signal_num);
    std::vector<proto::PaneNotificationFrame> drainNotifications();
    void setMinCommandNotifyMs(uint32_t ms) noexcept;

    [[nodiscard]] const std::string &paneId() const noexcept { return pane_id_; }
    [[nodiscard]] const std::string &historyPath() const noexcept { return history_path_; }
    [[nodiscard]] int pollFd() const noexcept { return pty_ ? pty_->pollFd() : -1; }
    [[nodiscard]] bool wantPtyWrite() const noexcept { return pty_ && pty_->wantWrite(); }
    void flushPtyWrites() { if (pty_) pty_->flushPendingWrites(); }
    [[nodiscard]] bool isAlive() const noexcept { return !exited_ && pty_ && pty_->isAlive(); }
    [[nodiscard]] bool hasExited() const noexcept { return exited_; }
    [[nodiscard]] int32_t exitCode() const noexcept { return exit_code_; }
    [[nodiscard]] uint16_t cols() const noexcept { return cols_; }
    [[nodiscard]] uint16_t rows() const noexcept { return rows_; }
    [[nodiscard]] bool hasResized() const noexcept;
    [[nodiscard]] proto::LeaseHolder leaseHolder() const noexcept { return lease_holder_; }
    [[nodiscard]] const std::string &holderDeviceId() const noexcept { return holder_device_id_; }
    [[nodiscard]] uint64_t leaseEpoch() const noexcept { return lease_epoch_; }
    [[nodiscard]] uint64_t latestSeq() const noexcept;

    void setLease(proto::LeaseHolder holder, std::string device_id, uint64_t epoch) {
        lease_holder_ = holder;
        holder_device_id_ = std::move(device_id);
        lease_epoch_ = epoch;
    }

    [[nodiscard]] GhosttyTerminal terminalForTest() const noexcept { return terminal_.get(); }

private:
    static void onWritePty(GhosttyTerminal terminal, void *userdata,
                           const uint8_t *data, size_t len);
    static void onTitleChanged(GhosttyTerminal terminal, void *userdata);
    static void onPwdChanged(GhosttyTerminal terminal, void *userdata);
    static bool onSizeQuery(GhosttyTerminal terminal, void *userdata,
                            GhosttySizeReportSize *out_size);
    static bool onColorSchemeQuery(GhosttyTerminal terminal, void *userdata,
                                   GhosttyColorScheme *out_scheme);
    static bool onDeviceAttributesQuery(GhosttyTerminal terminal, void *userdata,
                                        GhosttyDeviceAttributes *out_attrs);
    static GhosttyString onXtversionQuery(GhosttyTerminal terminal, void *userdata);
    static void onReset(GhosttyTerminal terminal, void *userdata);
    static void onSemanticPrompt(GhosttyTerminal terminal, void *userdata,
                                 const GhosttyTerminalSemanticPrompt *event);
    static void onDesktopNotification(GhosttyTerminal terminal, void *userdata,
                                      const GhosttyTerminalDesktopNotification *notification);
    static void onBell(GhosttyTerminal terminal, void *userdata);

    void enqueueNotificationLocked(proto::PaneNotificationKind kind,
                                   bool has_exit_code,
                                   int32_t exit_code,
                                   std::string_view title,
                                   std::string_view body);
    std::string fallbackNotificationBodyLocked() const;

    proto::PromptState effectivePromptStateLocked() const noexcept;
    std::string effectiveCwdLocked() const;
    std::string effectiveForegroundProcessLocked() const;

    std::string pane_id_;
    std::string initial_cwd_;
    std::string history_path_;
    uint16_t cols_{80};
    uint16_t rows_{24};
    bool has_resized_{false};

    mutable std::mutex vt_mutex_;
    proto::TerminalHandle terminal_;
    proto::SeqRingBuffer ring_;
    std::unique_ptr<IPtyHost> pty_;

    std::string title_;
    std::string osc7_cwd_;
    proto::PromptState prompt_state_{proto::PromptState::Unknown};
    bool meta_dirty_{false};

    proto::LeaseHolder lease_holder_{proto::LeaseHolder::Desktop};
    std::string holder_device_id_{"desktop"};
    uint64_t lease_epoch_{1};

    bool exited_{false};
    int32_t exit_code_{0};

    std::vector<proto::PaneNotificationFrame> pending_notifications_;
    bool was_running_{false};
    std::chrono::steady_clock::time_point running_since_{};
    std::string active_command_;
    std::chrono::steady_clock::time_point last_bell_at_{};
    bool has_bell_at_{false};
    std::chrono::steady_clock::time_point last_osc_notify_at_{};
    bool has_osc_notify_at_{false};
    std::string last_osc_sig_;
    uint32_t min_command_notify_ms_{3000};
};

struct SessionActionResult {
    std::vector<proto::FrameVariant> direct_replies;
    std::vector<proto::FrameVariant> broadcast_frames;
};

class DaemonSessionStore {
public:
    explicit DaemonSessionStore(
        const DaemonLogger *logger = nullptr,
        PtyHostFactory pty_factory = {},
        size_t ring_capacity_bytes = proto::kDefaultSeqRingCapacityBytes);

    proto::Result<SessionActionResult> spawnPane(const proto::LocalSpawnPaneFrame &req);
    proto::Result<SessionActionResult> spawnRemoteManagedPane(const proto::PaneManageFrame &req);
    SessionActionResult handleRemoteCloseExitedPane(std::string_view pane_id);
    SessionActionResult handlePaneAttach(const proto::PaneAttachFrame &req,
                                         std::string_view caller_device_id,
                                         bool is_local_ipc = false);
    SessionActionResult handlePaneInput(const proto::PaneInputFrame &req,
                                        proto::LeaseHolder caller_holder,
                                        std::string_view caller_device_id);
    SessionActionResult handleLeaseAcquire(const proto::LeaseAcquireFrame &req,
                                           proto::LeaseHolder caller_holder,
                                           std::string_view caller_device_id);
    SessionActionResult handleLeaseRelease(const proto::LeaseReleaseFrame &req,
                                           proto::LeaseHolder caller_holder,
                                           std::string_view caller_device_id);
    SessionActionResult detachLocalPane(std::string_view pane_id);
    SessionActionResult terminatePane(const proto::LocalTerminatePaneFrame &req);
    std::optional<proto::WorkspaceStateFrame> applyLocalWorkspaceLayout(
        const proto::LocalWorkspaceLayoutFrame &layout);
    proto::WorkspaceStateFrame reorderFromLocalWorkspaceState(
        const proto::WorkspaceStateFrame &local_tree);
    std::vector<proto::FrameVariant> releaseMobileLeases(std::string_view device_id = {});
    std::vector<proto::FrameVariant> revokeDevice(std::string_view device_id);

    proto::WorkspaceStateFrame buildWorkspaceState() const;
    proto::WorkspaceStateFrame buildRemoteWorkspaceState() const;
    [[nodiscard]] bool isPaneRemoteVisible(std::string_view pane_id) const;
    std::vector<PaneOutputEvent> pollAllPtys();
    void flushAllPtyWrites();
    MetaPollResult pollMetaAndWorkspaceChanges(bool force_all = false);
    std::vector<proto::LocalPaneMetaFrame> pollExitedAndMeta(bool force_all = false);
    void setMinCommandNotifyMs(uint32_t ms) noexcept;

    struct PtyPollEntry {
        int fd{-1};
        bool want_write{false};
    };

    [[nodiscard]] DaemonPane *findPane(std::string_view pane_id) noexcept;
    [[nodiscard]] const DaemonPane *findPane(std::string_view pane_id) const noexcept;
    [[nodiscard]] std::vector<PtyPollEntry> activePtyPollEntries() const;
    [[nodiscard]] size_t paneCount() const noexcept { return panes_.size(); }

    static proto::PaneDeltaFrame makeDeltaFrame(std::string_view pane_id,
                                                uint64_t seq,
                                                std::span<const uint8_t> raw_bytes,
                                                bool allow_zlib);

private:
    [[nodiscard]] PaneTabMetadata effectiveTabMeta(const std::string &pane_id) const;

    const DaemonLogger *logger_;
    PtyHostFactory pty_factory_;
    size_t ring_capacity_bytes_;
    std::unordered_map<std::string, std::unique_ptr<DaemonPane>> panes_;
    std::vector<std::string> pane_order_;
    std::unordered_map<std::string, PaneTabMetadata> pane_tabs_;
    bool has_scoped_layout_{false};
    std::unordered_map<std::string, proto::LocalPaneMetaFrame> last_meta_;
    std::unordered_map<std::string, PaneWsTrack> last_ws_track_;
    proto::InputDedupLedger dedup_ledger_;
    uint32_t min_command_notify_ms_{3000};
    uint64_t next_notification_event_id_{1};
};

} // namespace ghostty_union::daemon
