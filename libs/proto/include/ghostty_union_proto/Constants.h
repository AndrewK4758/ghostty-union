#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ghostty_union::proto {

enum class OuterMessageType : uint8_t {
    NoiseXX = 0x01,
    NoiseIK = 0x02,
    NoiseTransport = 0x03,
};

enum class FrameType : uint8_t {
    WorkspaceState = 0x01,
    PaneAttach = 0x02,
    PaneDelta = 0x03,
    PaneSnapshotBegin = 0x04,
    PaneSnapshotChunk = 0x05,
    PaneSnapshotEnd = 0x06,
    PaneInput = 0x07,
    InputAck = 0x08,
    LeaseAcquire = 0x09,
    LeaseState = 0x0A,
    LeaseRelease = 0x0B,
    Ping = 0x0C,
    Pong = 0x0D,
    Error = 0x0E,
    RotatePrepare = 0x0F,
    PaneManage = 0x10,
    PaneNotification = 0x11,
    FileOpenRequest = 0x12,
    FileOffer = 0x13,
    FileChunk = 0x14,
    FileAck = 0x15,

    LocalSpawnPane = 0x80,
    LocalPaneMeta = 0x81,
    LocalConfigUpdate = 0x82,
    LocalPairControl = 0x83,
    LocalDetachPane = 0x84,
    LocalTerminatePane = 0x85,
    LocalWorkspaceLayout = 0x86,
    LocalSendFile = 0x87,
};

enum class CompressionCodec : uint8_t {
    Raw = 0,
    Zlib = 1,
    ReservedZstd = 2,
};

enum class SnapshotFormat : uint8_t {
    GhosttySnapshot = 0,
    FormatterVt = 1,
};

enum class PromptState : uint8_t {
    Unknown = 0,
    Running = 1,
    WaitingForInput = 2,
};

enum class LeaseHolder : uint8_t {
    None = 0,
    Desktop = 1,
    Mobile = 2,
};

enum class PaneManageOp : uint8_t {
    CreateTab = 0,
    SplitPane = 1,
    CloseExitedPane = 2,
};

enum class PaneNotificationKind : uint8_t {
    CommandFinished = 0,
    NeedsAttention = 1,
    TerminalNotification = 2,
};

enum class FileAckStatus : uint8_t {
    Accept = 0,
    ChunkAck = 1,
    Completed = 2,
    Rejected = 3,
};

enum class PairControlOp : uint8_t {
    StartPair = 0,
    CancelPair = 1,
    CommitPairedDevice = 2,
    RevokeDevice = 3,
    ReloadDevices = 4,
    StartHandoff = 5,
    StopHandoff = 6,
};

inline constexpr uint32_t kCodecBitRaw = 1u << 0;
inline constexpr uint32_t kCodecBitZlib = 1u << 1;

inline constexpr size_t kOuterHeaderBytes = 1;
inline constexpr size_t kInnerHeaderBytes = 5;
inline constexpr size_t kAeadTagBytes = 16;
inline constexpr size_t kAeadKeyBytes = 32;
inline constexpr size_t kAeadNonceBytes = 12;
inline constexpr size_t kDhKeyBytes = 32;
inline constexpr size_t kHashBytes = 64;
inline constexpr size_t kSha256Bytes = 32;
inline constexpr size_t kRoomSecretBytes = 32;
inline constexpr size_t kAdmitKeyBytes = 32;

inline constexpr size_t kMaxHandshakeMessageBytes = 65535;
inline constexpr size_t kMaxInnerPayloadBytes = 1048576;      // 1 MiB
inline constexpr size_t kMaxInnerFrameBytes =
    kInnerHeaderBytes + kMaxInnerPayloadBytes;                 // 1,048,581 B
inline constexpr size_t kMaxValidTransportOuterBytes =
    kOuterHeaderBytes + kMaxInnerFrameBytes + kAeadTagBytes;   // 1,048,598 B
inline constexpr size_t kRelayMaxOuterWsBytes = 1048640;       // 1 MiB + 64 B
inline constexpr size_t kMaxWsControlPayloadBytes = 125;

inline constexpr uint16_t kWsCloseNormal = 1000;
inline constexpr uint16_t kWsCloseGoingAway = 1001;
inline constexpr uint16_t kWsCloseProtocolError = 1002;
inline constexpr uint16_t kWsCloseUnsupportedData = 1003;
inline constexpr uint16_t kWsCloseMessageTooBig = 1009;
inline constexpr uint16_t kWsCloseRoleReplaced = 4001;
inline constexpr uint16_t kWsCloseSlowReader = 4002;

