#include "GhosttyUnionIOSBridge.h"

#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ProtoBridge.h"
#include "TerminalBridge.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/PairingUri.h"
#include "ghostty_union_proto/WireFrames.h"

struct GuIosNoiseSession {
    std::unique_ptr<ghostty_union::android_bridge::MobileNoiseSession> impl;
};

struct GuIosTerminal {
    std::unique_ptr<ghostty_union::android_bridge::TerminalBridge> impl;
};

namespace {

namespace ab = ghostty_union::android_bridge;
namespace proto = ghostty_union::proto;

char *dupCString(std::string_view sv) {
    char *p = static_cast<char *>(std::malloc(sv.size() + 1));
    if (!p) return nullptr;
    if (!sv.empty()) {
        std::memcpy(p, sv.data(), sv.size());
    }
    p[sv.size()] = '\0';
    return p;
}

GuIosBytes copyBytes(std::span<const uint8_t> src) {
    GuIosBytes out{nullptr, 0};
    if (src.empty()) return out;
    auto *p = static_cast<uint8_t *>(std::malloc(src.size()));
    if (!p) return out;
    std::memcpy(p, src.data(), src.size());
    out.data = p;
    out.len = src.size();
    return out;
}

void setErr(GuIosString *out_err, std::string_view msg) {
    if (!out_err) return;
    gu_ios_free_string(out_err);
    out_err->data = dupCString(msg);
}

void wipeAndFreeCString(char *&ptr) {
    if (!ptr) return;
    const size_t n = std::strlen(ptr);
    if (n > 0) proto::secureZero(ptr, n);
    std::free(ptr);
    ptr = nullptr;
}

} // namespace

