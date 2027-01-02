#include "ghostty_union_platform_fs/PrivateFileIo.h"
#include "ghostty_union_platform_fs/PlatformPaths.h"

#include <filesystem>
#include <vector>

#include <sodium/randombytes.h>

#include "ghostty_union_proto/CryptoUtil.h"

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <fstream>
#include <windows.h>
#endif

namespace ghostty_union::platform_fs {

namespace {

bool hasEmbeddedNul(std::string_view s) noexcept {
    return s.find('\0') != std::string_view::npos;
}

#ifdef _WIN32
std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    const int n = ::MultiByteToWideChar(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    ::MultiByteToWideChar(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}
#else
proto::Result<void> verifyDirMode0700(const std::string &path, bool tighten_existing_mode) {
    struct stat st {};
    if (::lstat(path.c_str(), &st) != 0) {
        return proto::Result<void>(proto::ErrorCode::AuthRejected,
                                   "cannot stat runtime directory");
    }
    if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
        return proto::Result<void>(proto::ErrorCode::AuthRejected,
                                   "runtime path is not a real directory");
    }
    if (st.st_uid != ::geteuid()) {
        return proto::Result<void>(proto::ErrorCode::AuthRejected,
                                   "runtime directory owned by another UID");
    }
    if ((st.st_mode & 0777) != 0700) {
        if (tighten_existing_mode && ::chmod(path.c_str(), 0700) == 0) {
            return {};
        }
        return proto::Result<void>(proto::ErrorCode::AuthRejected,
                                   "runtime directory mode must be 0700");
    }
    return {};
}
#endif

} // namespace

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

proto::Result<void> ensureSecureOwnerDir(std::string_view dir_path,
                                          bool tighten_existing_mode) {
    if (dir_path.empty() || hasEmbeddedNul(dir_path)) {
        return proto::Result<void>(proto::ErrorCode::InvalidArgument,
                                   "empty or invalid directory path");
    }
#ifdef _WIN32
    (void)tighten_existing_mode;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(utf8ToWide(dir_path)), ec);
    if (ec) {
        return proto::Result<void>(proto::ErrorCode::InternalError,
                                   "failed to create directory");
    }
    return {};
#else
    std::string target(dir_path);
    while (target.size() > 1 && target.back() == '/') target.pop_back();

    std::vector<std::string> to_create;
    std::string cur = target;
    while (!cur.empty() && cur != "/") {
        struct stat st {};
        if (::lstat(cur.c_str(), &st) == 0) {
            if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
                return proto::Result<void>(proto::ErrorCode::AuthRejected,
                                           "path component is symlink or non-directory");
            }
            break;
        }
        if (errno != ENOENT) {
            return proto::Result<void>(proto::ErrorCode::InternalError,
                                       "lstat failed on path component");
        }
        to_create.push_back(cur);
        cur = parentDirectoryOf(cur);
    }
    for (auto it = to_create.rbegin(); it != to_create.rend(); ++it) {
        if (::mkdir(it->c_str(), 0700) != 0 && errno != EEXIST) {
            return proto::Result<void>(proto::ErrorCode::InternalError,
                                       "mkdir 0700 failed");
        }
        struct stat st {};
        if (::lstat(it->c_str(), &st) == 0 && !S_ISLNK(st.st_mode) &&
            S_ISDIR(st.st_mode) && st.st_uid == ::geteuid()) {
            ::chmod(it->c_str(), 0700);
        }
    }
    return verifyDirMode0700(target, tighten_existing_mode);
#endif
}

