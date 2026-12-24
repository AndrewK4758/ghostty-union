#include "ghostty_union_daemon/PairedDevicesStore.h"
#include "PrivateFileUtil.h"

#include <cstring>

#include <sodium.h>

#include "ghostty_union_daemon/DaemonPaths.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/PairingUri.h"

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <fstream>
#endif

namespace ghostty_union::daemon {

namespace detail {

std::string trimAscii(std::string_view sv) {
    size_t b = 0;
    while (b < sv.size() &&
           (sv[b] == ' ' || sv[b] == '\t' || sv[b] == '\r' || sv[b] == '\n')) {
        ++b;
    }
    size_t e = sv.size();
    while (e > b &&
           (sv[e - 1] == ' ' || sv[e - 1] == '\t' || sv[e - 1] == '\r' || sv[e - 1] == '\n')) {
        --e;
    }
    return std::string(sv.substr(b, e - b));
}

proto::Result<std::optional<std::string>> readStrictPrivateFile(
    std::string_view path,
    size_t max_bytes) {
    if (path.empty()) {
        return proto::Result<std::optional<std::string>>(
            proto::ErrorCode::InvalidArgument, "empty file path");
    }
    const std::string p(path);
#ifndef _WIN32
    const int fd = ::open(p.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        if (errno == ENOENT) return std::optional<std::string>{std::nullopt};
        if (errno == ELOOP) {
            return proto::Result<std::optional<std::string>>(
                proto::ErrorCode::AuthRejected, "refused symlink private file");
        }
        return proto::Result<std::optional<std::string>>(
            proto::ErrorCode::InternalError, "failed to open private file");
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0) {
        ::close(fd);
        return proto::Result<std::optional<std::string>>(
            proto::ErrorCode::InternalError, "fstat failed on private file");
    }
    if (!S_ISREG(st.st_mode)) {
        ::close(fd);
        return proto::Result<std::optional<std::string>>(
            proto::ErrorCode::AuthRejected, "private file is not regular");
    }
    if (st.st_uid != ::geteuid()) {
        ::close(fd);
        return proto::Result<std::optional<std::string>>(
            proto::ErrorCode::AuthRejected, "private file owned by another UID");
    }
    if ((st.st_mode & 0077) != 0) {
        ::close(fd);
        return proto::Result<std::optional<std::string>>(
            proto::ErrorCode::AuthRejected, "private file must have 0600 permissions");
    }
    if (st.st_size < 0 || static_cast<uint64_t>(st.st_size) > max_bytes) {
        ::close(fd);
        return proto::Result<std::optional<std::string>>(
            proto::ErrorCode::FrameTooLarge, "private file exceeds size cap");
    }
    std::string content;
    content.reserve(static_cast<size_t>(st.st_size));
    char buf[4096];
    for (;;) {
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n > 0) {
            if (content.size() + static_cast<size_t>(n) > max_bytes) {
                proto::secureZero(buf, sizeof(buf));
                proto::secureZero(content.data(), content.size());
                ::close(fd);
                return proto::Result<std::optional<std::string>>(
                    proto::ErrorCode::FrameTooLarge, "private file grew past cap");
            }
            content.append(buf, static_cast<size_t>(n));
            continue;
        }
        if (n == 0) break;
        if (errno == EINTR) continue;
        proto::secureZero(buf, sizeof(buf));
        proto::secureZero(content.data(), content.size());
        ::close(fd);
        return proto::Result<std::optional<std::string>>(
            proto::ErrorCode::InternalError, "read error on private file");
    }
    proto::secureZero(buf, sizeof(buf));
    ::close(fd);
    return std::optional<std::string>{std::move(content)};
#else
    std::ifstream in(p, std::ios::binary);
    if (!in.is_open()) return std::optional<std::string>{std::nullopt};
    std::string content;
    char buf[4096];
    while (in.read(buf, sizeof(buf)) || in.gcount() > 0) {
        const auto n = static_cast<size_t>(in.gcount());
        if (content.size() + n > max_bytes) {
            proto::secureZero(buf, sizeof(buf));
            proto::secureZero(content.data(), content.size());
            return proto::Result<std::optional<std::string>>(
                proto::ErrorCode::FrameTooLarge, "private file exceeds size cap");
        }
        content.append(buf, n);
    }
    proto::secureZero(buf, sizeof(buf));
    return std::optional<std::string>{std::move(content)};
#endif
}

} // namespace detail

