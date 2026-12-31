#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include <sodium.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include "ghostty_union_daemon/DaemonPaths.h"
#include "ghostty_union_daemon/DaemonServer.h"
#include "ghostty_union_daemon/LocalIpcServer.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/WireFrames.h"

namespace {

int g_failures = 0;

#define WIN_CHECK(cond)                                                            \
    do {                                                                           \
        if (!(cond)) {                                                             \
            ++g_failures;                                                          \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond    \
                      << "\n";                                                     \
        }                                                                          \
    } while (false)

#ifdef _WIN32
uint32_t readU32BE(const uint8_t *p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

bool writeExact(HANDLE pipe, const uint8_t *data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        DWORD wrote = 0;
        if (!::WriteFile(pipe, data + sent, static_cast<DWORD>(len - sent), &wrote, nullptr)) {
            return false;
        }
        if (wrote == 0) return false;
        sent += wrote;
    }
    return true;
}

bool readExact(HANDLE pipe, uint8_t *buf, size_t len) {
    size_t got = 0;
    while (got < len) {
        DWORD n = 0;
        if (!::ReadFile(pipe, buf + got, static_cast<DWORD>(len - got), &n, nullptr)) {
            return false;
        }
        if (n == 0) return false;
        got += n;
    }
    return true;
}

std::string makeUniqueTestPipe() {
    auto resolved = ghostty_union::daemon::resolveSocketPath();
    if (!resolved) return {};
    // Distinct valid SID suffix is rejected, so test directly on the current-user SID pipe.
    return resolved.value();
}

void testWindowsNamedPipeIpc() {
    using namespace ghostty_union;
    using namespace ghostty_union::daemon;

    // 1. Default socket path resolves to a valid SID-scoped Windows Named Pipe.
    const std::string pipe_name = makeUniqueTestPipe();
    WIN_CHECK(!pipe_name.empty());
    WIN_CHECK(isValidWindowsPipeName(pipe_name));

    // 2. Reject invalid non-SID pipe names and foreign SID pipe names (fail-closed).
    LocalIpcServer srv;
    WIN_CHECK(!srv.listen("\\\\.\\pipe\\ghostty-union-local").ok());
    WIN_CHECK(srv.listen("\\\\.\\pipe\\ghostty-union-S-1-5-21-1-2-3-999999999").code() ==
              proto::ErrorCode::AuthRejected);

    // 3. Valid owner-only SID pipe accepts client, rejects duplicate instance, and exchanges Ping/Pong.
    WIN_CHECK(srv.listen(pipe_name).ok());
    WIN_CHECK(srv.isListening());

    LocalIpcServer dup;
    WIN_CHECK(!dup.listen(pipe_name).ok());

    std::atomic<bool> stop{false};
    std::atomic<bool> got_ping{false};
    srv.setFrameCallback([&](uint64_t cid, const proto::FrameVariant &f) {
        if (const auto *ping = std::get_if<proto::PingFrame>(&f)) {
            got_ping.store(true);
            (void)srv.sendFrame(cid, proto::PongFrame{ping->nonce});
        }
    });

    std::thread loop([&]() {
        while (!stop.load(std::memory_order_relaxed)) {
            srv.serviceWindows(10);
        }
    });

    HANDLE cli = ::CreateFileA(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                               OPEN_EXISTING, 0, nullptr);
    WIN_CHECK(cli != INVALID_HANDLE_VALUE);
    if (cli != INVALID_HANDLE_VALUE) {
        auto enc = proto::encodeFrame(proto::PingFrame{0x123456789ABCDEF0ULL});
        WIN_CHECK(enc.ok());
        WIN_CHECK(writeExact(cli, enc.value().data(), enc.value().size()));

        uint8_t hdr[proto::kInnerHeaderBytes]{};
        WIN_CHECK(readExact(cli, hdr, sizeof(hdr)));
        const uint32_t plen = readU32BE(hdr + 1);
        WIN_CHECK(plen <= proto::kMaxInnerPayloadBytes);
        std::vector<uint8_t> raw(sizeof(hdr) + plen);
        std::memcpy(raw.data(), hdr, sizeof(hdr));
        if (plen > 0) WIN_CHECK(readExact(cli, raw.data() + sizeof(hdr), plen));
        auto dec = proto::decodeFrame(raw);
        WIN_CHECK(dec.ok());
        const auto *pong = dec ? std::get_if<proto::PongFrame>(&dec.value()) : nullptr;
        WIN_CHECK(pong != nullptr && pong->nonce == 0x123456789ABCDEF0ULL);
        WIN_CHECK(got_ping.load());
        ::CloseHandle(cli);
    }

    stop.store(true);
    loop.join();
    srv.close();
    WIN_CHECK(!srv.isListening());
}

void testDaemonServerStartupAndPingPong() {
    using namespace ghostty_union;
    using namespace ghostty_union::daemon;

    const std::string pipe_name = makeUniqueTestPipe();
    WIN_CHECK(!pipe_name.empty());

    const auto tmp = std::filesystem::temp_directory_path() /
                     ("gu-win-daemon-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);

    DaemonServerOptions opts;
    opts.paths.socket_path = pipe_name;
    opts.paths.paired_devices_path = (tmp / "paired-devices.json").string();
    opts.paths.relay_env_path = (tmp / "relay.env").string();
    opts.paths.host_key_path = (tmp / "daemon-identity.key").string();

    DaemonServer server(std::move(opts));
    auto sr = server.start();
    WIN_CHECK(sr.ok());

    std::atomic<bool> stop{false};
    std::thread runner([&]() { server.run(stop); });

    HANDLE cli = ::CreateFileA(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                               OPEN_EXISTING, 0, nullptr);
    WIN_CHECK(cli != INVALID_HANDLE_VALUE);
    if (cli != INVALID_HANDLE_VALUE) {
        auto enc = proto::encodeFrame(proto::PingFrame{77ULL});
        WIN_CHECK(enc.ok());
        WIN_CHECK(writeExact(cli, enc.value().data(), enc.value().size()));

        uint8_t hdr[proto::kInnerHeaderBytes]{};
        WIN_CHECK(readExact(cli, hdr, sizeof(hdr)));
        const uint32_t plen = readU32BE(hdr + 1);
        std::vector<uint8_t> raw(sizeof(hdr) + plen);
        std::memcpy(raw.data(), hdr, sizeof(hdr));
        if (plen > 0) WIN_CHECK(readExact(cli, raw.data() + sizeof(hdr), plen));
        auto dec = proto::decodeFrame(raw);
        const auto *pong = dec ? std::get_if<proto::PongFrame>(&dec.value()) : nullptr;
        WIN_CHECK(pong != nullptr && pong->nonce == 77ULL);
        ::CloseHandle(cli);
    }

    stop.store(true);
    runner.join();
    std::filesystem::remove_all(tmp, ec);
}
#endif

} // namespace

int main() {
    if (sodium_init() < 0) return 1;
#ifdef _WIN32
    testWindowsNamedPipeIpc();
    testDaemonServerStartupAndPingPong();
#endif
    if (g_failures > 0) {
        std::cerr << "daemon_win_ipc_test: " << g_failures << " failure(s)\n";
        return 1;
    }
    return 0;
}
