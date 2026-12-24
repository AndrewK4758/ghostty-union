#pragma once

#include "relay_server.h"

#include <arpa/inet.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <netinet/in.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace relay_test {

using namespace ghostty_union::relay;

inline constexpr const char* kTestKey =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
inline constexpr const char* kBadKey =
    "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";
inline constexpr const char* kRoomA = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
inline constexpr const char* kTok1 =
    "1111111111111111111111111111111111111111111111111111111111111111";
inline constexpr const char* kTok2 =
    "2222222222222222222222222222222222222222222222222222222222222222";
inline constexpr const char* kWsKey = "dGhlIHNhbXBsZSBub25jZQ==";

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                        \
        }                                                                        \
    } while (0)

struct TestServer {
    std::atomic<int64_t> fake_now_ms{10000};
    std::mutex log_mu;
    std::vector<std::string> logs;
    RelayServer server;
    std::thread th;

    explicit TestServer(int64_t idle_sec = 300)
        : server(
              RelayConfig{"127.0.0.1", 0, kTestKey, idle_sec, kMaxRooms},
              [this]() { return fake_now_ms.load(); },
              [this](std::string_view line) {
                  std::lock_guard<std::mutex> lk(log_mu);
                  logs.emplace_back(line);
              }) {
        CHECK(server.start());
        th = std::thread([this]() { server.run(); });
    }
    ~TestServer() {
        server.requestStop();
        if (th.joinable()) th.join();
    }
    uint16_t port() const { return server.boundPort(); }
    std::string allLogs() {
        std::lock_guard<std::mutex> lk(log_mu);
        std::string s;
        for (const auto& l : logs) s.append(l).push_back('\n');
        return s;
    }
};

inline int connectLoopback(uint16_t port, int timeout_ms = 5000) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd >= 0);
    timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    (void)::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    CHECK(::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr) == 1);
    CHECK(::connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0);
    return fd;
}

inline void sendAll(int fd, const void* data, size_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = ::send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        CHECK(n > 0);
        sent += static_cast<size_t>(n);
    }
}

inline void recvExact(int fd, uint8_t* out, size_t len) {
    size_t got = 0;
    while (got < len) {
        ssize_t n = ::recv(fd, out + got, len - got, 0);
        CHECK(n > 0);
        got += static_cast<size_t>(n);
    }
}

inline std::string readHttpHead(int fd) {
    std::string resp;
    char ch = 0;
    while (resp.find("\r\n\r\n") == std::string::npos) {
        ssize_t n = ::recv(fd, &ch, 1, 0);
        CHECK(n == 1);
        resp.push_back(ch);
        CHECK(resp.size() < 4096);
    }
    return resp;
}

inline std::string makeUpgradeReq(std::string_view room, std::string_view role,
                                  std::string_view key, std::string_view tok) {
    std::string r = "GET /v1/relay?room=" + std::string(room) + "&role=" + std::string(role) +
                    " HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\n"
                    "Connection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
                    "Sec-WebSocket-Key: " + std::string(kWsKey) + "\r\n";
    if (!key.empty()) r += "Authorization: Bearer " + std::string(key) + "\r\n";
    if (!tok.empty()) r += "X-Room-Token: " + std::string(tok) + "\r\n";
    r += "\r\n";
    return r;
}

inline int openWs(uint16_t port, std::string_view room, std::string_view role,
                  std::string_view tok, std::string_view key = kTestKey) {
    int fd = connectLoopback(port);
    std::string req = makeUpgradeReq(room, role, key, tok);
    sendAll(fd, req.data(), req.size());
    CHECK(readHttpHead(fd).find("HTTP/1.1 101 ") == 0);
    return fd;
}

inline void sendMaskedFrame(int fd, uint8_t op, bool fin, const uint8_t* payload, size_t len, bool mask = true) {
    std::vector<uint8_t> f;
    f.reserve(len + 14);
    f.push_back(static_cast<uint8_t>((fin ? 0x80u : 0x00u) | op));
    const uint8_t mbit = mask ? 0x80u : 0x00u;
    if (len < 126) f.push_back(static_cast<uint8_t>(mbit | len));
    else if (len <= 65535) {
        f.push_back(static_cast<uint8_t>(mbit | 126));
        f.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
        f.push_back(static_cast<uint8_t>(len & 0xFFu));
    } else {
        f.push_back(static_cast<uint8_t>(mbit | 127));
        for (int i = 7; i >= 0; --i) f.push_back(static_cast<uint8_t>((len >> (i * 8)) & 0xFFu));
    }
    const uint8_t m[4] = {0x37, 0xFA, 0x21, 0x3D};
    if (mask) f.insert(f.end(), m, m + 4);
    for (size_t i = 0; i < len; ++i) f.push_back(mask ? static_cast<uint8_t>(payload[i] ^ m[i & 3u]) : payload[i]);
    sendAll(fd, f.data(), f.size());
}

struct RxFrame { uint8_t op; std::vector<uint8_t> data; };
inline RxFrame recvServerFrame(int fd) {
    uint8_t hdr[2];
    recvExact(fd, hdr, 2);
    CHECK((hdr[1] & 0x80u) == 0);
    uint64_t len = hdr[1] & 0x7Fu;
    if (len == 126) {
        uint8_t e[2]; recvExact(fd, e, 2);
        len = (static_cast<uint64_t>(e[0]) << 8) | e[1];
    } else if (len == 127) {
        uint8_t e[8]; recvExact(fd, e, 8);
        len = 0; for (int i = 0; i < 8; ++i) len = (len << 8) | e[i];
    }
    RxFrame out{static_cast<uint8_t>(hdr[0] & 0x0Fu), std::vector<uint8_t>(static_cast<size_t>(len))};
    if (len > 0) recvExact(fd, out.data.data(), static_cast<size_t>(len));
    return out;
}

inline uint16_t closeCodeOf(const RxFrame& f) {
    CHECK(f.op == 0x8 && f.data.size() >= 2);
    return static_cast<uint16_t>((static_cast<uint16_t>(f.data[0]) << 8) | f.data[1]);
}

} // namespace relay_test