proto::Result<RelayEnvConfig> loadRelayEnvReadOnly(std::string_view path,
                                                   bool allow_loopback_ws) {
    if (auto init = proto::ensureCryptoInit(); !init) return init.error();
    auto raw = detail::readStrictPrivateFile(path, kMaxRelayEnvFileBytes);
    if (!raw) return raw.error();
    if (!raw.value().has_value()) {
        return proto::Result<RelayEnvConfig>(proto::ErrorCode::InvalidArgument,
                                             "relay.env not found");
    }
    std::string text = std::move(*raw.value());
    std::string pref_url, fb_url, pref_key, fb_key;
    auto wipe_all = [&]() {
        proto::secureZero(text.data(), text.size());
        proto::secureZero(pref_key.data(), pref_key.size());
        proto::secureZero(fb_key.data(), fb_key.size());
    };
    size_t pos = 0;
    while (pos <= text.size()) {
        const size_t nl = text.find('\n', pos);
        const std::string_view line = (nl == std::string::npos)
            ? std::string_view(text).substr(pos)
            : std::string_view(text).substr(pos, nl - pos);
        std::string trimmed = detail::trimAscii(line);
        if (!trimmed.empty() && trimmed[0] != '#') {
            if (trimmed.starts_with("export ")) {
                trimmed = detail::trimAscii(std::string_view(trimmed).substr(7));
            }
            const size_t eq = trimmed.find('=');
            if (eq != std::string::npos) {
                const std::string k = detail::trimAscii(std::string_view(trimmed).substr(0, eq));
                std::string v = detail::trimAscii(std::string_view(trimmed).substr(eq + 1));
                if (v.size() >= 2 &&
                    ((v.front() == '"' && v.back() == '"') ||
                     (v.front() == '\'' && v.back() == '\''))) {
                    v = v.substr(1, v.size() - 2);
                }
                if (k == "GHOSTTY_UNION_RELAY_URL") pref_url = std::move(v);
                else if (k == "RELAY_URL") fb_url = std::move(v);
                else if (k == "GHOSTTY_UNION_RELAY_ADMISSION_KEY") pref_key = std::move(v);
                else if (k == "RELAY_ADMISSION_KEY") fb_key = std::move(v);
                else proto::secureZero(v.data(), v.size());
            }
        }
        proto::secureZero(trimmed.data(), trimmed.size());
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    RelayEnvConfig cfg;
    cfg.relay_url = !pref_url.empty() ? pref_url : fb_url;
    const std::string &chosen_key = !pref_key.empty() ? pref_key : fb_key;
    auto uok = proto::validateRelayUrl(cfg.relay_url, {allow_loopback_ws});
    auto kok = proto::admitKeyFromHex(chosen_key);
    wipe_all();
    if (!uok) return uok.error();
    if (!kok) return kok.error();
    cfg.admission_key = std::move(kok.value());
    return cfg;
}

proto::Result<proto::X25519Keypair> loadOrCreateHostIdentityKey(std::string_view path) {
    if (auto init = proto::ensureCryptoInit(); !init) return init.error();
    if (auto dir_ok = ensureSecureOwnerDir(parentDirectoryOf(path)); !dir_ok) {
        return dir_ok.error();
    }
    auto parse_key_file = [](std::string content) -> proto::Result<proto::X25519Keypair> {
        std::string hex = detail::trimAscii(content);
        proto::secureZero(content.data(), content.size());
        auto bytes = proto::lowerHexToBytes(hex, proto::kDhKeyBytes);
        proto::secureZero(hex.data(), hex.size());
        if (!bytes) return bytes.error();
        proto::Key32 priv{};
        std::memcpy(priv.data(), bytes.value().data(), proto::kDhKeyBytes);
        proto::secureZero(bytes.value().data(), bytes.value().size());
        auto kp = proto::x25519KeypairFromPrivate(priv);
        proto::secureZero(priv.data(), priv.size());
        return kp;
    };
    auto existing = detail::readStrictPrivateFile(path, 256);
    if (!existing) return existing.error();
    if (existing.value().has_value()) return parse_key_file(std::move(*existing.value()));

    auto kp = proto::generateX25519Keypair();
    if (!kp) return kp.error();
    auto hex = proto::bytesToLowerHex(kp.value().private_key);
    if (!hex) return hex.error();
    std::string payload = std::move(hex.value());
    payload.push_back('\n');
#ifndef _WIN32
    const uint32_t rnd = randombytes_random();
    const std::string p(path);
    const std::string tmp = p + ".tmp." + std::to_string(::getpid()) + "." + std::to_string(rnd);
    const int fd = ::open(tmp.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        proto::secureZero(payload.data(), payload.size());
        return proto::Result<proto::X25519Keypair>(proto::ErrorCode::InternalError,
                                                   "failed to create identity temp file");
    }
    size_t written = 0;
    while (written < payload.size()) {
        const ssize_t w = ::write(fd, payload.data() + written, payload.size() - written);
        if (w > 0) { written += static_cast<size_t>(w); continue; }
        if (w < 0 && errno == EINTR) continue;
        ::close(fd);
        ::unlink(tmp.c_str());
        proto::secureZero(payload.data(), payload.size());
        return proto::Result<proto::X25519Keypair>(proto::ErrorCode::InternalError,
                                                   "failed writing identity key");
    }
    proto::secureZero(payload.data(), payload.size());
    if (::fsync(fd) != 0 || ::close(fd) != 0) {
        ::unlink(tmp.c_str());
        return proto::Result<proto::X25519Keypair>(proto::ErrorCode::InternalError,
                                                   "fsync failed on identity key");
    }
    if (::link(tmp.c_str(), p.c_str()) == 0) {
        ::unlink(tmp.c_str());
        return kp;
    }
    const int link_err = errno;
    if (link_err == EEXIST) {
        ::unlink(tmp.c_str());
        auto reread = detail::readStrictPrivateFile(path, 256);
        if (!reread || !reread.value().has_value()) {
            return proto::Result<proto::X25519Keypair>(proto::ErrorCode::InternalError,
                                                       "concurrent identity key load failed");
        }
        return parse_key_file(std::move(*reread.value()));
    }
    if (::rename(tmp.c_str(), p.c_str()) != 0) {
        ::unlink(tmp.c_str());
        return proto::Result<proto::X25519Keypair>(proto::ErrorCode::InternalError,
                                                   "atomic rename failed on identity key");
    }
#else
    std::ofstream out(std::string(path), std::ios::binary | std::ios::trunc);
    out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    proto::secureZero(payload.data(), payload.size());
    if (!out.good()) {
        return proto::Result<proto::X25519Keypair>(proto::ErrorCode::InternalError,
                                                   "failed writing identity key");
    }
#endif
    return kp;
}

} // namespace ghostty_union::daemon