extern "C" {

void gu_ios_free_bytes(GuIosBytes *buf) {
    if (!buf) return;
    if (buf->data) {
        if (buf->len > 0) proto::secureZero(buf->data, buf->len);
        std::free(buf->data);
        buf->data = nullptr;
    }
    buf->len = 0;
}

void gu_ios_free_string(GuIosString *str) {
    if (!str) return;
    wipeAndFreeCString(str->data);
}

void gu_ios_free_pairing_info(GuIosPairingInfo *info) {
    if (!info) return;
    wipeAndFreeCString(info->relay_url);
    wipeAndFreeCString(info->admit_hex64);
    wipeAndFreeCString(info->host_pub_b64url);
    wipeAndFreeCString(info->room_secret_b64url);
    wipeAndFreeCString(info->host_name);
    wipeAndFreeCString(info->direct_endpoint);
}

void gu_ios_free_keypair(GuIosKeypair *kp) {
    if (!kp) return;
    wipeAndFreeCString(kp->private_key_b64url);
    wipeAndFreeCString(kp->public_key_b64url);
}

void gu_ios_free_derived_room(GuIosDerivedRoom *room) {
    if (!room) return;
    wipeAndFreeCString(room->room_id);
    wipeAndFreeCString(room->room_token);
    room->epoch = 0;
}

void gu_ios_free_handshake_step(GuIosHandshakeStep *step) {
    if (!step) return;
    gu_ios_free_bytes(&step->outbound_outer);
    gu_ios_free_bytes(&step->inner_frame);
    step->handshake_completed = false;
    step->promoted_pending = false;
    step->has_active_transport = false;
}

bool gu_ios_parse_pairing_uri(const char *uri,
                              bool allow_loopback_ws,
                              GuIosPairingInfo *out_info,
                              GuIosString *out_err) {
    if (!uri || !out_info) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_info = {};
    if (auto init = proto::ensureCryptoInit(); !init) {
        setErr(out_err, init.error().message);
        return false;
    }
    auto parsed = proto::parsePairingUri(uri, {allow_loopback_ws});
    if (!parsed) {
        setErr(out_err, parsed.error().message);
        return false;
    }
    auto admit_hex = proto::admitKeyToBearerHex(parsed.value().admit_key.span());
    parsed.value().admit_key.clear();
    if (!admit_hex) {
        parsed.value().room_derivation_secret.clear();
        setErr(out_err, admit_hex.error().message);
        return false;
    }
    auto host_pub_b64 = proto::base64UrlEncodeNoPad(parsed.value().host_static_pubkey);
    auto sec_b64 = proto::base64UrlEncodeNoPad(parsed.value().room_derivation_secret.span());
    parsed.value().room_derivation_secret.clear();
    if (!host_pub_b64 || !sec_b64) {
        if (!admit_hex.value().empty()) {
            proto::secureZero(admit_hex.value().data(), admit_hex.value().size());
        }
        setErr(out_err, "base64url_encode_failed");
        return false;
    }

    out_info->relay_url = dupCString(parsed.value().relay_url);
    out_info->admit_hex64 = dupCString(admit_hex.value());
    out_info->host_pub_b64url = dupCString(host_pub_b64.value());
    out_info->room_secret_b64url = dupCString(sec_b64.value());
    out_info->host_name = dupCString(parsed.value().host_name);
    out_info->direct_endpoint = dupCString(parsed.value().direct_endpoint);

    proto::secureZero(admit_hex.value().data(), admit_hex.value().size());
    proto::secureZero(sec_b64.value().data(), sec_b64.value().size());
    if (!out_info->relay_url || !out_info->admit_hex64 || !out_info->host_pub_b64url ||
        !out_info->room_secret_b64url || !out_info->host_name || !out_info->direct_endpoint) {
        gu_ios_free_pairing_info(out_info);
        setErr(out_err, "out_of_memory");
        return false;
    }
    return true;
}

bool gu_ios_validate_direct_endpoint(const char *endpoint) {
    if (!endpoint) return false;
    return proto::validateDirectEndpoint(endpoint).ok();
}

bool gu_ios_generate_keypair(GuIosKeypair *out_kp, GuIosString *out_err) {
    if (!out_kp) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_kp = {};
    auto res = ab::generateClientKeypairBridge();
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    out_kp->private_key_b64url = dupCString(res.value().private_key_b64url);
    out_kp->public_key_b64url = dupCString(res.value().public_key_b64url);
    if (!out_kp->private_key_b64url || !out_kp->public_key_b64url) {
        gu_ios_free_keypair(out_kp);
        setErr(out_err, "out_of_memory");
        return false;
    }
    return true;
}

bool gu_ios_derive_room(const char *room_secret_b64url,
                        uint64_t epoch,
                        GuIosDerivedRoom *out_room,
                        GuIosString *out_err) {
    if (!room_secret_b64url || !out_room) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_room = {};
    auto res = ab::deriveRoomBridge(room_secret_b64url, epoch);
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    out_room->epoch = res.value().epoch;
    out_room->room_id = dupCString(res.value().room_id);
    out_room->room_token = dupCString(res.value().room_token);
    proto::secureZero(res.value().room_token.data(), res.value().room_token.size());
    if (!out_room->room_id || !out_room->room_token) {
        gu_ios_free_derived_room(out_room);
        setErr(out_err, "out_of_memory");
        return false;
    }
    return true;
}

bool gu_ios_verify_rotate_prepare(const char *room_secret_b64url,
                                  uint64_t current_epoch,
                                  uint64_t next_epoch,
                                  const char *next_room_id,
                                  const char *next_room_token,
                                  GuIosString *out_err) {
    if (!room_secret_b64url || !next_room_id || !next_room_token) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    auto res = ab::verifyRotatePrepareBridge(
        room_secret_b64url, current_epoch, next_epoch, next_room_id, next_room_token);
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    return true;
}

bool gu_ios_decompress_delta(const uint8_t *payload,
                             size_t payload_len,
                             uint8_t raw_codec,
                             GuIosBytes *out_plain,
                             GuIosString *out_err) {
    if (!out_plain || (!payload && payload_len > 0)) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_plain = {};
    auto res = ab::decompressDeltaBridge(std::span<const uint8_t>(payload, payload_len), raw_codec);
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    *out_plain = copyBytes(res.value());
    return true;
}

GuIosNoiseSession *gu_ios_noise_create(const char *client_private_key_b64url,
                                       const char *expected_host_pub_b64url,
                                       GuIosString *out_err) {
    if (!client_private_key_b64url || !expected_host_pub_b64url) {
        setErr(out_err, "invalid_argument");
        return nullptr;
    }
    auto res = ab::MobileNoiseSession::create(client_private_key_b64url, expected_host_pub_b64url);
    if (!res) {
        setErr(out_err, res.error().message);
        return nullptr;
    }
    auto *wrap = new (std::nothrow) GuIosNoiseSession{std::move(res.value())};
    if (!wrap) {
        setErr(out_err, "out_of_memory");
        return nullptr;
    }
    return wrap;
}

void gu_ios_noise_destroy(GuIosNoiseSession *session) {
    delete session;
}

bool gu_ios_noise_start_xx(GuIosNoiseSession *session,
                           GuIosBytes *out_msg1,
                           GuIosString *out_err) {
    if (!session || !session->impl || !out_msg1) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_msg1 = {};
    auto res = session->impl->startXX();
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    *out_msg1 = copyBytes(res.value());
    return true;
}

bool gu_ios_noise_start_ik(GuIosNoiseSession *session,
                           GuIosBytes *out_msg1,
                           GuIosString *out_err) {
    if (!session || !session->impl || !out_msg1) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_msg1 = {};
    auto res = session->impl->startIK();
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    *out_msg1 = copyBytes(res.value());
    return true;
}

bool gu_ios_noise_handle_outer(GuIosNoiseSession *session,
                               const uint8_t *outer,
                               size_t outer_len,
                               GuIosHandshakeStep *out_step,
                               GuIosString *out_err) {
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
    }
    if (res.value().inner_frame.has_value()) {
        out_step->inner_frame = copyBytes(*res.value().inner_frame);
    }
    out_step->handshake_completed = res.value().handshake_completed;
    out_step->promoted_pending = res.value().promoted_pending;
    out_step->has_active_transport = res.value().has_active_transport;
    return true;
}

