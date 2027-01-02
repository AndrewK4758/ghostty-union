#pragma once

#include "DaemonTestUtil.h"

#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ghostty_union_daemon/DaemonAutostart.h"
#include "ghostty_union_daemon/ILocalIpcBackend.h"
#include "ghostty_union_daemon/IRemoteTransport.h"
#include "ghostty_union_daemon/LocalIpcServer.h"
#include "ghostty_union_daemon/RemoteTransportMux.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::daemon::test {

class MockRemoteTransport final : public IRemoteTransport {
public:
    explicit MockRemoteTransport(std::string name, int poll_fd)
        : name_(std::move(name)), poll_fd_(poll_fd) {}

    [[nodiscard]] std::string_view transportName() const noexcept override { return name_; }
    void setRemoteFrameCallback(RemoteFrameCallback cb) override { remote_cb = std::move(cb); }
    void setPeerReadyCallback(PeerReadyCallback cb) override { ready_cb = std::move(cb); }

    void reloadPairedDevices(PairedDevicesSnapshot) override { ++reload_count; }
    void revokeDevice(std::string_view id) override {
        revoked.emplace_back(id);
        connected.erase(std::string(id));
    }

    [[nodiscard]] bool hasConnectedDevice(std::string_view id) const noexcept override {
        return connected.contains(std::string(id));
    }
    [[nodiscard]] std::vector<std::string> connectedDeviceIds() const override {
        std::vector<std::string> out(connected_order.begin(), connected_order.end());
        return out;
    }

    bool sendFrameToDevice(std::string_view id, const proto::FrameVariant &frame) override {
        if (!hasConnectedDevice(id)) return false;
        sent_frames.emplace_back(std::string(id), frame);
        return true;
    }
    void broadcastFrame(const proto::FrameVariant &frame) override {
        broadcastFrameExcluding(frame, {});
    }
    void broadcastFrameExcluding(
        const proto::FrameVariant &frame,
        const std::function<bool(std::string_view)> &should_skip) override {
        for (const auto &id : connected_order) {
            if (!connected.contains(id)) continue;
            if (should_skip && should_skip(id)) continue;
            sent_frames.emplace_back(id, frame);
        }
    }

    void subscribeDeviceToPane(std::string_view dev_id,
                               std::string_view pane_id,
                               bool allow_zlib) override {
        zlib_map[std::string(dev_id)] = allow_zlib;
        subs[std::string(pane_id)].push_back(std::string(dev_id));
    }
    [[nodiscard]] bool deviceSupportsZlib(std::string_view dev_id) const noexcept override {
        auto it = zlib_map.find(std::string(dev_id));
        return it != zlib_map.end() && it->second;
    }
    [[nodiscard]] std::vector<std::string> subscribersForPane(
        std::string_view pane_id) const override {
        auto it = subs.find(std::string(pane_id));
        return it == subs.end() ? std::vector<std::string>{} : it->second;
    }

    void handleSystemWake() override { ++wake_count; }
    void tick() override { ++tick_count; }
    [[nodiscard]] std::vector<RelayPollEntry> pollEntries() const override {
        return {{poll_fd_, true, false}};
    }

    void addConnected(std::string id, bool allow_zlib = true) {
        if (connected.insert(id).second) connected_order.push_back(id);
        zlib_map[id] = allow_zlib;
    }

    std::string name_;
    int poll_fd_{-1};
    RemoteFrameCallback remote_cb;
    PeerReadyCallback ready_cb;
    std::unordered_set<std::string> connected;
    std::vector<std::string> connected_order;
    std::unordered_map<std::string, bool> zlib_map;
    std::unordered_map<std::string, std::vector<std::string>> subs;
    std::vector<std::pair<std::string, proto::FrameVariant>> sent_frames;
    std::vector<std::string> revoked;
    int reload_count{0};
    int wake_count{0};
    int tick_count{0};
};

