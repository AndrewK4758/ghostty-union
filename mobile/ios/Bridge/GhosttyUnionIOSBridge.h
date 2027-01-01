#ifndef GHOSTTY_UNION_IOS_BRIDGE_H
#define GHOSTTY_UNION_IOS_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct GuIosBytes {
    uint8_t *data;
    size_t len;
} GuIosBytes;

typedef struct GuIosString {
    char *data;
} GuIosString;

typedef struct GuIosPairingInfo {
    char *relay_url;
    char *admit_hex64;
    char *host_pub_b64url;
    char *room_secret_b64url;
    char *host_name;
    char *direct_endpoint;
} GuIosPairingInfo;

typedef struct GuIosKeypair {
    char *private_key_b64url;
    char *public_key_b64url;
} GuIosKeypair;

typedef struct GuIosDerivedRoom {
    uint64_t epoch;
    char *room_id;
    char *room_token;
} GuIosDerivedRoom;

typedef struct GuIosHandshakeStep {
    GuIosBytes outbound_outer;
    GuIosBytes inner_frame;
    bool handshake_completed;
    bool promoted_pending;
    bool has_active_transport;
} GuIosHandshakeStep;

typedef struct GuIosNoiseSession GuIosNoiseSession;
typedef struct GuIosTerminal GuIosTerminal;

void gu_ios_free_bytes(GuIosBytes *buf);
void gu_ios_free_string(GuIosString *str);
void gu_ios_free_pairing_info(GuIosPairingInfo *info);
void gu_ios_free_keypair(GuIosKeypair *kp);
void gu_ios_free_derived_room(GuIosDerivedRoom *room);
void gu_ios_free_handshake_step(GuIosHandshakeStep *step);

/* Pairing & crypto helpers */
bool gu_ios_parse_pairing_uri(const char *uri,
                              bool allow_loopback_ws,
                              GuIosPairingInfo *out_info,
                              GuIosString *out_err);
bool gu_ios_validate_direct_endpoint(const char *endpoint);
bool gu_ios_generate_keypair(GuIosKeypair *out_kp, GuIosString *out_err);
bool gu_ios_derive_room(const char *room_secret_b64url,
                        uint64_t epoch,
                        GuIosDerivedRoom *out_room,
                        GuIosString *out_err);
bool gu_ios_verify_rotate_prepare(const char *room_secret_b64url,
                                  uint64_t current_epoch,
                                  uint64_t next_epoch,
                                  const char *next_room_id,
                                  const char *next_room_token,
                                  GuIosString *out_err);
bool gu_ios_decompress_delta(const uint8_t *payload,
                             size_t payload_len,
                             uint8_t raw_codec,
                             GuIosBytes *out_plain,
                             GuIosString *out_err);

/* Noise session lifecycle */
GuIosNoiseSession *gu_ios_noise_create(const char *client_private_key_b64url,
                                       const char *expected_host_pub_b64url,
                                       GuIosString *out_err);
void gu_ios_noise_destroy(GuIosNoiseSession *session);
bool gu_ios_noise_start_xx(GuIosNoiseSession *session,
                           GuIosBytes *out_msg1,
                           GuIosString *out_err);
bool gu_ios_noise_start_ik(GuIosNoiseSession *session,
                           GuIosBytes *out_msg1,
                           GuIosString *out_err);
bool gu_ios_noise_handle_outer(GuIosNoiseSession *session,
                               const uint8_t *outer,
                               size_t outer_len,
                               GuIosHandshakeStep *out_step,
                               GuIosString *out_err);
bool gu_ios_noise_encrypt_inner(GuIosNoiseSession *session,
                                const uint8_t *inner,
                                size_t inner_len,
                                GuIosBytes *out_outer,
                                GuIosString *out_err);
bool gu_ios_noise_has_transport(const GuIosNoiseSession *session);

/* Remote wire frame encoders (0x01..0x10) */
bool gu_ios_encode_pane_attach(const char *pane_id,
                               uint64_t last_seen_seq,
                               const char *client_instance_id,
                               bool force_formatter,
                               GuIosBytes *out_frame,
                               GuIosString *out_err);
bool gu_ios_encode_pane_input(const char *pane_id,
                              const char *client_instance_id,
                              uint64_t client_input_seq,
                              const uint8_t *data,
                              size_t data_len,
                              GuIosBytes *out_frame,
                              GuIosString *out_err);
bool gu_ios_encode_lease_acquire(const char *pane_id,
                                 uint64_t expected_epoch,
                                 uint16_t cols,
                                 uint16_t rows,
                                 bool force,
                                 GuIosBytes *out_frame,
                                 GuIosString *out_err);
bool gu_ios_encode_lease_release(const char *pane_id,
                                 uint64_t lease_epoch,
                                 GuIosBytes *out_frame,
                                 GuIosString *out_err);
bool gu_ios_encode_pane_manage(uint8_t op,
                               const char *target_pane_id,
                               uint16_t cols,
                               uint16_t rows,
                               bool split_vertical,
                               GuIosBytes *out_frame,
                               GuIosString *out_err);
bool gu_ios_encode_ping(uint64_t nonce, GuIosBytes *out_frame, GuIosString *out_err);
bool gu_ios_encode_pong(uint64_t nonce, GuIosBytes *out_frame, GuIosString *out_err);

/* libghostty-vt terminal bridge */
GuIosTerminal *gu_ios_term_create(uint16_t cols, uint16_t rows, GuIosString *out_err);
void gu_ios_term_destroy(GuIosTerminal *term);
bool gu_ios_term_feed(GuIosTerminal *term,
                      const uint8_t *bytes,
                      size_t len,
                      GuIosString *out_err);
bool gu_ios_term_apply_binary_snapshot(GuIosTerminal *term,
                                       const uint8_t *bytes,
                                       size_t len,
                                       GuIosString *out_err);
bool gu_ios_term_apply_formatter_snapshot(GuIosTerminal *term,
                                          const uint8_t *bytes,
                                          size_t len,
                                          uint16_t cols,
                                          uint16_t rows,
                                          GuIosString *out_err);
bool gu_ios_term_resize(GuIosTerminal *term,
                        uint16_t cols,
                        uint16_t rows,
                        GuIosString *out_err);
bool gu_ios_term_scroll_delta(GuIosTerminal *term,
                              int32_t delta_lines,
                              GuIosString *out_err);
bool gu_ios_term_scroll_bottom(GuIosTerminal *term, GuIosString *out_err);
bool gu_ios_term_pack_render_frame(GuIosTerminal *term,
                                   GuIosBytes *out_frame,
                                   GuIosString *out_err);
bool gu_ios_term_encode_paste(GuIosTerminal *term,
                              const char *utf8_text,
                              bool allow_unsafe,
                              GuIosBytes *out_bytes,
                              GuIosString *out_err);

#ifdef __cplusplus
}
#endif

#endif /* GHOSTTY_UNION_IOS_BRIDGE_H */
