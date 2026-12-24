#include "ghostty_union_daemon/PtyHost.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <libproc.h>
#include <util.h>
#else
#include <pty.h>
#endif

extern char **environ;

namespace ghostty_union::daemon {

namespace {

bool hasNul(std::string_view sv) noexcept { return sv.find('\0') != std::string_view::npos; }

bool isExecutableRegularFile(const std::string &path) {
    struct stat st {};
    return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && ::access(path.c_str(), X_OK) == 0;
}

proto::Result<std::string> resolveExecutable(std::string_view program) {
    if (program.empty() || hasNul(program)) {
        return {proto::ErrorCode::InvalidArgument, "invalid executable path"};
    }
    const std::string prog(program);
    if (prog.find('/') != std::string::npos) {
        if (!isExecutableRegularFile(prog)) {
            return {proto::ErrorCode::InvalidArgument, "executable not found or not executable"};
        }
        return prog;
    }
    const char *path_env = std::getenv("PATH");
    if (!path_env || path_env[0] == '\0') path_env = "/usr/bin:/bin";
    std::string_view paths(path_env);
    for (size_t pos = 0; pos <= paths.size();) {
        const size_t colon = paths.find(':', pos);
        const auto dir = (colon == std::string_view::npos) ? paths.substr(pos)
                                                           : paths.substr(pos, colon - pos);
        std::string cand = dir.empty() ? prog : (std::string(dir) + "/" + prog);
        if (isExecutableRegularFile(cand)) return cand;
        if (colon == std::string_view::npos) break;
        pos = colon + 1;
    }
    return {proto::ErrorCode::InvalidArgument, "executable not found on PATH"};
}

int sanitizeSignal(int sig) noexcept {
    return (sig == SIGTERM || sig == SIGHUP || sig == SIGINT || sig == SIGKILL) ? sig : SIGTERM;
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
    std::snprintf(link_path, sizeof(link_path), "/proc/%ld/cwd", static_cast<long>(pid));
    char target[4096];
    const ssize_t n = ::readlink(link_path, target, sizeof(target) - 1);
    return (n > 0) ? std::string(target, static_cast<size_t>(n)) : std::string{};
#endif
}

class PosixPtyHost final : public IPtyHost {
public:
    PosixPtyHost() = default;
    ~PosixPtyHost() override { cleanupOnDestroy(); }

