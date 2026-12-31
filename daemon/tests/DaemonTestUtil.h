#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <sodium.h>

#include "ghostty_union_daemon/DaemonPaths.h"
#include "ghostty_union_daemon/PairedDevicesStore.h"
#include "ghostty_union_daemon/PtyHost.h"
#include "ghostty_union_daemon/WsClient.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/WireFrames.h"

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace ghostty_union::daemon::test {

inline int g_failures = 0;

#define DAEMON_CHECK(cond)                                                        \
    do {                                                                          \
        if (!(cond)) {                                                            \
            ++ghostty_union::daemon::test::g_failures;                            \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond   \
                      << "\n";                                                    \
        }                                                                         \
    } while (false)

#define DAEMON_CHECK_EQ(a, b)                                                     \
    do {                                                                          \
        const auto _da = (a);                                                     \
        const auto _db = (b);                                                     \
        if (!(_da == _db)) {                                                      \
            ++ghostty_union::daemon::test::g_failures;                            \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #a      \
                      << " != " #b << "\n";                                       \
        }                                                                         \
    } while (false)

inline constexpr std::string_view kTestPaneUuid1 = "11111111-2222-4333-8444-555555555551";
inline constexpr std::string_view kTestPaneUuid2 = "11111111-2222-4333-8444-555555555552";
inline constexpr std::string_view kTestClientInst1 = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeee1";
inline constexpr std::string_view kTestClientInst2 = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeee2";

class TempDir {
public:
    explicit TempDir(std::string_view prefix = "gu-dt") {
        const uint32_t r = randombytes_random();
        path_ = "/tmp/" + std::string(prefix) + "-" + std::to_string(::getpid()) + "-" +
                std::to_string(r & 0xFFFFu);
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
#ifndef _WIN32
        ::mkdir(path_.c_str(), 0700);
        ::chmod(path_.c_str(), 0700);
#else
        std::filesystem::create_directories(path_, ec);
#endif
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    [[nodiscard]] const std::string &path() const noexcept { return path_; }

private:
    std::string path_;
};

inline bool writeFileWithMode(const std::string &path,
                              std::string_view content,
                              unsigned int mode = 0600) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.close();
#ifndef _WIN32
    ::chmod(path.c_str(), static_cast<mode_t>(mode));
#else
    (void)mode;
#endif
    return out.good();
}

inline std::string makePairedDevicesJson(const std::vector<PairedDeviceRecord> &devs,
                                         uint64_t revision = 1) {
    std::string j = "{\"version\":1,\"revision\":" + std::to_string(revision) + ",\"devices\":[";
    for (size_t i = 0; i < devs.size(); ++i) {
        if (i > 0) j += ",";
        const auto pub = proto::base64UrlEncodeNoPad(devs[i].static_pubkey).value();
        const auto sec = proto::base64UrlEncodeNoPad(devs[i].room_derivation_secret).value();
        j += "{\"device_id\":\"" + devs[i].device_id + "\",\"device_name\":\"" +
             devs[i].device_name + "\",\"static_pubkey_b64url\":\"" + pub +
             "\",\"room_derivation_secret_b64url\":\"" + sec +
             "\",\"relay_url\":\"" + devs[i].relay_url + "\"}";
    }
    j += "]}";
    return j;
}

class MockPtyHost final : public IPtyHost {
public:
    proto::Result<void> spawn(const PtyLaunchSpec &spec) override {
        last_spec = spec;
        alive = true;
        exited = false;
        return {};
    }
    int pollFd() const noexcept override { return -1; }
    PtyReadResult readNonBlocking(uint8_t *buf, size_t max_bytes) override {
        if (output_queue.empty()) return {0, pty_eof, !pty_eof};
        auto &front = output_queue.front();
        const size_t n = std::min(max_bytes, front.size());
        std::memcpy(buf, front.data(), n);
        if (n == front.size()) output_queue.pop_front();
        else front.erase(front.begin(), front.begin() + static_cast<std::ptrdiff_t>(n));
        return {n, false, false};
    }
    proto::Result<size_t> writeBytes(std::span<const uint8_t> data) override {
        if (fail_writes) return {proto::ErrorCode::InternalError, "injected_write_fail"};
        if (partial_write_override.has_value()) return *partial_write_override;
        written_bytes.insert(written_bytes.end(), data.begin(), data.end());
        return data.size();
    }
    proto::Result<void> resize(uint16_t cols, uint16_t rows) override {
        resize_history.emplace_back(cols, rows);
        return {};
    }
    PtyExitStatus pollExit() override { return {exited, exit_code}; }
    std::string foregroundCwd() const override { return fg_cwd; }
    std::string foregroundProcessName() const override { return fg_process; }
    bool isEchoOffCanonical() const override { return echo_off; }
    void terminate(int signal_num) override {
        signal_history.push_back(signal_num);
        alive = false;
        exited = true;
        exit_code = 128 + signal_num;
    }
    bool isAlive() const noexcept override { return alive && !exited; }
    bool isPtyEof() const noexcept override { return pty_eof; }

    void pushOutput(std::string_view sv) {
        output_queue.emplace_back(sv.begin(), sv.end());
    }

    PtyLaunchSpec last_spec;
    std::deque<std::vector<uint8_t>> output_queue;
    std::vector<uint8_t> written_bytes;
    std::vector<std::pair<uint16_t, uint16_t>> resize_history;
    std::vector<int> signal_history;
    std::string fg_cwd{"/tmp"};
    std::string fg_process;
    bool echo_off{false};
    bool alive{false};
    bool exited{false};
    int32_t exit_code{0};
    bool pty_eof{false};
    bool fail_writes{false};
    std::optional<size_t> partial_write_override;
};

struct MockWsState {
    WsConnectParams last_params;
    std::deque<std::vector<uint8_t>> outbound;
    std::vector<std::vector<uint8_t>> outbound_pings;
    size_t ping_count{0};
    bool auto_pong{true};
    std::vector<WsEvent> events;
    WsConnState state{WsConnState::Disconnected};
    bool closed_by_local{false};
    uint16_t local_close_code{0};

    void injectBinary(std::vector<uint8_t> bytes) {
        events.push_back(WsEvent{WsEvent::Kind::BinaryMessage, std::move(bytes),
                                 0, 0, false, {}});
    }
    void injectPong(std::vector<uint8_t> payload = {}) {
        events.push_back(WsEvent{WsEvent::Kind::Pong, std::move(payload),
                                 0, 0, false, {}});
    }
    void injectClosed(uint16_t code, int http_status = 0, bool codec_limit = false) {
        state = WsConnState::Closed;
        events.push_back(WsEvent{WsEvent::Kind::Closed, {}, code, http_status,
                                 codec_limit, "injected"});
    }
};

class MockWsConnection final : public IWsConnection {
public:
    explicit MockWsConnection(std::shared_ptr<MockWsState> st) : st_(std::move(st)) {}

    proto::Result<void> connect(WsConnectParams params) override {
        st_->last_params = params;
        st_->state = WsConnState::Open;
        st_->events.push_back(WsEvent{WsEvent::Kind::Opened, {}, 0, 101, false, {}});
        return {};
    }
    bool sendBinary(std::span<const uint8_t> payload) override {
        if (st_->state != WsConnState::Open) return false;
        st_->outbound.emplace_back(payload.begin(), payload.end());
        return true;
    }
    bool sendPing(std::span<const uint8_t> payload) override {
        if (st_->state != WsConnState::Open || payload.size() > 125u) return false;
        ++st_->ping_count;
        std::vector<uint8_t> copy(payload.begin(), payload.end());
        st_->outbound_pings.push_back(copy);
        if (st_->auto_pong) {
            st_->injectPong(std::move(copy));
        }
        return true;
    }
    void close(uint16_t code, std::string_view /*reason*/) override {
        st_->closed_by_local = true;
        st_->local_close_code = code;
        st_->state = WsConnState::Closed;
    }
    void step() override {}
    std::vector<WsEvent> drainEvents() override {
        auto out = std::move(st_->events);
        st_->events.clear();
        return out;
    }
    WsConnState state() const noexcept override { return st_->state; }
    int pollFd() const noexcept override { return -1; }
    bool wantRead() const noexcept override { return false; }
    bool wantWrite() const noexcept override { return false; }

private:
    std::shared_ptr<MockWsState> st_;
};

#ifndef _WIN32
class LocalIpcTestClient {
public:
    ~LocalIpcTestClient() { disconnect(); }

    bool connectTo(const std::string &path) {
        disconnect();
        fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd_ < 0) return false;
        struct sockaddr_un addr {};
        addr.sun_family = AF_UNIX;
        if (path.size() >= sizeof(addr.sun_path)) { disconnect(); return false; }
        std::memcpy(addr.sun_path, path.data(), path.size() + 1);
        if (::connect(fd_, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) != 0) {
            disconnect();
            return false;
        }
        return true;
    }

    void disconnect() {
        if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
    }

    bool sendFrame(const proto::FrameVariant &f) {
        auto enc = proto::encodeFrame(f);
        if (!enc || fd_ < 0) return false;
        size_t sent = 0;
        while (sent < enc.value().size()) {
            const ssize_t w = ::send(fd_, enc.value().data() + sent,
                                     enc.value().size() - sent, 0);
            if (w <= 0) return false;
            sent += static_cast<size_t>(w);
        }
        return true;
    }

    std::optional<proto::FrameVariant> recvFrame(int timeout_ms = 500) {
        if (fd_ < 0) return std::nullopt;
        uint8_t hdr[5]{};
        if (!readExact(hdr, 5, timeout_ms)) return std::nullopt;
        const uint32_t len = (static_cast<uint32_t>(hdr[1]) << 24) |
                             (static_cast<uint32_t>(hdr[2]) << 16) |
                             (static_cast<uint32_t>(hdr[3]) << 8) |
                             static_cast<uint32_t>(hdr[4]);
        std::vector<uint8_t> full(5 + len);
        std::memcpy(full.data(), hdr, 5);
        if (len > 0 && !readExact(full.data() + 5, len, timeout_ms)) return std::nullopt;
        auto dec = proto::decodeFrame(full);
        if (!dec) return std::nullopt;
        return std::move(dec.value());
    }

    bool isPeerClosed(int timeout_ms = 200) {
        if (fd_ < 0) return true;
        struct pollfd p { fd_, POLLIN, 0 };
        const int rc = ::poll(&p, 1, timeout_ms);
        if (rc <= 0) return false;
        uint8_t b = 0;
        const ssize_t r = ::recv(fd_, &b, 1, MSG_PEEK);
        return r <= 0;
    }

private:
    bool readExact(uint8_t *dst, size_t n, int timeout_ms) {
        size_t got = 0;
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(timeout_ms);
        while (got < n) {
            const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
            if (rem <= 0) return false;
            struct pollfd p { fd_, POLLIN, 0 };
            const int rc = ::poll(&p, 1, static_cast<int>(rem));
            if (rc <= 0) return false;
            const ssize_t r = ::recv(fd_, dst + got, n - got, 0);
            if (r <= 0) return false;
            got += static_cast<size_t>(r);
        }
        return true;
    }

    int fd_{-1};
};
#endif

} // namespace ghostty_union::daemon::test
