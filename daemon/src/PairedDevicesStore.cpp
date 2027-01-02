#include "ghostty_union_daemon/PairedDevicesStore.h"

#include <cstring>

#include "ghostty_union_daemon/DaemonPaths.h"
#include "ghostty_union_platform_fs/PrivateFileIo.h"
#include "ghostty_union_platform_fs/RelayEnvParser.h"
#include "ghostty_union_proto/CryptoUtil.h"

namespace ghostty_union::daemon {

proto::Result<std::optional<RelayEnvConfig>> loadRelayEnvReadOnly(std::string_view path,
                                                                  bool allow_loopback_ws) {
    auto loaded = platform_fs::loadRelayEnvStrict(
        path, allow_loopback_ws, /*require_relay_url=*/true);
    if (!loaded) return loaded.error();
    if (!loaded.value().has_value()) {
        return std::optional<RelayEnvConfig>{std::nullopt};
    }
    RelayEnvConfig cfg;
    cfg.relay_url = std::move(loaded.value()->relay_url);
    cfg.admission_key = std::move(loaded.value()->admission_key);
    return std::optional<RelayEnvConfig>{std::move(cfg)};
}

proto::Result<proto::X25519Keypair> loadOrCreateHostIdentityKey(std::string_view path) {
    if (auto init = proto::ensureCryptoInit(); !init) return init.error();
    if (auto dir_ok = ensureSecureOwnerDir(parentDirectoryOf(path)); !dir_ok) {
        return dir_ok.error();
    }
    auto parse_key_file = [](std::string content) -> proto::Result<proto::X25519Keypair> {
        std::string hex = platform_fs::trimAscii(content);
        proto::secureWipeString(content);
        auto bytes = proto::lowerHexToBytes(hex, proto::kDhKeyBytes);
        proto::secureWipeString(hex);
        if (!bytes) return bytes.error();
        proto::Key32 priv{};
        std::memcpy(priv.data(), bytes.value().data(), proto::kDhKeyBytes);
        proto::secureZero(bytes.value().data(), bytes.value().size());
        auto kp = proto::x25519KeypairFromPrivate(priv);
        proto::secureZero(priv.data(), priv.size());
        return kp;
    };
    auto existing = platform_fs::readStrictPrivateFile(path, 256);
    if (!existing) return existing.error();
    if (existing.value().has_value()) return parse_key_file(std::move(*existing.value()));

    auto kp = proto::generateX25519Keypair();
    if (!kp) return kp.error();
    auto hex = proto::bytesToLowerHex(kp.value().private_key);
    if (!hex) return hex.error();
    std::string payload = std::move(hex.value());
    payload.push_back('\n');

    auto wr = platform_fs::atomicWritePrivateFile(
        path,
        std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(payload.data()),
                                 payload.size()),
        /*fail_if_exists_via_link=*/true);
    proto::secureWipeString(payload);
    if (!wr) return wr.error();
    if (wr.value() == platform_fs::AtomicWriteOutcome::AlreadyExisted) {
        auto reread = platform_fs::readStrictPrivateFile(path, 256);
        if (!reread || !reread.value().has_value()) {
            return proto::Result<proto::X25519Keypair>(
                proto::ErrorCode::InternalError, "concurrent identity key load failed");
        }
        return parse_key_file(std::move(*reread.value()));
    }
    return kp;
}

} // namespace ghostty_union::daemon
