#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include "ghostty_union_proto/Error.h"

namespace ghostty_union::daemon {

inline constexpr size_t kMaxUnixSocketPathBytes = 104;
inline constexpr std::string_view kWindowsPipePrefix = "\\\\.\\pipe\\ghostty-union-";

struct DaemonPathOverrides {
    std::string socket_path;
    std::string paired_devices_path;
    std::string relay_env_path;
    std::string host_key_path;
};

proto::Result<std::string> resolveSocketPath(std::string_view explicit_override = {});
proto::Result<std::string> resolveConfigDir();
proto::Result<std::string> resolvePairedDevicesPath(std::string_view explicit_override = {});
proto::Result<std::string> resolveRelayEnvPath(std::string_view explicit_override = {});
proto::Result<std::string> resolveHostKeyPath(std::string_view explicit_override = {});

proto::Result<void> validateUnixSocketPath(std::string_view path);
proto::Result<void> ensureSecureOwnerDir(std::string_view dir_path);
std::string parentDirectoryOf(std::string_view path);

// Safe history unlink guard: basename must equal <pane_id>.history, zero ".." segments,
// and POSIX lstat must verify regular owner-owned non-symlink files.
bool isSafeHistoryPathForPane(std::string_view history_path, std::string_view pane_id);
bool unlinkSafeHistoryFiles(std::string_view history_path, std::string_view pane_id);

// OS-agnostic Windows Named Pipe SID/name validation helpers.
bool isValidWindowsSid(std::string_view sid) noexcept;
proto::Result<std::string> buildWindowsPipeNameForSid(std::string_view sid);
bool isValidWindowsPipeName(std::string_view pipe_name) noexcept;

} // namespace ghostty_union::daemon
