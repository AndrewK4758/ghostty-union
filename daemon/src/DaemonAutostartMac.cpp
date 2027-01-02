#include "ghostty_union_daemon/DaemonAutostart.h"
#include "DaemonAutostartPosixUtil.h"

#include <cstring>
#include <limits.h>
#include <mach-o/dyld.h>

#include "ghostty_union_platform_fs/PlatformPaths.h"

namespace ghostty_union::daemon {

namespace {

class MacOsAutostartBackend final : public IDaemonAutostartBackend {
public:
    [[nodiscard]] AutostartPlatform platform() const noexcept override {
        return AutostartPlatform::MacOsLaunchAgent;
    }

    proto::Result<std::string> resolveExecutablePath(std::string_view argv0) const override {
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
    }

    proto::Result<std::string> defaultArtifactPath(
        std::string_view target_dir_override) const override {
        if (!target_dir_override.empty()) {
            return autostart_posix::stripTrailingSlashes(std::string(target_dir_override)) +
                   "/" + std::string(kMacOsLaunchAgentFilename);
        }
        const std::string home = autostart_posix::getEnvStr("HOME");
        if (home.empty()) {
            return {proto::ErrorCode::InvalidArgument, "HOME is unset"};
        }
        return autostart_posix::stripTrailingSlashes(home) + "/" +
               std::string(platform_fs::kMacOsAutostartPlistRelPath);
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

        auto plist_res = renderMacOsLaunchAgentPlist(exec_path, opts.direct_listen);
        if (!plist_res) return plist_res.error();

        AutostartStatus st;
        st.platform = platform();
        st.artifact_path = path_res.value();
        if (auto wr = autostart_posix::writeAtomicFilePosix(
                st.artifact_path, plist_res.value(), 0644);
            !wr) {
            return wr.error();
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

        proto::ErrorCode ec = proto::ErrorCode::Ok;
        std::string emsg;
        if (!autostart_posix::removeRegularFilePosix(st.artifact_path, ec, emsg)) {
            return {ec, emsg};
        }
        st.detail = "removed_launch_agent_plist";
        return st;
    }

    proto::Result<AutostartStatus> queryStatus(const AutostartOptions &opts) const override {
        auto path_res = defaultArtifactPath(opts.target_dir_override);
        if (!path_res) return path_res.error();

        AutostartStatus st;
        st.platform = platform();
        st.artifact_path = path_res.value();
        st.installed = autostart_posix::queryRegularFileInstalled(st.artifact_path);
        return st;
    }
};

} // namespace

const IDaemonAutostartBackend &platformAutostartBackend() noexcept {
    static const MacOsAutostartBackend kBackend;
    return kBackend;
}

} // namespace ghostty_union::daemon
