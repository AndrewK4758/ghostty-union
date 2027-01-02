#include "ghostty_union_mobile_core/ProtoBridge.h"

#include <cstring>

#include <ghostty/vt/version.h>

namespace ghostty_union::mobile_core {

namespace {

proto::Result<proto::Key32> decodeKey32B64Url(std::string_view b64) {
    auto bytes = proto::base64UrlDecodeNoPad(b64, proto::kDhKeyBytes);
    if (!bytes) return bytes.error();
    proto::Key32 key{};
    std::memcpy(key.data(), bytes.value().data(), key.size());
    return key;
}

} // namespace

ParsedPairingInfo::~ParsedPairingInfo() {
    proto::secureWipeString(admit_hex64);
    proto::secureWipeString(room_secret_b64url);
}

GeneratedKeypairB64::~GeneratedKeypairB64() {
    proto::secureWipeString(private_key_b64url);
}

proto::Result<ParsedPairingInfo> parsePairingUriBridge(
    std::string_view uri,
    bool allow_loopback_ws) {
    if (auto init = proto::ensureCryptoInit(); !init) return init.error();
    auto parsed = proto::parsePairingUri(uri, {allow_loopback_ws});
    if (!parsed) return parsed.error();

    auto admit_hex = proto::admitKeyToBearerHex(parsed.value().admit_key.span());
    if (!admit_hex) return admit_hex.error();
    auto pub_b64 = proto::base64UrlEncodeNoPad(parsed.value().host_static_pubkey);
    if (!pub_b64) return pub_b64.error();
    auto sec_b64 = proto::base64UrlEncodeNoPad(parsed.value().room_derivation_secret.span());
    if (!sec_b64) return sec_b64.error();

    ParsedPairingInfo out;
    out.relay_url = std::move(parsed.value().relay_url);
    out.admit_hex64 = std::move(admit_hex.value());
    out.host_pub_b64url = std::move(pub_b64.value());
    out.room_secret_b64url = std::move(sec_b64.value());
    out.host_name = std::move(parsed.value().host_name);
    out.direct_endpoint = std::move(parsed.value().direct_endpoint);
    return out;
}

bool validateDirectEndpointBridge(std::string_view endpoint) {
    return proto::validateDirectEndpoint(endpoint).ok();
}

proto::Result<GeneratedKeypairB64> generateClientKeypairBridge() {
    if (auto init = proto::ensureCryptoInit(); !init) return init.error();
    auto kp = proto::generateX25519Keypair();
    if (!kp) return kp.error();
    auto priv_b64 = proto::base64UrlEncodeNoPad(kp.value().private_key);
    auto pub_b64 = proto::base64UrlEncodeNoPad(kp.value().public_key);
    kp.value().wipe();
    if (!priv_b64) return priv_b64.error();
    if (!pub_b64) return pub_b64.error();
    GeneratedKeypairB64 out;
    out.private_key_b64url = std::move(priv_b64.value());
    out.public_key_b64url = std::move(pub_b64.value());
    return out;
}

proto::Result<proto::DerivedRoom> deriveRoomBridge(
    std::string_view room_secret_b64url,
    uint64_t epoch) {
    if (auto init = proto::ensureCryptoInit(); !init) return init.error();
    auto secret = decodeKey32B64Url(room_secret_b64url);
    if (!secret) return secret.error();
    auto res = proto::deriveRoom(secret.value(), epoch);
    proto::secureZero(secret.value().data(), secret.value().size());
    return res;
}

proto::Result<void> verifyRotatePrepareBridge(
    std::string_view room_secret_b64url,
    uint64_t current_epoch,
    uint64_t next_epoch,
    std::string_view next_room_id,
    std::string_view next_room_token) {
    if (auto init = proto::ensureCryptoInit(); !init) return init.error();
    auto secret = decodeKey32B64Url(room_secret_b64url);
    if (!secret) return secret.error();
    proto::RotatePrepareFrame frame{
        next_epoch, std::string(next_room_id), std::string(next_room_token)};
    auto res = proto::verifyRotatePrepare(secret.value(), current_epoch, frame);
    proto::secureZero(secret.value().data(), secret.value().size());
    return res;
}

proto::Result<std::vector<uint8_t>> decompressDeltaBridge(
    std::span<const uint8_t> payload,
    uint8_t raw_codec) {
    return proto::decompressSingleFrame(payload, raw_codec, proto::kMaxDeltaInflatedBytes);
}

MobileNoiseSession::MobileNoiseSession(std::unique_ptr<proto::NoisePeerSession> session,
                                       proto::Key32 expected_host_pub)
    : session_(std::move(session)), expected_host_pub_(expected_host_pub) {}

MobileNoiseSession::~MobileNoiseSession() {
    proto::secureZero(expected_host_pub_.data(), expected_host_pub_.size());
}

proto::Result<std::unique_ptr<MobileNoiseSession>> MobileNoiseSession::create(
    std::string_view client_private_key_b64url,
    std::string_view expected_host_pub_b64url) {
    if (auto init = proto::ensureCryptoInit(); !init) return init.error();
    auto priv = decodeKey32B64Url(client_private_key_b64url);
    if (!priv) return priv.error();
    auto host_pub = decodeKey32B64Url(expected_host_pub_b64url);
    if (!host_pub) {
        proto::secureZero(priv.value().data(), priv.value().size());
        return host_pub.error();
    }
    auto kp = proto::x25519KeypairFromPrivate(priv.value());
    proto::secureZero(priv.value().data(), priv.value().size());
    if (!kp) return kp.error();

    auto peer = std::make_unique<proto::NoisePeerSession>(
        proto::NoiseRole::Initiator, kp.value(), std::vector<proto::Key32>{host_pub.value()});
    kp.value().wipe();
    return std::unique_ptr<MobileNoiseSession>(
        new MobileNoiseSession(std::move(peer), host_pub.value()));
}

proto::Result<std::vector<uint8_t>> MobileNoiseSession::startXX() {
    return session_->startXX(expected_host_pub_);
}

proto::Result<std::vector<uint8_t>> MobileNoiseSession::startIK() {
    return session_->startIK(expected_host_pub_);
}

proto::Result<HandshakeStepResult> MobileNoiseSession::handleOuterMessage(
    std::span<const uint8_t> outer_bytes) {
    auto res = session_->handleOuterMessage(outer_bytes);
    if (!res) return res.error();

    if (res.value().inner_frame_bytes.has_value() &&
        !res.value().inner_frame_bytes->empty()) {
        const uint8_t raw_type = (*res.value().inner_frame_bytes)[0];
        if (!proto::isRemoteWireFrameType(raw_type)) {
            return {proto::ErrorCode::AuthRejected, "local_frame_disallowed_on_wan"};
        }
    }

    HandshakeStepResult out;
    out.outbound_outer = std::move(res.value().outbound_outer_frame);
    out.inner_frame = std::move(res.value().inner_frame_bytes);
    out.handshake_completed = res.value().handshake_completed;
    out.promoted_pending = res.value().promoted_pending_transport;
    out.has_active_transport = session_->hasActiveTransport();
    return out;
}

proto::Result<std::vector<uint8_t>> MobileNoiseSession::encryptInnerFrame(
    std::span<const uint8_t> inner_frame_bytes) {
    if (inner_frame_bytes.empty() || !proto::isRemoteWireFrameType(inner_frame_bytes[0])) {
        return {proto::ErrorCode::AuthRejected, "disallowed_remote_frame_type"};
    }
    return session_->encryptTransport(inner_frame_bytes);
}

bool MobileNoiseSession::hasActiveTransport() const noexcept {
    return session_ && session_->hasActiveTransport();
}

void MobileSnapshotAssembler::reset() noexcept {
    active_ = false;
    pane_id_.clear();
    snapshot_seq_ = 0;
    expected_chunk_index_ = 0;
    vt_version_.clear();
    inflater_ = proto::StreamingSnapshotInflater{};
}

proto::Result<void> MobileSnapshotAssembler::begin(
    const proto::PaneSnapshotBeginFrame &header) {
    reset();
    auto r = inflater_.begin(static_cast<uint8_t>(header.codec),
                             proto::kMaxSnapshotInflatedBytes);
    if (!r) return r.error();
    active_ = true;
    pane_id_ = header.pane_id;
    snapshot_seq_ = header.snapshot_seq;
    expected_chunk_index_ = 0;
    format_ = header.format;
    vt_version_ = header.ghostty_vt_version;
    return {};
}

proto::Result<void> MobileSnapshotAssembler::feedChunk(
    const proto::PaneSnapshotChunkFrame &chunk) {
    if (!active_) return {proto::ErrorCode::InvalidState, "no_active_snapshot"};
    if (chunk.pane_id != pane_id_ || chunk.snapshot_seq != snapshot_seq_ ||
        chunk.chunk_index != expected_chunk_index_) {
        reset();
        return {proto::ErrorCode::MalformedFrame, "snapshot_chunk_mismatch"};
    }
    auto r = inflater_.feedChunk(chunk.data);
    if (!r) {
        reset();
        return r.error();
    }
    ++expected_chunk_index_;
    return {};
}

proto::Result<CompletedSnapshot> MobileSnapshotAssembler::finish(
    const proto::PaneSnapshotEndFrame &end_frame) {
    if (!active_) return {proto::ErrorCode::InvalidState, "no_active_snapshot"};
    if (end_frame.pane_id != pane_id_ || end_frame.snapshot_seq != snapshot_seq_) {
        reset();
        return {proto::ErrorCode::MalformedFrame, "snapshot_end_mismatch"};
    }
    auto inflated = inflater_.finish(end_frame.uncompressed_sha256,
                                     end_frame.uncompressed_size);
    if (!inflated) {
        reset();
        return inflated.error();
    }
    CompletedSnapshot out;
    out.pane_id = std::move(pane_id_);
    out.snapshot_seq = snapshot_seq_;
    out.format = format_;
    out.ghostty_vt_version = std::move(vt_version_);
    out.payload = std::move(inflated.value());
    reset();
    return out;
}

proto::Result<std::vector<uint8_t>> encodePaneAttachBridge(
    std::string_view pane_id,
    uint64_t last_seen_seq,
    std::string_view client_instance_id,
    bool force_formatter,
    uint64_t last_applied_input_seq) {
    proto::PaneAttachFrame f;
    f.pane_id = std::string(pane_id);
    f.last_seen_seq = last_seen_seq;
    f.ghostty_vt_version = GHOSTTY_VT_VERSION;
    f.supported_codecs = proto::kCodecBitRaw | proto::kCodecBitZlib;
    f.client_instance_id = std::string(client_instance_id);
    f.force_formatter = force_formatter;
    f.last_applied_input_seq = last_applied_input_seq;
    return proto::encodeFrame(f);
}

proto::Result<std::vector<uint8_t>> encodePaneInputBridge(
    std::string_view pane_id,
    std::string_view client_instance_id,
    uint64_t client_input_seq,
    std::span<const uint8_t> data) {
    proto::PaneInputFrame f;
    f.pane_id = std::string(pane_id);
    f.client_instance_id = std::string(client_instance_id);
    f.client_input_seq = client_input_seq;
    f.data.assign(data.begin(), data.end());
    return proto::encodeFrame(f);
}

proto::Result<std::vector<uint8_t>> encodeLeaseAcquireBridge(
    std::string_view pane_id,
    uint64_t expected_epoch,
    uint16_t cols,
    uint16_t rows,
    bool force) {
    proto::LeaseAcquireFrame f;
    f.pane_id = std::string(pane_id);
    f.expected_epoch = expected_epoch;
    f.cols = cols;
    f.rows = rows;
    f.force = force;
    return proto::encodeFrame(f);
}

proto::Result<std::vector<uint8_t>> encodeLeaseReleaseBridge(
    std::string_view pane_id,
    uint64_t lease_epoch) {
    return proto::encodeFrame(proto::LeaseReleaseFrame{std::string(pane_id), lease_epoch});
}

proto::Result<std::vector<uint8_t>> encodePaneManageBridge(
    proto::PaneManageOp op,
    std::string_view target_pane_id,
    uint16_t cols,
    uint16_t rows,
    bool split_vertical) {
    proto::PaneManageFrame f;
    f.op = op;
    f.target_pane_id = std::string(target_pane_id);
    f.cols = cols;
    f.rows = rows;
    f.split_vertical = split_vertical;
    return proto::encodeFrame(f);
}

proto::Result<std::vector<uint8_t>> encodePaneNotificationBridge(
    const proto::PaneNotificationFrame &frame) {
    return proto::encodeFrame(frame);
}

proto::Result<std::vector<uint8_t>> encodeFileOpenRequestBridge(
    std::string_view pane_id,
    std::string_view path,
    uint64_t request_id) {
    proto::FileOpenRequestFrame f;
    f.pane_id = std::string(pane_id);
    f.path = std::string(path);
    f.request_id = request_id;
    return proto::encodeFrame(f);
}

proto::Result<std::vector<uint8_t>> encodeFileAckBridge(
    std::string_view transfer_id,
    proto::FileAckStatus status,
    uint32_t next_chunk_index,
    std::string_view reason) {
    proto::FileAckFrame f;
    f.transfer_id = std::string(transfer_id);
    f.status = status;
    f.next_chunk_index = next_chunk_index;
    f.reason = std::string(reason);
    return proto::encodeFrame(f);
}

proto::Result<std::vector<uint8_t>> encodePingBridge(uint64_t nonce) {
    return proto::encodeFrame(proto::PingFrame{nonce});
}

proto::Result<std::vector<uint8_t>> encodePongBridge(uint64_t nonce) {
    return proto::encodeFrame(proto::PongFrame{nonce});
}

proto::Result<proto::FrameVariant> decodeRemoteFrameBridge(
    std::span<const uint8_t> inner_bytes) {
    if (inner_bytes.empty() || !proto::isRemoteWireFrameType(inner_bytes[0])) {
        return {proto::ErrorCode::AuthRejected, "local_frame_disallowed_on_wan"};
    }
    return proto::decodeFrame(inner_bytes);
}

} // namespace ghostty_union::mobile_core
