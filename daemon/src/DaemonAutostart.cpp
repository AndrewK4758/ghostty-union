#include "ghostty_union_daemon/DaemonAutostart.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "ghostty_union_daemon/PtyHost.h"
#include "ghostty_union_platform_fs/PlatformPaths.h"
#include "ghostty_union_proto/PairingUri.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif

namespace ghostty_union::daemon {

namespace {

std::string getEnvStr(const char *name) {
    const char *v = std::getenv(name);
    return v ? std::string(v) : std::string{};
}

std::string escapeSystemdArg(std::string_view raw) {
    std::string out;
    out.reserve(raw.size() + 8);
    for (const char ch : raw) {
        if (ch == '\\') {
            out += "\\\\";
        } else if (ch == '"') {
            out += "\\\"";
        } else if (ch == '%') {
            out += "%%";
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

std::string escapeXml(std::string_view raw) {
    std::string out;
    out.reserve(raw.size() + 8);
    for (const char ch : raw) {
        switch (ch) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out.push_back(ch); break;
        }
    }
    return out;
}

bool isAbsoluteExecPath(std::string_view p) noexcept {
    if (p.empty()) return false;
    if (p.front() == '/') return true;
    if (p.size() >= 3 &&
        ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) &&
        p[1] == ':' && (p[2] == '\\' || p[2] == '/')) {
        return true;
    }
    if (p.size() >= 3 && p[0] == '\\' && p[1] == '\\' && p[2] != '\\') {
        return true;
    }
    return false;
}

proto::Result<void> validateCommonInputs(std::string_view exec_path,
                                         std::string_view direct_listen) {
    if (auto ok = validateAutostartExecPath(exec_path); !ok) return ok.error();
    if (!direct_listen.empty()) {
        if (auto dok = proto::validateDirectEndpoint(direct_listen); !dok) {
            return dok.error();
        }
    }
    return {};
}

std::string stripTrailingSlashes(std::string s) {
    while (s.size() > 1 && (s.back() == '/' || s.back() == '\\')) s.pop_back();
    return s;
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

std::string wideToUtf8(std::wstring_view ws) {
    if (ws.empty()) return {};
    const int n = ::WideCharToMultiByte(
        CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()),
        nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    ::WideCharToMultiByte(
        CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()),
        out.data(), n, nullptr, nullptr);
    return out;
}

proto::Result<void> writeAtomicRegularFileWin(const std::string &path,
                                              const std::string &content) {
    const std::filesystem::path target(path);
    std::error_code ec;
    if (std::filesystem::is_symlink(target, ec)) {
        return {proto::ErrorCode::AuthRejected, "autostart target is a symlink"};
    }
    const auto parent = target.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return {proto::ErrorCode::InternalError, "failed creating autostart directory"};
        }
        if (std::filesystem::is_symlink(parent, ec)) {
            return {proto::ErrorCode::AuthRejected, "autostart directory is a symlink"};
        }
    }
    const std::string tmp_path = path + ".tmp." + std::to_string(::GetCurrentProcessId());
    {
        std::ofstream ofs(tmp_path, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            return {proto::ErrorCode::InternalError, "failed opening temp autostart file"};
        }
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        ofs.close();
        if (!ofs) {
            std::filesystem::remove(tmp_path, ec);
            return {proto::ErrorCode::InternalError, "failed writing temp autostart file"};
        }
    }
    const std::wstring wtmp = utf8ToWide(tmp_path);
    const std::wstring wdst = utf8ToWide(path);
    if (::MoveFileExW(wtmp.c_str(), wdst.c_str(),
                      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
        std::filesystem::remove(tmp_path, ec);
        return {proto::ErrorCode::InternalError, "failed replacing autostart file"};
    }
    return {};
}

#else

proto::Result<void> verifyNoSymlinkChainPosix(const std::filesystem::path &dir_path) {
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

proto::Result<void> ensureDirPosix(const std::filesystem::path &dir_path) {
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

proto::Result<void> writeAtomicFilePosix(const std::string &path,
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

bool removeRegularFilePosix(const std::string &path, proto::ErrorCode &err_out,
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

#if !defined(__APPLE__)
int runExecArgsPosix(const std::vector<const char *> &argv) {
    const pid_t pid = ::fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        const int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            (void)::dup2(devnull, STDIN_FILENO);
            (void)::dup2(devnull, STDOUT_FILENO);
            (void)::dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) ::close(devnull);
        }
        ::execvp(argv[0], const_cast<char *const *>(argv.data()));
        _exit(127);
    }
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}
#endif

#endif

} // namespace

AutostartPlatform currentAutostartPlatform() noexcept {
#if defined(_WIN32)
    return AutostartPlatform::WindowsRunKey;
#elif defined(__APPLE__)
    return AutostartPlatform::MacOsLaunchAgent;
#else
    return AutostartPlatform::LinuxSystemd;
#endif
}

std::string_view autostartPlatformName(AutostartPlatform platform) noexcept {
    switch (platform) {
        case AutostartPlatform::LinuxSystemd: return "systemd-user";
        case AutostartPlatform::MacOsLaunchAgent: return "launchd-agent";
        case AutostartPlatform::WindowsRunKey: return "windows-run-key";
    }
    return "unknown";
}

proto::Result<void> validateAutostartExecPath(std::string_view exec_path) {
    if (exec_path.empty()) {
        return {proto::ErrorCode::InvalidArgument, "executable path must not be empty"};
    }
    if (exec_path.size() > 4096) {
        return {proto::ErrorCode::InvalidArgument, "executable path exceeds 4096 bytes"};
    }
    for (const unsigned char ch : exec_path) {
        if (ch < 0x20 || ch == 0x7F) {
            return {proto::ErrorCode::InvalidArgument,
                    "executable path contains control character"};
        }
    }
    if (!isAbsoluteExecPath(exec_path)) {
        return {proto::ErrorCode::InvalidArgument, "executable path must be absolute"};
    }
    return {};
}

proto::Result<std::string> renderSystemdUserUnit(std::string_view exec_path,
                                                 std::string_view direct_listen) {
    if (auto ok = validateCommonInputs(exec_path, direct_listen); !ok) return ok.error();
    std::string exec_start = "\"" + escapeSystemdArg(exec_path) + "\" --foreground";
    if (!direct_listen.empty()) {
        exec_start += " --direct-listen \"" + escapeSystemdArg(direct_listen) + "\"";
    }
    std::string unit;
    unit += "[Unit]\n";
    unit += "Description=Ghostty Union persistent terminal session daemon\n";
    unit += "After=network-online.target\n";
    unit += "Wants=network-online.target\n\n";
    unit += "[Service]\n";
    unit += "Type=simple\n";
    unit += "ExecStart=" + exec_start + "\n";
    unit += "Restart=on-failure\n";
    unit += "RestartSec=3\n";
    unit += "Environment=XDG_RUNTIME_DIR=%t\n\n";
    unit += "[Install]\n";
    unit += "WantedBy=default.target\n";
    return unit;
}

proto::Result<std::string> renderMacOsLaunchAgentPlist(std::string_view exec_path,
                                                       std::string_view direct_listen) {
    if (auto ok = validateCommonInputs(exec_path, direct_listen); !ok) return ok.error();
    std::string plist;
    plist += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    plist += "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
             "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n";
    plist += "<plist version=\"1.0\">\n";
    plist += "<dict>\n";
    plist += "  <key>Label</key>\n";
    plist += "  <string>" + std::string(kMacOsLaunchAgentLabel) + "</string>\n";
    plist += "  <key>ProgramArguments</key>\n";
    plist += "  <array>\n";
    plist += "    <string>" + escapeXml(exec_path) + "</string>\n";
    plist += "    <string>--foreground</string>\n";
    if (!direct_listen.empty()) {
        plist += "    <string>--direct-listen</string>\n";
        plist += "    <string>" + escapeXml(direct_listen) + "</string>\n";
    }
    plist += "  </array>\n";
    plist += "  <key>RunAtLoad</key>\n";
    plist += "  <true/>\n";
    plist += "  <key>KeepAlive</key>\n";
    plist += "  <dict>\n";
    plist += "    <key>SuccessfulExit</key>\n";
    plist += "    <false/>\n";
    plist += "  </dict>\n";
    plist += "  <key>ProcessType</key>\n";
    plist += "  <string>Background</string>\n";
    plist += "</dict>\n";
    plist += "</plist>\n";
    return plist;
}

proto::Result<std::string> renderWindowsRunCommand(std::string_view exec_path,
                                                   std::string_view direct_listen) {
    if (auto ok = validateCommonInputs(exec_path, direct_listen); !ok) return ok.error();
    std::vector<std::string> argv;
    argv.emplace_back(exec_path);
    argv.emplace_back("--foreground");
    if (!direct_listen.empty()) {
        argv.emplace_back("--direct-listen");
        argv.emplace_back(direct_listen);
    }
    return buildWindowsCommandLine(exec_path, argv);
}

proto::Result<std::string> resolveCurrentExecutablePath(std::string_view argv0) {
#if defined(_WIN32)
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = ::GetModuleFileNameW(
            nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return {proto::ErrorCode::InternalError, "GetModuleFileNameW failed"};
        }
        if (len < buf.size()) {
            buf.resize(len);
            break;
        }
        if (buf.size() >= 32768) {
            return {proto::ErrorCode::InternalError, "executable path exceeds Win32 limit"};
        }
        buf.resize(buf.size() * 2);
    }
    std::string out = wideToUtf8(buf);
    if (auto ok = validateAutostartExecPath(out); !ok) return ok.error();
    return out;
#elif defined(__APPLE__)
    uint32_t size = 0;
    (void)_NSGetExecutablePath(nullptr, &size);
    if (size > 0 && size <= 8192) {
        std::string raw(size, '\0');
        if (_NSGetExecutablePath(raw.data(), &size) == 0) {
            char resolved[PATH_MAX]{};
            if (::realpath(raw.c_str(), resolved) != nullptr) {
                std::string out(resolved);
                if (validateAutostartExecPath(out).ok()) return out;
            }
            raw.resize(std::strlen(raw.c_str()));
            if (validateAutostartExecPath(raw).ok()) return raw;
        }
    }
    if (!argv0.empty()) {
        std::error_code ec;
        const auto abs = std::filesystem::weakly_canonical(std::filesystem::path(argv0), ec);
        if (!ec && validateAutostartExecPath(abs.string()).ok()) return abs.string();
    }
    return {proto::ErrorCode::InternalError, "unable to resolve current executable path"};
#else
    std::vector<char> buf(4096, '\0');
    const ssize_t n = ::readlink("/proc/self/exe", buf.data(), buf.size() - 1);
    if (n > 0) {
        buf[static_cast<size_t>(n)] = '\0';
        std::string out(buf.data(), static_cast<size_t>(n));
        if (auto ok = validateAutostartExecPath(out); ok.ok()) return out;
    }
    if (!argv0.empty()) {
        std::error_code ec;
        const auto abs = std::filesystem::weakly_canonical(std::filesystem::path(argv0), ec);
        if (!ec && validateAutostartExecPath(abs.string()).ok()) return abs.string();
    }
    return {proto::ErrorCode::InternalError, "unable to resolve current executable path"};
#endif
}

proto::Result<std::string> defaultAutostartArtifactPath(std::string_view target_dir_override) {
    const AutostartPlatform plat = currentAutostartPlatform();
    if (!target_dir_override.empty()) {
        const std::string dir = stripTrailingSlashes(std::string(target_dir_override));
#ifdef _WIN32
        return dir + "\\" + std::string(kWindowsTestAutostartFilename);
#else
        const std::string_view fname = (plat == AutostartPlatform::MacOsLaunchAgent)
                                           ? kMacOsLaunchAgentFilename
                                           : kSystemdUnitFilename;
        return dir + "/" + std::string(fname);
#endif
    }
#if defined(_WIN32)
    return "HKCU\\" + std::string(platform_fs::kWinAutostartRunSubkey) + "\\" +
           std::string(platform_fs::kWinAutostartRunValue);
#elif defined(__APPLE__)
    const std::string home = getEnvStr("HOME");
    if (home.empty()) {
        return {proto::ErrorCode::InvalidArgument, "HOME is unset"};
    }
    return stripTrailingSlashes(home) + "/" +
           std::string(platform_fs::kMacOsAutostartPlistRelPath);
#else
    std::string xdg = getEnvStr("XDG_CONFIG_HOME");
    if (xdg.empty()) {
        const std::string home = getEnvStr("HOME");
        if (home.empty()) {
            return {proto::ErrorCode::InvalidArgument, "HOME and XDG_CONFIG_HOME are unset"};
        }
        xdg = stripTrailingSlashes(home) + "/.config";
    } else {
        xdg = stripTrailingSlashes(xdg);
    }
    return xdg + "/" + std::string(platform_fs::kLinuxAutostartUnitRelPath);
#endif
}

proto::Result<AutostartStatus> installDaemonAutostart(const AutostartOptions &opts) {
    std::string exec_path = opts.executable_path;
    if (exec_path.empty()) {
        auto resolved = resolveCurrentExecutablePath();
        if (!resolved) return resolved.error();
        exec_path = std::move(resolved.value());
    }
    auto path_res = defaultAutostartArtifactPath(opts.target_dir_override);
    if (!path_res) return path_res.error();

    AutostartStatus st;
    st.platform = currentAutostartPlatform();
    st.artifact_path = path_res.value();

#if defined(_WIN32)
    auto cmd_res = renderWindowsRunCommand(exec_path, opts.direct_listen);
    if (!cmd_res) return cmd_res.error();
    if (!opts.target_dir_override.empty()) {
        const std::string body = "@echo off\r\nstart \"\" " + cmd_res.value() + "\r\n";
        if (auto wr = writeAtomicRegularFileWin(st.artifact_path, body); !wr) return wr.error();
        st.installed = true;
        st.detail = "installed_override_file";
        return st;
    }
    HKEY hkey = nullptr;
    const std::wstring wsubkey = utf8ToWide(platform_fs::kWinAutostartRunSubkey);
    const std::wstring wval = utf8ToWide(platform_fs::kWinAutostartRunValue);
    const LONG open_rc = ::RegCreateKeyExW(
        HKEY_CURRENT_USER, wsubkey.c_str(), 0, nullptr, 0,
        KEY_SET_VALUE, nullptr, &hkey, nullptr);
    if (open_rc != ERROR_SUCCESS || !hkey) {
        return {proto::ErrorCode::InternalError, "RegCreateKeyExW failed for HKCU Run key"};
    }
    const std::wstring wcmd = utf8ToWide(cmd_res.value());
    const DWORD bytes = static_cast<DWORD>((wcmd.size() + 1) * sizeof(wchar_t));
    const LONG set_rc = ::RegSetValueExW(
        hkey, wval.c_str(), 0, REG_SZ,
        reinterpret_cast<const BYTE *>(wcmd.c_str()), bytes);
    ::RegCloseKey(hkey);
    if (set_rc != ERROR_SUCCESS) {
        return {proto::ErrorCode::InternalError, "RegSetValueExW failed for HKCU Run key"};
    }
    st.installed = true;
    st.detail = "installed_for_next_login";
    return st;
#elif defined(__APPLE__)
    auto plist_res = renderMacOsLaunchAgentPlist(exec_path, opts.direct_listen);
    if (!plist_res) return plist_res.error();
    if (auto wr = writeAtomicFilePosix(st.artifact_path, plist_res.value(), 0644); !wr) {
        return wr.error();
    }
    st.installed = true;
    st.detail = "installed_for_next_login";
    return st;
#else
    auto unit_res = renderSystemdUserUnit(exec_path, opts.direct_listen);
    if (!unit_res) return unit_res.error();
    if (auto wr = writeAtomicFilePosix(st.artifact_path, unit_res.value(), 0644); !wr) {
        return wr.error();
    }
    st.installed = true;
    if (opts.skip_service_control) {
        st.detail = "installed_service_control_skipped";
        return st;
    }
    const int reload_rc = runExecArgsPosix({"systemctl", "--user", "daemon-reload", nullptr});
    const int enable_rc = runExecArgsPosix(
        {"systemctl", "--user", "enable", "ghostty-uniond.service", nullptr});
    if (reload_rc == 0 && enable_rc == 0) {
        st.detail = "enabled_systemd_user_unit";
    } else {
        st.detail = "unit_written_systemctl_unavailable_or_failed";
    }
    return st;
#endif
}

proto::Result<AutostartStatus> uninstallDaemonAutostart(const AutostartOptions &opts) {
    auto path_res = defaultAutostartArtifactPath(opts.target_dir_override);
    if (!path_res) return path_res.error();

    AutostartStatus st;
    st.platform = currentAutostartPlatform();
    st.artifact_path = path_res.value();
    st.installed = false;

#if defined(_WIN32)
    if (!opts.target_dir_override.empty()) {
        std::error_code ec;
        if (std::filesystem::is_symlink(st.artifact_path, ec)) {
            return {proto::ErrorCode::AuthRejected, "autostart target is a symlink"};
        }
        std::filesystem::remove(st.artifact_path, ec);
        st.detail = "removed_override_file";
        return st;
    }
    HKEY hkey = nullptr;
    const std::wstring wsubkey = utf8ToWide(platform_fs::kWinAutostartRunSubkey);
    const std::wstring wval = utf8ToWide(platform_fs::kWinAutostartRunValue);
    const LONG open_rc = ::RegOpenKeyExW(
        HKEY_CURRENT_USER, wsubkey.c_str(), 0, KEY_SET_VALUE, &hkey);
    if (open_rc == ERROR_FILE_NOT_FOUND) {
        st.detail = "not_installed";
        return st;
    }
    if (open_rc != ERROR_SUCCESS || !hkey) {
        return {proto::ErrorCode::InternalError, "RegOpenKeyExW failed for HKCU Run key"};
    }
    const LONG del_rc = ::RegDeleteValueW(hkey, wval.c_str());
    ::RegCloseKey(hkey);
    if (del_rc != ERROR_SUCCESS && del_rc != ERROR_FILE_NOT_FOUND) {
        return {proto::ErrorCode::InternalError, "RegDeleteValueW failed for HKCU Run key"};
    }
    st.detail = (del_rc == ERROR_SUCCESS) ? "removed_windows_run_key" : "not_installed";
    return st;
#elif defined(__APPLE__)
    proto::ErrorCode ec = proto::ErrorCode::Ok;
    std::string emsg;
    if (!removeRegularFilePosix(st.artifact_path, ec, emsg)) return {ec, emsg};
    st.detail = "removed_launch_agent_plist";
    return st;
#else
    int disable_rc = 0;
    if (!opts.skip_service_control) {
        disable_rc = runExecArgsPosix(
            {"systemctl", "--user", "disable", "ghostty-uniond.service", nullptr});
    }
    proto::ErrorCode ec = proto::ErrorCode::Ok;
    std::string emsg;
    if (!removeRegularFilePosix(st.artifact_path, ec, emsg)) return {ec, emsg};
    if (!opts.skip_service_control) {
        (void)runExecArgsPosix({"systemctl", "--user", "daemon-reload", nullptr});
        st.detail = (disable_rc == 0) ? "disabled_and_removed_systemd_unit"
                                      : "removed_systemd_unit";
    } else {
        st.detail = "removed_service_control_skipped";
    }
    return st;
#endif
}

proto::Result<AutostartStatus> queryDaemonAutostartStatus(const AutostartOptions &opts) {
    auto path_res = defaultAutostartArtifactPath(opts.target_dir_override);
    if (!path_res) return path_res.error();

    AutostartStatus st;
    st.platform = currentAutostartPlatform();
    st.artifact_path = path_res.value();

#if defined(_WIN32)
    if (!opts.target_dir_override.empty()) {
        std::error_code ec;
        st.installed = std::filesystem::exists(st.artifact_path, ec) &&
                       !std::filesystem::is_symlink(st.artifact_path, ec) &&
                       std::filesystem::is_regular_file(st.artifact_path, ec);
        return st;
    }
    HKEY hkey = nullptr;
    const std::wstring wsubkey = utf8ToWide(platform_fs::kWinAutostartRunSubkey);
    const std::wstring wval = utf8ToWide(platform_fs::kWinAutostartRunValue);
    const LONG open_rc = ::RegOpenKeyExW(
        HKEY_CURRENT_USER, wsubkey.c_str(), 0, KEY_QUERY_VALUE, &hkey);
    if (open_rc != ERROR_SUCCESS || !hkey) {
        st.installed = false;
        return st;
    }
    DWORD type = 0;
    DWORD cb = 0;
    const LONG q_rc = ::RegQueryValueExW(
        hkey, wval.c_str(), nullptr, &type, nullptr, &cb);
    ::RegCloseKey(hkey);
    st.installed = (q_rc == ERROR_SUCCESS && type == REG_SZ && cb > 0);
    return st;
#else
    struct stat sb {};
    st.installed = (::lstat(st.artifact_path.c_str(), &sb) == 0 &&
                    !S_ISLNK(sb.st_mode) && S_ISREG(sb.st_mode));
    return st;
#endif
}

} // namespace ghostty_union::daemon