    proto::Result<void> spawn(const PtyLaunchSpec &spec) override {
        if (master_fd_ >= 0 || child_pid_ > 0) {
            return {proto::ErrorCode::InvalidState, "PTY host already spawned"};
        }
        if (!isValidTerminalDimensions(spec.cols, spec.rows)) {
            return {proto::ErrorCode::InvalidArgument, "invalid terminal dimensions"};
        }
        if (hasNul(spec.cwd)) return {proto::ErrorCode::InvalidArgument, "cwd contains NUL"};
        auto resolved = resolveExecutable(spec.program);
        if (!resolved) return resolved.error();

        std::vector<std::string> argv_storage;
        if (spec.argv.empty()) {
            argv_storage.push_back(spec.program);
        } else {
            argv_storage.reserve(spec.argv.size());
            for (const auto &a : spec.argv) {
                if (hasNul(a)) return {proto::ErrorCode::InvalidArgument, "argv contains NUL"};
                argv_storage.push_back(a);
            }
        }
        std::vector<char *> argv_ptrs;
        argv_ptrs.reserve(argv_storage.size() + 1);
        for (auto &a : argv_storage) argv_ptrs.push_back(a.data());
        argv_ptrs.push_back(nullptr);

        // Materialize full envp strictly pre-fork so child performs only async-signal-safe syscalls.
        std::unordered_map<std::string, std::string> env_map;
        if (environ != nullptr) {
            for (char **p = environ; *p != nullptr; ++p) {
                if (const char *eq = std::strchr(*p, '='); eq != nullptr && eq != *p) {
                    env_map[std::string(*p, static_cast<size_t>(eq - *p))] = eq + 1;
                }
            }
        }
        for (const auto &[k, v] : spec.env) {
            if (k.empty() || k.find('=') != std::string::npos || hasNul(k) || hasNul(v)) {
                return {proto::ErrorCode::InvalidArgument, "invalid env entry"};
            }
            env_map[k] = v;
        }
        env_map.try_emplace("TERM", "xterm-256color");
        std::vector<std::string> env_storage;
        env_storage.reserve(env_map.size());
        for (const auto &[k, v] : env_map) env_storage.push_back(k + "=" + v);
        std::vector<char *> env_ptrs;
        env_ptrs.reserve(env_storage.size() + 1);
        for (auto &e : env_storage) env_ptrs.push_back(e.data());
        env_ptrs.push_back(nullptr);

        struct winsize ws {};
        ws.ws_col = spec.cols;
        ws.ws_row = spec.rows;
        ws.ws_xpixel = static_cast<unsigned short>(std::min<int>(65535, spec.cols * 8));
        ws.ws_ypixel = static_cast<unsigned short>(std::min<int>(65535, spec.rows * 16));

        int master_fd = -1, slave_fd = -1;
        if (::openpty(&master_fd, &slave_fd, nullptr, nullptr, &ws) != 0) {
            return {proto::ErrorCode::InternalError, "openpty failed"};
        }
        ::fcntl(master_fd, F_SETFD, FD_CLOEXEC);
        ::fcntl(slave_fd, F_SETFD, FD_CLOEXEC);

        int err_pipe[2] = {-1, -1};
        if (::pipe(err_pipe) != 0) {
            ::close(master_fd);
            ::close(slave_fd);
            return {proto::ErrorCode::InternalError, "pipe failed"};
        }
        ::fcntl(err_pipe[0], F_SETFD, FD_CLOEXEC);
        ::fcntl(err_pipe[1], F_SETFD, FD_CLOEXEC);

        const char *cwd_cstr = spec.cwd.empty() ? nullptr : spec.cwd.c_str();
        const char *exec_path = resolved.value().c_str();
        const long max_fd = std::min<long>(::sysconf(_SC_OPEN_MAX), 4096);

        const pid_t pid = ::fork();
        if (pid < 0) {
            ::close(master_fd); ::close(slave_fd);
            ::close(err_pipe[0]); ::close(err_pipe[1]);
            return {proto::ErrorCode::InternalError, "fork failed"};
        }
        if (pid == 0) {
            ::setsid();
            ::ioctl(slave_fd, TIOCSCTTY, 0);
            ::dup2(slave_fd, STDIN_FILENO);
            ::dup2(slave_fd, STDOUT_FILENO);
            ::dup2(slave_fd, STDERR_FILENO);
            ::close(master_fd);
            ::close(slave_fd);
            ::close(err_pipe[0]);
            for (int fd = 3; fd < max_fd; ++fd) {
                if (fd != err_pipe[1]) ::close(fd);
            }
            ::signal(SIGPIPE, SIG_DFL); ::signal(SIGHUP, SIG_DFL);
            ::signal(SIGINT, SIG_DFL); ::signal(SIGTERM, SIG_DFL);
            if (cwd_cstr != nullptr && ::chdir(cwd_cstr) != 0) {
                const int err = errno;
                const ssize_t ignored = ::write(err_pipe[1], &err, sizeof(err));
                (void)ignored;
                ::_exit(126);
            }
            ::execve(exec_path, argv_ptrs.data(), env_ptrs.data());
            const int err = errno;
            const ssize_t ignored = ::write(err_pipe[1], &err, sizeof(err));
            (void)ignored;
            ::_exit(127);
        }

        ::close(slave_fd);
        ::close(err_pipe[1]);
        int child_err = 0;
        ssize_t er = 0;
        do { er = ::read(err_pipe[0], &child_err, sizeof(child_err)); } while (er < 0 && errno == EINTR);
        ::close(err_pipe[0]);
        if (er == static_cast<ssize_t>(sizeof(child_err))) {
            int st = 0;
            while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
            ::close(master_fd);
            return {proto::ErrorCode::InvalidArgument, "child execve or chdir failed"};
        }

        const int flags = ::fcntl(master_fd, F_GETFL, 0);
        if (flags >= 0) ::fcntl(master_fd, F_SETFL, flags | O_NONBLOCK);
        master_fd_ = master_fd;
        child_pid_ = pid;
        exited_ = false;
        exit_code_ = 0;
        pty_eof_ = false;
        return {};
    }