class MockLocalIpcBackend final : public ILocalIpcBackend {
public:
    void setCallbacks(Callbacks callbacks) override { cbs = std::move(callbacks); }
    proto::Result<void> listen(std::string_view ep) override {
        endpoint = std::string(ep);
        listening = true;
        return {};
    }
    void close() noexcept override {
        listening = false;
        endpoint.clear();
        active_clients.clear();
    }
    [[nodiscard]] bool isListening() const noexcept override { return listening; }
    [[nodiscard]] const std::string &endpointPath() const noexcept override { return endpoint; }
    [[nodiscard]] std::vector<LocalIpcPollEntry> pollEntries() const override { return {}; }
    void acceptPending(size_t, size_t) override {}
    void serviceReadyFds(const std::unordered_map<int, short> &) override {}
    void serviceWait(int) override {}
    bool enqueueWrite(uint64_t client_id, std::vector<uint8_t> bytes) override {
        if (!active_clients.contains(client_id)) return false;
        written_by_client[client_id].push_back(std::move(bytes));
        return true;
    }
    void dropClient(uint64_t client_id) override {
        active_clients.erase(client_id);
        ++silent_drops;
    }

    void simulateConnect(uint64_t id) {
        active_clients.insert(id);
        if (cbs.on_client_connected) cbs.on_client_connected(id);
    }
    void simulateBytes(uint64_t id, const std::vector<uint8_t> &bytes) {
        if (cbs.on_client_bytes) cbs.on_client_bytes(id, bytes);
    }
    void simulateDisconnect(uint64_t id) {
        active_clients.erase(id);
        if (cbs.on_client_disconnected) cbs.on_client_disconnected(id);
    }

    Callbacks cbs;
    std::string endpoint;
    bool listening{false};
    std::unordered_set<uint64_t> active_clients;
    std::unordered_map<uint64_t, std::vector<std::vector<uint8_t>>> written_by_client;
    int silent_drops{0};
};

