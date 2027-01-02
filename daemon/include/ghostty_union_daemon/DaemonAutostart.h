#pragma once

#include <string>
#include <string_view>

#include "ghostty_union_proto/Error.h"

namespace ghostty_union::daemon {

inline constexpr std::string_view kSystemdUnitFilename = "ghostty-uniond.service";
inline constexpr std::string_view kMacOsLaunchAgentLabel =
    "io.github.andrewk4758.ghosttyuniond";
inline constexpr std::string_view kMacOsLaunchAgentFilename =
    "io.github.andrewk4758.ghosttyuniond.plist";
inline constexpr std::string_view kWindowsRunValueName = "GhosttyUnionDaemon";
inline constexpr std::string_view kWindowsRunKeyPath =
    "HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr std::string_view kWindowsTestAutostartFilename =
    "ghostty-uniond-autostart.cmd";

enum class AutostartPlatform {
    LinuxSystemd,
    MacOsLaunchAgent,
    WindowsRunKey,
};

struct AutostartOptions {
    std::string executable_path;
    std::string direct_listen;
    std::string target_dir_override;
    bool skip_service_control{false};
};

struct AutostartStatus {
    AutostartPlatform platform{AutostartPlatform::LinuxSystemd};
    bool installed{false};
    std::string artifact_path;
    std::string detail;
};

[[nodiscard]] AutostartPlatform currentAutostartPlatform() noexcept;
[[nodiscard]] std::string_view autostartPlatformName(AutostartPlatform platform) noexcept;

proto::Result<void> validateAutostartExecPath(std::string_view exec_path);

proto::Result<std::string> renderSystemdUserUnit(
    std::string_view exec_path,
    std::string_view direct_listen = {});

proto::Result<std::string> renderMacOsLaunchAgentPlist(
    std::string_view exec_path,
    std::string_view direct_listen = {});

proto::Result<std::string> renderWindowsRunCommand(
    std::string_view exec_path,
    std::string_view direct_listen = {});

class IDaemonAutostartBackend {
public:
    virtual ~IDaemonAutostartBackend() = default;

    [[nodiscard]] virtual AutostartPlatform platform() const noexcept = 0;
    virtual proto::Result<std::string> resolveExecutablePath(std::string_view argv0) const = 0;
    virtual proto::Result<std::string> defaultArtifactPath(
        std::string_view target_dir_override) const = 0;
    virtual proto::Result<AutostartStatus> install(const AutostartOptions &opts) const = 0;
    virtual proto::Result<AutostartStatus> uninstall(const AutostartOptions &opts) const = 0;
    virtual proto::Result<AutostartStatus> queryStatus(const AutostartOptions &opts) const = 0;
};

[[nodiscard]] const IDaemonAutostartBackend &platformAutostartBackend() noexcept;

proto::Result<std::string> resolveCurrentExecutablePath(
    std::string_view argv0 = {});

proto::Result<std::string> defaultAutostartArtifactPath(
    std::string_view target_dir_override = {});

proto::Result<AutostartStatus> installDaemonAutostart(
    const AutostartOptions &opts);

proto::Result<AutostartStatus> uninstallDaemonAutostart(
    const AutostartOptions &opts = {});

proto::Result<AutostartStatus> queryDaemonAutostartStatus(
    const AutostartOptions &opts = {});

} // namespace ghostty_union::daemon
