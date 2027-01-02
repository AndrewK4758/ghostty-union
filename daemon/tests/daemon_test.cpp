#include "DaemonTestUtil.h"
#include "DaemonRegressionsAutostartWake.h"
#include "DaemonRegressionsDirect.h"
#include "DaemonRegressionsFileTransfer.h"
#include "DaemonRegressionsInterfaces.h"
#include "DaemonRegressionsNet.h"
#include "DaemonRegressionsNotify.h"
#include "DaemonRegressionsResizeScope.h"
#include "DaemonRegressionsState.h"
#include "DaemonRegressionsTabs.h"
#include "DaemonRegressionsWorkspace.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <thread>
#include <vector>

#include "ghostty_union_daemon/DaemonLog.h"
#include "ghostty_union_daemon/DaemonPaths.h"
#include "ghostty_union_daemon/DaemonServer.h"
#include "ghostty_union_daemon/DaemonSessionStore.h"
#include "ghostty_union_daemon/LocalIpcServer.h"
#include "ghostty_union_daemon/PairedDevicesStore.h"
#include "ghostty_union_daemon/PtyHost.h"

namespace {

using namespace ghostty_union;
using namespace ghostty_union::daemon;
using namespace ghostty_union::daemon::test;

void testPtyHostSafeExecAndDelayedReap() {
    auto pty = createPlatformPtyHost();
    // Reject embedded NUL and missing executable fail-closed.
    PtyLaunchSpec bad_nul;
    bad_nul.program = std::string("/bin/sh\0x", 9);
    DAEMON_CHECK(!pty->spawn(bad_nul).ok());

    PtyLaunchSpec bad_missing;
    bad_missing.program = "/nonexistent/ghostty-union-missing-bin";
    DAEMON_CHECK(!pty->spawn(bad_missing).ok());

    // Direct execve passes literal semicolon without shell re-parsing.
    PtyLaunchSpec spec;
    spec.program = "/bin/echo";
    spec.argv = {"/bin/echo", "safe;not-a-cmd"};
    spec.cols = 80;
    spec.rows = 24;
    DAEMON_CHECK(pty->spawn(spec).ok());
    std::string collected;
    for (int i = 0; i < 40; ++i) {
        uint8_t buf[512];
        const auto r = pty->readNonBlocking(buf, sizeof(buf));
        if (r.bytes_read > 0) collected.append(reinterpret_cast<char *>(buf), r.bytes_read);
        if (pty->pollExit().exited) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    DAEMON_CHECK(collected.find("safe;not-a-cmd") != std::string::npos);
    DAEMON_CHECK_EQ(pty->pollExit().exit_code, 0);

    // Delayed child exit after PTY EOF: waitpid(WNOHANG)==0 must retain PID and return exit 42.
    auto delayed = createPlatformPtyHost();
    PtyLaunchSpec dspec;
    dspec.program = "/bin/sh";
    dspec.argv = {"/bin/sh", "-c", "exec </dev/null >/dev/null 2>&1; sleep 0.15; exit 42"};
    DAEMON_CHECK(delayed->spawn(dspec).ok());
    bool saw_eof_before_exit = false;
    PtyExitStatus final_st{};
    for (int i = 0; i < 80; ++i) {
        uint8_t buf[128];
        (void)delayed->readNonBlocking(buf, sizeof(buf));
        final_st = delayed->pollExit();
        if (delayed->isPtyEof() && !final_st.exited) saw_eof_before_exit = true;
        if (final_st.exited) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
#if !defined(__APPLE__)
    // Linux pts raises immediate EIO when slave fds close before child exit; Darwin XNU PTY
    // may return EAGAIN until the session leader exits, so macOS still asserts waitpid exit 42.
    DAEMON_CHECK(saw_eof_before_exit);
#endif
    (void)saw_eof_before_exit;
    DAEMON_CHECK(final_st.exited);
    DAEMON_CHECK_EQ(final_st.exit_code, 42);
    // Closed fd must fail closed returning true for isEchoOffCanonical().
    DAEMON_CHECK(delayed->isEchoOffCanonical());

    // Live stty -echo vs stty echo and foregroundCwd().
    TempDir cwd_dir("gu-cwd");
    auto live = createPlatformPtyHost();
    PtyLaunchSpec lspec;
    lspec.program = "/bin/sh";
    lspec.argv = {"/bin/sh", "-c", "stty -echo; echo READY1; sleep 0.25; stty echo; echo READY2; sleep 0.4"};
    lspec.cwd = cwd_dir.path();
    DAEMON_CHECK(live->spawn(lspec).ok());
    std::string out;
    bool checked_off = false, checked_on = false;
    for (int i = 0; i < 80; ++i) {
        uint8_t buf[256];
        const auto r = live->readNonBlocking(buf, sizeof(buf));
        if (r.bytes_read > 0) out.append(reinterpret_cast<char *>(buf), r.bytes_read);
        if (!checked_off && out.find("READY1") != std::string::npos) {
            DAEMON_CHECK(live->isEchoOffCanonical());
            DAEMON_CHECK(!live->foregroundCwd().empty());
            checked_off = true;
        }
        if (checked_off && !checked_on && out.find("READY2") != std::string::npos) {
            DAEMON_CHECK(!live->isEchoOffCanonical());
            checked_on = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    DAEMON_CHECK(checked_off && checked_on);
    live->terminate(15);
}

void testWindowsSeamsOsAgnostic() {
    DAEMON_CHECK_EQ(quoteWindowsArg("plain"), "plain");
    DAEMON_CHECK_EQ(quoteWindowsArg("a b"), "\"a b\"");
    DAEMON_CHECK_EQ(quoteWindowsArg("a\"b\\"), "\"a\\\"b\\\\\"");
    auto cmd = buildWindowsCommandLine("C:\\Program Files\\pwsh.exe",
                                       {"C:\\Program Files\\pwsh.exe", "-NoLogo", "hi there"});
    DAEMON_CHECK(cmd.ok());
    DAEMON_CHECK_EQ(cmd.value(), "\"C:\\Program Files\\pwsh.exe\" -NoLogo \"hi there\"");
    DAEMON_CHECK(!buildWindowsCommandLine("", {}).ok());

    auto pipe = buildWindowsPipeNameForSid("S-1-5-21-3623811015-3361044348-30300820-1013");
    DAEMON_CHECK(pipe.ok());
    DAEMON_CHECK(isValidWindowsPipeName(pipe.value()));
    DAEMON_CHECK(!isValidWindowsPipeName("\\\\.\\pipe\\ghostty-union-..\\evil"));
    DAEMON_CHECK(!isValidWindowsSid("S-2-1-0"));
    DAEMON_CHECK(!isValidWindowsSid("S-1-5-abc"));
}

void testAuthoritativeVtCallbacksOsc133AndWorkspaceOrder() {
    MockPtyHost *raw_pty1 = nullptr;
    MockPtyHost *raw_pty2 = nullptr;
    int created = 0;
    DaemonSessionStore store(nullptr, [&]() -> std::unique_ptr<IPtyHost> {
        auto m = std::make_unique<MockPtyHost>();
        if (created++ == 0) raw_pty1 = m.get();
        else raw_pty2 = m.get();
        return m;
    });

    proto::LocalSpawnPaneFrame s1{std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24};
    proto::LocalSpawnPaneFrame s2{std::string(kTestPaneUuid2), "/bin/sh", {}, {}, "/tmp", {}, 80, 24};
    DAEMON_CHECK(store.spawnPane(s1).ok());
    DAEMON_CHECK(store.spawnPane(s2).ok());
    DAEMON_CHECK(raw_pty1 != nullptr && raw_pty2 != nullptr);

    // Feed DA1 query, OSC 0 title, OSC 7 pwd, and OSC 133 A/C/D + alt screen.
    auto *p1 = store.findPane(kTestPaneUuid1);
    DAEMON_CHECK(p1 != nullptr);
    const std::string vt_seq =
        "\x1b[c"
        "\x1b]0;BuildTab\x07"
        "\x1b]7;file://localhost/var/tmp/work\x07"
        "\x1b]133;A\x07";
    raw_pty1->pushOutput(vt_seq);
    (void)store.pollAllPtys();
    // Daemon answered DA1 directly into PTY.
    const std::string da_reply(raw_pty1->written_bytes.begin(), raw_pty1->written_bytes.end());
    DAEMON_CHECK(da_reply.find("\x1b[?") != std::string::npos);

    raw_pty1->fg_cwd.clear();
    auto sum = p1->buildSummary();
    DAEMON_CHECK_EQ(sum.title, "BuildTab");
    DAEMON_CHECK_EQ(sum.cwd, "/var/tmp/work");
    DAEMON_CHECK(sum.prompt_state == proto::PromptState::WaitingForInput);

    // OSC 133 C -> Running; alternate screen -> Unknown.
    raw_pty1->pushOutput("\x1b]133;C\x07");
    (void)store.pollAllPtys();
    DAEMON_CHECK(p1->buildSummary().prompt_state == proto::PromptState::Running);
    raw_pty1->pushOutput("\x1b[?1049h\x1b]133;A\x07");
    (void)store.pollAllPtys();
    DAEMON_CHECK(p1->buildSummary().prompt_state == proto::PromptState::Unknown);

    // Local WORKSPACE_STATE reorders panes without forging lease or liveness.
    proto::WorkspaceStateFrame req;
    req.panes.push_back(proto::PaneSummary{
        std::string(kTestPaneUuid2), "", "", 80, 24, proto::PromptState::Unknown,
        proto::LeaseHolder::Mobile, 999, false});
    proto::PaneSummary p1_req;
    p1_req.pane_id = std::string(kTestPaneUuid1);
    req.panes.push_back(std::move(p1_req));
    const auto canonical = store.reorderFromLocalWorkspaceState(req);
    DAEMON_CHECK_EQ(canonical.panes.size(), 2u);
    DAEMON_CHECK_EQ(canonical.panes[0].pane_id, std::string(kTestPaneUuid2));
    DAEMON_CHECK(canonical.panes[0].lease_holder == proto::LeaseHolder::Desktop);
    DAEMON_CHECK_EQ(canonical.panes[0].lease_epoch, 1u);
    DAEMON_CHECK(canonical.panes[0].alive);
}

void testPairedDevicesAndRelayEnvReadOnlyGuards() {
    TempDir td("gu-pd");
    const std::string pd_path = td.path() + "/paired-devices.json";
    const std::string env_path = td.path() + "/relay.env";
    const std::string key_path = td.path() + "/daemon-identity.key";

    // Missing paired-devices.json returns empty snapshot cleanly.
    auto empty = loadPairedDevicesReadOnly(pd_path);
    DAEMON_CHECK(empty.ok() && empty.value().devices.empty());

    // Valid 0600 paired-devices.json loads cleanly.
    PairedDeviceRecord dev;
    dev.device_id = "pixel-9";
    dev.device_name = "Pixel 9";
    dev.static_pubkey = proto::generateX25519Keypair().value().public_key;
    randombytes_buf(dev.room_derivation_secret.data(), dev.room_derivation_secret.size());
    dev.relay_url = "wss://relay.example.com/v1/relay";
    DAEMON_CHECK(writeFileWithMode(pd_path, makePairedDevicesJson({dev}, 7), 0600));
    auto ok_snap = loadPairedDevicesReadOnly(pd_path);
    DAEMON_CHECK(ok_snap.ok() && ok_snap.value().revision == 7 &&
                 ok_snap.value().devices.size() == 1);

    // 0644 mode fails closed.
    ::chmod(pd_path.c_str(), 0644);
    DAEMON_CHECK_EQ(loadPairedDevicesReadOnly(pd_path).code(), proto::ErrorCode::AuthRejected);
    ::chmod(pd_path.c_str(), 0600);

    // Symlink fails closed.
    const std::string sym_path = td.path() + "/paired-link.json";
    DAEMON_CHECK(::symlink(pd_path.c_str(), sym_path.c_str()) == 0);
    DAEMON_CHECK_EQ(loadPairedDevicesReadOnly(sym_path).code(), proto::ErrorCode::AuthRejected);

    // Reserved "desktop" device_id fails closed.
    dev.device_id = "Desktop";
    DAEMON_CHECK(writeFileWithMode(pd_path, makePairedDevicesJson({dev}, 8), 0600));
    DAEMON_CHECK_EQ(loadPairedDevicesReadOnly(pd_path).code(), proto::ErrorCode::InvalidArgument);

    // Corrupt JSON fails closed.
    DAEMON_CHECK(writeFileWithMode(pd_path, "{broken", 0600));
    DAEMON_CHECK_EQ(loadPairedDevicesReadOnly(pd_path).code(), proto::ErrorCode::MalformedFrame);

    // relay.env fallback RELAY_URL/RELAY_ADMISSION_KEY and GHOSTTY_UNION_* precedence.
    const std::string hex64(64, 'a');
    DAEMON_CHECK(writeFileWithMode(
        env_path,
        "RELAY_URL=wss://fallback.example.com/v1/relay\n"
        "RELAY_ADMISSION_KEY=" + hex64 + "\n",
        0600));
    auto env_fb = loadRelayEnvReadOnly(env_path);
    DAEMON_CHECK(env_fb.ok() && env_fb.value().has_value() &&
                 env_fb.value()->relay_url == "wss://fallback.example.com/v1/relay");

    ::chmod(env_path.c_str(), 0644);
    DAEMON_CHECK_EQ(loadRelayEnvReadOnly(env_path).code(), proto::ErrorCode::AuthRejected);

    // Atomic 0600 daemon-identity.key create + reload.
    auto kp1 = loadOrCreateHostIdentityKey(key_path);
    auto kp2 = loadOrCreateHostIdentityKey(key_path);
    DAEMON_CHECK(kp1.ok() && kp2.ok());
    DAEMON_CHECK(proto::constantTimeEqual(kp1.value().public_key, kp2.value().public_key));
    struct stat st {};
    DAEMON_CHECK(::lstat(key_path.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
}

void testLocalIpcPermsUidAuthAndHistoryLifecycle() {
    TempDir td("gu-ipc");
    std::vector<std::string> logs;
    DaemonLogger logger([&](std::string_view line) { logs.emplace_back(line); });

    // Reject sun_path > 104 B and verify headless $XDG_RUNTIME_DIR-unset fallback.
    LocalIpcServer srv(&logger);
    DAEMON_CHECK(!srv.listen("/tmp/" + std::string(110, 'a') + "/daemon.sock").ok());
    {
        const char *old_s = std::getenv("GHOSTTY_UNION_DAEMON_SOCKET");
        const char *old_x = std::getenv("XDG_RUNTIME_DIR");
        const std::string save_s = old_s ? old_s : "";
        const std::string save_x = old_x ? old_x : "";
        ::unsetenv("GHOSTTY_UNION_DAEMON_SOCKET");
        ::unsetenv("XDG_RUNTIME_DIR");
        auto fb = resolveSocketPath();
        if (old_s) ::setenv("GHOSTTY_UNION_DAEMON_SOCKET", save_s.c_str(), 1);
        if (old_x) ::setenv("XDG_RUNTIME_DIR", save_x.c_str(), 1);
        const std::string expected =
            "/tmp/gu-" + std::to_string(static_cast<unsigned long>(::geteuid())) + "/daemon.sock";
        DAEMON_CHECK(fb.ok() && fb.value() == expected && fb.value().size() <= kMaxUnixSocketPathBytes);
    }

    // Reject 0755 insecure parent dir and symlink dir.
    const std::string bad_dir = td.path() + "/open-dir";
    ::mkdir(bad_dir.c_str(), 0755);
    ::chmod(bad_dir.c_str(), 0755);
    DAEMON_CHECK_EQ(srv.listen(bad_dir + "/daemon.sock").code(), proto::ErrorCode::AuthRejected);

    const std::string link_dir = td.path() + "/sym-dir";
    DAEMON_CHECK(::symlink(td.path().c_str(), link_dir.c_str()) == 0);
    DAEMON_CHECK_EQ(srv.listen(link_dir + "/daemon.sock").code(), proto::ErrorCode::AuthRejected);

    // Valid 0700 dir + 0600 socket + UID mismatch disconnect.
    const std::string sock = td.path() + "/rt/daemon.sock";
    srv.setPeerUidVerifierForTest([](int) { return false; });
    DAEMON_CHECK(srv.listen(sock).ok());
    struct stat dir_st {}, sock_st {};
    DAEMON_CHECK(::lstat((td.path() + "/rt").c_str(), &dir_st) == 0 &&
                 (dir_st.st_mode & 0777) == 0700);
    DAEMON_CHECK(::lstat(sock.c_str(), &sock_st) == 0 && (sock_st.st_mode & 0777) == 0600);

    LocalIpcTestClient bad_cli;
    DAEMON_CHECK(bad_cli.connectTo(sock));
    srv.acceptPending();
    DAEMON_CHECK_EQ(srv.clientCount(), 0u);
    DAEMON_CHECK(bad_cli.isPeerClosed(300));
    bool saw_uid_log = false;
    for (const auto &l : logs) {
        if (l.find("UNSOUND_CONDITION") != std::string::npos &&
            l.find("ipc_uid_mismatch") != std::string::npos) {
            saw_uid_log = true;
        }
    }
    DAEMON_CHECK(saw_uid_log);
    srv.close();

    // Detach preserves PTY + history; Terminate kills PTY and deletes regular history file only.
    const std::string hist = td.path() + "/" + std::string(kTestPaneUuid1) + ".history";
    const std::string hist_lock = hist + ".LOCK";
    DAEMON_CHECK(writeFileWithMode(hist, "echo hi\n", 0600));
    DAEMON_CHECK(writeFileWithMode(hist_lock, "1", 0600));

    DaemonServerOptions dopts;
    dopts.paths.socket_path = sock;
    dopts.paths.paired_devices_path = td.path() + "/paired.json";
    dopts.paths.relay_env_path = td.path() + "/no-relay.env";
    dopts.paths.host_key_path = td.path() + "/host.key";
    DaemonServer server(std::move(dopts));
    DAEMON_CHECK(server.start().ok());

    LocalIpcTestClient cli;
    DAEMON_CHECK(cli.connectTo(sock));
    server.runOnce(10);
    DAEMON_CHECK(cli.sendFrame(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {"/bin/sh", "-c", "sleep 5"},
        {}, td.path(), hist, 80, 24}));
    for (int i = 0; i < 10; ++i) server.runOnce(10);
    DAEMON_CHECK_EQ(server.sessionStore().paneCount(), 1u);

    DAEMON_CHECK(cli.sendFrame(proto::LocalDetachPaneFrame{std::string(kTestPaneUuid1)}));
    for (int i = 0; i < 5; ++i) server.runOnce(10);
    cli.disconnect();
    for (int i = 0; i < 5; ++i) server.runOnce(10);
    DAEMON_CHECK(server.sessionStore().findPane(kTestPaneUuid1) != nullptr);
    DAEMON_CHECK(server.sessionStore().findPane(kTestPaneUuid1)->isAlive());
    DAEMON_CHECK(std::filesystem::exists(hist));

    // Reconnect and send explicit LOCAL_TERMINATE_PANE.
    DAEMON_CHECK(cli.connectTo(sock));
    server.runOnce(10);
    DAEMON_CHECK(cli.sendFrame(proto::LocalTerminatePaneFrame{std::string(kTestPaneUuid1), 15}));
    for (int i = 0; i < 10; ++i) server.runOnce(10);
    DAEMON_CHECK_EQ(server.sessionStore().paneCount(), 0u);
    DAEMON_CHECK(!std::filesystem::exists(hist));
    DAEMON_CHECK(!std::filesystem::exists(hist_lock));

    // History guard refuses traversal ".." and wrong basename.
    DAEMON_CHECK(!isSafeHistoryPathForPane(td.path() + "/../" + std::string(kTestPaneUuid1) + ".history",
                                           kTestPaneUuid1));
    DAEMON_CHECK(!isSafeHistoryPathForPane(td.path() + "/wrong.history", kTestPaneUuid1));
    server.stop();
}

} // namespace

int main() {
    if (sodium_init() < 0) return 2;
    testPtyHostSafeExecAndDelayedReap();
    testWindowsSeamsOsAgnostic();
    testAuthoritativeVtCallbacksOsc133AndWorkspaceOrder();
    testPairedDevicesAndRelayEnvReadOnlyGuards();
    testLocalIpcPermsUidAuthAndHistoryLifecycle();
    testWsDecoderAndLocalIpcPipelinedBuffers();
    testNoiseIkMsg1ReplayDoesNotDispatch();
    testPaneNotificationsAndScrubbing();
    testOverlapRolloverAndHandoffLeaseLifecycle();
    testPtyFailureDedupRelayEnvAuditAndJsonUnicode();
    testInitialWorkspaceStatePushRegressions();
    testTabLayoutFgProcessAndAttachMeta();
    testResizeReplayEnvAndWindowScope();
    testDirectListenerSecurityAndRoundTrip();
    testRemotePaneManageGuardsAndHeadlessSpawn();
    testDaemonAutostartRenderersAndLifecycle();
    testSleepWakeReconnectAndMultiEpochJump();
    testRemoteTransportMuxPriorityAndDedup();
    testLocalIpcServerWithMockBackend();
    testAutostartBackendInterface();
    testRemoteFileTransferPolicyAndManager();
    testRemoteFileTransferEncryptedDirectAndRelay();
    if (g_failures > 0) {
        std::cerr << "daemon_test: " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "daemon_test: PASS\n";
    return 0;
}
