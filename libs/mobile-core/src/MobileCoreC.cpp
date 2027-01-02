#include "ghostty_union_mobile_core/MobileCoreC.h"

#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <string_view>

#include "ghostty_union_mobile_core/FileTransferBridge.h"
#include "ghostty_union_mobile_core/MobileSessionCore.h"
#include "ghostty_union_mobile_core/ProtoBridge.h"
#include "ghostty_union_mobile_core/TerminalBridge.h"
#include "ghostty_union_proto/CryptoUtil.h"

struct GuMobileNoiseSession {
    std::unique_ptr<ghostty_union::mobile_core::MobileNoiseSession> impl;
};

struct GuMobileSnapshotAssembler {
    std::unique_ptr<ghostty_union::mobile_core::MobileSnapshotAssembler> impl;
};

struct GuMobileFileReceiver {
    std::unique_ptr<ghostty_union::mobile_core::MobileFileReceiver> impl;
};

struct GuMobileTerminal {
    std::unique_ptr<ghostty_union::mobile_core::TerminalBridge> impl;
};

struct GuMobileSession {
    std::unique_ptr<ghostty_union::mobile_core::MobileSessionCore> impl;
};

namespace {

namespace mc = ghostty_union::mobile_core;
namespace proto = ghostty_union::proto;

char *dupCString(std::string_view sv) {
    auto *p = static_cast<char *>(std::malloc(sv.size() + 1));
    if (!p) return nullptr;
    if (!sv.empty()) {
        std::memcpy(p, sv.data(), sv.size());
    }
    p[sv.size()] = '\0';
    return p;
}

GuMobileBytes copyBytes(std::span<const uint8_t> src) {
    GuMobileBytes out{nullptr, 0};
    if (src.empty()) return out;
    auto *p = static_cast<uint8_t *>(std::malloc(src.size()));
    if (!p) return out;
    std::memcpy(p, src.data(), src.size());
    out.data = p;
    out.len = src.size();
    return out;
}

void setErr(GuMobileString *out_err, std::string_view msg) {
    if (!out_err) return;
    gu_mobile_free_string(out_err);
    out_err->data = dupCString(msg);
}

void wipeAndFreeCString(char *&ptr) noexcept {
    if (!ptr) return;
    const size_t n = std::strlen(ptr);
    if (n > 0) proto::secureZero(ptr, n);
    std::free(ptr);
    ptr = nullptr;
}

bool assignResultBytes(const proto::Result<std::vector<uint8_t>> &res,
                       GuMobileBytes *out_bytes,
                       GuMobileString *out_err) {
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    *out_bytes = copyBytes(res.value());
    if (!res.value().empty() && !out_bytes->data) {
        setErr(out_err, "out_of_memory");
        return false;
    }
    return true;
}

} // namespace

