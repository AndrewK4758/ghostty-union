#include "ghostty_union_daemon/DaemonAutostart.h"

#include <filesystem>
#include <fstream>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "ghostty_union_platform_fs/PlatformPaths.h"

namespace ghostty_union::daemon {

namespace {

std::string stripTrailingSlashesWin(std::string s) {
    while (s.size() > 1 && (s.back() == '/' || s.back() == '\\')) s.pop_back();
    return s;
}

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

class WindowsAutostartBackend final : public IDaemonAutostartBackend {
public:
    [[nodiscard]] AutostartPlatform platform() const noexcept override {
        return AutostartPlatform::WindowsRunKey;
    }

    proto::Result<std::string> resolveExecutablePath(std::string_view /*argv0*/) const override {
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
    }

    proto::Result<std::string> defaultArtifactPath(
        std::string_view target_dir_override) const override {
        if (!target_dir_override.empty()) {
            return stripTrailingSlashesWin(std::string(target_dir_override)) + "\\" +
                   std::string(kWindowsTestAutostartFilename);
        }
        return "HKCU\\" + std::string(platform_fs::kWinAutostartRunSubkey) + "\\" +
               std::string(platform_fs::kWinAutostartRunValue);
    }

    proto::Result<AutostartStatus> install(const AutostartOptions &opts) const override {
        std::string exec_path = opts.executable_path;
        if (exec_path.empty()) {
            auto resolved = resolveExecutablePath({});
            if (!resolved) return resolved.error();
            exec_path = std::move(resolved.value());
        }
        auto path_res = defaultArtifactPath(opts.target_dir_override);
        if (!path_res) return path_res.error();
        auto cmd_res = renderWindowsRunCommand(exec_path, opts.direct_listen);
        if (!cmd_res) return cmd_res.error();

        AutostartStatus st;
        st.platform = platform();
        st.artifact_path = path_res.value();
        if (!opts.target_dir_override.empty()) {
            const std::string body = "@echo off\r\nstart \"\" " + cmd_res.value() + "\r\n";
            if (auto wr = writeAtomicRegularFileWin(st.artifact_path, body); !wr) {
                return wr.error();
            }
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
    }

    proto::Result<AutostartStatus> uninstall(const AutostartOptions &opts) const override {
        auto path_res = defaultArtifactPath(opts.target_dir_override);
        if (!path_res) return path_res.error();

        AutostartStatus st;
        st.platform = platform();
        st.artifact_path = path_res.value();
        st.installed = false;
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
    }

    proto::Result<AutostartStatus> queryStatus(const AutostartOptions &opts) const override {
        auto path_res = defaultArtifactPath(opts.target_dir_override);
        if (!path_res) return path_res.error();

        AutostartStatus st;
        st.platform = platform();
        st.artifact_path = path_res.value();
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
    }
};

} // namespace

const IDaemonAutostartBackend &platformAutostartBackend() noexcept {
    static const WindowsAutostartBackend kBackend;
    return kBackend;
}

} // namespace ghostty_union::daemon
