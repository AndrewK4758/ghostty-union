#include "ghostty_union_daemon/DaemonAutostart.h"
#include "DaemonAutostartPosixUtil.h"

#include <sys/wait.h>

#include "ghostty_union_platform_fs/PlatformPaths.h"

namespace ghostty_union::daemon {

namespace {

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

class LinuxAutostartBackend final : public IDaemonAutostartBackend {
public:
    [[nodiscard]] AutostartPlatform platform() const noexcept override {
        return AutostartPlatform::LinuxSystemd;
    }

    proto::Result<std::string> resolveExecutablePath(std::string_view argv0) const override {
        std::vector<char> buf(4096, '\0');
        const ssize_t n = ::readlink("/proc/self/exe", buf.data(), buf.size() - 1);
        if (n > 0) {
            buf[static_cast<size_t>(n)] = '\0';
            std::string out(buf.data(), static_cast<size_t>(n));
            if (validateAutostartExecPath(out).ok()) return out;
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
                   "/" + std::string(kSystemdUnitFilename);
        }
        std::string xdg = autostart_posix::getEnvStr("XDG_CONFIG_HOME");
        if (xdg.empty()) {
            const std::string home = autostart_posix::getEnvStr("HOME");
            if (home.empty()) {
                return {proto::ErrorCode::InvalidArgument, "HOME and XDG_CONFIG_HOME are unset"};
            }
            xdg = autostart_posix::stripTrailingSlashes(home) + "/.config";
        } else {
            xdg = autostart_posix::stripTrailingSlashes(xdg);
        }
        return xdg + "/" + std::string(platform_fs::kLinuxAutostartUnitRelPath);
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

        auto unit_res = renderSystemdUserUnit(exec_path, opts.direct_listen);
        if (!unit_res) return unit_res.error();

        AutostartStatus st;
        st.platform = platform();
        st.artifact_path = path_res.value();
        if (auto wr = autostart_posix::writeAtomicFilePosix(
                st.artifact_path, unit_res.value(), 0644);
            !wr) {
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
        st.detail = (reload_rc == 0 && enable_rc == 0)
                        ? "enabled_systemd_user_unit"
                        : "unit_written_systemctl_unavailable_or_failed";
        return st;
    }

    proto::Result<AutostartStatus> uninstall(const AutostartOptions &opts) const override {
        auto path_res = defaultArtifactPath(opts.target_dir_override);
        if (!path_res) return path_res.error();

        AutostartStatus st;
        st.platform = platform();
        st.artifact_path = path_res.value();
        st.installed = false;

        int disable_rc = 0;
        if (!opts.skip_service_control) {
            disable_rc = runExecArgsPosix(
                {"systemctl", "--user", "disable", "ghostty-uniond.service", nullptr});
        }
        proto::ErrorCode ec = proto::ErrorCode::Ok;
        std::string emsg;
        if (!autostart_posix::removeRegularFilePosix(st.artifact_path, ec, emsg)) {
            return {ec, emsg};
        }
        if (!opts.skip_service_control) {
            (void)runExecArgsPosix({"systemctl", "--user", "daemon-reload", nullptr});
            st.detail = (disable_rc == 0) ? "disabled_and_removed_systemd_unit"
                                          : "removed_systemd_unit";
        } else {
            st.detail = "removed_service_control_skipped";
        }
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
    static const LinuxAutostartBackend kBackend;
    return kBackend;
}

} // namespace ghostty_union::daemon
