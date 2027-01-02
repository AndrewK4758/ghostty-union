#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/Error.h"
#include "ghostty_union_proto/NoiseSession.h"
#include "ghostty_union_proto/PairingUri.h"
#include "ghostty_union_proto/WireFrames.h"
#include "ghostty_union_proto/ZlibCodec.h"

namespace ghostty_union::mobile_core {

struct ParsedPairingInfo {
    std::string relay_url;
    std::string admit_hex64;
    std::string host_pub_b64url;
    std::string room_secret_b64url;
    std::string host_name;
    std::string direct_endpoint;

    ~ParsedPairingInfo();
    ParsedPairingInfo() = default;
    ParsedPairingInfo(ParsedPairingInfo &&) noexcept = default;
    ParsedPairingInfo &operator=(ParsedPairingInfo &&) noexcept = default;
    ParsedPairingInfo(const ParsedPairingInfo &) = delete;
    ParsedPairingInfo &operator=(const ParsedPairingInfo &) = delete;
};

struct GeneratedKeypairB64 {
    std::string private_key_b64url;
    std::string public_key_b64url;

    ~GeneratedKeypairB64();
    GeneratedKeypairB64() = default;
    GeneratedKeypairB64(GeneratedKeypairB64 &&) noexcept = default;
    GeneratedKeypairB64 &operator=(GeneratedKeypairB64 &&) noexcept = default;
    GeneratedKeypairB64(const GeneratedKeypairB64 &) = delete;
    GeneratedKeypairB64 &operator=(const GeneratedKeypairB64 &) = delete;
};

struct HandshakeStepResult {
    std::optional<std::vector<uint8_t>> outbound_outer;
    std::optional<std::vector<uint8_t>> inner_frame;
    bool handshake_completed{false};
    bool promoted_pending{false};
    bool has_active_transport{false};
};

proto::Result<ParsedPairingInfo> parsePairingUriBridge(
    std::string_view uri,
    bool allow_loopback_ws = false);

bool validateDirectEndpointBridge(std::string_view endpoint);

proto::Result<GeneratedKeypairB64> generateClientKeypairBridge();

proto::Result<proto::DerivedRoom> deriveRoomBridge(
    std::string_view room_secret_b64url,
    uint64_t epoch);

proto::Result<void> verifyRotatePrepareBridge(
    std::string_view room_secret_b64url,
    uint64_t current_epoch,
    uint64_t next_epoch,
    std::string_view next_room_id,
    std::string_view next_room_token);

proto::Result<std::vector<uint8_t>> decompressDeltaBridge(
    std::span<const uint8_t> payload,
    uint8_t raw_codec);

class MobileNoiseSession {
public:
    static proto::Result<std::unique_ptr<MobileNoiseSession>> create(
        std::string_view client_private_key_b64url,
        std::string_view expected_host_pub_b64url);

    ~MobileNoiseSession();
    MobileNoiseSession(const MobileNoiseSession &) = delete;
    MobileNoiseSession &operator=(const MobileNoiseSession &) = delete;

    proto::Result<std::vector<uint8_t>> startXX();
    proto::Result<std::vector<uint8_t>> startIK();
    proto::Result<HandshakeStepResult> handleOuterMessage(
        std::span<const uint8_t> outer_bytes);
    proto::Result<std::vector<uint8_t>> encryptInnerFrame(
        std::span<const uint8_t> inner_frame_bytes);

    [[nodiscard]] bool hasActiveTransport() const noexcept;

private:
    MobileNoiseSession(std::unique_ptr<proto::NoisePeerSession> session,
                       proto::Key32 expected_host_pub);

    std::unique_ptr<proto::NoisePeerSession> session_;
    proto::Key32 expected_host_pub_{};
};

struct CompletedSnapshot {
    std::string pane_id;
    uint64_t snapshot_seq{0};
    proto::SnapshotFormat format{proto::SnapshotFormat::GhosttySnapshot};
    std::string ghostty_vt_version;
    std::vector<uint8_t> payload;
};

class MobileSnapshotAssembler {
public:
    proto::Result<void> begin(const proto::PaneSnapshotBeginFrame &header);
    proto::Result<void> feedChunk(const proto::PaneSnapshotChunkFrame &chunk);
    proto::Result<CompletedSnapshot> finish(const proto::PaneSnapshotEndFrame &end_frame);
    void reset() noexcept;

    [[nodiscard]] bool inProgress() const noexcept { return active_; }

private:
    bool active_{false};
    std::string pane_id_;
    uint64_t snapshot_seq_{0};
    uint32_t expected_chunk_index_{0};
    proto::SnapshotFormat format_{proto::SnapshotFormat::GhosttySnapshot};
    std::string vt_version_;
    proto::StreamingSnapshotInflater inflater_;
};

// Wire frame helpers restricting all remote traffic to 0x01..0x15.
proto::Result<std::vector<uint8_t>> encodePaneAttachBridge(
    std::string_view pane_id,
    uint64_t last_seen_seq,
    std::string_view client_instance_id,
    bool force_formatter,
    uint64_t last_applied_input_seq = 0);

proto::Result<std::vector<uint8_t>> encodePaneInputBridge(
    std::string_view pane_id,
    std::string_view client_instance_id,
    uint64_t client_input_seq,
    std::span<const uint8_t> data);

proto::Result<std::vector<uint8_t>> encodeLeaseAcquireBridge(
    std::string_view pane_id,
    uint64_t expected_epoch,
    uint16_t cols,
    uint16_t rows,
    bool force);

proto::Result<std::vector<uint8_t>> encodeLeaseReleaseBridge(
    std::string_view pane_id,
    uint64_t lease_epoch);

proto::Result<std::vector<uint8_t>> encodePaneManageBridge(
    proto::PaneManageOp op,
    std::string_view target_pane_id,
    uint16_t cols,
    uint16_t rows,
    bool split_vertical);

proto::Result<std::vector<uint8_t>> encodePaneNotificationBridge(
    const proto::PaneNotificationFrame &frame);

proto::Result<std::vector<uint8_t>> encodeFileOpenRequestBridge(
    std::string_view pane_id,
    std::string_view path,
    uint64_t request_id);

proto::Result<std::vector<uint8_t>> encodeFileAckBridge(
    std::string_view transfer_id,
    proto::FileAckStatus status,
    uint32_t next_chunk_index,
    std::string_view reason);

proto::Result<std::vector<uint8_t>> encodePingBridge(uint64_t nonce);
proto::Result<std::vector<uint8_t>> encodePongBridge(uint64_t nonce);

proto::Result<proto::FrameVariant> decodeRemoteFrameBridge(
    std::span<const uint8_t> inner_bytes);

} // namespace ghostty_union::mobile_core
