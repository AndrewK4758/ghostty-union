#include "ghostty_union_proto/CryptoUtil.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <mutex>

#include <sodium/core.h>
#include <sodium/crypto_auth_hmacsha256.h>
#include <sodium/crypto_generichash_blake2b.h>
#include <sodium/crypto_hash_sha256.h>
#include <sodium/crypto_scalarmult_curve25519.h>
#include <sodium/randombytes.h>
#include <sodium/utils.h>

namespace ghostty_union::proto {

namespace {

constexpr size_t kBlake2bBlockBytes = 128;

} // namespace

Result<void> ensureCryptoInit() {
    static std::once_flag once;
    static int init_rc = -1;
    std::call_once(once, []() { init_rc = sodium_init(); });
    if (init_rc < 0) {
        return Result<void>(ErrorCode::CryptoFailure, "sodium_init failed");
    }
    return {};
}

void secureZero(void *ptr, size_t len) noexcept {
    if (ptr != nullptr && len > 0) {
        sodium_memzero(ptr, len);
    }
}

Result<std::string> generateUuidV4() {
    auto init = ensureCryptoInit();
    if (!init) return init.error();
    uint8_t b[16]{};
    randombytes_buf(b, sizeof(b));
    b[6] = static_cast<uint8_t>((b[6] & 0x0Fu) | 0x40u);
    b[8] = static_cast<uint8_t>((b[8] & 0x3Fu) | 0x80u);
    std::string out(36, '\0');
    std::snprintf(out.data(), out.size() + 1,
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
                  b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return out;
}

Result<std::string> base64StdEncode(std::span<const uint8_t> data) {
    auto init = ensureCryptoInit();
    if (!init) return init.error();
    const size_t max_len =
        sodium_base64_encoded_len(data.size(), sodium_base64_VARIANT_ORIGINAL);
    std::string out(max_len, '\0');
    if (sodium_bin2base64(out.data(), out.size(),
                          data.empty() ? nullptr : data.data(), data.size(),
                          sodium_base64_VARIANT_ORIGINAL) == nullptr) {
        return Result<std::string>(ErrorCode::InternalError,
                                   "base64 encode failed");
    }
    out.resize(std::strlen(out.c_str()));
    return out;
}

bool constantTimeEqual(std::span<const uint8_t> a,
                       std::span<const uint8_t> b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    if (a.empty()) {
        return true;
    }
    return sodium_memcmp(a.data(), b.data(), a.size()) == 0;
}

bool constantTimeEqual(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    if (a.empty()) {
        return true;
    }
    return sodium_memcmp(a.data(), b.data(), a.size()) == 0;
}

SecureBytes::SecureBytes(size_t n) : data_(n, 0) {}

SecureBytes::SecureBytes(std::span<const uint8_t> data)
    : data_(data.begin(), data.end()) {}

SecureBytes::SecureBytes(const SecureBytes &other) : data_(other.data_) {}

SecureBytes &SecureBytes::operator=(const SecureBytes &other) {
    if (this != &other) {
        clear();
        data_ = other.data_;
    }
    return *this;
}

SecureBytes::SecureBytes(SecureBytes &&other) noexcept
    : data_(std::move(other.data_)) {}

SecureBytes &SecureBytes::operator=(SecureBytes &&other) noexcept {
    if (this != &other) {
        clear();
        data_ = std::move(other.data_);
    }
    return *this;
}

SecureBytes::~SecureBytes() { clear(); }

void SecureBytes::clear() noexcept {
    if (!data_.empty()) {
        secureZero(data_.data(), data_.size());
        data_.clear();
    }
}

void SecureBytes::assign(std::span<const uint8_t> data) {
    clear();
    data_.assign(data.begin(), data.end());
}

void SecureBytes::resize(size_t n) {
    if (n < data_.size()) {
        secureZero(data_.data() + n, data_.size() - n);
        data_.resize(n);
    } else if (n > data_.capacity()) {
        std::vector<uint8_t> next(n, 0);
        if (!data_.empty()) {
            std::copy(data_.begin(), data_.end(), next.begin());
            secureZero(data_.data(), data_.size());
        }
        data_.swap(next);
    } else if (n > data_.size()) {
        data_.resize(n, 0);
    }
}

X25519Keypair::X25519Keypair(X25519Keypair &&other) noexcept
    : private_key(other.private_key), public_key(other.public_key) {
    other.wipe();
}

X25519Keypair &X25519Keypair::operator=(X25519Keypair &&other) noexcept {
    if (this != &other) {
        wipe();
        private_key = other.private_key;
        public_key = other.public_key;
        other.wipe();
    }
    return *this;
}

X25519Keypair::~X25519Keypair() { wipe(); }

void X25519Keypair::wipe() noexcept {
    secureZero(private_key.data(), private_key.size());
    secureZero(public_key.data(), public_key.size());
}

Result<X25519Keypair> generateX25519Keypair() {
    auto init = ensureCryptoInit();
    if (!init) return init.error();
    X25519Keypair kp;
    randombytes_buf(kp.private_key.data(), kp.private_key.size());
    if (crypto_scalarmult_curve25519_base(kp.public_key.data(),
                                          kp.private_key.data()) != 0) {
        kp.wipe();
        return Result<X25519Keypair>(ErrorCode::CryptoFailure,
                                     "X25519 basepoint derivation failed");
    }
    return kp;
}

Result<X25519Keypair> x25519KeypairFromPrivate(const Key32 &private_key) {
    auto init = ensureCryptoInit();
    if (!init) return init.error();
    X25519Keypair kp;
    kp.private_key = private_key;
    if (crypto_scalarmult_curve25519_base(kp.public_key.data(),
                                          kp.private_key.data()) != 0) {
        kp.wipe();
        return Result<X25519Keypair>(ErrorCode::CryptoFailure,
                                     "X25519 public key derivation failed");
    }
    return kp;
}

Result<Key32> x25519Dh(const Key32 &private_key, const Key32 &remote_public_key) {
    auto init = ensureCryptoInit();
    if (!init) return init.error();
    Key32 shared{};
    if (crypto_scalarmult_curve25519(shared.data(), private_key.data(),
                                     remote_public_key.data()) != 0) {
        secureZero(shared.data(), shared.size());
        return Result<Key32>(ErrorCode::CryptoFailure,
                             "X25519 DH rejected low-order point");
    }
    return shared;
}

Result<Hash64> blake2b512(std::span<const uint8_t> data) {
    auto init = ensureCryptoInit();
    if (!init) return init.error();
    Hash64 out{};
    if (crypto_generichash_blake2b(out.data(), out.size(),
                                   data.empty() ? nullptr : data.data(),
                                   data.size(), nullptr, 0) != 0) {
        return Result<Hash64>(ErrorCode::CryptoFailure, "blake2b512 failed");
    }
    return out;
}

Result<Hash64> blake2b512Concat(std::span<const uint8_t> a,
                                std::span<const uint8_t> b) {
    auto init = ensureCryptoInit();
    if (!init) return init.error();
    crypto_generichash_blake2b_state st;
    if (crypto_generichash_blake2b_init(&st, nullptr, 0, kHashBytes) != 0) {
        return Result<Hash64>(ErrorCode::CryptoFailure, "blake2b init failed");
    }
    if (!a.empty()) {
        crypto_generichash_blake2b_update(&st, a.data(), a.size());
    }
    if (!b.empty()) {
        crypto_generichash_blake2b_update(&st, b.data(), b.size());
    }
    Hash64 out{};
    if (crypto_generichash_blake2b_final(&st, out.data(), out.size()) != 0) {
        secureZero(&st, sizeof(st));
        return Result<Hash64>(ErrorCode::CryptoFailure, "blake2b final failed");
    }
    secureZero(&st, sizeof(st));
    return out;
}

Result<Hash64> hmacBlake2b512(std::span<const uint8_t> key,
                              std::span<const uint8_t> data) {
    auto init = ensureCryptoInit();
    if (!init) return init.error();

    std::array<uint8_t, kBlake2bBlockBytes> key_block{};
    if (key.size() > kBlake2bBlockBytes) {
        auto hashed = blake2b512(key);
        if (!hashed) return hashed.error();
        std::copy(hashed.value().begin(), hashed.value().end(), key_block.begin());
        secureZero(hashed.value().data(), hashed.value().size());
    } else if (!key.empty()) {
        std::copy(key.begin(), key.end(), key_block.begin());
    }

    std::array<uint8_t, kBlake2bBlockBytes> ipad{};
    std::array<uint8_t, kBlake2bBlockBytes> opad{};
    for (size_t i = 0; i < kBlake2bBlockBytes; ++i) {
        ipad[i] = static_cast<uint8_t>(key_block[i] ^ 0x36u);
        opad[i] = static_cast<uint8_t>(key_block[i] ^ 0x5Cu);
    }

    auto inner = blake2b512Concat(ipad, data);
    secureZero(key_block.data(), key_block.size());
    secureZero(ipad.data(), ipad.size());
    if (!inner) {
        secureZero(opad.data(), opad.size());
        return inner.error();
    }

    auto outer = blake2b512Concat(opad, inner.value());
    secureZero(opad.data(), opad.size());
    secureZero(inner.value().data(), inner.value().size());
    return outer;
}

Result<std::array<Hash64, 2>> hkdfBlake2b2(std::span<const uint8_t> ck,
                                           std::span<const uint8_t> ikm) {
    auto temp_key = hmacBlake2b512(ck, ikm);
    if (!temp_key) return temp_key.error();

    const uint8_t c1 = 0x01;
    auto out1 = hmacBlake2b512(temp_key.value(), std::span<const uint8_t>(&c1, 1));
    if (!out1) {
        secureZero(temp_key.value().data(), temp_key.value().size());
        return out1.error();
    }

    std::array<uint8_t, kHashBytes + 1> in2{};
    std::copy(out1.value().begin(), out1.value().end(), in2.begin());
    in2[kHashBytes] = 0x02;
    auto out2 = hmacBlake2b512(temp_key.value(), in2);
    secureZero(temp_key.value().data(), temp_key.value().size());
    secureZero(in2.data(), in2.size());
    if (!out2) {
        secureZero(out1.value().data(), out1.value().size());
        return out2.error();
    }

    std::array<Hash64, 2> pair{out1.value(), out2.value()};
    secureZero(out1.value().data(), out1.value().size());
    secureZero(out2.value().data(), out2.value().size());
    return pair;
}

Result<Sha256Digest> sha256(std::span<const uint8_t> data) {
    auto init = ensureCryptoInit();
    if (!init) return init.error();
    Sha256Digest out{};
    if (crypto_hash_sha256(out.data(), data.empty() ? nullptr : data.data(),
                           data.size()) != 0) {
        return Result<Sha256Digest>(ErrorCode::CryptoFailure, "sha256 failed");
    }
    return out;
}

Result<Sha256Digest> hmacSha256(const Key32 &key, std::span<const uint8_t> data) {
    auto init = ensureCryptoInit();
    if (!init) return init.error();
    Sha256Digest out{};
    if (crypto_auth_hmacsha256(out.data(), data.empty() ? nullptr : data.data(),
                               data.size(), key.data()) != 0) {
        return Result<Sha256Digest>(ErrorCode::CryptoFailure, "hmac-sha256 failed");
    }
    return out;
}

Result<std::string> bytesToLowerHex(std::span<const uint8_t> data) {
    auto init = ensureCryptoInit();
    if (!init) return init.error();
    std::string out(data.size() * 2 + 1, '\0');
    sodium_bin2hex(out.data(), out.size(), data.empty() ? nullptr : data.data(),
                   data.size());
    out.resize(data.size() * 2);
    return out;
}

Result<std::vector<uint8_t>> lowerHexToBytes(std::string_view hex,
                                             size_t expected_bytes) {
    auto init = ensureCryptoInit();
    if (!init) return init.error();
    if (hex.size() != expected_bytes * 2) {
        return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                            "unexpected hex length");
    }
    for (const char ch : hex) {
        const bool ok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
        if (!ok) {
            return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                                "invalid lowercase hex character");
        }
    }
    std::vector<uint8_t> out(expected_bytes);
    size_t written = 0;
    const char *end = nullptr;
    if (sodium_hex2bin(out.data(), out.size(), hex.data(), hex.size(), nullptr,
                       &written, &end) != 0 ||
        written != expected_bytes || end != hex.data() + hex.size()) {
        secureZero(out.data(), out.size());
        return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                            "hex decode failed");
    }
    return out;
}

