#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include "ghostty_union_proto/Error.h"

namespace ghostty_union::platform_fs {

inline constexpr size_t kMaxUnixSocketPathBytes = 104;
inline constexpr std::string_view kWindowsPipePrefix = "\\\\.\\pipe\\ghostty-union-";

inline constexpr std::string_view kLinuxAutostartUnitRelPath =
    "systemd/user/ghostty-uniond.service";
inline constexpr std::string_view kMacOsAutostartPlistRelPath =
    "Library/LaunchAgents/io.github.andrewk4758.ghosttyuniond.plist";
inline constexpr std::string_view kWinAutostartRunSubkey =
    "Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr std::string_view kWinAutostartRunValue = "GhosttyUnionDaemon";

std::string queryCurrentUserWindowsSid();

std::string parentDirectoryOf(std::string_view path);
proto::Result<void> validateUnixSocketPath(std::string_view path);
proto::Result<std::string> resolveConfigDir();
proto::Result<std::string> resolveSocketPath(std::string_view explicit_override = {});
proto::Result<std::string> resolvePairedDevicesPath(std::string_view explicit_override = {});
proto::Result<std::string> resolveRelayEnvPath(std::string_view explicit_override = {});
proto::Result<std::string> resolveHostKeyPath(std::string_view explicit_override = {});

bool isSafeHistoryPathForPane(std::string_view history_path, std::string_view pane_id);
bool unlinkSafeHistoryFiles(std::string_view history_path, std::string_view pane_id);

bool isValidWindowsSid(std::string_view sid) noexcept;
proto::Result<std::string> buildWindowsPipeNameForSid(std::string_view sid);
bool isValidWindowsPipeName(std::string_view pipe_name) noexcept;

} // namespace ghostty_union::platform_fs
