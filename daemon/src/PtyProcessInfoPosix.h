#pragma once

#include <string>
#include <string_view>

#include <sys/types.h>

#include "ghostty_union_proto/Error.h"

namespace ghostty_union::daemon::posix_pty {

bool hasNul(std::string_view sv) noexcept;
proto::Result<std::string> resolveExecutable(std::string_view program);
int sanitizeSignal(int sig) noexcept;
std::string sanitizeProcessName(std::string_view raw);
std::string extractProgramBasename(std::string_view program);
std::string readPidCwd(pid_t pid);
std::string readPidProcessName(pid_t pid);

} // namespace ghostty_union::daemon::posix_pty
