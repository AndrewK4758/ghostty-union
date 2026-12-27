#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ghostty_union_proto/Error.h"

namespace ghostty_union::daemon {

inline constexpr uint16_t kMinTerminalDim = 1;
inline constexpr uint16_t kMaxTerminalDim = 1000;

struct PtyLaunchSpec {
    std::string program;
    std::vector<std::string> argv;
    std::vector<std::pair<std::string, std::string>> env;
    std::string cwd;
    uint16_t cols{80};
    uint16_t rows{24};
};

struct PtyReadResult {
    size_t bytes_read{0};
    bool eof{false};
    bool would_block{false};
};

struct PtyExitStatus {
    bool exited{false};
    int32_t exit_code{0};
};

class IPtyHost {
public:
    virtual ~IPtyHost() = default;

    virtual proto::Result<void> spawn(const PtyLaunchSpec &spec) = 0;
    [[nodiscard]] virtual int pollFd() const noexcept = 0;
    [[nodiscard]] virtual bool wantWrite() const noexcept { return false; }
    virtual void flushPendingWrites() {}
    virtual PtyReadResult readNonBlocking(uint8_t *buf, size_t max_bytes) = 0;
    virtual proto::Result<size_t> writeBytes(std::span<const uint8_t> data) = 0;
    virtual proto::Result<void> resize(uint16_t cols, uint16_t rows) = 0;
    virtual PtyExitStatus pollExit() = 0;
    [[nodiscard]] virtual std::string foregroundCwd() const = 0;
    [[nodiscard]] virtual std::string foregroundProcessName() const { return {}; }
    [[nodiscard]] virtual bool isEchoOffCanonical() const = 0;
    virtual void terminate(int signal_num) = 0;
    [[nodiscard]] virtual bool isAlive() const noexcept = 0;
    [[nodiscard]] virtual bool isPtyEof() const noexcept = 0;
};

using PtyHostFactory = std::function<std::unique_ptr<IPtyHost>()>;

std::unique_ptr<IPtyHost> createPlatformPtyHost();

inline constexpr bool isValidTerminalDimensions(uint16_t cols, uint16_t rows) noexcept {
    return cols >= kMinTerminalDim && cols <= kMaxTerminalDim &&
           rows >= kMinTerminalDim && rows <= kMaxTerminalDim;
}

// OS-agnostic Windows command-line quoting helpers (tested on all platforms).
std::string quoteWindowsArg(std::string_view arg);
proto::Result<std::string> buildWindowsCommandLine(
    std::string_view program,
    const std::vector<std::string> &argv);

} // namespace ghostty_union::daemon
