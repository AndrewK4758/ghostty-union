#pragma once

#include <string>

#include "ghostty_union_platform_fs/PlatformPaths.h"
#include "ghostty_union_platform_fs/PrivateFileIo.h"

namespace ghostty_union::daemon {

using platform_fs::buildWindowsPipeNameForSid;
using platform_fs::ensureSecureOwnerDir;
using platform_fs::isSafeHistoryPathForPane;
using platform_fs::isValidWindowsPipeName;
using platform_fs::isValidWindowsSid;
using platform_fs::kMaxUnixSocketPathBytes;
using platform_fs::kWindowsPipePrefix;
using platform_fs::parentDirectoryOf;
using platform_fs::resolveConfigDir;
using platform_fs::resolveHostKeyPath;
using platform_fs::resolvePairedDevicesPath;
using platform_fs::resolveRelayEnvPath;
using platform_fs::resolveSocketPath;
using platform_fs::unlinkSafeHistoryFiles;
using platform_fs::validateUnixSocketPath;

struct DaemonPathOverrides {
    std::string socket_path;
    std::string paired_devices_path;
    std::string relay_env_path;
    std::string host_key_path;
};

} // namespace ghostty_union::daemon