    int pollFd() const noexcept override { return pty_eof_ ? -1 : master_fd_; }
    bool wantWrite() const noexcept override {
        return master_fd_ >= 0 && !pty_eof_ && tx_off_ < tx_buf_.size();
    }

    void flushPendingWrites() override {
        if (master_fd_ < 0 || pty_eof_ || tx_off_ >= tx_buf_.size()) return;
        while (tx_off_ < tx_buf_.size()) {
            const ssize_t w = ::write(master_fd_, tx_buf_.data() + tx_off_,
                                      tx_buf_.size() - tx_off_);
            if (w > 0) { tx_off_ += static_cast<size_t>(w); continue; }
            if (w < 0 && errno == EINTR) continue;
            if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
            tx_buf_.clear(); tx_off_ = 0; pty_eof_ = true;
            return;
        }
        if (tx_off_ >= tx_buf_.size()) {
            tx_buf_.clear(); tx_off_ = 0;
            if (tx_buf_.capacity() > 65536) std::vector<uint8_t>{}.swap(tx_buf_);
        } else if (tx_off_ >= 65536) {
            const size_t rem = tx_buf_.size() - tx_off_;
            std::memmove(tx_buf_.data(), tx_buf_.data() + tx_off_, rem);
            tx_buf_.resize(rem); tx_off_ = 0;
        }
    }

    PtyReadResult readNonBlocking(uint8_t *buf, size_t max_bytes) override {
        if (master_fd_ < 0 || pty_eof_ || !buf || max_bytes == 0) return {0, pty_eof_, !pty_eof_};
        for (;;) {
            const ssize_t n = ::read(master_fd_, buf, max_bytes);
            if (n > 0) return {static_cast<size_t>(n), false, false};
            if (n == 0) { pty_eof_ = true; return {0, true, false}; }
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return {0, false, true};
            pty_eof_ = true;
            return {0, true, false};
        }
    }

    proto::Result<size_t> writeBytes(std::span<const uint8_t> data) override {
        static constexpr size_t kMaxPtyTxQueueBytes = 1024u * 1024u;
        if (master_fd_ < 0 || pty_eof_) return {proto::ErrorCode::InvalidState, "PTY closed"};
        if (data.empty()) return size_t{0};
        flushPendingWrites();
        if (pty_eof_) return {proto::ErrorCode::InternalError, "PTY write failed"};
        size_t sent = 0;
        if (tx_off_ == tx_buf_.size()) {
            while (sent < data.size()) {
                const ssize_t w = ::write(master_fd_, data.data() + sent, data.size() - sent);
                if (w > 0) { sent += static_cast<size_t>(w); continue; }
                if (w < 0 && errno == EINTR) continue;
                if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
                pty_eof_ = true;
                return {proto::ErrorCode::InternalError, "PTY write failed"};
            }
        }
        if (sent < data.size()) {
            const size_t rem = data.size() - sent;
            if ((tx_buf_.size() - tx_off_) + rem > kMaxPtyTxQueueBytes) {
                return {proto::ErrorCode::FrameTooLarge, "PTY write queue full"};
            }
            tx_buf_.insert(tx_buf_.end(), data.begin() + static_cast<std::ptrdiff_t>(sent), data.end());
        }
        return data.size();
    }

