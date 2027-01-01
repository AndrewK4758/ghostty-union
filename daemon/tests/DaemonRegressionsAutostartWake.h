#pragma once

#include "DaemonRegressionsDirect.h"
#include "DaemonTestUtil.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <sodium.h>

#include "ghostty_union_daemon/DaemonAutostart.h"
#include "ghostty_union_daemon/DaemonServer.h"
#include "ghostty_union_daemon/PairedDevicesStore.h"
#include "ghostty_union_daemon/RelayBridge.h"
#include "ghostty_union_proto/NoiseSession.h"
#include "ghostty_union_proto/PairingUri.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::daemon::test {

inline void testDaemonAutostartRenderersAndLifecycle() {
    DAEMON_CHECK(!validateAutostartExecPath("").ok());
    DAEMON_CHECK(!validateAutostartExecPath("ghostty-uniond").ok());
    DAEMON_CHECK(!validateAutostartExecPath("/usr/bin/a\nb").ok());
    DAEMON_CHECK(validateAutostartExecPath("/home/user/.local/bin/ghostty-uniond").ok());
    DAEMON_CHECK(validateAutostartExecPath("C:\\Program Files\\GhosttyUnion\\ghostty-uniond.exe").ok());
    DAEMON_CHECK(validateAutostartExecPath("\\\\server\\share\\ghostty-uniond.exe").ok());

    auto unit = renderSystemdUserUnit("/opt/gu dir/ghostty-uniond%1", "10.0.0.1:44443");
    DAEMON_CHECK(unit.ok());
    DAEMON_CHECK(unit.value().find("[Unit]") != std::string::npos);
    DAEMON_CHECK(unit.value().find("[Service]") != std::string::npos);
    DAEMON_CHECK(unit.value().find("[Install]") != std::string::npos);
    DAEMON_CHECK(unit.value().find("ExecStart=\"/opt/gu dir/ghostty-uniond%%1\" --foreground --direct-listen \"10.0.0.1:44443\"") != std::string::npos);
    DAEMON_CHECK(unit.value().find("Restart=on-failure") != std::string::npos);
    DAEMON_CHECK(unit.value().find("Environment=XDG_RUNTIME_DIR=%t") != std::string::npos);
    DAEMON_CHECK(unit.value().find("WantedBy=default.target") != std::string::npos);
    DAEMON_CHECK(!renderSystemdUserUnit("/usr/bin/ghostty-uniond", "bad-endpoint").ok());
    DAEMON_CHECK(!renderSystemdUserUnit("/usr/bin/ghostty-uniond\nExecStart=/bin/sh").ok());

    auto plist = renderMacOsLaunchAgentPlist("/Applications/Ghostty&Union/ghostty-uniond", "10.0.0.2:9000");
    DAEMON_CHECK(plist.ok());
    DAEMON_CHECK(plist.value().find("io.github.andrewk4758.ghosttyuniond") != std::string::npos);
    DAEMON_CHECK(plist.value().find("Ghostty&amp;Union") != std::string::npos);
    DAEMON_CHECK(plist.value().find("<string>--foreground</string>") != std::string::npos);
    DAEMON_CHECK(plist.value().find("<string>--direct-listen</string>") != std::string::npos);
    DAEMON_CHECK(plist.value().find("<string>10.0.0.2:9000</string>") != std::string::npos);
    DAEMON_CHECK(plist.value().find("<key>RunAtLoad</key>") != std::string::npos);
    DAEMON_CHECK(plist.value().find("<key>SuccessfulExit</key>") != std::string::npos);

    auto wincmd = renderWindowsRunCommand("C:\\Program Files\\Ghostty Union\\ghostty-uniond.exe", "192.168.1.5:4242");
    DAEMON_CHECK(wincmd.ok());
    DAEMON_CHECK(wincmd.value().find("\"C:\\Program Files\\Ghostty Union\\ghostty-uniond.exe\"") != std::string::npos);
    DAEMON_CHECK(wincmd.value().find("--foreground") != std::string::npos);
    DAEMON_CHECK(wincmd.value().find("--direct-listen") != std::string::npos);
    DAEMON_CHECK(wincmd.value().find("192.168.1.5:4242") != std::string::npos);

    TempDir td("gu-autostart");
    AutostartOptions opts;
    opts.target_dir_override = td.path();
    opts.skip_service_control = true;
#ifdef _WIN32
    opts.executable_path = "C:\\Tools\\ghostty-uniond.exe";
#else
    opts.executable_path = "/usr/local/bin/ghostty-uniond";
#endif
    opts.direct_listen = "127.0.0.1:44443";

    auto st0 = queryDaemonAutostartStatus(opts);
    DAEMON_CHECK(st0.ok() && !st0.value().installed);

    auto inst = installDaemonAutostart(opts);
    DAEMON_CHECK(inst.ok() && inst.value().installed);
    DAEMON_CHECK(std::filesystem::exists(inst.value().artifact_path));

    auto st1 = queryDaemonAutostartStatus(opts);
    DAEMON_CHECK(st1.ok() && st1.value().installed);

    auto uninst = uninstallDaemonAutostart(opts);
    DAEMON_CHECK(uninst.ok() && !uninst.value().installed);
    DAEMON_CHECK(!std::filesystem::exists(uninst.value().artifact_path));

    auto st2 = queryDaemonAutostartStatus(opts);
    DAEMON_CHECK(st2.ok() && !st2.value().installed);

#ifndef _WIN32
    // Reject symlink targets on POSIX install and uninstall.
    const std::string victim = td.path() + "/victim";
    DAEMON_CHECK(writeFileWithMode(victim, "keep", 0600));
    DAEMON_CHECK(::symlink(victim.c_str(), inst.value().artifact_path.c_str()) == 0);
    DAEMON_CHECK_EQ(installDaemonAutostart(opts).code(), proto::ErrorCode::AuthRejected);
    DAEMON_CHECK_EQ(uninstallDaemonAutostart(opts).code(), proto::ErrorCode::AuthRejected);
    DAEMON_CHECK(std::filesystem::exists(victim));
#endif
}

