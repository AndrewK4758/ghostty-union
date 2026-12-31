#include "ghostty_union_proto/NoiseSession.h"

#include <array>
#include <limits>

#include <sodium/crypto_aead_chacha20poly1305.h>

namespace ghostty_union::proto {

namespace {

std::array<uint8_t, kAeadNonceBytes> encodeNoiseNonce(uint64_t counter) noexcept {
    // Noise Rev-34 section 5.2: 4 zero bytes followed by 64-bit little-endian nonce.
    std::array<uint8_t, kAeadNonceBytes> nonce{};
    for (size_t i = 0; i < 8; ++i) {
        nonce[4 + i] = static_cast<uint8_t>((counter >> (8 * i)) & 0xFFu);
    }
    return nonce;
}

} // namespace

CipherState::CipherState(CipherState &&other) noexcept
    : key_(other.key_), has_key_(other.has_key_), nonce_(other.nonce_) {
    other.clear();
}

CipherState &CipherState::operator=(CipherState &&other) noexcept {
    if (this != &other) {
        clear();
        key_ = other.key_;
        has_key_ = other.has_key_;
        nonce_ = other.nonce_;
        other.clear();
    }
    return *this;
}

CipherState::~CipherState() { clear(); }

void CipherState::initializeKey(const Key32 &key) noexcept {
    clear();
    key_ = key;
    has_key_ = true;
    nonce_ = 0;
}

void CipherState::clear() noexcept {
    secureZero(key_.data(), key_.size());
    has_key_ = false;
    nonce_ = 0;
}

Result<std::vector<uint8_t>> CipherState::encryptWithAd(
    std::span<const uint8_t> ad,
    std::span<const uint8_t> plaintext) {
    if (!has_key_) {
        return std::vector<uint8_t>(plaintext.begin(), plaintext.end());
    }
    if (nonce_ == std::numeric_limits<uint64_t>::max()) {
        return Result<std::vector<uint8_t>>(ErrorCode::NonceExhausted,
                                            "AEAD nonce exhausted");
    }
    auto init = ensureCryptoInit();
    if (!init) return init.error();

    const auto nonce = encodeNoiseNonce(nonce_);
    std::vector<uint8_t> out(plaintext.size() + kAeadTagBytes);
    unsigned long long out_len = 0;
    const int rc = crypto_aead_chacha20poly1305_ietf_encrypt(
        out.data(), &out_len,
        plaintext.empty() ? nullptr : plaintext.data(), plaintext.size(),
        ad.empty() ? nullptr : ad.data(), ad.size(),
        nullptr, nonce.data(), key_.data());
    if (rc != 0) {
        secureZero(out.data(), out.size());
        return Result<std::vector<uint8_t>>(ErrorCode::CryptoFailure,
                                            "AEAD encrypt failed");
    }
    out.resize(static_cast<size_t>(out_len));
    ++nonce_;
    return out;
}

Result<std::vector<uint8_t>> CipherState::decryptWithAd(
    std::span<const uint8_t> ad,
    std::span<const uint8_t> ciphertext) {
    if (!has_key_) {
        return std::vector<uint8_t>(ciphertext.begin(), ciphertext.end());
    }
    if (nonce_ == std::numeric_limits<uint64_t>::max()) {
        return Result<std::vector<uint8_t>>(ErrorCode::NonceExhausted,
                                            "AEAD nonce exhausted");
    }
    if (ciphertext.size() < kAeadTagBytes) {
        return Result<std::vector<uint8_t>>(ErrorCode::CryptoFailure,
                                            "ciphertext shorter than AEAD tag");
    }
    auto init = ensureCryptoInit();
    if (!init) return init.error();

    const auto nonce = encodeNoiseNonce(nonce_);
    std::vector<uint8_t> out(ciphertext.size() - kAeadTagBytes);
    unsigned long long out_len = 0;
    const int rc = crypto_aead_chacha20poly1305_ietf_decrypt(
        out.empty() ? nullptr : out.data(), &out_len, nullptr,
        ciphertext.data(), ciphertext.size(),
        ad.empty() ? nullptr : ad.data(), ad.size(),
        nonce.data(), key_.data());
    if (rc != 0) {
        secureZero(out.data(), out.size());
        return Result<std::vector<uint8_t>>(ErrorCode::CryptoFailure,
                                            "AEAD authentication failed");
    }
    out.resize(static_cast<size_t>(out_len));
    ++nonce_;
    return out;
}

TransportPair::TransportPair(TransportPair &&other) noexcept
    : send(std::move(other.send)),
      recv(std::move(other.recv)),
      remote_static(other.remote_static),
      handshake_hash(other.handshake_hash) {
    other.wipe();
}

TransportPair &TransportPair::operator=(TransportPair &&other) noexcept {
    if (this != &other) {
        wipe();
        send = std::move(other.send);
        recv = std::move(other.recv);
        remote_static = other.remote_static;
        handshake_hash = other.handshake_hash;
        other.wipe();
    }
    return *this;
}

void TransportPair::wipe() noexcept {
    send.clear();
    recv.clear();
    secureZero(remote_static.data(), remote_static.size());
    secureZero(handshake_hash.data(), handshake_hash.size());
}

TransportPair::~TransportPair() { wipe(); }

} // namespace ghostty_union::proto