inline void testRemoteTransportMuxPriorityAndDedup() {
    MockRemoteTransport direct("direct", 11);
    MockRemoteTransport relay("relay", 22);
    direct.addConnected("dev-both", /*allow_zlib=*/false);
    relay.addConnected("dev-both", /*allow_zlib=*/true);
    relay.addConnected("dev-relay", /*allow_zlib=*/true);

    RemoteTransportMux mux;
    mux.addTransport(&direct);
    mux.addTransport(&relay);

    DAEMON_CHECK_EQ(mux.transportCount(), 2u);
    DAEMON_CHECK(mux.hasConnectedDevice("dev-both"));
    DAEMON_CHECK(mux.hasConnectedDevice("dev-relay"));
    DAEMON_CHECK(!mux.hasConnectedDevice("dev-missing"));
    DAEMON_CHECK(mux.hasOtherConnectedTransport("dev-both", &direct));
    DAEMON_CHECK(mux.hasOtherConnectedTransport("dev-both", &relay));
    DAEMON_CHECK(!mux.hasOtherConnectedTransport("dev-relay", &relay));

    const auto devs = mux.connectedDeviceIds();
    DAEMON_CHECK_EQ(devs.size(), 2u);
    DAEMON_CHECK_EQ(devs[0], "dev-both");
    DAEMON_CHECK_EQ(devs[1], "dev-relay");
    DAEMON_CHECK(mux.firstConnectedDeviceId().has_value() &&
                 *mux.firstConnectedDeviceId() == "dev-both");

    // sendFrameToDevice routes to direct for dev-both, relay for dev-relay.
    DAEMON_CHECK(mux.sendFrameToDevice("dev-both", proto::PingFrame{1}));
    DAEMON_CHECK_EQ(direct.sent_frames.size(), 1u);
    DAEMON_CHECK_EQ(relay.sent_frames.size(), 0u);
    DAEMON_CHECK(mux.sendFrameToDevice("dev-relay", proto::PingFrame{2}));
    DAEMON_CHECK_EQ(relay.sent_frames.size(), 1u);
    DAEMON_CHECK(!mux.sendFrameToDevice("dev-missing", proto::PingFrame{3}));

    // broadcastFrame delivers exactly once to dev-both (via direct) and once to dev-relay.
    direct.sent_frames.clear();
    relay.sent_frames.clear();
    mux.broadcastFrame(proto::PongFrame{9});
    DAEMON_CHECK_EQ(direct.sent_frames.size(), 1u);
    DAEMON_CHECK_EQ(direct.sent_frames[0].first, "dev-both");
    DAEMON_CHECK_EQ(relay.sent_frames.size(), 1u);
    DAEMON_CHECK_EQ(relay.sent_frames[0].first, "dev-relay");

    // fanOutPaneDelta lazily encodes raw once and zlib once across 3 subscriptions.
    direct.sent_frames.clear();
    relay.sent_frames.clear();
    direct.addConnected("dev-direct-z", /*allow_zlib=*/true);
    mux.subscribeDeviceToPane("dev-both", kTestPaneUuid1, /*allow_zlib=*/false);
    mux.subscribeDeviceToPane("dev-direct-z", kTestPaneUuid1, /*allow_zlib=*/true);
    mux.subscribeDeviceToPane("dev-relay", kTestPaneUuid1, /*allow_zlib=*/true);
    // Duplicate subscription on relay for dev-both must be skipped.
    relay.subscribeDeviceToPane("dev-both", kTestPaneUuid1, /*allow_zlib=*/true);

    int raw_builds = 0;
    int zlib_builds = 0;
    std::optional<proto::FrameVariant> raw_cache;
    std::optional<proto::FrameVariant> zlib_cache;
    mux.fanOutPaneDelta(kTestPaneUuid1, [&](bool allow_zlib) -> const proto::FrameVariant & {
        auto &slot = allow_zlib ? zlib_cache : raw_cache;
        if (!slot) {
            if (allow_zlib) { ++zlib_builds; slot = proto::PingFrame{200}; }
            else { ++raw_builds; slot = proto::PingFrame{100}; }
        }
        return *slot;
    });
    DAEMON_CHECK_EQ(raw_builds, 1);
    DAEMON_CHECK_EQ(zlib_builds, 1);
    DAEMON_CHECK_EQ(direct.sent_frames.size(), 2u);
    DAEMON_CHECK_EQ(relay.sent_frames.size(), 1u);
    DAEMON_CHECK_EQ(relay.sent_frames[0].first, "dev-relay");

    // Forwarding lifecycle operations.
    PairedDevicesSnapshot snap;
    mux.reloadPairedDevices(snap);
    mux.handleSystemWake();
    mux.tick();
    const auto entries = mux.pollEntries();
    DAEMON_CHECK_EQ(direct.reload_count, 1);
    DAEMON_CHECK_EQ(relay.reload_count, 1);
    DAEMON_CHECK_EQ(direct.wake_count, 1);
    DAEMON_CHECK_EQ(relay.wake_count, 1);
    DAEMON_CHECK_EQ(direct.tick_count, 1);
    DAEMON_CHECK_EQ(relay.tick_count, 1);
    DAEMON_CHECK_EQ(entries.size(), 2u);
    DAEMON_CHECK_EQ(entries[0].fd, 11);
    DAEMON_CHECK_EQ(entries[1].fd, 22);

    mux.revokeDevice("dev-both");
    DAEMON_CHECK(!mux.hasConnectedDevice("dev-both"));
}