extern "C" {

void gu_mobile_free_bytes(GuMobileBytes *buf) {
    if (!buf) return;
    if (buf->data) {
        if (buf->len > 0) proto::secureZero(buf->data, buf->len);
        std::free(buf->data);
        buf->data = nullptr;
    }
    buf->len = 0;
}

void gu_mobile_free_string(GuMobileString *str) {
    if (!str) return;
    wipeAndFreeCString(str->data);
}

void gu_mobile_free_pairing_info(GuMobilePairingInfo *info) {
    if (!info) return;
    wipeAndFreeCString(info->relay_url);
    wipeAndFreeCString(info->admit_hex64);
    wipeAndFreeCString(info->host_pub_b64url);
    wipeAndFreeCString(info->room_secret_b64url);
    wipeAndFreeCString(info->host_name);
    wipeAndFreeCString(info->direct_endpoint);
}

void gu_mobile_free_keypair(GuMobileKeypair *kp) {
    if (!kp) return;
    wipeAndFreeCString(kp->private_key_b64url);
    wipeAndFreeCString(kp->public_key_b64url);
}

void gu_mobile_free_derived_room(GuMobileDerivedRoom *room) {
    if (!room) return;
    wipeAndFreeCString(room->room_id);
    wipeAndFreeCString(room->room_token);
    room->epoch = 0;
}

void gu_mobile_free_handshake_step(GuMobileHandshakeStep *step) {
    if (!step) return;
    gu_mobile_free_bytes(&step->outbound_outer);
    gu_mobile_free_bytes(&step->inner_frame);
    step->handshake_completed = false;
    step->promoted_pending = false;
    step->has_active_transport = false;
}

void gu_mobile_free_completed_file(GuMobileCompletedFile *file) {
    if (!file) return;
    wipeAndFreeCString(file->transfer_id);
    wipeAndFreeCString(file->filename);
    wipeAndFreeCString(file->mime_type);
    gu_mobile_free_bytes(&file->payload);
    file->request_id = 0;
}

bool gu_mobile_parse_pairing_uri(const char *uri,
                                 bool allow_loopback_ws,
                                 GuMobilePairingInfo *out_info,
                                 GuMobileString *out_err) {
    if (!uri || !out_info) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_info = {};
    auto res = mc::parsePairingUriBridge(uri, allow_loopback_ws);
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    auto &v = res.value();
    out_info->relay_url = dupCString(v.relay_url);
    out_info->admit_hex64 = dupCString(v.admit_hex64);
    out_info->host_pub_b64url = dupCString(v.host_pub_b64url);
    out_info->room_secret_b64url = dupCString(v.room_secret_b64url);
    out_info->host_name = dupCString(v.host_name);
    out_info->direct_endpoint = dupCString(v.direct_endpoint);
    if (!out_info->relay_url || !out_info->admit_hex64 || !out_info->host_pub_b64url ||
        !out_info->room_secret_b64url || !out_info->host_name || !out_info->direct_endpoint) {
        gu_mobile_free_pairing_info(out_info);
        setErr(out_err, "out_of_memory");
        return false;
    }
    return true;
}

bool gu_mobile_validate_direct_endpoint(const char *endpoint) {
    if (!endpoint) return false;
    return mc::validateDirectEndpointBridge(endpoint);
}

bool gu_mobile_generate_keypair(GuMobileKeypair *out_kp, GuMobileString *out_err) {
    if (!out_kp) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_kp = {};
    auto res = mc::generateClientKeypairBridge();
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    out_kp->private_key_b64url = dupCString(res.value().private_key_b64url);
    out_kp->public_key_b64url = dupCString(res.value().public_key_b64url);
    if (!out_kp->private_key_b64url || !out_kp->public_key_b64url) {
        gu_mobile_free_keypair(out_kp);
        setErr(out_err, "out_of_memory");
        return false;
    }
    return true;
}

bool gu_mobile_derive_room(const char *room_secret_b64url,
                           uint64_t epoch,
                           GuMobileDerivedRoom *out_room,
                           GuMobileString *out_err) {
    if (!room_secret_b64url || !out_room) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_room = {};
    auto res = mc::deriveRoomBridge(room_secret_b64url, epoch);
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    out_room->epoch = res.value().epoch;
    out_room->room_id = dupCString(res.value().room_id);
    out_room->room_token = dupCString(res.value().room_token);
    proto::secureWipeString(res.value().room_token);
    if (!out_room->room_id || !out_room->room_token) {
        gu_mobile_free_derived_room(out_room);
        setErr(out_err, "out_of_memory");
        return false;
    }
    return true;
}

bool gu_mobile_verify_rotate_prepare(const char *room_secret_b64url,
                                     uint64_t current_epoch,
                                     uint64_t next_epoch,
                                     const char *next_room_id,
                                     const char *next_room_token,
                                     GuMobileString *out_err) {
    if (!room_secret_b64url || !next_room_id || !next_room_token) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    auto res = mc::verifyRotatePrepareBridge(
        room_secret_b64url, current_epoch, next_epoch, next_room_id, next_room_token);
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    return true;
}

bool gu_mobile_decompress_delta(const uint8_t *payload,
                                size_t payload_len,
                                uint8_t raw_codec,
                                GuMobileBytes *out_plain,
                                GuMobileString *out_err) {
    if (!out_plain || (!payload && payload_len > 0)) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_plain = {};
    return assignResultBytes(
        mc::decompressDeltaBridge(std::span<const uint8_t>(payload, payload_len), raw_codec),
        out_plain,
        out_err);
}

GuMobileNoiseSession *gu_mobile_noise_create(const char *client_private_key_b64url,
                                             const char *expected_host_pub_b64url,
                                             GuMobileString *out_err) {
    if (!client_private_key_b64url || !expected_host_pub_b64url) {
        setErr(out_err, "invalid_argument");
        return nullptr;
    }
    auto res = mc::MobileNoiseSession::create(client_private_key_b64url,
                                              expected_host_pub_b64url);
    if (!res) {
        setErr(out_err, res.error().message);
        return nullptr;
    }
    auto *wrap = new (std::nothrow) GuMobileNoiseSession{std::move(res.value())};
    if (!wrap) {
        setErr(out_err, "out_of_memory");
        return nullptr;
    }
    return wrap;
}

void gu_mobile_noise_destroy(GuMobileNoiseSession *session) {
    delete session;
}

bool gu_mobile_noise_start_xx(GuMobileNoiseSession *session,
                              GuMobileBytes *out_msg1,
                              GuMobileString *out_err) {
    if (!session || !session->impl || !out_msg1) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_msg1 = {};
    return assignResultBytes(session->impl->startXX(), out_msg1, out_err);
}

bool gu_mobile_noise_start_ik(GuMobileNoiseSession *session,
                              GuMobileBytes *out_msg1,
                              GuMobileString *out_err) {
    if (!session || !session->impl || !out_msg1) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_msg1 = {};
    return assignResultBytes(session->impl->startIK(), out_msg1, out_err);
}

bool gu_mobile_noise_handle_outer(GuMobileNoiseSession *session,
                                  const uint8_t *outer,
                                  size_t outer_len,
                                  GuMobileHandshakeStep *out_step,
                                  GuMobileString *out_err) {
    if (!session || !session->impl || !out_step || (!outer && outer_len > 0)) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_step = {};
    auto res = session->impl->handleOuterMessage(std::span<const uint8_t>(outer, outer_len));
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    if (res.value().outbound_outer.has_value()) {
        out_step->outbound_outer = copyBytes(*res.value().outbound_outer);
        if (!res.value().outbound_outer->empty() && !out_step->outbound_outer.data) {
            setErr(out_err, "out_of_memory");
            return false;
        }
    }
    if (res.value().inner_frame.has_value()) {
        out_step->inner_frame = copyBytes(*res.value().inner_frame);
        if (!res.value().inner_frame->empty() && !out_step->inner_frame.data) {
            gu_mobile_free_handshake_step(out_step);
            setErr(out_err, "out_of_memory");
            return false;
        }
    }
    out_step->handshake_completed = res.value().handshake_completed;
    out_step->promoted_pending = res.value().promoted_pending;
    out_step->has_active_transport = res.value().has_active_transport;
    return true;
}

bool gu_mobile_noise_encrypt_inner(GuMobileNoiseSession *session,
                                   const uint8_t *inner,
                                   size_t inner_len,
                                   GuMobileBytes *out_outer,
                                   GuMobileString *out_err) {
    if (!session || !session->impl || !out_outer || (!inner && inner_len > 0)) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_outer = {};
    return assignResultBytes(
        session->impl->encryptInnerFrame(std::span<const uint8_t>(inner, inner_len)),
        out_outer,
        out_err);
}

bool gu_mobile_noise_has_transport(const GuMobileNoiseSession *session) {
    return session && session->impl && session->impl->hasActiveTransport();
}

GuMobileSnapshotAssembler *gu_mobile_snapshot_create(void) {
    auto impl = std::make_unique<mc::MobileSnapshotAssembler>();
    auto *wrap = new (std::nothrow) GuMobileSnapshotAssembler{std::move(impl)};
    return wrap;
}

void gu_mobile_snapshot_destroy(GuMobileSnapshotAssembler *assembler) {
    delete assembler;
}

void gu_mobile_snapshot_reset(GuMobileSnapshotAssembler *assembler) {
    if (assembler && assembler->impl) {
        assembler->impl->reset();
    }
}

bool gu_mobile_snapshot_begin(GuMobileSnapshotAssembler *assembler,
                              const char *pane_id,
                              uint64_t snapshot_seq,
                              uint8_t format,
                              uint8_t codec,
                              const char *vt_version,
                              GuMobileString *out_err) {
    if (!assembler || !assembler->impl || !pane_id || !vt_version || format > 1) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    proto::PaneSnapshotBeginFrame f;
    f.pane_id = pane_id;
    f.snapshot_seq = snapshot_seq;
    f.format = static_cast<proto::SnapshotFormat>(format);
    f.codec = static_cast<proto::CompressionCodec>(codec);
    f.ghostty_vt_version = vt_version;
    auto r = assembler->impl->begin(f);
    if (!r) {
        setErr(out_err, r.error().message);
        return false;
    }
    return true;
}

bool gu_mobile_snapshot_feed(GuMobileSnapshotAssembler *assembler,
                             const char *pane_id,
                             uint64_t snapshot_seq,
                             uint32_t chunk_index,
                             const uint8_t *data,
                             size_t data_len,
                             GuMobileString *out_err) {
    if (!assembler || !assembler->impl || !pane_id || (!data && data_len > 0)) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    proto::PaneSnapshotChunkFrame f;
    f.pane_id = pane_id;
    f.snapshot_seq = snapshot_seq;
    f.chunk_index = chunk_index;
    if (data_len > 0) {
        f.data.assign(data, data + data_len);
    }
    auto r = assembler->impl->feedChunk(f);
    if (!r) {
        setErr(out_err, r.error().message);
        return false;
    }
    return true;
}

bool gu_mobile_snapshot_finish(GuMobileSnapshotAssembler *assembler,
                               const char *pane_id,
                               uint64_t snapshot_seq,
                               const uint8_t *sha256,
                               size_t sha256_len,
                               uint64_t uncompressed_size,
                               GuMobileBytes *out_payload,
                               GuMobileString *out_err) {
    if (!assembler || !assembler->impl || !pane_id || !sha256 ||
        sha256_len != proto::kSha256Bytes || !out_payload) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_payload = {};
    proto::PaneSnapshotEndFrame f;
    f.pane_id = pane_id;
    f.snapshot_seq = snapshot_seq;
    std::memcpy(f.uncompressed_sha256.data(), sha256, proto::kSha256Bytes);
    f.uncompressed_size = uncompressed_size;
    auto r = assembler->impl->finish(f);
    if (!r) {
        setErr(out_err, r.error().message);
        return false;
    }
    *out_payload = copyBytes(r.value().payload);
    if (!r.value().payload.empty() && !out_payload->data) {
        setErr(out_err, "out_of_memory");
        return false;
    }
    return true;
}

bool gu_mobile_encode_pane_attach(const char *pane_id,
                                  uint64_t last_seen_seq,
                                  const char *client_instance_id,
                                  bool force_formatter,
                                  uint64_t last_applied_input_seq,
                                  GuMobileBytes *out_frame,
                                  GuMobileString *out_err) {
    if (!pane_id || !client_instance_id || !out_frame) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    return assignResultBytes(
        mc::encodePaneAttachBridge(pane_id,
                                   last_seen_seq,
                                   client_instance_id,
                                   force_formatter,
                                   last_applied_input_seq),
        out_frame,
        out_err);
}

bool gu_mobile_encode_pane_input(const char *pane_id,
                                 const char *client_instance_id,
                                 uint64_t client_input_seq,
                                 const uint8_t *data,
                                 size_t data_len,
                                 GuMobileBytes *out_frame,
                                 GuMobileString *out_err) {
    if (!pane_id || !client_instance_id || !out_frame || (!data && data_len > 0)) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    return assignResultBytes(
        mc::encodePaneInputBridge(pane_id,
                                  client_instance_id,
                                  client_input_seq,
                                  std::span<const uint8_t>(data, data_len)),
        out_frame,
        out_err);
}

bool gu_mobile_encode_lease_acquire(const char *pane_id,
                                    uint64_t expected_epoch,
                                    uint16_t cols,
                                    uint16_t rows,
                                    bool force,
                                    GuMobileBytes *out_frame,
                                    GuMobileString *out_err) {
    if (!pane_id || !out_frame) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    return assignResultBytes(
        mc::encodeLeaseAcquireBridge(pane_id, expected_epoch, cols, rows, force),
        out_frame,
        out_err);
}

bool gu_mobile_encode_lease_release(const char *pane_id,
                                    uint64_t lease_epoch,
                                    GuMobileBytes *out_frame,
                                    GuMobileString *out_err) {
    if (!pane_id || !out_frame) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    return assignResultBytes(mc::encodeLeaseReleaseBridge(pane_id, lease_epoch),
                             out_frame,
                             out_err);
}

bool gu_mobile_encode_pane_manage(uint8_t op,
                                  const char *target_pane_id,
                                  uint16_t cols,
                                  uint16_t rows,
                                  bool split_vertical,
                                  GuMobileBytes *out_frame,
                                  GuMobileString *out_err) {
    if (!out_frame || op > static_cast<uint8_t>(proto::PaneManageOp::CloseExitedPane)) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    return assignResultBytes(
        mc::encodePaneManageBridge(static_cast<proto::PaneManageOp>(op),
                                   target_pane_id ? target_pane_id : "",
                                   cols,
                                   rows,
                                   split_vertical),
        out_frame,
        out_err);
}

bool gu_mobile_encode_pane_notification(const char *pane_id,
                                        uint8_t kind,
                                        bool has_exit_code,
                                        int32_t exit_code,
                                        const char *title,
                                        const char *body,
                                        uint64_t event_id,
                                        GuMobileBytes *out_frame,
                                        GuMobileString *out_err) {
    if (!pane_id || !title || !body || !out_frame ||
        kind > static_cast<uint8_t>(proto::PaneNotificationKind::TerminalNotification)) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    proto::PaneNotificationFrame f;
    f.pane_id = pane_id;
    f.kind = static_cast<proto::PaneNotificationKind>(kind);
    f.has_exit_code = has_exit_code;
    f.exit_code = exit_code;
    f.title = title;
    f.body = body;
    f.event_id = event_id;
    return assignResultBytes(mc::encodePaneNotificationBridge(f), out_frame, out_err);
}

bool gu_mobile_encode_file_open_request(const char *pane_id,
                                        const char *path,
                                        uint64_t request_id,
                                        GuMobileBytes *out_frame,
                                        GuMobileString *out_err) {
    if (!path || !out_frame) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    return assignResultBytes(
        mc::encodeFileOpenRequestBridge(pane_id ? pane_id : "", path, request_id),
        out_frame,
        out_err);
}

bool gu_mobile_encode_file_ack(const char *transfer_id,
                               uint8_t status,
                               uint32_t next_chunk_index,
                               const char *reason,
                               GuMobileBytes *out_frame,
                               GuMobileString *out_err) {
    if (!transfer_id || !out_frame ||
        status > static_cast<uint8_t>(proto::FileAckStatus::Rejected)) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    return assignResultBytes(
        mc::encodeFileAckBridge(transfer_id,
                                static_cast<proto::FileAckStatus>(status),
                                next_chunk_index,
                                reason ? reason : ""),
        out_frame,
        out_err);
}

GuMobileFileReceiver *gu_mobile_file_receiver_create(void) {
    auto impl = std::make_unique<mc::MobileFileReceiver>();
    return new (std::nothrow) GuMobileFileReceiver{std::move(impl)};
}

void gu_mobile_file_receiver_destroy(GuMobileFileReceiver *receiver) {
    delete receiver;
}

void gu_mobile_file_receiver_reset(GuMobileFileReceiver *receiver) {
    if (receiver && receiver->impl) {
        receiver->impl->resetAll();
    }
}

bool gu_mobile_file_receiver_on_offer(GuMobileFileReceiver *receiver,
                                      const char *transfer_id,
                                      uint64_t request_id,
                                      const char *filename,
                                      const char *mime_type,
                                      uint64_t uncompressed_size,
                                      uint8_t raw_codec,
                                      const uint8_t *sha256,
                                      size_t sha256_len,
                                      GuMobileBytes *out_ack_frame,
                                      GuMobileString *out_err) {
    if (!receiver || !receiver->impl || !transfer_id || !filename || !mime_type ||
        !sha256 || sha256_len != proto::kSha256Bytes || !out_ack_frame) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_ack_frame = {};
    proto::FileOfferFrame offer;
    offer.transfer_id = transfer_id;
    offer.request_id = request_id;
    offer.filename = filename;
    offer.mime_type = mime_type;
    offer.uncompressed_size = uncompressed_size;
    offer.codec = static_cast<proto::CompressionCodec>(raw_codec);
    std::memcpy(offer.uncompressed_sha256.data(), sha256, proto::kSha256Bytes);
    const auto ack = receiver->impl->handleOffer(offer);
    return assignResultBytes(
        mc::encodeFileAckBridge(ack.transfer_id, ack.status, ack.next_chunk_index, ack.reason),
        out_ack_frame,
        out_err);
}

bool gu_mobile_file_receiver_on_chunk(GuMobileFileReceiver *receiver,
                                      const char *transfer_id,
                                      uint32_t chunk_index,
                                      bool is_last,
                                      const uint8_t *data,
                                      size_t data_len,
                                      GuMobileBytes *out_ack_frame,
                                      bool *out_completed,
                                      GuMobileCompletedFile *out_file,
                                      GuMobileString *out_err) {
    if (!receiver || !receiver->impl || !transfer_id || (!data && data_len > 0) ||
        !out_ack_frame || !out_completed || !out_file) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_ack_frame = {};
    *out_completed = false;
    *out_file = {};
    proto::FileChunkFrame chunk;
    chunk.transfer_id = transfer_id;
    chunk.chunk_index = chunk_index;
    chunk.is_last = is_last;
    if (data_len > 0) {
        chunk.data.assign(data, data + data_len);
    }
    auto step = receiver->impl->handleChunk(chunk);
    if (!assignResultBytes(
            mc::encodeFileAckBridge(step.ack.transfer_id,
                                    step.ack.status,
                                    step.ack.next_chunk_index,
                                    step.ack.reason),
            out_ack_frame,
            out_err)) {
        return false;
    }
    if (step.completed.has_value()) {
        auto &done = *step.completed;
        out_file->transfer_id = dupCString(done.transfer_id);
        out_file->request_id = done.request_id;
        out_file->filename = dupCString(done.filename);
        out_file->mime_type = dupCString(done.mime_type);
        out_file->payload = copyBytes(done.bytes);
        if (!out_file->transfer_id || !out_file->filename || !out_file->mime_type ||
            (!done.bytes.empty() && !out_file->payload.data)) {
            gu_mobile_free_completed_file(out_file);
            gu_mobile_free_bytes(out_ack_frame);
            setErr(out_err, "out_of_memory");
            return false;
        }
        *out_completed = true;
    }
    return true;
}

bool gu_mobile_encode_ping(uint64_t nonce,
                           GuMobileBytes *out_frame,
                           GuMobileString *out_err) {
    if (!out_frame) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    return assignResultBytes(mc::encodePingBridge(nonce), out_frame, out_err);
}

bool gu_mobile_encode_pong(uint64_t nonce,
                           GuMobileBytes *out_frame,
                           GuMobileString *out_err) {
    if (!out_frame) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    return assignResultBytes(mc::encodePongBridge(nonce), out_frame, out_err);
}

GuMobileTerminal *gu_mobile_term_create(uint16_t cols,
                                        uint16_t rows,
                                        GuMobileString *out_err) {
    auto tb = std::make_unique<mc::TerminalBridge>();
    auto init = tb->initialize(cols, rows);
    if (!init) {
        setErr(out_err, init.error().message);
        return nullptr;
    }
    auto *wrap = new (std::nothrow) GuMobileTerminal{std::move(tb)};
    if (!wrap) {
        setErr(out_err, "out_of_memory");
        return nullptr;
    }
    return wrap;
}

void gu_mobile_term_destroy(GuMobileTerminal *term) {
    delete term;
}

bool gu_mobile_term_feed(GuMobileTerminal *term,
                         const uint8_t *bytes,
                         size_t len,
                         GuMobileString *out_err) {
    if (!term || !term->impl || (!bytes && len > 0)) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    auto r = term->impl->feedVtBytes(std::span<const uint8_t>(bytes, len));
    if (!r) {
        setErr(out_err, r.error().message);
        return false;
    }
    return true;
}

bool gu_mobile_term_apply_binary_snapshot(GuMobileTerminal *term,
                                          const uint8_t *bytes,
                                          size_t len,
                                          GuMobileString *out_err) {
    if (!term || !term->impl || (!bytes && len > 0)) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    auto r = term->impl->applyBinarySnapshot(std::span<const uint8_t>(bytes, len));
    if (!r) {
        setErr(out_err, r.error().message);
        return false;
    }
    return true;
}

bool gu_mobile_term_apply_formatter_snapshot(GuMobileTerminal *term,
                                             const uint8_t *bytes,
                                             size_t len,
                                             uint16_t cols,
                                             uint16_t rows,
                                             GuMobileString *out_err) {
    if (!term || !term->impl || (!bytes && len > 0)) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    auto r = term->impl->applyFormatterSnapshot(std::span<const uint8_t>(bytes, len), cols, rows);
    if (!r) {
        setErr(out_err, r.error().message);
        return false;
    }
    return true;
}

bool gu_mobile_term_resize(GuMobileTerminal *term,
                           uint16_t cols,
                           uint16_t rows,
                           GuMobileString *out_err) {
    if (!term || !term->impl) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    auto r = term->impl->resize(cols, rows);
    if (!r) {
        setErr(out_err, r.error().message);
        return false;
    }
    return true;
}

bool gu_mobile_term_scroll_delta(GuMobileTerminal *term,
                                 int32_t delta_lines,
                                 GuMobileString *out_err) {
    if (!term || !term->impl) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    auto r = term->impl->scrollViewportDelta(delta_lines);
    if (!r) {
        setErr(out_err, r.error().message);
        return false;
    }
    return true;
}

bool gu_mobile_term_scroll_bottom(GuMobileTerminal *term,
                                  GuMobileString *out_err) {
    if (!term || !term->impl) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    auto r = term->impl->scrollToBottom();
    if (!r) {
        setErr(out_err, r.error().message);
        return false;
    }
    return true;
}

bool gu_mobile_term_compress_supported(const GuMobileTerminal *term) {
    return term && term->impl && term->impl->isCompressHistorySupported();
}

bool gu_mobile_term_encode_mouse_event(GuMobileTerminal *term,
                                       uint8_t action,
                                       uint8_t button,
                                       uint16_t col,
                                       uint16_t row,
                                       uint16_t mods,
                                       GuMobileBytes *out_bytes,
                                       GuMobileString *out_err) {
    if (!term || !term->impl || !out_bytes) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_bytes = {};
    return assignResultBytes(term->impl->encodeMouseEvent(action, button, col, row, mods),
                             out_bytes,
                             out_err);
}

bool gu_mobile_term_pack_render_frame(GuMobileTerminal *term,
                                      GuMobileBytes *out_frame,
                                      GuMobileString *out_err) {
    if (!term || !term->impl || !out_frame) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    return assignResultBytes(term->impl->packRenderFrame(), out_frame, out_err);
}

bool gu_mobile_term_encode_paste(GuMobileTerminal *term,
                                 const char *utf8_text,
                                 bool allow_unsafe,
                                 GuMobileBytes *out_bytes,
                                 GuMobileString *out_err) {
    if (!term || !term->impl || !utf8_text || !out_bytes) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_bytes = {};
    return assignResultBytes(term->impl->encodePaste(utf8_text, allow_unsafe),
                             out_bytes,
                             out_err);
}

GuMobileSession *gu_mobile_session_create(const char *client_private_key_b64url,
                                          const char *expected_host_pub_b64url,
                                          const char *client_instance_id,
                                          uint16_t initial_cols,
                                          uint16_t initial_rows,
                                          GuMobileString *out_err) {
    if (!client_private_key_b64url || !expected_host_pub_b64url || !client_instance_id) {
        setErr(out_err, "invalid_argument");
        return nullptr;
    }
    auto res = mc::MobileSessionCore::create(client_private_key_b64url,
                                             expected_host_pub_b64url,
                                             client_instance_id,
                                             initial_cols,
                                             initial_rows);
    if (!res) {
        setErr(out_err, res.error().message);
        return nullptr;
    }
    auto *wrap = new (std::nothrow) GuMobileSession{std::move(res.value())};
    if (!wrap) {
        setErr(out_err, "out_of_memory");
        return nullptr;
    }
    return wrap;
}

void gu_mobile_session_destroy(GuMobileSession *session) {
    delete session;
}

bool gu_mobile_session_start_xx(GuMobileSession *session,
                                GuMobileBytes *out_msg1,
                                GuMobileString *out_err) {
    if (!session || !session->impl || !out_msg1) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_msg1 = {};
    return assignResultBytes(session->impl->startXX(), out_msg1, out_err);
}

bool gu_mobile_session_start_ik(GuMobileSession *session,
                                GuMobileBytes *out_msg1,
                                GuMobileString *out_err) {
    if (!session || !session->impl || !out_msg1) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_msg1 = {};
    return assignResultBytes(session->impl->startIK(), out_msg1, out_err);
}

bool gu_mobile_session_has_transport(const GuMobileSession *session) {
    return session && session->impl && session->impl->hasActiveTransport();
}

bool gu_mobile_session_pack_render_frame(GuMobileSession *session,
                                         GuMobileBytes *out_frame,
                                         GuMobileString *out_err) {
    if (!session || !session->impl || !out_frame) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    return assignResultBytes(session->impl->packRenderFrame(), out_frame, out_err);
}

} // extern "C"