    proto::Result<void> resize(uint16_t cols, uint16_t rows) override {
        if (!isValidTerminalDimensions(cols, rows)) {
            return {proto::ErrorCode::InvalidArgument, "invalid resize dimensions"};
        }
        if (master_fd_ < 0) return {proto::ErrorCode::InvalidState, "PTY closed"};
        struct winsize ws {};
        ws.ws_col = cols;
        ws.ws_row = rows;
        ws.ws_xpixel = static_cast<unsigned short>(std::min<int>(65535, cols * 8));
        ws.ws_ypixel = static_cast<unsigned short>(std::min<int>(65535, rows * 16));
        if (::ioctl(master_fd_, TIOCSWINSZ, &ws) != 0) {
            return {proto::ErrorCode::InternalError, "TIOCSWINSZ failed"};
        }
        return {};
    }

    PtyExitStatus pollExit() override {
        if (exited_) return {true, exit_code_};
        if (child_pid_ <= 0) return {false, 0};
        int status = 0;
        pid_t w = 0;
        do { w = ::waitpid(child_pid_, &status, WNOHANG); } while (w < 0 && errno == EINTR);
        if (w == 0) return {false, 0}; // Retain child_pid_ until reaped.
        if (w > 0) {
            if (WIFEXITED(status)) exit_code_ = WEXITSTATUS(status);
            else if (WIFSIGNALED(status)) exit_code_ = 128 + WTERMSIG(status);
            else exit_code_ = 1;
            child_pid_ = -1;
            exited_ = true;
            closeMaster();
            return {true, exit_code_};
        }
        if (errno == ECHILD) {
            child_pid_ = -1;
            exited_ = true;
            closeMaster();
            return {true, exit_code_};
        }
        return {false, 0};
    }

    std::string foregroundCwd() const override {
        if (master_fd_ >= 0) {
            if (const pid_t fg = ::tcgetpgrp(master_fd_); fg > 0) {
                if (auto cwd = readPidCwd(fg); !cwd.empty()) return cwd;
            }
        }
        return child_pid_ > 0 ? readPidCwd(child_pid_) : std::string{};
    }

    bool isEchoOffCanonical() const override {
        if (master_fd_ < 0) return true;
        struct termios tio {};
        if (::tcgetattr(master_fd_, &tio) != 0) return true;
        return (tio.c_lflag & ICANON) != 0 && (tio.c_lflag & ECHO) == 0;
    }

    void terminate(int signal_num) override {
        if (child_pid_ <= 0) return;
        const int sig = sanitizeSignal(signal_num);
        ::kill(-child_pid_, sig);
        ::kill(child_pid_, sig);
    }

    bool isAlive() const noexcept override { return child_pid_ > 0 && !exited_; }
    bool isPtyEof() const noexcept override { return pty_eof_; }

private:
    void closeMaster() noexcept {
        if (master_fd_ >= 0) { ::close(master_fd_); master_fd_ = -1; }
    }

    void cleanupOnDestroy() noexcept {
        closeMaster();
        if (child_pid_ <= 0) return;
        terminate(SIGTERM);
        for (int i = 0; i < 30; ++i) {
            if (pollExit().exited) return;
            ::usleep(5000);
        }
        terminate(SIGKILL);
        int st = 0;
        while (child_pid_ > 0 && ::waitpid(child_pid_, &st, 0) < 0 && errno == EINTR) {}
        child_pid_ = -1;
        exited_ = true;
    }

    int master_fd_{-1};
    pid_t child_pid_{-1};
    bool exited_{false};
    int32_t exit_code_{0};
    bool pty_eof_{false};
    std::vector<uint8_t> tx_buf_;
    size_t tx_off_{0};
};

} // namespace

std::unique_ptr<IPtyHost> createPlatformPtyHost() { return std::make_unique<PosixPtyHost>(); }

} // namespace ghostty_union::daemon
