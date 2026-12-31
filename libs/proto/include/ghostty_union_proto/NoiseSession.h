#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/Error.h"

namespace ghostty_union::proto {

enum class NoisePattern : uint8_t {
    XX = 0,
    IK = 1,
};

enum class NoiseRole : uint8_t {
    Initiator = 0,
    Responder = 1,
};

class CipherState {
public:
    CipherState() = default;
    CipherState(const CipherState &) = delete;
    CipherState &operator=(const CipherState &) = delete;
    CipherState(CipherState &&other) noexcept;
    CipherState &operator=(CipherState &&other) noexcept;
    ~CipherState();

    void initializeKey(const Key32 &key) noexcept;
    void clear() noexcept;

    [[nodiscard]] bool hasKey() const noexcept { return has_key_; }
    [[nodiscard]] uint64_t nonce() const noexcept { return nonce_; }
    void setNonceForTest(uint64_t n) noexcept { nonce_ = n; }

    Result<std::vector<uint8_t>> encryptWithAd(std::span<const uint8_t> ad,
                                               std::span<const uint8_t> plaintext);
    Result<std::vector<uint8_t>> decryptWithAd(std::span<const uint8_t> ad,
                                               std::span<const uint8_t> ciphertext);

private:
    Key32 key_{};
    bool has_key_{false};
    uint64_t nonce_{0};
};

struct TransportPair {
    CipherState send;
    CipherState recv;
    Key32 remote_static{};
    Hash64 handshake_hash{};

    TransportPair() = default;
    TransportPair(const TransportPair &) = delete;
    TransportPair &operator=(const TransportPair &) = delete;
    TransportPair(TransportPair &&other) noexcept;
    TransportPair &operator=(TransportPair &&other) noexcept;
    void wipe() noexcept;
    ~TransportPair();
};

class NoiseHandshake {
public:
    NoiseHandshake(NoisePattern pattern, NoiseRole role);
    NoiseHandshake(const NoiseHandshake &) = delete;
    NoiseHandshake &operator=(const NoiseHandshake &) = delete;
    NoiseHandshake(NoiseHandshake &&) noexcept;
    NoiseHandshake &operator=(NoiseHandshake &&) noexcept;
    ~NoiseHandshake();

    Result<void> initialize(const X25519Keypair &local_static,
                            std::optional<Key32> remote_static = std::nullopt,
                            std::span<const uint8_t> prologue = {});

    // Deterministic ephemeral override strictly for Known Answer Test vectors.
    Result<void> setFixedEphemeralForTest(const Key32 &ephemeral_private);

    [[nodiscard]] bool isHandshakeComplete() const noexcept;
    [[nodiscard]] bool isMyTurnToWrite() const noexcept;
    [[nodiscard]] size_t messagesProcessed() const noexcept { return step_; }
    [[nodiscard]] const std::optional<Key32> &remoteStatic() const noexcept {
        return remote_static_;
    }

    Result<std::vector<uint8_t>> writeMessage(std::span<const uint8_t> payload);
    Result<std::vector<uint8_t>> readMessage(std::span<const uint8_t> message);
    Result<TransportPair> split();

    void wipe() noexcept;

private:
    Result<void> mixKey(std::span<const uint8_t> ikm);
    Result<void> mixHash(std::span<const uint8_t> data);
    Result<std::vector<uint8_t>> encryptAndHash(std::span<const uint8_t> plaintext);
    Result<std::vector<uint8_t>> decryptAndHash(std::span<const uint8_t> ciphertext);

    NoisePattern pattern_;
    NoiseRole role_;
    bool initialized_{false};
    bool poisoned_{false};
    size_t step_{0};
    CipherState cipher_;
    Hash64 ck_{};
    Hash64 h_{};
    X25519Keypair s_{};
    std::optional<X25519Keypair> e_;
    std::optional<Key32> remote_static_;
    std::optional<Key32> remote_ephemeral_;
};

struct PeerIncomingResult {
    std::optional<std::vector<uint8_t>> outbound_outer_frame;
    std::optional<std::vector<uint8_t>> inner_frame_bytes;
    bool handshake_completed{false};
    bool promoted_pending_transport{false};
};

class NoisePeerSession {
public:
    NoisePeerSession(NoiseRole role,
                     const X25519Keypair &local_static,
                     std::vector<Key32> allowed_remote_statics = {},
                     ProtocolEventCallback event_cb = {});
    ~NoisePeerSession();

    NoisePeerSession(const NoisePeerSession &) = delete;
    NoisePeerSession &operator=(const NoisePeerSession &) = delete;

    void setAllowedRemoteStatics(std::vector<Key32> allowed);
    void setAllowPairingXX(bool allow) noexcept { allow_xx_pairing_ = allow; }
    void setEventCallback(ProtocolEventCallback cb);

    // Start client/initiator handshake (returns outer-tagged Msg 1).
    // Noise_XX requires the pinned host static public key (e.g. from Pairing URI v1).
    Result<std::vector<uint8_t>> startXX(const Key32 &expected_responder_static,
                                         std::span<const uint8_t> payload = {});
    Result<std::vector<uint8_t>> startIK(const Key32 &responder_static,
                                         std::span<const uint8_t> payload = {});

    // Encrypt an inner frame into outer NOISE_TRANSPORT (0x03) message.
    Result<std::vector<uint8_t>> encryptTransport(
        std::span<const uint8_t> inner_frame_bytes);

    // Dispatch any incoming outer WS binary message (0x01 / 0x02 / 0x03).
    Result<PeerIncomingResult> handleOuterMessage(
        std::span<const uint8_t> outer_frame);

    [[nodiscard]] bool hasActiveTransport() const noexcept {
        return active_transport_.has_value();
    }
    [[nodiscard]] bool hasPendingTransport() const noexcept {
        return pending_transport_.has_value();
    }
    [[nodiscard]] std::optional<Key32> activeRemoteStatic() const noexcept;
    [[nodiscard]] std::optional<Hash64> activeHandshakeHash() const noexcept;

    // Test hook to inspect/advance active send cipher nonce boundary.
    void setActiveSendNonceForTest(uint64_t nonce) noexcept;

private:
    bool isPeerAllowed(const Key32 &pubkey) const noexcept;
    void emitEvent(EventCategory category, std::string name, std::string detail);
    Result<void> checkHandshakePayloadNonMutating(std::span<const uint8_t> payload);
    Result<PeerIncomingResult> handleXXMessage(std::span<const uint8_t> body);
    Result<PeerIncomingResult> handleIKMessage(std::span<const uint8_t> body);
    Result<PeerIncomingResult> handleTransportMessage(std::span<const uint8_t> body);

    NoiseRole role_;
    bool allow_xx_pairing_{false};
    X25519Keypair local_static_;
    std::vector<Key32> allowed_remote_statics_;
    ProtocolEventCallback event_cb_;

    std::unique_ptr<NoiseHandshake> xx_handshake_;
    std::optional<Key32> expected_xx_remote_static_;
    std::unique_ptr<NoiseHandshake> ik_client_handshake_;
    std::optional<TransportPair> active_transport_;
    std::optional<TransportPair> pending_transport_;
};

} // namespace ghostty_union::proto