proto::Result<std::optional<std::string>> readStrictPrivateFile(
    std::string_view path,
    size_t max_bytes,
    PrivateFileMode mode) {
    if (path.empty() || hasEmbeddedNul(path)) {
        return proto::Result<std::optional<std::string>>(
            proto::ErrorCode::InvalidArgument, "empty or invalid file path");
    }
    const std::string p(path);
#ifndef _WIN32
    int flags = O_RDONLY;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    const int fd = ::open(p.c_str(), flags);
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
    const mode_t perms = st.st_mode & 0777;
    const bool mode_ok = (mode == PrivateFileMode::Exact0600)
                             ? (perms == 0600)
                             : ((perms & 0077) == 0);
    if (!mode_ok) {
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
                proto::secureWipeString(content);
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
        proto::secureWipeString(content);
        ::close(fd);
        return proto::Result<std::optional<std::string>>(
            proto::ErrorCode::InternalError, "read error on private file");
    }
    proto::secureZero(buf, sizeof(buf));
    ::close(fd);
    return std::optional<std::string>{std::move(content)};
#else
    (void)mode;
    const std::filesystem::path fp(utf8ToWide(p));
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(fp, ec);
    if (ec || st.type() == std::filesystem::file_type::not_found) {
        return std::optional<std::string>{std::nullopt};
    }
    if (st.type() == std::filesystem::file_type::symlink ||
        st.type() != std::filesystem::file_type::regular) {
        return proto::Result<std::optional<std::string>>(
            proto::ErrorCode::AuthRejected, "private file invalid or symlink");
    }
    const auto fsize = std::filesystem::file_size(fp, ec);
    if (!ec && fsize > max_bytes) {
        return proto::Result<std::optional<std::string>>(
            proto::ErrorCode::FrameTooLarge, "private file exceeds size cap");
    }
    std::ifstream in(fp, std::ios::binary);
    if (!in.is_open()) {
        return std::optional<std::string>{std::nullopt};
    }
    std::string content;
    char buf[4096];
    while (in.read(buf, sizeof(buf)) || in.gcount() > 0) {
        const auto n = static_cast<size_t>(in.gcount());
        if (content.size() + n > max_bytes) {
            proto::secureZero(buf, sizeof(buf));
            proto::secureWipeString(content);
            return proto::Result<std::optional<std::string>>(
                proto::ErrorCode::FrameTooLarge, "private file exceeds size cap");
        }
        content.append(buf, n);
    }
    proto::secureZero(buf, sizeof(buf));
    return std::optional<std::string>{std::move(content)};
#endif
}

