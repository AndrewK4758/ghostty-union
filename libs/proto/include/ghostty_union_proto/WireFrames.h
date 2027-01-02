#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/Error.h"

namespace ghostty_union::proto {

struct RawInnerFrame {
    FrameType type{FrameType::Ping};
    std::vector<uint8_t> payload;
};

struct PaneSummary {
    std::string pane_id;
    std::string title;
    std::string cwd;
    uint16_t cols{80};
    uint16_t rows{24};
    PromptState prompt_state{PromptState::Unknown};
    LeaseHolder lease_holder{LeaseHolder::None};
    uint64_t lease_epoch{0};
    bool alive{true};
    std::string tab_id{};
    std::string tab_title{};
    uint32_t tab_index{0};
    std::string foreground_process{};
};

struct WorkspaceStateFrame {
    std::vector<PaneSummary> panes;
};

struct PaneAttachFrame {
    std::string pane_id;
    uint64_t last_seen_seq{0};
    std::string ghostty_vt_version;
    uint32_t supported_codecs{kCodecBitRaw | kCodecBitZlib};
    std::string client_instance_id;
    bool force_formatter{false};
    uint64_t last_applied_input_seq{0};
};

struct PaneDeltaFrame {
    std::string pane_id;
    uint64_t seq{0};
    CompressionCodec codec{CompressionCodec::Raw};
    std::vector<uint8_t> data;
};

struct PaneSnapshotBeginFrame {
    std::string pane_id;
    uint64_t snapshot_seq{0};
    SnapshotFormat format{SnapshotFormat::GhosttySnapshot};
    CompressionCodec codec{CompressionCodec::Zlib};
    std::string ghostty_vt_version;
};

struct PaneSnapshotChunkFrame {
    std::string pane_id;
    uint64_t snapshot_seq{0};
    uint32_t chunk_index{0};
    std::vector<uint8_t> data;
};

struct PaneSnapshotEndFrame {
    std::string pane_id;
    uint64_t snapshot_seq{0};
    Sha256Digest uncompressed_sha256{};
    uint64_t uncompressed_size{0};
};

struct PaneInputFrame {
    std::string pane_id;
    std::string client_instance_id;
    uint64_t client_input_seq{0};
    std::vector<uint8_t> data;
};

struct InputAckFrame {
    std::string pane_id;
    std::string client_instance_id;
    uint64_t last_applied_input_seq{0};
};

struct LeaseAcquireFrame {
    std::string pane_id;
    uint64_t expected_epoch{0};
    uint16_t cols{80};
    uint16_t rows{24};
    bool force{false};
};

struct LeaseStateFrame {
    std::string pane_id;
    uint64_t lease_epoch{0};
    LeaseHolder holder{LeaseHolder::None};
    std::string holder_device_id;
    uint16_t cols{80};
    uint16_t rows{24};
};

struct LeaseReleaseFrame {
    std::string pane_id;
    uint64_t lease_epoch{0};
};

struct PingFrame {
    uint64_t nonce{0};
};

struct PongFrame {
    uint64_t nonce{0};
};

struct ErrorFrame {
    ErrorCode code{ErrorCode::InternalError};
    std::string reason;
};

struct RotatePrepareFrame {
    uint64_t next_epoch{0};
    std::string next_room_id;
    std::string next_room_token;
};

struct PaneManageFrame {
    PaneManageOp op{PaneManageOp::CreateTab};
    std::string target_pane_id;
    uint16_t cols{80};
    uint16_t rows{24};
    bool split_vertical{false};
};

struct PaneNotificationFrame {
    std::string pane_id;
    PaneNotificationKind kind{PaneNotificationKind::CommandFinished};
    bool has_exit_code{false};
    int32_t exit_code{0};
    std::string title;
    std::string body;
    uint64_t event_id{0};
};

struct LocalSpawnPaneFrame {
    std::string pane_id;
    std::string program;
    std::vector<std::string> argv;
    std::vector<std::pair<std::string, std::string>> env;
    std::string cwd;
    std::string history_path;
    uint16_t cols{80};
    uint16_t rows{24};
};

struct LocalPaneMetaFrame {
    std::string pane_id;
    std::string foreground_cwd;
    bool echo_off_canonical{true};
    PromptState prompt_state{PromptState::Unknown};
    int32_t exit_code{0};
    bool exited{false};
    std::string foreground_process{};
};

struct LocalConfigUpdateFrame {
    std::string relay_url;
    uint32_t idle_timeout_minutes{30};
    bool daemon_enabled{false};
    bool allow_remote_pane_manage{true};
    std::string direct_listen;
};

struct LocalPairControlFrame {
    PairControlOp op{PairControlOp::ReloadDevices};
    std::string device_id;
    std::string device_name;
    std::string relay_url;
    std::string static_pubkey_b64url;
    std::string room_secret_b64url;
};

struct LocalDetachPaneFrame {
    std::string pane_id;
};

struct LocalTerminatePaneFrame {
    std::string pane_id;
    int32_t signal{15};
};

struct TabLayoutEntry {
    std::string tab_id;
    std::string tab_title;
    uint32_t tab_index{0};
    std::vector<std::string> pane_ids;
};

struct LocalWorkspaceLayoutFrame {
    std::vector<TabLayoutEntry> tabs;
};

using FrameVariant = std::variant<
    WorkspaceStateFrame,
    PaneAttachFrame,
    PaneDeltaFrame,
    PaneSnapshotBeginFrame,
    PaneSnapshotChunkFrame,
    PaneSnapshotEndFrame,
    PaneInputFrame,
    InputAckFrame,
    LeaseAcquireFrame,
    LeaseStateFrame,
    LeaseReleaseFrame,
    PingFrame,
    PongFrame,
    ErrorFrame,
    RotatePrepareFrame,
    PaneManageFrame,
    PaneNotificationFrame,
    LocalSpawnPaneFrame,
    LocalPaneMetaFrame,
    LocalConfigUpdateFrame,
    LocalPairControlFrame,
    LocalDetachPaneFrame,
    LocalTerminatePaneFrame,
    LocalWorkspaceLayoutFrame>;

Result<std::vector<uint8_t>> encodeOuterEnvelope(OuterMessageType type,
                                                 std::span<const uint8_t> body);

struct OuterEnvelopeView {
    OuterMessageType type{OuterMessageType::NoiseTransport};
    std::span<const uint8_t> body;
};

Result<OuterEnvelopeView> parseOuterEnvelope(std::span<const uint8_t> raw);

Result<std::vector<uint8_t>> encodeRawInnerFrame(FrameType type,
                                                 std::span<const uint8_t> payload);
Result<RawInnerFrame> decodeRawInnerFrame(std::span<const uint8_t> raw);

Result<std::vector<uint8_t>> encodeFrame(const FrameVariant &frame);
Result<FrameVariant> decodeFrame(std::span<const uint8_t> raw);

// Internal Local IPC encode/decode helpers (implemented in LocalFrames.cpp).
Result<std::vector<uint8_t>> encodeLocalPayload(const FrameVariant &frame,
                                                FrameType &out_type);
Result<FrameVariant> decodeLocalPayload(FrameType type,
                                        std::span<const uint8_t> payload);

} // namespace ghostty_union::proto
