#include "ghostty_union_daemon/DaemonPaths.h"

#include <cstdlib>
#include <filesystem>
#include <vector>

#include "ghostty_union_proto/ByteBuffer.h"

#ifndef _WIN32
#include <cerrno>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#else
#include <windows.h>
#include <sddl.h>
#endif

namespace ghostty_union::daemon {

namespace {

std::string getEnvString(const char *name) {
    const char *v = std::getenv(name);
    return v ? std::string(v) : std::string{};
}

bool hasEmbeddedNul(std::string_view s) noexcept {
    return s.find('\0') != std::string_view::npos;
}

#ifdef _WIN32
std::string queryCurrentUserWindowsSid() {
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return {};
    }
    DWORD needed = 0;
    ::GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    if (needed == 0) {
        ::CloseHandle(token);
        return {};
    }
    std::vector<uint8_t> buf(needed);
    if (!::GetTokenInformation(token, TokenUser, buf.data(), needed, &needed)) {
        ::CloseHandle(token);
        return {};
    }
    ::CloseHandle(token);
    auto *tu = reinterpret_cast<TOKEN_USER *>(buf.data());
    LPSTR sid_str = nullptr;
    if (!::ConvertSidToStringSidA(tu->User.Sid, &sid_str) || !sid_str) {
        return {};
    }
    std::string out(sid_str);
    ::LocalFree(sid_str);
    return out;
}
#endif

#ifndef _WIN32
proto::Result<void> verifyDirMode0700(const std::string &path) {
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
        return proto::Result<void>(proto::ErrorCode::AuthRejected,
                                   "runtime directory mode must be 0700");
    }
    return {};
}
#endif

} // namespace

std::string parentDirectoryOf(std::string_view path) {
    if (path.empty()) return {};
    const size_t pos = path.find_last_of("/\\");
    if (pos == std::string_view::npos) return {};
    if (pos == 0) return "/";
    return std::string(path.substr(0, pos));
}

proto::Result<void> validateUnixSocketPath(std::string_view path) {
    if (path.empty() || hasEmbeddedNul(path)) {
        return proto::Result<void>(proto::ErrorCode::InvalidArgument,
                                   "socket path empty or contains NUL");
    }
    size_t max_len = kMaxUnixSocketPathBytes;
#ifndef _WIN32
    const size_t os_cap = sizeof(sockaddr_un::sun_path) - 1;
    if (os_cap < max_len) max_len = os_cap;
#endif
    if (path.size() > max_len) {
        return proto::Result<void>(proto::ErrorCode::InvalidArgument,
                                   "socket path exceeds sun_path ceiling");
    }
    return {};
}

proto::Result<std::string> resolveSocketPath(std::string_view explicit_override) {
    std::string chosen;
    if (!explicit_override.empty()) {
        chosen = std::string(explicit_override);
    } else if (auto env_sock = getEnvString("GHOSTTY_UNION_DAEMON_SOCKET");
               !env_sock.empty()) {
        chosen = std::move(env_sock);
    } else {
#ifdef _WIN32
        const std::string sid = queryCurrentUserWindowsSid();
        auto pipe_res = buildWindowsPipeNameForSid(sid);
        if (!pipe_res) return pipe_res.error();
        chosen = std::move(pipe_res.value());
#else
        if (auto xdg = getEnvString("XDG_RUNTIME_DIR"); !xdg.empty()) {
            while (xdg.size() > 1 && xdg.back() == '/') xdg.pop_back();
            chosen = xdg + "/ghostty-union/daemon.sock";
        } else {
            chosen = "/tmp/gu-" + std::to_string(static_cast<unsigned long>(::geteuid())) +
                     "/daemon.sock";
        }
#endif
    }
#ifndef _WIN32
    if (auto ok = validateUnixSocketPath(chosen); !ok) return ok.error();
#endif
    return chosen;
}

proto::Result<std::string> resolveConfigDir() {
#ifdef _WIN32
    if (auto local = getEnvString("LOCALAPPDATA"); !local.empty()) {
        while (local.size() > 1 && (local.back() == '\\' || local.back() == '/')) local.pop_back();
        return local + "\\ghostty-union";
    }
    if (auto appdata = getEnvString("APPDATA"); !appdata.empty()) {
        while (appdata.size() > 1 && (appdata.back() == '\\' || appdata.back() == '/')) appdata.pop_back();
        return appdata + "\\ghostty-union";
    }
    if (auto prof = getEnvString("USERPROFILE"); !prof.empty()) {
        while (prof.size() > 1 && (prof.back() == '\\' || prof.back() == '/')) prof.pop_back();
        return prof + "\\.config\\ghostty-union";
    }
#endif
    if (auto xdg = getEnvString("XDG_CONFIG_HOME"); !xdg.empty()) {
        while (xdg.size() > 1 && xdg.back() == '/') xdg.pop_back();
        return xdg + "/ghostty-union";
    }
    if (auto home = getEnvString("HOME"); !home.empty()) {
        while (home.size() > 1 && home.back() == '/') home.pop_back();
        return home + "/.config/ghostty-union";
    }
    return proto::Result<std::string>(proto::ErrorCode::InvalidArgument,
                                      "unable to resolve config directory");
}

