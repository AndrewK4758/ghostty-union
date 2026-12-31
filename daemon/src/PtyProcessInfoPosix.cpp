#include "PtyProcessInfoPosix.h"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <libproc.h>
#include <sys/sysctl.h>
#endif

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/Constants.h"

namespace ghostty_union::daemon::posix_pty {

namespace {

bool isExecutableRegularFile(const std::string &path) {
    struct stat st {};
    return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) &&
           ::access(path.c_str(), X_OK) == 0;
}

} // namespace

bool hasNul(std::string_view sv) noexcept {
    return sv.find('\0') != std::string_view::npos;
}

proto::Result<std::string> resolveExecutable(std::string_view program) {
    if (program.empty() || hasNul(program)) {
        return {proto::ErrorCode::InvalidArgument, "invalid executable path"};
    }
    const std::string prog(program);
    if (prog.find('/') != std::string::npos) {
        if (!isExecutableRegularFile(prog)) {
            return {proto::ErrorCode::InvalidArgument,
                    "executable not found or not executable"};
        }
        return prog;
    }
    const char *path_env = std::getenv("PATH");
    if (!path_env || path_env[0] == '\0') path_env = "/usr/bin:/bin";
    std::string_view paths(path_env);
    for (size_t pos = 0; pos <= paths.size();) {
        const size_t colon = paths.find(':', pos);
        const auto dir = (colon == std::string_view::npos)
                             ? paths.substr(pos)
                             : paths.substr(pos, colon - pos);
        std::string cand = dir.empty() ? prog : (std::string(dir) + "/" + prog);
        if (isExecutableRegularFile(cand)) return cand;
        if (colon == std::string_view::npos) break;
        pos = colon + 1;
    }
    return {proto::ErrorCode::InvalidArgument, "executable not found on PATH"};
}

int sanitizeSignal(int sig) noexcept {
    return (sig == SIGTERM || sig == SIGHUP || sig == SIGINT || sig == SIGKILL)
               ? sig
               : SIGTERM;
}

std::string sanitizeProcessName(std::string_view raw) {
    while (!raw.empty() &&
           (raw.front() == ' ' || raw.front() == '\t' ||
            raw.front() == '\r' || raw.front() == '\n')) {
        raw.remove_prefix(1);
    }
    while (!raw.empty() &&
           (raw.back() == ' ' || raw.back() == '\t' ||
            raw.back() == '\r' || raw.back() == '\n')) {
        raw.remove_suffix(1);
    }
    return proto::sanitizeReasonText(raw, proto::kMaxForegroundProcessBytes);
}

std::string extractProgramBasename(std::string_view program) {
    while (!program.empty() && program.back() == '/') {
        program.remove_suffix(1);
    }
    const size_t slash = program.rfind('/');
    const std::string_view base =
        (slash == std::string_view::npos) ? program : program.substr(slash + 1);
    return sanitizeProcessName(base);
}

std::string readPidCwd(pid_t pid) {
    if (pid <= 0) return {};
#if defined(__APPLE__)
    proc_vnodepathinfo vpi{};
    if (::proc_pidinfo(pid, PROC_PIDVNODEPATHINFO, 0, &vpi, sizeof(vpi)) ==
        static_cast<int>(sizeof(vpi))) {
        return std::string(vpi.pvi_cdir.vip_path);
    }
    return {};
#else
    char link_path[64];
    std::snprintf(link_path, sizeof(link_path), "/proc/%ld/cwd",
                  static_cast<long>(pid));
    char target[4096];
    const ssize_t n = ::readlink(link_path, target, sizeof(target) - 1);
    return (n > 0) ? std::string(target, static_cast<size_t>(n)) : std::string{};
#endif
}

std::string readPidProcessName(pid_t pid) {
    if (pid <= 0) return {};
#if defined(__APPLE__)
    char name[256]{};
    const int n = ::proc_name(pid, name, static_cast<uint32_t>(sizeof(name)));
    if (n > 0) {
        name[sizeof(name) - 1] = '\0';
        if (auto clean = sanitizeProcessName(name); !clean.empty()) return clean;
    }
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
    struct kinfo_proc kp {};
    size_t sz = sizeof(kp);
    if (::sysctl(mib, 4, &kp, &sz, nullptr, 0) == 0 && sz >= sizeof(kp)) {
        const size_t len = ::strnlen(kp.kp_proc.p_comm, sizeof(kp.kp_proc.p_comm));
        return sanitizeProcessName(std::string_view(kp.kp_proc.p_comm, len));
    }
    return {};
#else
    char path[64];
    std::snprintf(path, sizeof(path), "/proc/%ld/comm", static_cast<long>(pid));
    const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {};
    char buf[256];
    ssize_t n = -1;
    do {
        n = ::read(fd, buf, sizeof(buf));
    } while (n < 0 && errno == EINTR);
    ::close(fd);
    if (n <= 0) return {};
    return sanitizeProcessName(std::string_view(buf, static_cast<size_t>(n)));
#endif
}

} // namespace ghostty_union::daemon::posix_pty