inline void testSleepWakeReconnectAndMultiEpochJump() {
    TempDir td("gu-wake");
    auto mob_a = proto::generateX25519Keypair().value();
    auto mob_b = proto::generateX25519Keypair().value();
    proto::Key32 sec_a{};
    proto::Key32 sec_b{};
    randombytes_buf(sec_a.data(), sec_a.size());
    randombytes_buf(sec_b.data(), sec_b.size());

    const std::string hex64(64, 'd');
    DAEMON_CHECK(writeFileWithMode(
        td.path() + "/relay.env",
        "GHOSTTY_UNION_RELAY_URL=wss://relay.example.com/v1/relay\n"
        "GHOSTTY_UNION_RELAY_ADMISSION_KEY=" + hex64 + "\n",
        0600));

    PairedDeviceRecord dev_a;
    dev_a.device_id = "dev-wake-a";
    dev_a.device_name = "Phone A";
    dev_a.static_pubkey = mob_a.public_key;
    dev_a.room_derivation_secret = sec_a;
    dev_a.relay_url = "wss://relay.example.com/v1/relay";

    PairedDeviceRecord dev_b;
    dev_b.device_id = "dev-wake-b";
    dev_b.device_name = "Phone B";
    dev_b.static_pubkey = mob_b.public_key;
    dev_b.room_derivation_secret = sec_b;
    dev_b.relay_url = "wss://relay.example.com/v1/relay";

    DAEMON_CHECK(writeFileWithMode(
        td.path() + "/paired.json",
        makePairedDevicesJson({dev_a, dev_b}, 1),
        0600));

    std::vector<std::shared_ptr<MockWsState>> sockets;
    std::vector<std::string> logs;
    int64_t wall_s = 1000;
    int64_t steady_s = 100;

    DaemonServerOptions opts;
    opts.paths.socket_path = td.path() + "/daemon.sock";
    opts.paths.paired_devices_path = td.path() + "/paired.json";
    opts.paths.relay_env_path = td.path() + "/relay.env";
    opts.paths.host_key_path = td.path() + "/host.key";
    opts.direct_listen = "127.0.0.1:0";
    opts.auto_standby_on_start = true;
    opts.pty_factory = []() { return std::make_unique<MockPtyHost>(); };
    opts.ws_factory = [&]() {
        auto st = std::make_shared<MockWsState>();
        sockets.push_back(st);
        return std::make_unique<MockWsConnection>(st);
    };
    opts.clock_fn = [&]() { return wall_s; };
    opts.steady_clock_fn = [&]() { return steady_s; };
    opts.log_sink = [&](std::string_view line) { logs.emplace_back(line); };

    DaemonServer server(std::move(opts));
    DAEMON_CHECK(server.start().ok());
    const auto host_kp = loadOrCreateHostIdentityKey(td.path() + "/host.key").value();
    DAEMON_CHECK(server.relayBridge() != nullptr);
    DAEMON_CHECK_EQ(sockets.size(), 2u);
    auto ws_a0 = sockets[0];
    auto ws_b0 = sockets[1];

    // Identify which socket belongs to dev-wake-b (unordered_map order) and reject it with HTTP 401.
    const auto derived_b0 = proto::deriveRoom(sec_b, proto::roomEpochForUtc(static_cast<uint64_t>(wall_s))).value();
    const bool first_is_b = (ws_a0->last_params.room_id == derived_b0.room_id);
    auto ws_ok = first_is_b ? ws_b0 : ws_a0;
    auto ws_blk = first_is_b ? ws_a0 : ws_b0;
    ws_blk->injectClosed(1000, 401);
    server.runOnce(0);
    DAEMON_CHECK(server.relayBridge()->isRetryBlockedForDevice("dev-wake-b"));
    DAEMON_CHECK(!server.relayBridge()->isRetryBlockedForDevice("dev-wake-a"));

    // Normal 1-second progression must NOT trigger system wake reconnect.
    const size_t before_normal = sockets.size();
    wall_s += 1;
    steady_s += 1;
    server.runOnce(0);
    DAEMON_CHECK_EQ(sockets.size(), before_normal);
    DAEMON_CHECK(!ws_ok->closed_by_local);

    // Simulate suspend/resume: wall clock jumps +120s while steady clock holds (+0s).
    wall_s += 120;
    server.runOnce(0);
    DAEMON_CHECK(ws_ok->closed_by_local);
    DAEMON_CHECK_EQ(sockets.size(), before_normal + 1u);
    DAEMON_CHECK(server.relayBridge()->isRetryBlockedForDevice("dev-wake-b"));
    bool saw_wake_log = false;
    for (const auto &l : logs) {
        if (l.find("relay.system_wake_reconnect") != std::string::npos) {
            saw_wake_log = true;
            break;
        }
    }
    DAEMON_CHECK(saw_wake_log);
    auto ws_ok_after_wake = sockets.back();
    DAEMON_CHECK(!ws_ok_after_wake->closed_by_local);

    // Multi-epoch suspend jump (+7200s across 2+ 3300s epochs) jumps straight to fresh epoch.
    const size_t before_epoch_jump = sockets.size();
    wall_s += 7200;
    server.runOnce(0);
    const uint64_t expected_epoch = proto::roomEpochForUtc(static_cast<uint64_t>(wall_s));
    DAEMON_CHECK_EQ(sockets.size(), before_epoch_jump + 1u);
    DAEMON_CHECK_EQ(server.relayBridge()->currentEpochForDevice("dev-wake-a"), expected_epoch);

    // Direct listener sleep/wake disconnects stale pre-sleep direct peer and releases mobile lease.
    DAEMON_CHECK(server.sessionStore().spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    const uint16_t dport = server.directListener()->boundPort();
    DAEMON_CHECK(dport != 0);
    auto cs = direct_detail::connectLoopback(dport);
    DAEMON_CHECK(cs != direct_detail::kInvalidTestSock);
    proto::NoisePeerSession mob_dir(proto::NoiseRole::Initiator, mob_a, {host_kp.public_key});
    DAEMON_CHECK(direct_detail::sendFramed(cs, mob_dir.startIK(host_kp.public_key).value()));
    std::vector<uint8_t> m2;
    DAEMON_CHECK(direct_detail::recvFramed(cs, m2, &server));
    DAEMON_CHECK(mob_dir.handleOuterMessage(m2).ok());
    const proto::LeaseAcquireFrame acq{std::string(kTestPaneUuid1), 1, 100, 30, true};
    DAEMON_CHECK(direct_detail::sendFramed(
        cs, mob_dir.encryptTransport(proto::encodeFrame(acq).value()).value()));
    for (int i = 0; i < 20 && !server.directListener()->hasConnectedDevice("dev-wake-a"); ++i) {
        server.runOnce(5);
    }
    DAEMON_CHECK(server.directListener()->hasConnectedDevice("dev-wake-a"));
    for (int i = 0; i < 20 &&
                    server.sessionStore().findPane(kTestPaneUuid1)->leaseHolder() !=
                        proto::LeaseHolder::Mobile;
         ++i) {
        server.runOnce(5);
    }
    DAEMON_CHECK(server.sessionStore().findPane(kTestPaneUuid1)->leaseHolder() ==
                 proto::LeaseHolder::Mobile);

    // Advance both clocks by 20s and notify wake -> stale direct peer dropped & lease released.
    wall_s += 20;
    steady_s += 20;
    server.notifySystemWake();
    DAEMON_CHECK(!server.directListener()->hasConnectedDevice("dev-wake-a"));
    DAEMON_CHECK(server.sessionStore().findPane(kTestPaneUuid1)->leaseHolder() ==
                 proto::LeaseHolder::None);
    direct_detail::testCloseSock(cs);
    server.stop();
}

} // namespace ghostty_union::daemon::test
