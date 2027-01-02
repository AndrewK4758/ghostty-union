#ifndef GHOSTTY_UNION_MOBILE_CORE_C_H
#define GHOSTTY_UNION_MOBILE_CORE_C_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct GuMobileBytes {
    uint8_t *data;
    size_t len;
} GuMobileBytes;

typedef struct GuMobileString {
    char *data;
} GuMobileString;

typedef struct GuMobilePairingInfo {
    char *relay_url;
    char *admit_hex64;
    char *host_pub_b64url;
    char *room_secret_b64url;
    char *host_name;
    char *direct_endpoint;
} GuMobilePairingInfo;

typedef struct GuMobileKeypair {
    char *private_key_b64url;
    char *public_key_b64url;
} GuMobileKeypair;

typedef struct GuMobileDerivedRoom {
    uint64_t epoch;
    char *room_id;
    char *room_token;
} GuMobileDerivedRoom;

typedef struct GuMobileHandshakeStep {
    GuMobileBytes outbound_outer;
    GuMobileBytes inner_frame;
    bool handshake_completed;
    bool promoted_pending;
    bool has_active_transport;
} GuMobileHandshakeStep;

typedef struct GuMobileCompletedFile {
    char *transfer_id;
    uint64_t request_id;
    char *filename;
    char *mime_type;
    GuMobileBytes payload;
} GuMobileCompletedFile;

typedef struct GuMobileNoiseSession GuMobileNoiseSession;
typedef struct GuMobileSnapshotAssembler GuMobileSnapshotAssembler;
typedef struct GuMobileFileReceiver GuMobileFileReceiver;
typedef struct GuMobileTerminal GuMobileTerminal;
typedef struct GuMobileSession GuMobileSession;

void gu_mobile_free_bytes(GuMobileBytes *buf);
void gu_mobile_free_string(GuMobileString *str);
void gu_mobile_free_pairing_info(GuMobilePairingInfo *info);
void gu_mobile_free_keypair(GuMobileKeypair *kp);
void gu_mobile_free_derived_room(GuMobileDerivedRoom *room);
void gu_mobile_free_handshake_step(GuMobileHandshakeStep *step);
void gu_mobile_free_completed_file(GuMobileCompletedFile *file);

/* Pairing & crypto helpers */
bool gu_mobile_parse_pairing_uri(const char *uri,
                                 bool allow_loopback_ws,
                                 GuMobilePairingInfo *out_info,
                                 GuMobileString *out_err);
bool gu_mobile_validate_direct_endpoint(const char *endpoint);
bool gu_mobile_generate_keypair(GuMobileKeypair *out_kp, GuMobileString *out_err);
bool gu_mobile_derive_room(const char *room_secret_b64url,
                           uint64_t epoch,
                           GuMobileDerivedRoom *out_room,
                           GuMobileString *out_err);
bool gu_mobile_verify_rotate_prepare(const char *room_secret_b64url,
                                     uint64_t current_epoch,
                                     uint64_t next_epoch,
                                     const char *next_room_id,
                                     const char *next_room_token,
                                     GuMobileString *out_err);
bool gu_mobile_decompress_delta(const uint8_t *payload,
                                size_t payload_len,
                                uint8_t raw_codec,
                                GuMobileBytes *out_plain,
                                GuMobileString *out_err);

/* Noise session lifecycle */
GuMobileNoiseSession *gu_mobile_noise_create(const char *client_private_key_b64url,
                                             const char *expected_host_pub_b64url,
                                             GuMobileString *out_err);
void gu_mobile_noise_destroy(GuMobileNoiseSession *session);
bool gu_mobile_noise_start_xx(GuMobileNoiseSession *session,
                              GuMobileBytes *out_msg1,
                              GuMobileString *out_err);
bool gu_mobile_noise_start_ik(GuMobileNoiseSession *session,
                              GuMobileBytes *out_msg1,
                              GuMobileString *out_err);
