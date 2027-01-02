#pragma once

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ghostty_union_proto/Error.h"

namespace ghostty_union::daemon::autostart_posix {

inline std::string getEnvStr(const char *name) {
    const char *v = std::getenv(name);
    return v ? std::string(v) : std::string{};
}

inline std::string stripTrailingSlashes(std::string s) {
    while (s.size() > 1 && (s.back() == '/' || s.back() == '\\')) s.pop_back();
    return s;
}

inline proto::Result<void> verifyNoSymlinkChainPosix(const std::filesystem::path &dir_path) {
    struct stat st {};
    if (::lstat(dir_path.c_str(), &st) == 0) {
        if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
            return {proto::ErrorCode::AuthRejected,
                    "autostart directory is symlink or non-directory"};
        }
        return {};
    }
    if (errno != ENOENT) {
        return {proto::ErrorCode::InternalError, "lstat failed on autostart directory"};
    }
    return {};
}

inline proto::Result<void> ensureDirPosix(const std::filesystem::path &dir_path) {
    std::vector<std::filesystem::path> to_create;
    std::filesystem::path cur = dir_path;
    while (!cur.empty() && cur != cur.root_path()) {
        struct stat st {};
        if (::lstat(cur.c_str(), &st) == 0) {
            if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
                return {proto::ErrorCode::AuthRejected,
                        "autostart directory component is symlink or non-directory"};
            }
            break;
        }
        if (errno != ENOENT) {
            return {proto::ErrorCode::InternalError, "lstat failed on autostart path"};
        }
        to_create.push_back(cur);
        cur = cur.parent_path();
    }
    for (auto it = to_create.rbegin(); it != to_create.rend(); ++it) {
        if (::mkdir(it->c_str(), 0755) != 0 && errno != EEXIST) {
            return {proto::ErrorCode::InternalError, "mkdir failed for autostart directory"};
        }
        if (auto ok = verifyNoSymlinkChainPosix(*it); !ok) return ok.error();
    }
    return verifyNoSymlinkChainPosix(dir_path);
}

inline proto::Result<void> writeAtomicFilePosix(const std::string &path,
                                                const std::string &content,
                                                mode_t mode) {
    const std::filesystem::path target(path);
    const std::filesystem::path parent = target.parent_path();
    if (parent.empty()) {
        return {proto::ErrorCode::InvalidArgument, "autostart target missing parent directory"};
    }
    if (auto dok = ensureDirPosix(parent); !dok) return dok.error();

    struct stat existing {};
    if (::lstat(path.c_str(), &existing) == 0) {
        if (S_ISLNK(existing.st_mode) || !S_ISREG(existing.st_mode)) {
            return {proto::ErrorCode::AuthRejected,
                    "autostart target is symlink or non-regular file"};
        }
    } else if (errno != ENOENT) {
        return {proto::ErrorCode::InternalError, "lstat failed on autostart target"};
    }

    const std::string tmpl = path + ".tmp.XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    const int fd = ::mkstemp(buf.data());
    if (fd < 0) {
        return {proto::ErrorCode::InternalError, "mkstemp failed for autostart target"};
    }
    const std::string tmp_path(buf.data());

    size_t off = 0;
    while (off < content.size()) {
        const ssize_t n = ::write(fd, content.data() + off, content.size() - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            ::unlink(tmp_path.c_str());
            return {proto::ErrorCode::InternalError, "write failed for autostart target"};
        }
        off += static_cast<size_t>(n);
    }
    if (::fchmod(fd, mode) != 0) {
        ::close(fd);
        ::unlink(tmp_path.c_str());
        return {proto::ErrorCode::InternalError, "fchmod failed for autostart target"};
    }
    if (::fsync(fd) != 0) {
        ::close(fd);
        ::unlink(tmp_path.c_str());
        return {proto::ErrorCode::InternalError, "fsync failed for autostart target"};
    }
    if (::close(fd) != 0) {
        ::unlink(tmp_path.c_str());
        return {proto::ErrorCode::InternalError, "close failed for autostart target"};
    }
    if (::rename(tmp_path.c_str(), path.c_str()) != 0) {
        ::unlink(tmp_path.c_str());
        return {proto::ErrorCode::InternalError, "rename failed for autostart target"};
    }
    return {};
}

inline bool removeRegularFilePosix(const std::string &path,
                                   proto::ErrorCode &err_out,
                                   std::string &msg_out) {
    struct stat st {};
    if (::lstat(path.c_str(), &st) != 0) {
        if (errno == ENOENT) return true;
        err_out = proto::ErrorCode::InternalError;
        msg_out = "lstat failed on autostart target";
        return false;
    }
    if (S_ISLNK(st.st_mode) || !S_ISREG(st.st_mode)) {
        err_out = proto::ErrorCode::AuthRejected;
        msg_out = "autostart target is symlink or non-regular file";
        return false;
    }
    if (::unlink(path.c_str()) != 0 && errno != ENOENT) {
        err_out = proto::ErrorCode::InternalError;
        msg_out = "failed removing autostart target";
        return false;
    }
    return true;
}

inline bool queryRegularFileInstalled(const std::string &path) {
    struct stat sb {};
    return ::lstat(path.c_str(), &sb) == 0 && !S_ISLNK(sb.st_mode) && S_ISREG(sb.st_mode);
}

} // namespace ghostty_union::daemon::autostart_posix