inline constexpr size_t kMaxDeltaInflatedBytes = 1048576;      // 1 MiB
inline constexpr size_t kMaxSnapshotInflatedBytes = 67108864;  // 64 MiB
inline constexpr size_t kDefaultSeqRingCapacityBytes = 4194304;// 4 MiB
inline constexpr size_t kContinuationMaxBytes = 1048576;       // 1 MiB
inline constexpr uint64_t kMobileKittyImageStorageLimitBytes = 16777216; // 16 MiB
inline constexpr size_t kMaxErrorReasonBytes = 512;
inline constexpr size_t kMaxNotificationTitleBytes = 128;
inline constexpr size_t kMaxNotificationBodyBytes = 256;
inline constexpr uint64_t kMaxRemoteFileBytes = 16u * 1024u * 1024u; // 16 MiB
inline constexpr size_t kRemoteFileChunkUncompressedBytes = 128u * 1024u; // 128 KiB
inline constexpr size_t kMaxRemoteFileNameBytes = 255;
inline constexpr size_t kMaxRemoteFileMimeBytes = 128;
inline constexpr size_t kMaxRemoteFileReasonBytes = 256;
inline constexpr size_t kMaxRemoteFileChunkBytes = kMaxInnerPayloadBytes - 64;
inline constexpr size_t kMaxTitleBytes = 512;
inline constexpr size_t kMaxTabIdBytes = 64;
inline constexpr size_t kMaxTabTitleBytes = 512;
inline constexpr size_t kMaxForegroundProcessBytes = 128;
inline constexpr size_t kMaxPathBytes = 4096;
inline constexpr size_t kMaxVtVersionBytes = 64;
inline constexpr size_t kMaxDeviceIdBytes = 128;
inline constexpr size_t kMaxDeviceNameBytes = 128;
inline constexpr size_t kMaxRelayUrlBytes = 2048;
inline constexpr size_t kMaxDirectEndpointBytes = 256;
inline constexpr size_t kMaxArgBytes = 8192;
inline constexpr size_t kMaxEnvKeyBytes = 1024;
inline constexpr size_t kMaxEnvValBytes = 16384;
inline constexpr size_t kMaxKeyB64Bytes = 128;
inline constexpr size_t kMaxPaneCount = 1024;
inline constexpr size_t kMaxTabCount = 1024;
inline constexpr size_t kMaxArgvCount = 512;
inline constexpr size_t kMaxEnvCount = 1024;
inline constexpr size_t kMaxHostNameBytes = 64;
inline constexpr size_t kMaxDedupLedgerEntries = 1024;
inline constexpr size_t kUuidCanonicalLength = 36;

inline constexpr std::string_view kDefaultTabId = "default";
inline constexpr std::string_view kDefaultTabTitle = "Terminal";

inline constexpr uint64_t kPairingUriTtlSeconds = 300;
inline constexpr uint64_t kRoomEpochSeconds = 3300;
inline constexpr uint64_t kRotatePrepareLeadSeconds = 60;

inline constexpr std::string_view kRoomIdDomain = "gu-room-id-v1";
inline constexpr std::string_view kRoomTokenDomain = "gu-room-token-v1";
inline constexpr std::string_view kPairingUriPrefix = "ghostty-union://pair/v1";

inline constexpr bool isMutatingFrameType(FrameType type) noexcept {
    return type == FrameType::PaneInput ||
           type == FrameType::LeaseAcquire ||
           type == FrameType::LeaseRelease ||
           type == FrameType::PaneManage;
}

inline constexpr bool isSupportedCodec(uint8_t codec) noexcept {
    return codec == static_cast<uint8_t>(CompressionCodec::Raw) ||
           codec == static_cast<uint8_t>(CompressionCodec::Zlib);
}

inline constexpr bool isSafeRemoteFilename(std::string_view name) noexcept {
    if (name.empty() || name.size() > kMaxRemoteFileNameBytes) return false;
    if (name == "." || name == "..") return false;
    for (const unsigned char c : name) {
        if (c < 0x20u || c == 0x7Fu || c == '/' || c == '\\' || c == '\0') {
            return false;
        }
    }
    return true;
}

inline constexpr bool isRemoteWireFrameType(uint8_t raw) noexcept {
    return raw >= 0x01 && raw <= 0x15;
}

inline constexpr bool isLocalIpcFrameType(uint8_t raw) noexcept {
    return raw >= 0x80 && raw <= 0x87;
}

inline constexpr bool isKnownFrameType(uint8_t raw) noexcept {
    return isRemoteWireFrameType(raw) || isLocalIpcFrameType(raw);
}

} // namespace ghostty_union::proto