bool gu_ios_noise_encrypt_inner(GuIosNoiseSession *session,
                                const uint8_t *inner,
                                size_t inner_len,
                                GuIosBytes *out_outer,
                                GuIosString *out_err) {
    if (!session || !session->impl || !out_outer || (!inner && inner_len > 0)) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_outer = {};
    auto res = session->impl->encryptInnerFrame(std::span<const uint8_t>(inner, inner_len));
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    *out_outer = copyBytes(res.value());
    return true;
}

bool gu_ios_noise_has_transport(const GuIosNoiseSession *session) {
    return session && session->impl && session->impl->hasActiveTransport();
}

bool gu_ios_encode_pane_attach(const char *pane_id,
                               uint64_t last_seen_seq,
                               const char *client_instance_id,
                               bool force_formatter,
                               GuIosBytes *out_frame,
                               GuIosString *out_err) {
    if (!pane_id || !client_instance_id || !out_frame) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    auto res = ab::encodePaneAttachBridge(pane_id, last_seen_seq, client_instance_id, force_formatter);
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    *out_frame = copyBytes(res.value());
    return true;
}

bool gu_ios_encode_pane_input(const char *pane_id,
                              const char *client_instance_id,
                              uint64_t client_input_seq,
                              const uint8_t *data,
                              size_t data_len,
                              GuIosBytes *out_frame,
                              GuIosString *out_err) {
    if (!pane_id || !client_instance_id || !out_frame || (!data && data_len > 0)) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    auto res = ab::encodePaneInputBridge(
        pane_id, client_instance_id, client_input_seq, std::span<const uint8_t>(data, data_len));
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    *out_frame = copyBytes(res.value());
    return true;
}

bool gu_ios_encode_lease_acquire(const char *pane_id,
                                 uint64_t expected_epoch,
                                 uint16_t cols,
                                 uint16_t rows,
                                 bool force,
                                 GuIosBytes *out_frame,
                                 GuIosString *out_err) {
    if (!pane_id || !out_frame) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    auto res = ab::encodeLeaseAcquireBridge(pane_id, expected_epoch, cols, rows, force);
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    *out_frame = copyBytes(res.value());
    return true;
}

