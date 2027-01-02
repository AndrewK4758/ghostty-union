#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/Error.h"

namespace ghostty_union::proto {

using Key32 = std::array<uint8_t, 32>;
using Hash64 = std::array<uint8_t, 64>;
using Sha256Digest = std::array<uint8_t, 32>;

Result<void> ensureCryptoInit();

void secureZero(void *ptr, size_t len) noexcept;

inline void secureWipeString(std::string &s) noexcept {
    if (!s.empty()) {
        secureZero(s.data(), s.size());
        s.clear();
    }
}

Result<std::string> generateUuidV4();
Result<std::string> base64StdEncode(std::span<const uint8_t> data);

[[nodiscard]] bool constantTimeEqual(std::span<const uint8_t> a,
                                     std::span<const uint8_t> b) noexcept;

[[nodiscard]] bool constantTimeEqual(std::string_view a,
                                     std::string_view b) noexcept;

class SecureBytes {
public:
    SecureBytes() = default;
    explicit SecureBytes(size_t n);
    explicit SecureBytes(std::span<const uint8_t> data);
    SecureBytes(const SecureBytes &other);
    SecureBytes &operator=(const SecureBytes &other);
    SecureBytes(SecureBytes &&other) noexcept;
    SecureBytes &operator=(SecureBytes &&other) noexcept;
    ~SecureBytes();

    void clear() noexcept;
    void assign(std::span<const uint8_t> data);
    void resize(size_t n);

    [[nodiscard]] uint8_t *data() noexcept { return data_.data(); }
    [[nodiscard]] const uint8_t *data() const noexcept { return data_.data(); }
    [[nodiscard]] size_t size() const noexcept { return data_.size(); }
    [[nodiscard]] bool empty() const noexcept { return data_.empty(); }
    [[nodiscard]] std::span<const uint8_t> span() const noexcept { return data_; }

private:
    std::vector<uint8_t> data_;
};

struct X25519Keypair {
    Key32 private_key{};
    Key32 public_key{};

    X25519Keypair() = default;
    X25519Keypair(const X25519Keypair &) = default;
    X25519Keypair &operator=(const X25519Keypair &) = default;
    X25519Keypair(X25519Keypair &&other) noexcept;
    X25519Keypair &operator=(X25519Keypair &&other) noexcept;
    ~X25519Keypair();

    void wipe() noexcept;
};

Result<X25519Keypair> generateX25519Keypair();
Result<X25519Keypair> x25519KeypairFromPrivate(const Key32 &private_key);
Result<Key32> x25519Dh(const Key32 &private_key, const Key32 &remote_public_key);

Result<Hash64> blake2b512(std::span<const uint8_t> data);
Result<Hash64> blake2b512Concat(std::span<const uint8_t> a,
                                std::span<const uint8_t> b);

// RFC 2104 HMAC-BLAKE2b-512 with BLOCKLEN=128 over unkeyed BLAKE2b-512.
Result<Hash64> hmacBlake2b512(std::span<const uint8_t> key,
                              std::span<const uint8_t> data);

// Noise Rev-34 HKDF(chaining_key, input_key_material, num_outputs) for 2 or 3 outputs.
Result<std::array<Hash64, 2>> hkdfBlake2b2(std::span<const uint8_t> ck,
                                           std::span<const uint8_t> ikm);

Result<Sha256Digest> sha256(std::span<const uint8_t> data);
Result<Sha256Digest> hmacSha256(const Key32 &key, std::span<const uint8_t> data);

Result<std::string> bytesToLowerHex(std::span<const uint8_t> data);
Result<std::vector<uint8_t>> lowerHexToBytes(std::string_view hex,
                                             size_t expected_bytes);

Result<std::string> base64UrlEncodeNoPad(std::span<const uint8_t> data);
Result<SecureBytes> base64UrlDecodeNoPad(std::string_view encoded,
                                         size_t expected_bytes);

} // namespace ghostty_union::proto