inline void testLocalIpcServerWithMockBackend() {
    auto owned = std::make_unique<MockLocalIpcBackend>();
    MockLocalIpcBackend *mock = owned.get();

    std::vector<std::pair<uint64_t, proto::FrameVariant>> received;
    std::vector<uint64_t> disconnects;
    LocalIpcServer server(nullptr, std::move(owned));
    server.setFrameCallback([&](uint64_t cid, const proto::FrameVariant &f) {
        received.emplace_back(cid, f);
    });
    server.setDisconnectCallback([&](uint64_t cid) {
        disconnects.push_back(cid);
    });

    DAEMON_CHECK(server.listen("/mock/daemon.sock").ok());
    DAEMON_CHECK(server.isListening());
    DAEMON_CHECK_EQ(server.socketPath(), "/mock/daemon.sock");

    mock->simulateConnect(1);
    mock->simulateConnect(2);
    DAEMON_CHECK_EQ(server.clientCount(), 2u);

    // Pipelined split delivery of two Ping frames.
    const auto p1 = proto::encodeFrame(proto::PingFrame{11}).value();
    const auto p2 = proto::encodeFrame(proto::PingFrame{22}).value();
    std::vector<uint8_t> stream(p1.begin(), p1.end());
    stream.insert(stream.end(), p2.begin(), p2.end());
    mock->simulateBytes(1, std::vector<uint8_t>(stream.begin(), stream.begin() + 3));
    DAEMON_CHECK_EQ(received.size(), 0u);
    mock->simulateBytes(1, std::vector<uint8_t>(stream.begin() + 3, stream.end()));
    DAEMON_CHECK_EQ(received.size(), 2u);

    // Pane subscriber broadcast reaches only subscribed client.
    server.subscribeClientToPane(1, kTestPaneUuid1, true);
    server.broadcastToPaneSubscribers(kTestPaneUuid1, proto::PongFrame{55});
    DAEMON_CHECK_EQ(mock->written_by_client[1].size(), 1u);
    DAEMON_CHECK_EQ(mock->written_by_client[2].size(), 0u);

    // FrameTooLarge triggers ErrorFrame + single disconnect callback + silent backend drop.
    std::vector<uint8_t> huge_hdr{
        static_cast<uint8_t>(proto::FrameType::Ping), 0x01, 0x00, 0x00, 0x00};
    mock->simulateBytes(1, huge_hdr);
    DAEMON_CHECK_EQ(server.clientCount(), 1u);
    DAEMON_CHECK_EQ(disconnects.size(), 1u);
    DAEMON_CHECK_EQ(disconnects[0], 1u);
    DAEMON_CHECK_EQ(mock->silent_drops, 1);
    DAEMON_CHECK_EQ(mock->written_by_client[1].size(), 2u);
    auto err_dec = proto::decodeFrame(mock->written_by_client[1][1]);
    DAEMON_CHECK(err_dec.ok() && std::holds_alternative<proto::ErrorFrame>(err_dec.value()) &&
                 std::get<proto::ErrorFrame>(err_dec.value()).code == proto::ErrorCode::FrameTooLarge);

    // Backend-initiated disconnect invokes disconnect_cb_ exactly once.
    mock->simulateDisconnect(2);
    DAEMON_CHECK_EQ(server.clientCount(), 0u);
    DAEMON_CHECK_EQ(disconnects.size(), 2u);
    DAEMON_CHECK_EQ(disconnects[1], 2u);
}

inline void testAutostartBackendInterface() {
    TempDir td("gu-autostart-iface");
    const auto &backend = platformAutostartBackend();
    DAEMON_CHECK(backend.platform() == currentAutostartPlatform());

    AutostartOptions opts;
    opts.target_dir_override = td.path();
    opts.skip_service_control = true;
#ifdef _WIN32
    opts.executable_path = "C:\\Tools\\ghostty-uniond.exe";
#else
    opts.executable_path = "/usr/local/bin/ghostty-uniond";
#endif
    auto s0 = backend.queryStatus(opts);
    DAEMON_CHECK(s0.ok() && !s0.value().installed);
    auto ins = backend.install(opts);
    DAEMON_CHECK(ins.ok() && ins.value().installed);
    auto s1 = backend.queryStatus(opts);
    DAEMON_CHECK(s1.ok() && s1.value().installed);
    auto rm = backend.uninstall(opts);
    DAEMON_CHECK(rm.ok() && !rm.value().installed);
}

} // namespace ghostty_union::daemon::test