bool gu_ios_encode_lease_release(const char *pane_id,
                                 uint64_t lease_epoch,
                                 GuIosBytes *out_frame,
                                 GuIosString *out_err) {
    if (!pane_id || !out_frame) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    auto res = ab::encodeLeaseReleaseBridge(pane_id, lease_epoch);
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    *out_frame = copyBytes(res.value());
    return true;
}

bool gu_ios_encode_pane_manage(uint8_t op,
                               const char *target_pane_id,
                               uint16_t cols,
                               uint16_t rows,
                               bool split_vertical,
                               GuIosBytes *out_frame,
                               GuIosString *out_err) {
    if (!out_frame || op > static_cast<uint8_t>(proto::PaneManageOp::CloseExitedPane)) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    proto::PaneManageFrame f;
    f.op = static_cast<proto::PaneManageOp>(op);
    f.target_pane_id = target_pane_id ? std::string(target_pane_id) : std::string{};
    f.cols = cols;
    f.rows = rows;
    f.split_vertical = split_vertical;
    auto res = proto::encodeFrame(f);
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    *out_frame = copyBytes(res.value());
    return true;
}

bool gu_ios_encode_ping(uint64_t nonce, GuIosBytes *out_frame, GuIosString *out_err) {
    if (!out_frame) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    auto res = ab::encodePingBridge(nonce);
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    *out_frame = copyBytes(res.value());
    return true;
}

bool gu_ios_encode_pong(uint64_t nonce, GuIosBytes *out_frame, GuIosString *out_err) {
    if (!out_frame) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    auto res = ab::encodePongBridge(nonce);
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    *out_frame = copyBytes(res.value());
    return true;
}

GuIosTerminal *gu_ios_term_create(uint16_t cols, uint16_t rows, GuIosString *out_err) {
    auto tb = std::make_unique<ab::TerminalBridge>();
    auto init = tb->initialize(cols, rows);
    if (!init) {
        setErr(out_err, init.error().message);
        return nullptr;
    }
    auto *wrap = new (std::nothrow) GuIosTerminal{std::move(tb)};
    if (!wrap) {
        setErr(out_err, "out_of_memory");
        return nullptr;
    }
    return wrap;
}

void gu_ios_term_destroy(GuIosTerminal *term) {
    delete term;
}

bool gu_ios_term_feed(GuIosTerminal *term,
                      const uint8_t *bytes,
                      size_t len,
                      GuIosString *out_err) {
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

bool gu_ios_term_apply_binary_snapshot(GuIosTerminal *term,
                                       const uint8_t *bytes,
                                       size_t len,
                                       GuIosString *out_err) {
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

bool gu_ios_term_apply_formatter_snapshot(GuIosTerminal *term,
                                          const uint8_t *bytes,
                                          size_t len,
                                          uint16_t cols,
                                          uint16_t rows,
                                          GuIosString *out_err) {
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

bool gu_ios_term_resize(GuIosTerminal *term,
                        uint16_t cols,
                        uint16_t rows,
                        GuIosString *out_err) {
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

bool gu_ios_term_scroll_delta(GuIosTerminal *term,
                              int32_t delta_lines,
                              GuIosString *out_err) {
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

bool gu_ios_term_scroll_bottom(GuIosTerminal *term, GuIosString *out_err) {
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

bool gu_ios_term_pack_render_frame(GuIosTerminal *term,
                                   GuIosBytes *out_frame,
                                   GuIosString *out_err) {
    if (!term || !term->impl || !out_frame) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_frame = {};
    auto res = term->impl->packRenderFrame();
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    *out_frame = copyBytes(res.value());
    return true;
}

bool gu_ios_term_encode_paste(GuIosTerminal *term,
                              const char *utf8_text,
                              bool allow_unsafe,
                              GuIosBytes *out_bytes,
                              GuIosString *out_err) {
    if (!term || !term->impl || !utf8_text || !out_bytes) {
        setErr(out_err, "invalid_argument");
        return false;
    }
    *out_bytes = {};
    auto res = term->impl->encodePaste(utf8_text, allow_unsafe);
    if (!res) {
        setErr(out_err, res.error().message);
        return false;
    }
    *out_bytes = copyBytes(res.value());
    return true;
}

} // extern "C"
