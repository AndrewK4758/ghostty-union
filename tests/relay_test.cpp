#include "relay_test_helpers.h"
#include "ws_handshake.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <sodium.h>
#include <string>
#include <thread>
#include <vector>

using namespace relay_test;

namespace {

thread_local bool g_track_alloc = false;
thread_local size_t g_alloc_count = 0;

} // namespace

void* operator new(size_t sz) {
    if (g_track_alloc) ++g_alloc_count;
    void* p = std::malloc(sz ? sz : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

namespace {

void testHttpAuthAndProxyHeaders(TestServer& ts) {
    char accept[29]{};
    CHECK(computeWsAccept(kWsKey, accept));
    CHECK(std::string_view(accept, 28) == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    auto checkStatus = [&](std::string_view req, std::string_view expect) {
        int fd = connectLoopback(ts.port());
        sendAll(fd, req.data(), req.size());
        CHECK(readHttpHead(fd).find(expect) == 0);
        ::close(fd);
    };
    checkStatus("GET /healthz HTTP/1.1\r\nHost: x\r\n\r\n", "HTTP/1.1 200 OK");
    checkStatus("GET /health HTTP/1.1\r\nHost: x\r\n\r\n", "HTTP/1.1 200 OK");
    checkStatus("GET /nope HTTP/1.1\r\nHost: x\r\n\r\n", "HTTP/1.1 404 ");
    checkStatus("POST /v1/relay HTTP/1.1\r\nHost: x\r\n\r\n", "HTTP/1.1 405 ");
    checkStatus(makeUpgradeReq(kRoomA, "host", "", kTok1), "HTTP/1.1 401 ");
    checkStatus(makeUpgradeReq(kRoomA, "host", kBadKey, kTok1), "HTTP/1.1 401 ");

    std::string dup_auth = "GET /v1/relay?room=" + std::string(kRoomA) +
        "&role=host HTTP/1.1\r\nHost: x\r\nAuthorization: Bearer " + kTestKey +
        "\r\nAuthorization: Bearer " + kTestKey + "\r\n\r\n";
    checkStatus(dup_auth, "HTTP/1.1 401 ");

    std::string q_tok = "GET /v1/relay?room=" + std::string(kRoomA) + "&role=host&token=abc HTTP/1.1\r\n"
        "Host: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
        "Sec-WebSocket-Key: " + std::string(kWsKey) + "\r\nAuthorization: Bearer " + kTestKey +
        "\r\nX-Room-Token: " + kTok1 + "\r\n\r\n";
    checkStatus(q_tok, "HTTP/1.1 400 ");
    checkStatus(makeUpgradeReq("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", "host", kTestKey, kTok1), "HTTP/1.1 400 ");
    checkStatus(makeUpgradeReq(kRoomA, "spy", kTestKey, kTok1), "HTTP/1.1 400 ");
    checkStatus(makeUpgradeReq(kRoomA, "host", kTestKey, ""), "HTTP/1.1 400 ");
    std::string te_req = makeUpgradeReq(kRoomA, "host", kTestKey, kTok1);
    te_req.insert(te_req.size() - 2, "Transfer-Encoding: chunked\r\n");
    checkStatus(te_req, "HTTP/1.1 400 ");
    std::string cl_req = makeUpgradeReq(kRoomA, "host", kTestKey, kTok1);
    cl_req.insert(cl_req.size() - 2, "Content-Length: 1\r\n");
    checkStatus(cl_req, "HTTP/1.1 400 ");
    std::string dup_tok = makeUpgradeReq(kRoomA, "host", kTestKey, kTok1);
    dup_tok.insert(dup_tok.size() - 2, "X-Room-Token: " + std::string(kTok1) + "\r\n");
    checkStatus(dup_tok, "HTTP/1.1 400 ");
    checkStatus(makeUpgradeReq(kRoomA, "host", kTestKey, kTok1) + "X", "HTTP/1.1 400 ");
    CHECK(ts.server.activeRoomCount() == 0);

    std::string proxy_req = "GET /v1/relay?room=" + std::string(kRoomA) + "&role=host HTTP/1.1\r\n"
        "host: relay.run.app\r\nupgrade: WebSocket\r\nconnection: keep-alive, Upgrade\r\n"
        "sec-websocket-version: 13\r\nsec-websocket-key: " + std::string(kWsKey) + "\r\n"
        "authorization: Bearer " + kTestKey + "\r\nx-room-token: " + kTok1 + "\r\n"
        "x-forwarded-for: 1.2.3.4\r\nx-forwarded-for: 5.6.7.8\r\nvia: 1.1 google\r\n\r\n";
    int pfd = connectLoopback(ts.port());
    sendAll(pfd, proxy_req.data(), proxy_req.size());
    CHECK(readHttpHead(pfd).find("HTTP/1.1 101 ") == 0);
    ::close(pfd);
    for (int i = 0; i < 40 && ts.server.activeRoomCount() != 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(ts.server.activeRoomCount() == 0);
}

void testHijackForwardReplaceAndFrames(TestServer& ts) {
    int host = openWs(ts.port(), kRoomA, "host", kTok1);
    int evil = connectLoopback(ts.port());
    auto hijack = makeUpgradeReq(kRoomA, "client", kTestKey, kTok2);
    sendAll(evil, hijack.data(), hijack.size());
    CHECK(readHttpHead(evil).find("HTTP/1.1 403 ") == 0);
    ::close(evil);

    int c1 = openWs(ts.port(), kRoomA, "client", kTok1);
    sendMaskedFrame(host, 0x2, false, reinterpret_cast<const uint8_t*>("ab"), 2);
    sendMaskedFrame(host, 0x0, false, reinterpret_cast<const uint8_t*>("cd"), 2);
    sendMaskedFrame(host, 0x0, true, reinterpret_cast<const uint8_t*>("ef"), 2);
    auto rx = recvServerFrame(c1);
    CHECK(rx.op == 0x2 && std::string(rx.data.begin(), rx.data.end()) == "abcdef");

    std::vector<uint8_t> big(1048598, 0x5A);
    big.front() = 0x03; big.back() = 0x7E;
    sendMaskedFrame(host, 0x2, true, big.data(), big.size());
    rx = recvServerFrame(c1);
    CHECK(rx.op == 0x2 && rx.data == big);

    std::vector<uint8_t> cap(1048640, 0xA5);
    sendMaskedFrame(host, 0x2, true, cap.data(), cap.size());
    rx = recvServerFrame(c1);
    CHECK(rx.op == 0x2 && rx.data == cap);

    sendMaskedFrame(host, 0xA, true, reinterpret_cast<const uint8_t*>("x"), 1);
    sendMaskedFrame(host, 0x9, true, reinterpret_cast<const uint8_t*>("hb"), 2);
    rx = recvServerFrame(host);
    CHECK(rx.op == 0xA && std::string(rx.data.begin(), rx.data.end()) == "hb");

    int c2 = openWs(ts.port(), kRoomA, "client", kTok1);
    CHECK(closeCodeOf(recvServerFrame(c1)) == 4001);
    ::close(c1);
    sendMaskedFrame(c2, 0x2, true, reinterpret_cast<const uint8_t*>("ok"), 2);
    rx = recvServerFrame(host);
    CHECK(rx.op == 0x2 && std::string(rx.data.begin(), rx.data.end()) == "ok");

    int over = openWs(ts.port(), "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", "host", kTok1);
    uint8_t bh[14] = {0x82, 0xFF, 0,0,0,0,0,0x10,0x00,0x41, 1,2,3,4};
    sendAll(over, bh, sizeof(bh));
    CHECK(closeCodeOf(recvServerFrame(over)) == 1009);
    ::close(over);

    auto expectClose = [&](uint8_t op, bool fin, bool mask, uint16_t code) {
        int s = openWs(ts.port(), "cccccccccccccccccccccccccccccccc", "host", kTok1);
        sendMaskedFrame(s, op, fin, reinterpret_cast<const uint8_t*>("z"), 1, mask);
        CHECK(closeCodeOf(recvServerFrame(s)) == code);
        ::close(s);
    };
    expectClose(0x1, true, true, 1003);
    expectClose(0x2, true, false, 1002);
    expectClose(0x0, true, true, 1002);
    expectClose(0x3, true, true, 1002);
    expectClose(0x8, true, true, 1002);
    {
        int s = openWs(ts.port(), "dddddddddddddddddddddddddddddddd", "host", kTok1);
        sendMaskedFrame(s, 0x2, false, reinterpret_cast<const uint8_t*>("a"), 1);
        sendMaskedFrame(s, 0x2, true, reinterpret_cast<const uint8_t*>("b"), 1);
        CHECK(closeCodeOf(recvServerFrame(s)) == 1002);
        ::close(s);
    }
    {
        int s = openWs(ts.port(), "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee", "host", kTok1);
        uint8_t msb[14] = {0x82, 0xFF, 0x80,0,0,0,0,0,0,0, 1,2,3,4};
        sendAll(s, msb, sizeof(msb));
        CHECK(closeCodeOf(recvServerFrame(s)) == 1002);
        ::close(s);
    }
    // RFC 6455 forbidden wire Close code 1006 -> server responds 1002
    {
        int s = openWs(ts.port(), "ffffffffffffffffffffffffffffffff", "host", kTok1);
        sendMaskedFrame(s, 0x8, true, reinterpret_cast<const uint8_t*>("\x03\xee"), 2);
        CHECK(closeCodeOf(recvServerFrame(s)) == 1002);
        ::close(s);
    }
    // Unmatched peer flood must not starve /health in poll()
    {
        int flood = openWs(ts.port(), "1234567890abcdef1234567890abcdef", "host", kTok1);
        std::atomic<bool> stop_flood{false};
        std::thread sender([&]() {
            std::vector<uint8_t> chunk(60000, 0x33);
            while (!stop_flood.load()) {
                sendMaskedFrame(flood, 0x2, true, chunk.data(), chunk.size());
            }
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        int h = connectLoopback(ts.port(), 2000);
        constexpr std::string_view kHealth = "GET /health HTTP/1.1\r\nHost: x\r\n\r\n";
        sendAll(h, kHealth.data(), kHealth.size());
        CHECK(readHttpHead(h).find("HTTP/1.1 200 OK") == 0);
        ::close(h);
        stop_flood.store(true);
        sender.join();
        ::close(flood);
    }

    sendMaskedFrame(c2, 0x8, true, reinterpret_cast<const uint8_t*>("\x03\xe8"), 2);
    CHECK(closeCodeOf(recvServerFrame(c2)) == 1000);
    ::close(c2);
    sendMaskedFrame(host, 0x9, true, reinterpret_cast<const uint8_t*>("up"), 2);
    rx = recvServerFrame(host);
    CHECK(rx.op == 0xA && std::string(rx.data.begin(), rx.data.end()) == "up");
    ::close(host);
}

void testSlowReaderReaperAndRoomCap() {
    {
        TestServer ts;
        int host = openWs(ts.port(), kRoomA, "host", kTok1);
        int slow = openWs(ts.port(), kRoomA, "client", kTok1);
        int small_rcv = 65536;
        (void)::setsockopt(slow, SOL_SOCKET, SO_RCVBUF, &small_rcv, sizeof(small_rcv));
        std::vector<uint8_t> chunk(1024 * 1024, 0x42);
        for (int i = 0; i < 12; ++i) sendMaskedFrame(host, 0x2, true, chunk.data(), chunk.size());
        bool saw_evict = false;
        for (int i = 0; i < 60 && !saw_evict; ++i) {
            if (ts.allLogs().find("relay.client.slow_reader_closed") != std::string::npos) {
                saw_evict = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        CHECK(saw_evict);
        sendMaskedFrame(host, 0x9, true, reinterpret_cast<const uint8_t*>("ok"), 2);
        CHECK(recvServerFrame(host).op == 0xA);
        ::close(slow);
        ::close(host);
    }
    {
        TestServer ts(2);
        int h1 = openWs(ts.port(), kRoomA, "host", kTok1);
        ts.fake_now_ms.fetch_add(1500);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        CHECK(ts.server.activeRoomCount() == 1);
        int h2 = openWs(ts.port(), kRoomA, "host", kTok1);
        CHECK(closeCodeOf(recvServerFrame(h1)) == 4001);
        ::close(h1);
        ts.fake_now_ms.fetch_add(1500);
        std::this_thread::sleep_for(std::chrono::milliseconds(350));
        CHECK(ts.server.activeRoomCount() == 1);
        ts.fake_now_ms.fetch_add(1000);
        for (int i = 0; i < 30 && ts.server.activeRoomCount() != 0; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
        CHECK(ts.server.activeRoomCount() == 0);
        ::close(h2);
    }
    {
        TestServer ts;
        std::vector<int> fds;
        fds.reserve(kMaxRooms);
        char rid[33];
        for (size_t i = 0; i < kMaxRooms; ++i) {
            std::snprintf(rid, sizeof(rid), "%032zx", i + 1);
            fds.push_back(openWs(ts.port(), rid, "host", kTok1));
        }
        CHECK(ts.server.activeRoomCount() == kMaxRooms);
        std::snprintf(rid, sizeof(rid), "%032zx", kMaxRooms + 1);
        int extra = connectLoopback(ts.port());
        auto req = makeUpgradeReq(rid, "host", kTestKey, kTok1);
        sendAll(extra, req.data(), req.size());
        CHECK(readHttpHead(extra).find("HTTP/1.1 503 ") == 0);
        ::close(extra);
        ::close(fds.back());
        fds.pop_back();
        for (int i = 0; i < 40 && ts.server.activeRoomCount() == kMaxRooms; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        int ok = openWs(ts.port(), rid, "host", kTok1);
        ::close(ok);
        for (int fd : fds) ::close(fd);
    }
}

} // namespace

int main() {
    CHECK(sodium_init() >= 0);
    // Zero heap allocation check on 401 parse + structured JSON logger
    {
        char sink_buf[256]{};
        size_t sink_len = 0;
        RelayLogger zero_logger([&](std::string_view sv) {
            sink_len = sv.size() < sizeof(sink_buf) ? sv.size() : sizeof(sink_buf);
            std::memcpy(sink_buf, sv.data(), sink_len);
        });
        const std::string bad_req = makeUpgradeReq(kRoomA, "host", kBadKey, kTok1);
        ParsedRequest req;
        g_alloc_count = 0;
        g_track_alloc = true;
        parseHttpUpgradeRequest(bad_req, 0, kTestKey, req);
        zero_logger.emit("handoff.auth.rejected", "UNSOUND_CONDITION", req.reason, 401);
        g_track_alloc = false;
        CHECK(req.status == ParseStatus::Unauthorized);
        CHECK(g_alloc_count == 0);
        CHECK(sink_len > 0);
    }
    TestServer ts;
    testHttpAuthAndProxyHeaders(ts);
    testHijackForwardReplaceAndFrames(ts);
    const std::string logs = ts.allLogs();
    CHECK(logs.find(kTestKey) == std::string::npos);
    CHECK(logs.find(kBadKey) == std::string::npos);
    CHECK(logs.find(kTok1) == std::string::npos);
    CHECK(logs.find(kTok2) == std::string::npos);
    CHECK(logs.find("handoff.auth.rejected") != std::string::npos);
    CHECK(logs.find("relay.peer.role_replaced") != std::string::npos);
    CHECK(logs.find("relay.frame.too_large") != std::string::npos);
    testSlowReaderReaperAndRoomCap();
    std::printf("relay tests passed\n");
    return 0;
}