proto::Result<std::string> resolvePairedDevicesPath(std::string_view explicit_override) {
    if (!explicit_override.empty()) return std::string(explicit_override);
    if (auto env_p = getEnvString("GHOSTTY_UNION_PAIRED_DEVICES_PATH"); !env_p.empty()) {
        return env_p;
    }
    auto dir = resolveConfigDir();
    if (!dir) return dir.error();
    return dir.value() + "/paired-devices.json";
}

proto::Result<std::string> resolveRelayEnvPath(std::string_view explicit_override) {
    if (!explicit_override.empty()) return std::string(explicit_override);
    if (auto env_p = getEnvString("GHOSTTY_UNION_RELAY_ENV_PATH"); !env_p.empty()) {
        return env_p;
    }
    auto dir = resolveConfigDir();
    if (!dir) return dir.error();
    return dir.value() + "/relay.env";
}

proto::Result<std::string> resolveHostKeyPath(std::string_view explicit_override) {
    if (!explicit_override.empty()) return std::string(explicit_override);
    if (auto env_p = getEnvString("GHOSTTY_UNION_DAEMON_KEY_PATH"); !env_p.empty()) {
        return env_p;
    }
    auto dir = resolveConfigDir();
    if (!dir) return dir.error();
    return dir.value() + "/daemon-identity.key";
}

proto::Result<void> ensureSecureOwnerDir(std::string_view dir_path) {
    if (dir_path.empty() || hasEmbeddedNul(dir_path)) {
        return proto::Result<void>(proto::ErrorCode::InvalidArgument,
                                   "empty or invalid directory path");
    }
#ifdef _WIN32
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(dir_path), ec);
    if (ec) {
        return proto::Result<void>(proto::ErrorCode::InternalError,
                                   "failed to create directory");
    }
    return {};
#else
    std::string target(dir_path);
    while (target.size() > 1 && target.back() == '/') target.pop_back();

    // Create missing intermediate directories with mode 0700 without touching existing parents.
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
        // Explicitly tighten newly created directory in case of unusual umask.
        struct stat st {};
        if (::lstat(it->c_str(), &st) == 0 && !S_ISLNK(st.st_mode) &&
            S_ISDIR(st.st_mode) && st.st_uid == ::geteuid()) {
            ::chmod(it->c_str(), 0700);
        }
    }
    return verifyDirMode0700(target);
#endif
}

bool isSafeHistoryPathForPane(std::string_view history_path, std::string_view pane_id) {
    if (history_path.empty() || hasEmbeddedNul(history_path) ||
        !proto::isCanonicalUuid(pane_id)) {
        return false;
    }
    const std::filesystem::path p(history_path);
    for (const auto &part : p) {
        if (part == "..") return false;
    }
    const std::string expected_name = std::string(pane_id) + ".history";
    return p.filename().string() == expected_name;
}

bool unlinkSafeHistoryFiles(std::string_view history_path, std::string_view pane_id) {
    if (!isSafeHistoryPathForPane(history_path, pane_id)) return false;
    bool ok = true;
    const std::string base(history_path);
    const std::string candidates[2] = {base, base + ".LOCK"};
    for (const auto &cand : candidates) {
#ifdef _WIN32
        std::error_code ec;
        if (std::filesystem::exists(cand, ec)) {
            if (!std::filesystem::is_regular_file(cand, ec) ||
                std::filesystem::is_symlink(cand, ec)) {
                ok = false;
                continue;
            }
            if (!std::filesystem::remove(cand, ec)) ok = false;
        }
#else
        struct stat st {};
        if (::lstat(cand.c_str(), &st) != 0) {
            if (errno == ENOENT) continue;
            ok = false;
            continue;
        }
        if (S_ISLNK(st.st_mode) || !S_ISREG(st.st_mode) ||
            st.st_uid != ::geteuid()) {
            ok = false;
            continue;
        }
        if (::unlink(cand.c_str()) != 0 && errno != ENOENT) ok = false;
#endif
    }
    return ok;
}

bool isValidWindowsSid(std::string_view sid) noexcept {
    if (sid.size() < 7 || sid.size() > 128) return false;
    if (!sid.starts_with("S-1-")) return false;
    bool prev_dash = true;
    size_t dash_count = 2;
    for (size_t i = 4; i < sid.size(); ++i) {
        const char ch = sid[i];
        if (ch >= '0' && ch <= '9') {
            prev_dash = false;
        } else if (ch == '-' && !prev_dash) {
            prev_dash = true;
            ++dash_count;
        } else {
            return false;
        }
    }
    return !prev_dash && dash_count >= 2;
}

proto::Result<std::string> buildWindowsPipeNameForSid(std::string_view sid) {
    if (!isValidWindowsSid(sid)) {
        return proto::Result<std::string>(proto::ErrorCode::InvalidArgument,
                                          "invalid Windows SID for pipe name");
    }
    return std::string(kWindowsPipePrefix) + std::string(sid);
}

bool isValidWindowsPipeName(std::string_view pipe_name) noexcept {
    if (!pipe_name.starts_with(kWindowsPipePrefix)) return false;
    return isValidWindowsSid(pipe_name.substr(kWindowsPipePrefix.size()));
}

} // namespace ghostty_union::daemon