Result<std::string> base64UrlEncodeNoPad(std::span<const uint8_t> data) {
    auto init = ensureCryptoInit();
    if (!init) return init.error();
    const size_t maxlen = sodium_base64_encoded_len(
        data.size(), sodium_base64_VARIANT_URLSAFE_NO_PADDING);
    std::string out(maxlen, '\0');
    if (sodium_bin2base64(out.data(), out.size(),
                          data.empty() ? nullptr : data.data(), data.size(),
                          sodium_base64_VARIANT_URLSAFE_NO_PADDING) == nullptr) {
        return Result<std::string>(ErrorCode::InternalError,
                                   "base64url encode failed");
    }
    out.resize(std::strlen(out.c_str()));
    return out;
}

Result<SecureBytes> base64UrlDecodeNoPad(std::string_view encoded,
                                         size_t expected_bytes) {
    auto init = ensureCryptoInit();
    if (!init) return init.error();
    const size_t expected_chars =
        sodium_base64_encoded_len(expected_bytes,
                                  sodium_base64_VARIANT_URLSAFE_NO_PADDING) - 1;
    if (encoded.size() != expected_chars) {
        return Result<SecureBytes>(ErrorCode::InvalidArgument,
                                   "unexpected base64url length");
    }
    for (const char ch : encoded) {
        const bool ok = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                        (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
        if (!ok) {
            return Result<SecureBytes>(ErrorCode::InvalidArgument,
                                       "invalid base64url character");
        }
    }
    SecureBytes out(expected_bytes);
    size_t bin_len = 0;
    const char *end = nullptr;
    if (sodium_base642bin(out.data(), out.size(), encoded.data(), encoded.size(),
                          nullptr, &bin_len, &end,
                          sodium_base64_VARIANT_URLSAFE_NO_PADDING) != 0 ||
        bin_len != expected_bytes || end != encoded.data() + encoded.size()) {
        out.clear();
        return Result<SecureBytes>(ErrorCode::InvalidArgument,
                                   "base64url decode failed");
    }
    // Enforce canonical unpadded encoding (rejects non-zero trailing pad bits).
    auto canonical = base64UrlEncodeNoPad(out.span());
    if (!canonical || !constantTimeEqual(canonical.value(), encoded)) {
        out.clear();
        return Result<SecureBytes>(ErrorCode::InvalidArgument,
                                   "non-canonical base64url encoding");
    }
    secureZero(canonical.value().data(), canonical.value().size());
    return out;
}

} // namespace ghostty_union::proto
