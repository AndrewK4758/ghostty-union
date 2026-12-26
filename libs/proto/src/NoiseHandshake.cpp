#include "ghostty_union_proto/NoiseSession.h"

#include <cstring>
#include <string_view>

namespace ghostty_union::proto {

namespace {

constexpr std::string_view kProtocolXX = "Noise_XX_25519_ChaChaPoly_BLAKE2b";
constexpr std::string_view kProtocolIK = "Noise_IK_25519_ChaChaPoly_BLAKE2b";

} // namespace

NoiseHandshake::NoiseHandshake(NoisePattern pattern, NoiseRole role)
    : pattern_(pattern), role_(role) {}

NoiseHandshake::NoiseHandshake(NoiseHandshake &&other) noexcept
    : pattern_(other.pattern_),
      role_(other.role_),
      initialized_(other.initialized_),
      poisoned_(other.poisoned_),
      step_(other.step_),
      cipher_(std::move(other.cipher_)),
      ck_(other.ck_),
      h_(other.h_),
      s_(std::move(other.s_)),
      e_(std::move(other.e_)),
      remote_static_(other.remote_static_),
      remote_ephemeral_(other.remote_ephemeral_) {
    other.wipe();
}

NoiseHandshake &NoiseHandshake::operator=(NoiseHandshake &&other) noexcept {
    if (this != &other) {
        wipe();
        pattern_ = other.pattern_;
        role_ = other.role_;
        initialized_ = other.initialized_;
        poisoned_ = other.poisoned_;
        step_ = other.step_;
        cipher_ = std::move(other.cipher_);
        ck_ = other.ck_;
        h_ = other.h_;
        s_ = std::move(other.s_);
        e_ = std::move(other.e_);
        remote_static_ = other.remote_static_;
        remote_ephemeral_ = other.remote_ephemeral_;
        other.wipe();
    }
    return *this;
}

NoiseHandshake::~NoiseHandshake() { wipe(); }

void NoiseHandshake::wipe() noexcept {
    cipher_.clear();
    secureZero(ck_.data(), ck_.size());
    secureZero(h_.data(), h_.size());
    s_.wipe();
    if (e_.has_value()) {
        e_->wipe();
        e_.reset();
    }
    remote_static_.reset();
    remote_ephemeral_.reset();
    initialized_ = false;
    poisoned_ = true;
}

Result<void> NoiseHandshake::initialize(const X25519Keypair &local_static,
                                        std::optional<Key32> remote_static,
                                        std::span<const uint8_t> prologue) {
    auto init = ensureCryptoInit();
    if (!init) return init.error();

    wipe();
    poisoned_ = false;
    step_ = 0;
    s_ = local_static;
    remote_static_ = remote_static;

    const std::string_view proto =
        (pattern_ == NoisePattern::XX) ? kProtocolXX : kProtocolIK;
    h_.fill(0);
    std::memcpy(h_.data(), proto.data(), proto.size());
    ck_ = h_;
    cipher_.clear();

    if (auto mh = mixHash(prologue); !mh) return mh.error();

    if (pattern_ == NoisePattern::IK) {
        if (role_ == NoiseRole::Initiator) {
            if (!remote_static_.has_value()) {
                return Result<void>(ErrorCode::InvalidArgument,
                                    "Noise_IK initiator requires remote static key");
            }
            if (auto pre = mixHash(*remote_static_); !pre) return pre.error();
        } else {
            if (auto pre = mixHash(s_.public_key); !pre) return pre.error();
        }
    }

    initialized_ = true;
    return {};
}

Result<void> NoiseHandshake::setFixedEphemeralForTest(
    const Key32 &ephemeral_private) {
    auto kp = x25519KeypairFromPrivate(ephemeral_private);
    if (!kp) return kp.error();
    e_ = std::move(kp.value());
    return {};
}

bool NoiseHandshake::isHandshakeComplete() const noexcept {
    const size_t total = (pattern_ == NoisePattern::XX) ? 3u : 2u;
    return initialized_ && !poisoned_ && step_ == total;
}

bool NoiseHandshake::isMyTurnToWrite() const noexcept {
    if (!initialized_ || poisoned_ || isHandshakeComplete()) {
        return false;
    }
    const bool initiator_turn = (step_ % 2 == 0);
    return (role_ == NoiseRole::Initiator) ? initiator_turn : !initiator_turn;
}

Result<void> NoiseHandshake::mixKey(std::span<const uint8_t> ikm) {
    auto derived = hkdfBlake2b2(ck_, ikm);
    if (!derived) return derived.error();
    ck_ = derived.value()[0];
    Key32 temp_k{};
    std::memcpy(temp_k.data(), derived.value()[1].data(), kAeadKeyBytes);
    cipher_.initializeKey(temp_k);
    secureZero(temp_k.data(), temp_k.size());
    secureZero(derived.value()[0].data(), kHashBytes);
    secureZero(derived.value()[1].data(), kHashBytes);
    return {};
}

Result<void> NoiseHandshake::mixHash(std::span<const uint8_t> data) {
    auto next_h = blake2b512Concat(h_, data);
    if (!next_h) return next_h.error();
    h_ = next_h.value();
    return {};
}

Result<std::vector<uint8_t>> NoiseHandshake::encryptAndHash(
    std::span<const uint8_t> plaintext) {
    auto ct = cipher_.encryptWithAd(h_, plaintext);
    if (!ct) return ct.error();
    if (auto mh = mixHash(ct.value()); !mh) return mh.error();
    return ct;
}

Result<std::vector<uint8_t>> NoiseHandshake::decryptAndHash(
    std::span<const uint8_t> ciphertext) {
    auto pt = cipher_.decryptWithAd(h_, ciphertext);
    if (!pt) return pt.error();
    if (auto mh = mixHash(ciphertext); !mh) return mh.error();
    return pt;
}

Result<std::vector<uint8_t>> NoiseHandshake::writeMessage(
    std::span<const uint8_t> payload) {
    if (!isMyTurnToWrite()) {
        return Result<std::vector<uint8_t>>(ErrorCode::InvalidState,
                                            "unexpected writeMessage state");
    }

    std::vector<uint8_t> out;
    auto append = [&](std::span<const uint8_t> s) {
        out.insert(out.end(), s.begin(), s.end());
    };
    auto fail = [&](Error err) -> Result<std::vector<uint8_t>> {
        poisoned_ = true;
        return err;
    };
    auto write_e = [&]() -> Result<void> {
        if (!e_.has_value()) {
            auto kp = generateX25519Keypair();
            if (!kp) return kp.error();
            e_ = std::move(kp.value());
        }
        append(e_->public_key);
        return mixHash(e_->public_key);
    };
    auto write_s = [&]() -> Result<void> {
        auto ct = encryptAndHash(s_.public_key);
        if (!ct) return ct.error();
        append(ct.value());
        return {};
    };
    auto do_dh = [&](const Key32 &priv, const Key32 &pub) -> Result<void> {
        auto sh = x25519Dh(priv, pub);
        if (!sh) return sh.error();
        auto mk = mixKey(sh.value());
        secureZero(sh.value().data(), sh.value().size());
        return mk;
    };

    if (pattern_ == NoisePattern::XX && step_ == 0) {
        if (auto r = write_e(); !r) return fail(r.error());
    } else if (pattern_ == NoisePattern::XX && step_ == 1) {
        if (auto r = write_e(); !r) return fail(r.error());
        if (auto r = do_dh(e_->private_key, *remote_ephemeral_); !r) return fail(r.error());
        if (auto r = write_s(); !r) return fail(r.error());
        if (auto r = do_dh(s_.private_key, *remote_ephemeral_); !r) return fail(r.error());
    } else if (pattern_ == NoisePattern::XX && step_ == 2) {
        if (auto r = write_s(); !r) return fail(r.error());
        if (auto r = do_dh(s_.private_key, *remote_ephemeral_); !r) return fail(r.error());
    } else if (pattern_ == NoisePattern::IK && step_ == 0) {
        if (auto r = write_e(); !r) return fail(r.error());
        if (auto r = do_dh(e_->private_key, *remote_static_); !r) return fail(r.error());
        if (auto r = write_s(); !r) return fail(r.error());
        if (auto r = do_dh(s_.private_key, *remote_static_); !r) return fail(r.error());
    } else if (pattern_ == NoisePattern::IK && step_ == 1) {
        if (auto r = write_e(); !r) return fail(r.error());
        if (auto r = do_dh(e_->private_key, *remote_ephemeral_); !r) return fail(r.error());
        if (auto r = do_dh(e_->private_key, *remote_static_); !r) return fail(r.error());
    }

    auto p_ct = encryptAndHash(payload);
    if (!p_ct) return fail(p_ct.error());
    append(p_ct.value());
    if (out.size() > kMaxHandshakeMessageBytes) {
        return fail(Error{ErrorCode::FrameTooLarge, "handshake message exceeds 65535 B"});
    }
    ++step_;
    return out;
}

Result<std::vector<uint8_t>> NoiseHandshake::readMessage(
    std::span<const uint8_t> message) {
    if (!initialized_ || poisoned_ || isHandshakeComplete() || isMyTurnToWrite()) {
        return Result<std::vector<uint8_t>>(ErrorCode::InvalidState,
                                            "unexpected readMessage state");
    }
    if (message.size() > kMaxHandshakeMessageBytes) {
        return Result<std::vector<uint8_t>>(ErrorCode::FrameTooLarge,
                                            "handshake message exceeds 65535 B");
    }

    size_t pos = 0;
    auto take = [&](size_t n) -> Result<std::span<const uint8_t>> {
        if (message.size() - pos < n) {
            return Result<std::span<const uint8_t>>(ErrorCode::MalformedFrame,
                                                    "truncated handshake message");
        }
        auto s = message.subspan(pos, n);
        pos += n;
        return s;
    };
    auto fail = [&](Error err) -> Result<std::vector<uint8_t>> {
        poisoned_ = true;
        return err;
    };
    auto read_re = [&]() -> Result<void> {
        auto s = take(kDhKeyBytes);
        if (!s) return s.error();
        Key32 re{};
        std::memcpy(re.data(), s.value().data(), kDhKeyBytes);
        remote_ephemeral_ = re;
        return mixHash(re);
    };
    auto read_rs = [&]() -> Result<void> {
        const size_t n = cipher_.hasKey() ? (kDhKeyBytes + kAeadTagBytes) : kDhKeyBytes;
        auto s = take(n);
        if (!s) return s.error();
        auto pt = decryptAndHash(s.value());
        if (!pt) return pt.error();
        if (pt.value().size() != kDhKeyBytes) {
            return Result<void>(ErrorCode::MalformedFrame, "invalid static key size");
        }
        Key32 rs{};
        std::memcpy(rs.data(), pt.value().data(), kDhKeyBytes);
        remote_static_ = rs;
        return {};
    };
    auto do_dh = [&](const Key32 &priv, const Key32 &pub) -> Result<void> {
        auto sh = x25519Dh(priv, pub);
        if (!sh) return sh.error();
        auto mk = mixKey(sh.value());
        secureZero(sh.value().data(), sh.value().size());
        return mk;
    };

    if (pattern_ == NoisePattern::XX && step_ == 0) {
        if (auto r = read_re(); !r) return fail(r.error());
    } else if (pattern_ == NoisePattern::XX && step_ == 1) {
        if (auto r = read_re(); !r) return fail(r.error());
        if (auto r = do_dh(e_->private_key, *remote_ephemeral_); !r) return fail(r.error());
        if (auto r = read_rs(); !r) return fail(r.error());
        if (auto r = do_dh(e_->private_key, *remote_static_); !r) return fail(r.error());
    } else if (pattern_ == NoisePattern::XX && step_ == 2) {
        if (auto r = read_rs(); !r) return fail(r.error());
        if (auto r = do_dh(e_->private_key, *remote_static_); !r) return fail(r.error());
    } else if (pattern_ == NoisePattern::IK && step_ == 0) {
        if (auto r = read_re(); !r) return fail(r.error());
        if (auto r = do_dh(s_.private_key, *remote_ephemeral_); !r) return fail(r.error());
        if (auto r = read_rs(); !r) return fail(r.error());
        if (auto r = do_dh(s_.private_key, *remote_static_); !r) return fail(r.error());
    } else if (pattern_ == NoisePattern::IK && step_ == 1) {
        if (auto r = read_re(); !r) return fail(r.error());
        if (auto r = do_dh(e_->private_key, *remote_ephemeral_); !r) return fail(r.error());
        if (auto r = do_dh(s_.private_key, *remote_ephemeral_); !r) return fail(r.error());
    }

    auto pt = decryptAndHash(message.subspan(pos));
    if (!pt) return fail(pt.error());
    ++step_;
    return pt;
}

Result<TransportPair> NoiseHandshake::split() {
    if (!isHandshakeComplete() || !remote_static_.has_value()) {
        return Result<TransportPair>(ErrorCode::InvalidState,
                                     "handshake incomplete for Split()");
    }
    auto derived = hkdfBlake2b2(ck_, {});
    if (!derived) return derived.error();

    Key32 k1{};
    Key32 k2{};
    std::memcpy(k1.data(), derived.value()[0].data(), kAeadKeyBytes);
    std::memcpy(k2.data(), derived.value()[1].data(), kAeadKeyBytes);
    secureZero(derived.value()[0].data(), kHashBytes);
    secureZero(derived.value()[1].data(), kHashBytes);

    TransportPair pair;
    if (role_ == NoiseRole::Initiator) {
        pair.send.initializeKey(k1);
        pair.recv.initializeKey(k2);
    } else {
        pair.send.initializeKey(k2);
        pair.recv.initializeKey(k1);
    }
    secureZero(k1.data(), k1.size());
    secureZero(k2.data(), k2.size());

    pair.remote_static = *remote_static_;
    pair.handshake_hash = h_;
    wipe();
    return pair;
}

} // namespace ghostty_union::proto
