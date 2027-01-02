#pragma once

#include "DaemonTestUtil.h"

#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "ghostty_union_daemon/DaemonServer.h"
#include "ghostty_union_daemon/DaemonSessionStore.h"
#include "ghostty_union_daemon/RelayBridge.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::daemon::test {

inline void testPaneNotificationsAndScrubbing() {
    auto mock_holder = std::make_shared<std::vector<MockPtyHost *>>();
    DaemonSessionStore store(
        nullptr,
        [mock_holder]() {
            auto p = std::make_unique<MockPtyHost>();
            mock_holder->push_back(p.get());
            return p;
        });
    store.setMinCommandNotifyMs(50);

    proto::LocalSpawnPaneFrame spawn;
    spawn.pane_id = std::string(kTestPaneUuid1);
    spawn.program = "/bin/sh";
    spawn.cwd = "/tmp";
    spawn.cols = 80;
    spawn.rows = 24;
    DAEMON_CHECK(store.spawnPane(spawn).ok());
    store.applyLocalWorkspaceLayout(proto::LocalWorkspaceLayoutFrame{{
        proto::TabLayoutEntry{"tab-0", "Main", 0, {spawn.pane_id}}}});

    DaemonPane *pane = store.findPane(spawn.pane_id);
    DAEMON_CHECK(pane != nullptr);
    DAEMON_CHECK(!mock_holder->empty());
    MockPtyHost *pty = mock_holder->back();

    // Establish baseline meta (echo_off=false).
    pty->echo_off = false;
    auto init_poll = store.pollMetaAndWorkspaceChanges(true);
    DAEMON_CHECK(init_poll.notifications.empty());

    // 1. Short exit-0 command suppressed.
    const std::string short_ok = "\x1b]133;C\x07ok\x1b]133;D;0\x07";
    (void)pane->onPtyBytes(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t *>(short_ok.data()), short_ok.size()));
    auto p_short = store.pollMetaAndWorkspaceChanges();
    DAEMON_CHECK(p_short.notifications.empty());

    // 2. Short non-zero command notifies with exit code and scrubs secret commands.
    const std::string secret_fail =
        "\x1b]133;C;cmdline=curl%20-H%20Authorization:%20Bearer%20secret123\x07"
        "\x1b]133;D;1\x07";
    (void)pane->onPtyBytes(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t *>(secret_fail.data()), secret_fail.size()));
    auto p_fail = store.pollMetaAndWorkspaceChanges();
    DAEMON_CHECK_EQ(p_fail.notifications.size(), 1u);
    if (!p_fail.notifications.empty()) {
        const auto &n = p_fail.notifications[0];
        DAEMON_CHECK(n.kind == proto::PaneNotificationKind::CommandFinished);
        DAEMON_CHECK(n.has_exit_code && n.exit_code == 1);
        DAEMON_CHECK_EQ(n.title, "Command failed");
        DAEMON_CHECK(n.body.find("secret123") == std::string::npos);
        DAEMON_CHECK(n.event_id > 0u);
    }

    // 3. Long-running exit-0 command notifies after min_command_notify_ms_.
    const std::string long_start = "\x1b]133;C;cmdline=cargo%20build\x07";
    (void)pane->onPtyBytes(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t *>(long_start.data()), long_start.size()));
    std::this_thread::sleep_for(std::chrono::milliseconds(65));
    const std::string long_end = "\x1b]133;D;0\x07";
    (void)pane->onPtyBytes(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t *>(long_end.data()), long_end.size()));
    auto p_long = store.pollMetaAndWorkspaceChanges();
    DAEMON_CHECK_EQ(p_long.notifications.size(), 1u);
    if (!p_long.notifications.empty()) {
        const auto &n = p_long.notifications[0];
        DAEMON_CHECK(n.kind == proto::PaneNotificationKind::CommandFinished);
        DAEMON_CHECK(n.has_exit_code && n.exit_code == 0);
        DAEMON_CHECK_EQ(n.title, "Command finished");
    }

    // 4. Bell triggers NeedsAttention with 5s cooldown dedup.
    const uint8_t bel = 0x07u;
    (void)pane->onPtyBytes(std::span<const uint8_t>(&bel, 1));
    (void)pane->onPtyBytes(std::span<const uint8_t>(&bel, 1));
    auto p_bel = store.pollMetaAndWorkspaceChanges();
    DAEMON_CHECK_EQ(p_bel.notifications.size(), 1u);
    if (!p_bel.notifications.empty()) {
        DAEMON_CHECK(p_bel.notifications[0].kind == proto::PaneNotificationKind::NeedsAttention);
    }

    // 5. OSC 777 desktop notification triggers TerminalNotification with 3s duplicate dedup.
    const std::string osc777 = "\x1b]777;notify;Deploy done;Staging ready\x07";
    (void)pane->onPtyBytes(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t *>(osc777.data()), osc777.size()));
    (void)pane->onPtyBytes(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t *>(osc777.data()), osc777.size()));
    auto p_osc = store.pollMetaAndWorkspaceChanges();
    DAEMON_CHECK_EQ(p_osc.notifications.size(), 1u);
    if (!p_osc.notifications.empty()) {
        DAEMON_CHECK(p_osc.notifications[0].kind == proto::PaneNotificationKind::TerminalNotification);
        DAEMON_CHECK_EQ(p_osc.notifications[0].title, "Deploy done");
        DAEMON_CHECK_EQ(p_osc.notifications[0].body, "Staging ready");
    }

    // 6. echo_off_canonical transition while Running triggers Input required.
    const std::string run_cmd = "\x1b]133;C\x07";
    (void)pane->onPtyBytes(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t *>(run_cmd.data()), run_cmd.size()));
    pty->echo_off = true;
    auto p_pw = store.pollMetaAndWorkspaceChanges();
    DAEMON_CHECK_EQ(p_pw.notifications.size(), 1u);
    if (!p_pw.notifications.empty()) {
        DAEMON_CHECK(p_pw.notifications[0].kind == proto::PaneNotificationKind::NeedsAttention);
        DAEMON_CHECK_EQ(p_pw.notifications[0].title, "Input required");
    }

    // 7. Process exit emits Pane exited notification.
    pty->exited = true;
    pty->exit_code = 0;
    auto p_exit = store.pollMetaAndWorkspaceChanges();
    DAEMON_CHECK_EQ(p_exit.notifications.size(), 1u);
    if (!p_exit.notifications.empty()) {
        DAEMON_CHECK(p_exit.notifications[0].kind == proto::PaneNotificationKind::CommandFinished);
        DAEMON_CHECK_EQ(p_exit.notifications[0].title, "Pane exited");
        DAEMON_CHECK(p_exit.notifications[0].has_exit_code && p_exit.notifications[0].exit_code == 0);
    }

    // 8. Verify RelayBridge::hasReadyDevice is per-device (never global count).
    auto host_kp = proto::generateX25519Keypair().value();
    auto dev_a_kp = proto::generateX25519Keypair().value();
    auto dev_b_kp = proto::generateX25519Keypair().value();
    proto::Key32 sec_a{}, sec_b{};
    randombytes_buf(sec_a.data(), sec_a.size());
    randombytes_buf(sec_b.data(), sec_b.size());
    std::vector<std::shared_ptr<MockWsState>> ws_list;
    RelayBridgeConfig cfg;
    cfg.host_keypair = host_kp;
    cfg.admission_key = proto::SecureBytes(proto::kAdmitKeyBytes);
    randombytes_buf(cfg.admission_key.data(), cfg.admission_key.size());
    cfg.default_relay_url = "wss://relay.example.com/v1/relay";
    RelayBridge bridge(std::move(cfg), nullptr, [&]() {
        auto st = std::make_shared<MockWsState>();
        ws_list.push_back(st);
        return std::make_unique<MockWsConnection>(st);
    });
    PairedDevicesSnapshot snap;
    {
        PairedDeviceRecord da;
        da.device_id = "dev-a";
        da.device_name = "A";
        da.static_pubkey = dev_a_kp.public_key;
        da.room_derivation_secret = sec_a;
        da.relay_url = "wss://relay.example.com/v1/relay";
        snap.devices.push_back(std::move(da));
        PairedDeviceRecord db;
        db.device_id = "dev-b";
        db.device_name = "B";
        db.static_pubkey = dev_b_kp.public_key;
        db.room_derivation_secret = sec_b;
        db.relay_url = "wss://relay.example.com/v1/relay";
        snap.devices.push_back(std::move(db));
    }
    bridge.reloadPairedDevices(std::move(snap));
    DAEMON_CHECK(bridge.startHandoff().ok());
    DAEMON_CHECK_EQ(ws_list.size(), 2u);
    ws_list[0]->state = WsConnState::Closed;
    ws_list[1]->state = WsConnState::Open;
    DAEMON_CHECK(bridge.readyConnectionCount() == 1u);
    // Exactly one device is ready and the other is not.
    const bool a_ready = bridge.hasReadyDevice("dev-a");
    const bool b_ready = bridge.hasReadyDevice("dev-b");
    DAEMON_CHECK(a_ready != b_ready);
    DAEMON_CHECK(!bridge.hasReadyDevice("dev-unknown"));
}

} // namespace ghostty_union::daemon::test