bool gu_mobile_noise_handle_outer(GuMobileNoiseSession *session,
                                  const uint8_t *outer,
                                  size_t outer_len,
                                  GuMobileHandshakeStep *out_step,
                                  GuMobileString *out_err);
bool gu_mobile_noise_encrypt_inner(GuMobileNoiseSession *session,
                                   const uint8_t *inner,
                                   size_t inner_len,
                                   GuMobileBytes *out_outer,
                                   GuMobileString *out_err);
bool gu_mobile_noise_has_transport(const GuMobileNoiseSession *session);

/* Streaming snapshot assembler */
GuMobileSnapshotAssembler *gu_mobile_snapshot_create(void);
void gu_mobile_snapshot_destroy(GuMobileSnapshotAssembler *assembler);
void gu_mobile_snapshot_reset(GuMobileSnapshotAssembler *assembler);
bool gu_mobile_snapshot_begin(GuMobileSnapshotAssembler *assembler,
                              const char *pane_id,
                              uint64_t snapshot_seq,
                              uint8_t format,
                              uint8_t codec,
                              const char *vt_version,
                              GuMobileString *out_err);
bool gu_mobile_snapshot_feed(GuMobileSnapshotAssembler *assembler,
                             const char *pane_id,
                             uint64_t snapshot_seq,
                             uint32_t chunk_index,
                             const uint8_t *data,
                             size_t data_len,
                             GuMobileString *out_err);
bool gu_mobile_snapshot_finish(GuMobileSnapshotAssembler *assembler,
                               const char *pane_id,
                               uint64_t snapshot_seq,
                               const uint8_t *sha256,
                               size_t sha256_len,
                               uint64_t uncompressed_size,
                               GuMobileBytes *out_payload,
                               GuMobileString *out_err);

/* Remote wire frame encoders (0x01..0x11) */
bool gu_mobile_encode_pane_attach(const char *pane_id,
                                  uint64_t last_seen_seq,
                                  const char *client_instance_id,
                                  bool force_formatter,
                                  uint64_t last_applied_input_seq,
                                  GuMobileBytes *out_frame,
                                  GuMobileString *out_err);
bool gu_mobile_encode_pane_input(const char *pane_id,
                                 const char *client_instance_id,
                                 uint64_t client_input_seq,
                                 const uint8_t *data,
                                 size_t data_len,
                                 GuMobileBytes *out_frame,
                                 GuMobileString *out_err);
bool gu_mobile_encode_lease_acquire(const char *pane_id,
                                    uint64_t expected_epoch,
                                    uint16_t cols,
                                    uint16_t rows,
                                    bool force,
                                    GuMobileBytes *out_frame,
                                    GuMobileString *out_err);
bool gu_mobile_encode_lease_release(const char *pane_id,
                                    uint64_t lease_epoch,
                                    GuMobileBytes *out_frame,
                                    GuMobileString *out_err);
bool gu_mobile_encode_pane_manage(uint8_t op,
                                  const char *target_pane_id,
                                  uint16_t cols,
                                  uint16_t rows,
                                  bool split_vertical,
                                  GuMobileBytes *out_frame,
                                  GuMobileString *out_err);
bool gu_mobile_encode_pane_notification(const char *pane_id,
                                        uint8_t kind,
                                        bool has_exit_code,
                                        int32_t exit_code,
                                        const char *title,
                                        const char *body,
                                        uint64_t event_id,
                                        GuMobileBytes *out_frame,
                                        GuMobileString *out_err);
bool gu_mobile_encode_file_open_request(const char *pane_id,
                                        const char *path,
                                        uint64_t request_id,
                                        GuMobileBytes *out_frame,
                                        GuMobileString *out_err);
bool gu_mobile_encode_file_ack(const char *transfer_id,
                               uint8_t status,
                               uint32_t next_chunk_index,
                               const char *reason,
                               GuMobileBytes *out_frame,
                               GuMobileString *out_err);
bool gu_mobile_encode_ping(uint64_t nonce,
                           GuMobileBytes *out_frame,
                           GuMobileString *out_err);
