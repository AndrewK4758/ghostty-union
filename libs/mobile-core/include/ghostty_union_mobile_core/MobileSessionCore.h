#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ghostty_union_mobile_core/FileTransferBridge.h"
#include "ghostty_union_mobile_core/ProtoBridge.h"
#include "ghostty_union_mobile_core/TerminalBridge.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/Error.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::mobile_core {

struct MobileSessionEvent {
    enum class Kind : uint8_t {
        WorkspaceState,
        RenderFrameReady,
        LeaseState,
        InputAck,
        RotatePrepare,
        PaneNotification,
        RemoteError,
        PingReceived,
        PongReceived,
        SnapshotFallbackRequested,
        FileOfferReceived,
        FileTransferProgress,
        FileReceived,
        FileTransferFailed,
    };

    Kind kind{Kind::PongReceived};
    std::vector<proto::PaneSummary> workspace_panes;
    proto::LeaseStateFrame lease_state;
    proto::InputAckFrame input_ack;
    proto::RotatePrepareFrame rotate_prepare;
    proto::PaneNotificationFrame pane_notification;
    proto::ErrorFrame error_frame;
    proto::FileOfferFrame file_offer;
    CompletedRemoteFile completed_file;
    std::string file_error_reason;
    uint64_t file_received_bytes{0};
    uint64_t file_total_bytes{0};
    uint64_t ping_pong_nonce{0};
    std::string pane_id;
    uint64_t seq{0};
};

struct MobileSessionStepOutput {
    std::vector<std::vector<uint8_t>> outbound_outer_frames;
    std::vector<MobileSessionEvent> events;
    bool handshake_completed{false};
    bool promoted_pending{false};
    bool has_active_transport{false};
};

// Pure sans-I/O mobile session facade uniting Noise_XX/IK, remote wire framing
// (0x01..0x11), streaming snapshot reassembly, and libghostty-vt terminal state.
class MobileSessionCore {
public:
    static proto::Result<std::unique_ptr<MobileSessionCore>> create(
        std::string_view client_private_key_b64url,
        std::string_view expected_host_pub_b64url,
        std::string_view client_instance_id,
        uint16_t initial_cols = 80,
        uint16_t initial_rows = 24);

    MobileSessionCore(const MobileSessionCore &) = delete;
    MobileSessionCore &operator=(const MobileSessionCore &) = delete;
    ~MobileSessionCore() = default;

    proto::Result<std::vector<uint8_t>> startXX();
    proto::Result<std::vector<uint8_t>> startIK();
    proto::Result<MobileSessionStepOutput> handleOuterMessage(
        std::span<const uint8_t> outer_bytes);

    proto::Result<std::vector<uint8_t>> attachPane(
        std::string_view pane_id,
        uint64_t last_seen_seq = 0,
        bool force_formatter = false,
        uint64_t last_applied_input_seq = 0);

    proto::Result<std::vector<uint8_t>> sendPaneInput(
        std::string_view pane_id,
        std::span<const uint8_t> data,
        uint64_t *out_input_seq = nullptr);

    proto::Result<std::vector<uint8_t>> acquireLease(
        std::string_view pane_id,
        uint64_t expected_epoch,
        uint16_t cols,
        uint16_t rows,
        bool force);

    proto::Result<std::vector<uint8_t>> releaseLease(
        std::string_view pane_id,
        uint64_t lease_epoch);

    proto::Result<std::vector<uint8_t>> managePane(
        proto::PaneManageOp op,
        std::string_view target_pane_id,
        uint16_t cols,
        uint16_t rows,
        bool split_vertical);

    proto::Result<std::vector<uint8_t>> sendPing(uint64_t nonce);

    proto::Result<std::vector<uint8_t>> requestOpenFile(
        std::string_view pane_id,
        std::string_view path,
        uint64_t *out_request_id = nullptr);

    void resetFileTransfers() noexcept { file_receiver_.resetAll(); }

    proto::Result<void> resizeTerminal(uint16_t cols, uint16_t rows);
    proto::Result<void> scrollViewportDelta(int32_t delta_lines);
    proto::Result<void> scrollToBottom();
    proto::Result<std::vector<uint8_t>> encodePaste(std::string_view utf8_text,
                                                    bool allow_unsafe);
    proto::Result<std::vector<uint8_t>> encodeMouseEvent(uint8_t action,
                                                         uint8_t button,
                                                         uint16_t col,
                                                         uint16_t row,
                                                         uint16_t mods);
    proto::Result<std::vector<uint8_t>> packRenderFrame();

    [[nodiscard]] bool hasActiveTransport() const noexcept;
    [[nodiscard]] const std::string &activePaneId() const noexcept { return active_pane_id_; }
    [[nodiscard]] uint64_t lastSeenSeq() const noexcept { return last_seen_seq_; }
    [[nodiscard]] uint64_t nextInputSeq() const noexcept { return next_input_seq_; }
    [[nodiscard]] TerminalBridge &terminal() noexcept { return terminal_; }
    [[nodiscard]] const TerminalBridge &terminal() const noexcept { return terminal_; }

private:
    MobileSessionCore(std::unique_ptr<MobileNoiseSession> noise,
                      std::string client_instance_id);

    proto::Result<std::vector<uint8_t>> encryptInnerResult(
        const proto::Result<std::vector<uint8_t>> &inner_res);

    std::unique_ptr<MobileNoiseSession> noise_;
    MobileSnapshotAssembler snapshot_assembler_;
    MobileFileReceiver file_receiver_;
    TerminalBridge terminal_;
    std::string client_instance_id_;
    std::string active_pane_id_;
    uint64_t last_seen_seq_{0};
    uint64_t next_input_seq_{1};
    uint64_t next_file_request_id_{1};
};

} // namespace ghostty_union::mobile_core