proto::Result<AtomicWriteOutcome> atomicWritePrivateFile(
    std::string_view path,
    std::span<const uint8_t> bytes,
    bool fail_if_exists_via_link) {
    if (path.empty() || hasEmbeddedNul(path)) {
        return proto::Result<AtomicWriteOutcome>(proto::ErrorCode::InvalidArgument,
                                                 "empty or invalid target path");
    }
    (void)proto::ensureCryptoInit();
    const std::string p(path);
#ifndef _WIN32
    struct stat st {};
    if (::lstat(p.c_str(), &st) == 0) {
        if (S_ISLNK(st.st_mode) || !S_ISREG(st.st_mode) || st.st_uid != ::geteuid()) {
            return proto::Result<AtomicWriteOutcome>(
                proto::ErrorCode::AuthRejected,
                "refusing atomic write to symlink or untrusted target");
        }
        if (fail_if_exists_via_link) {
            return AtomicWriteOutcome::AlreadyExisted;
        }
    }
    const uint32_t rnd = randombytes_random();
    const std::string tmp =
        p + ".tmp." + std::to_string(::getpid()) + "." + std::to_string(rnd);
    const int fd =
        ::open(tmp.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        return proto::Result<AtomicWriteOutcome>(proto::ErrorCode::InternalError,
                                                 "failed to create atomic temp file");
    }
    size_t written = 0;
    while (written < bytes.size()) {
        const ssize_t w = ::write(fd, bytes.data() + written, bytes.size() - written);
        if (w > 0) {
            written += static_cast<size_t>(w);
            continue;
        }
        if (w < 0 && errno == EINTR) continue;
        ::close(fd);
        ::unlink(tmp.c_str());
        return proto::Result<AtomicWriteOutcome>(proto::ErrorCode::InternalError,
                                                 "short write on atomic temp file");
    }
    if (::fsync(fd) != 0 || ::close(fd) != 0) {
        ::unlink(tmp.c_str());
        return proto::Result<AtomicWriteOutcome>(proto::ErrorCode::InternalError,
                                                 "fsync failed on atomic temp file");
    }
    if (fail_if_exists_via_link) {
        if (::link(tmp.c_str(), p.c_str()) == 0) {
            ::unlink(tmp.c_str());
            return AtomicWriteOutcome::Written;
        }
        const int link_err = errno;
        ::unlink(tmp.c_str());
        if (link_err == EEXIST) {
            return AtomicWriteOutcome::AlreadyExisted;
        }
        return proto::Result<AtomicWriteOutcome>(proto::ErrorCode::InternalError,
                                                 "atomic link failed");
    }
    if (::rename(tmp.c_str(), p.c_str()) != 0) {
        ::unlink(tmp.c_str());
        return proto::Result<AtomicWriteOutcome>(proto::ErrorCode::InternalError,
                                                 "atomic rename failed");
    }
    return AtomicWriteOutcome::Written;
#else
    const std::filesystem::path dst(utf8ToWide(p));
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(dst, ec);
    if (!ec && st.type() != std::filesystem::file_type::not_found) {
        if (st.type() == std::filesystem::file_type::symlink ||
            st.type() != std::filesystem::file_type::regular) {
            return proto::Result<AtomicWriteOutcome>(
                proto::ErrorCode::AuthRejected,
                "refusing atomic write to symlink or non-regular target");
        }
        if (fail_if_exists_via_link) {
            return AtomicWriteOutcome::AlreadyExisted;
        }
    }
    const uint32_t rnd = randombytes_random();
    const std::string tmp =
        p + ".tmp." + std::to_string(::GetCurrentProcessId()) + "." + std::to_string(rnd);
    const std::filesystem::path tmp_path(utf8ToWide(tmp));
    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            return proto::Result<AtomicWriteOutcome>(proto::ErrorCode::InternalError,
                                                     "failed to open temp file");
        }
        if (!bytes.empty()) {
            out.write(reinterpret_cast<const char *>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
        }
        out.close();
        if (!out) {
            std::filesystem::remove(tmp_path, ec);
            return proto::Result<AtomicWriteOutcome>(proto::ErrorCode::InternalError,
                                                     "failed writing temp file");
        }
    }
    const DWORD flags = fail_if_exists_via_link
                            ? MOVEFILE_WRITE_THROUGH
                            : (MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (::MoveFileExW(tmp_path.c_str(), dst.c_str(), flags) == 0) {
        const DWORD err = ::GetLastError();
        std::filesystem::remove(tmp_path, ec);
        if (fail_if_exists_via_link && (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS)) {
            return AtomicWriteOutcome::AlreadyExisted;
        }
        return proto::Result<AtomicWriteOutcome>(proto::ErrorCode::InternalError,
                                                 "MoveFileExW atomic commit failed");
    }
    return AtomicWriteOutcome::Written;
#endif
}

bool verifyUnixPeerUidMatchesSelf(int fd) noexcept {
#ifdef _WIN32
    (void)fd;
    return false;
#elif defined(__linux__)
    if (fd < 0) return false;
    struct ucred cred {};
    socklen_t len = sizeof(cred);
    return ::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0 &&
           len == sizeof(cred) && cred.uid == ::geteuid();
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
    if (fd < 0) return false;
    uid_t euid = static_cast<uid_t>(-1);
    gid_t egid = static_cast<gid_t>(-1);
    return ::getpeereid(fd, &euid, &egid) == 0 && euid == ::geteuid();
#else
    (void)fd;
    return false;
#endif
}

} // namespace ghostty_union::platform_fs