bool gu_mobile_encode_pong(uint64_t nonce,
                           GuMobileBytes *out_frame,
                           GuMobileString *out_err);

/* Desktop-to-phone file receiver (0x13..0x15) */
GuMobileFileReceiver *gu_mobile_file_receiver_create(void);
void gu_mobile_file_receiver_destroy(GuMobileFileReceiver *receiver);
void gu_mobile_file_receiver_reset(GuMobileFileReceiver *receiver);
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
                                      GuMobileString *out_err);
bool gu_mobile_file_receiver_on_chunk(GuMobileFileReceiver *receiver,
                                      const char *transfer_id,
                                      uint32_t chunk_index,
                                      bool is_last,
                                      const uint8_t *data,
                                      size_t data_len,
                                      GuMobileBytes *out_ack_frame,
                                      bool *out_completed,
                                      GuMobileCompletedFile *out_file,
                                      GuMobileString *out_err);

/* libghostty-vt terminal bridge */
GuMobileTerminal *gu_mobile_term_create(uint16_t cols,
                                        uint16_t rows,
                                        GuMobileString *out_err);
void gu_mobile_term_destroy(GuMobileTerminal *term);
bool gu_mobile_term_feed(GuMobileTerminal *term,
                         const uint8_t *bytes,
                         size_t len,
                         GuMobileString *out_err);
bool gu_mobile_term_apply_binary_snapshot(GuMobileTerminal *term,
                                          const uint8_t *bytes,
                                          size_t len,
                                          GuMobileString *out_err);
bool gu_mobile_term_apply_formatter_snapshot(GuMobileTerminal *term,
                                             const uint8_t *bytes,
                                             size_t len,
                                             uint16_t cols,
                                             uint16_t rows,
                                             GuMobileString *out_err);
bool gu_mobile_term_resize(GuMobileTerminal *term,
                           uint16_t cols,
                           uint16_t rows,
                           GuMobileString *out_err);
bool gu_mobile_term_scroll_delta(GuMobileTerminal *term,
                                 int32_t delta_lines,
                                 GuMobileString *out_err);
bool gu_mobile_term_scroll_bottom(GuMobileTerminal *term,
                                  GuMobileString *out_err);
bool gu_mobile_term_compress_supported(const GuMobileTerminal *term);
bool gu_mobile_term_encode_mouse_event(GuMobileTerminal *term,
                                       uint8_t action,
                                       uint8_t button,
                                       uint16_t col,
                                       uint16_t row,
                                       uint16_t mods,
                                       GuMobileBytes *out_bytes,
                                       GuMobileString *out_err);
bool gu_mobile_term_pack_render_frame(GuMobileTerminal *term,
                                      GuMobileBytes *out_frame,
                                      GuMobileString *out_err);
bool gu_mobile_term_encode_paste(GuMobileTerminal *term,
                                 const char *utf8_text,
                                 bool allow_unsafe,
                                 GuMobileBytes *out_bytes,
                                 GuMobileString *out_err);

/* Sans-I/O mobile session core */
GuMobileSession *gu_mobile_session_create(const char *client_private_key_b64url,
                                          const char *expected_host_pub_b64url,
                                          const char *client_instance_id,
                                          uint16_t initial_cols,
                                          uint16_t initial_rows,
                                          GuMobileString *out_err);
void gu_mobile_session_destroy(GuMobileSession *session);
bool gu_mobile_session_start_xx(GuMobileSession *session,
                                GuMobileBytes *out_msg1,
                                GuMobileString *out_err);
bool gu_mobile_session_start_ik(GuMobileSession *session,
                                GuMobileBytes *out_msg1,
                                GuMobileString *out_err);
bool gu_mobile_session_has_transport(const GuMobileSession *session);
bool gu_mobile_session_pack_render_frame(GuMobileSession *session,
                                         GuMobileBytes *out_frame,
                                         GuMobileString *out_err);

#ifdef __cplusplus
}
#endif

#endif /* GHOSTTY_UNION_MOBILE_CORE_C_H */
