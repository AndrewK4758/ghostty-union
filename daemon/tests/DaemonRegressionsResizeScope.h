#pragma once

#include "DaemonRegressionsWorkspace.h"
#include "DaemonTestUtil.h"

#include <chrono>
#include <cstdlib>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "ghostty_union_daemon/DaemonLog.h"
#include "ghostty_union_daemon/DaemonServer.h"
#include "ghostty_union_daemon/DaemonSessionStore.h"
#include "ghostty_union_daemon/PtyHost.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::daemon::test {

inline void testNoOpResizeGuardAndHasResized() {
    MockPtyHost *raw_pty = nullptr;
    DaemonSessionStore store(nullptr, [&]() -> std::unique_ptr<IPtyHost> {
        auto m = std::make_unique<MockPtyHost>();
        raw_pty = m.get();
        return m;
    });
    DAEMON_CHECK(store.spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    auto *pane = store.findPane(kTestPaneUuid1);
    DAEMON_CHECK(pane != nullptr && raw_pty != nullptr);
    DAEMON_CHECK(!pane->hasResized());
    DAEMON_CHECK(raw_pty->resize_history.empty());

    // Invalid dimensions fail closed without mutating hasResized or PTY.
    DAEMON_CHECK(!pane->resizeAuthoritative(0, 24).ok());
    DAEMON_CHECK(!pane->resizeAuthoritative(80, 0).ok());
    DAEMON_CHECK(!pane->hasResized());
    DAEMON_CHECK(raw_pty->resize_history.empty());

    // Identical dimensions are a strict no-op (no TIOCSWINSZ / SIGWINCH, hasResized stays false).
    DAEMON_CHECK(pane->resizeAuthoritative(80, 24).ok());
    DAEMON_CHECK(!pane->hasResized());
    DAEMON_CHECK(raw_pty->resize_history.empty());

    auto same_lease = store.handleLeaseAcquire(
        proto::LeaseAcquireFrame{std::string(kTestPaneUuid1), 1, 80, 24, false},
        proto::LeaseHolder::Desktop, kReservedDesktopDeviceId);
    DAEMON_CHECK(same_lease.direct_replies.empty());
    DAEMON_CHECK(!pane->hasResized());
    DAEMON_CHECK(raw_pty->resize_history.empty());

    // Genuine dimension change fires pty_->resize once and sets hasResized() = true.
    DAEMON_CHECK(pane->resizeAuthoritative(100, 32).ok());
    DAEMON_CHECK(pane->hasResized());
    DAEMON_CHECK_EQ(pane->cols(), 100);
    DAEMON_CHECK_EQ(pane->rows(), 32);
    DAEMON_CHECK_EQ(raw_pty->resize_history.size(), 1u);
    DAEMON_CHECK(raw_pty->resize_history[0].first == 100 &&
                 raw_pty->resize_history[0].second == 32);

    // Repeating the new dimensions is also a no-op.
    DAEMON_CHECK(pane->resizeAuthoritative(100, 32).ok());
    DAEMON_CHECK_EQ(raw_pty->resize_history.size(), 1u);
}

inline void testPostResizeAttachSendsSnapshotAndTelemetry() {
    std::vector<std::string> logs;
    DaemonLogger logger([&](std::string_view line) { logs.emplace_back(line); });
    MockPtyHost *raw_pty = nullptr;
    DaemonSessionStore store(&logger, [&]() -> std::unique_ptr<IPtyHost> {
        auto m = std::make_unique<MockPtyHost>();
        raw_pty = m.get();
        return m;
    });

    DAEMON_CHECK(store.spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    auto *pane = store.findPane(kTestPaneUuid1);
    DAEMON_CHECK(pane != nullptr && raw_pty != nullptr);

    raw_pty->pushOutput("BEFORE_RESIZE_LINE\r\n");
    (void)store.pollAllPtys();
    const uint64_t seq1 = pane->latestSeq();
    DAEMON_CHECK_EQ(seq1, 1u);

    // Pre-resize fresh attach (last_seen_seq=0) still uses delta_replay.
    logs.clear();
    auto pre = store.handlePaneAttach(
        proto::PaneAttachFrame{std::string(kTestPaneUuid1), 0, GHOSTTY_VT_VERSION,
                               proto::kCodecBitRaw, std::string(kTestClientInst1), false, 0},
        kReservedDesktopDeviceId, true);
    bool pre_delta = false, pre_snap = false;
    for (const auto &f : pre.direct_replies) {
        if (std::holds_alternative<proto::PaneDeltaFrame>(f)) pre_delta = true;
        if (std::holds_alternative<proto::PaneSnapshotBeginFrame>(f)) pre_snap = true;
    }
    DAEMON_CHECK(pre_delta && !pre_snap);
    bool saw_delta_log = false;
    for (const auto &l : logs) saw_delta_log |= (l.find("delta_replay") != std::string::npos);
    DAEMON_CHECK(saw_delta_log);

    // Resize pane to 40x24 and emit more output.
    DAEMON_CHECK(pane->resizeAuthoritative(40, 24).ok());
    DAEMON_CHECK(pane->hasResized());
    raw_pty->pushOutput("AFTER_RESIZE_LINE\r\n");
    (void)store.pollAllPtys();
    DAEMON_CHECK_EQ(pane->latestSeq(), 2u);

    // Post-resize fresh attach (last_seen_seq=0) MUST return PaneSnapshotBegin (GhosttySnapshot),
    // zero PaneDelta frames, and accurate "snapshot_binary" telemetry (never "delta_replay").
    logs.clear();
    auto post_bin = store.handlePaneAttach(
        proto::PaneAttachFrame{std::string(kTestPaneUuid1), 0, GHOSTTY_VT_VERSION,
                               proto::kCodecBitRaw, std::string(kTestClientInst1), false, 0},
        kReservedDesktopDeviceId, true);
    bool bin_begin = false, bin_end = false, bin_delta = false;
    for (const auto &f : post_bin.direct_replies) {
        if (const auto *b = std::get_if<proto::PaneSnapshotBeginFrame>(&f)) {
            bin_begin = (b->format == proto::SnapshotFormat::GhosttySnapshot);
        } else if (std::holds_alternative<proto::PaneSnapshotEndFrame>(f)) {
            bin_end = true;
        } else if (std::holds_alternative<proto::PaneDeltaFrame>(f)) {
            bin_delta = true;
        }
    }
    DAEMON_CHECK(bin_begin && bin_end && !bin_delta);
    bool saw_bin_log = false, saw_bad_delta_log = false;
    for (const auto &l : logs) {
        saw_bin_log |= (l.find("snapshot_binary") != std::string::npos);
        saw_bad_delta_log |= (l.find("delta_replay") != std::string::npos);
    }
    DAEMON_CHECK(saw_bin_log && !saw_bad_delta_log);

    // Post-resize fresh attach with version skew / force_formatter emits "formatter_fallback".
    logs.clear();
    auto post_fmt = store.handlePaneAttach(
        proto::PaneAttachFrame{std::string(kTestPaneUuid1), 0, "0.9.0",
                               proto::kCodecBitRaw, std::string(kTestClientInst2), false, 0},
        "mob-1", false);
    bool fmt_begin = false, fmt_delta = false;
    for (const auto &f : post_fmt.direct_replies) {
        if (const auto *b = std::get_if<proto::PaneSnapshotBeginFrame>(&f)) {
            fmt_begin = (b->format == proto::SnapshotFormat::FormatterVt);
        } else if (std::holds_alternative<proto::PaneDeltaFrame>(f)) {
            fmt_delta = true;
        }
    }
    DAEMON_CHECK(fmt_begin && !fmt_delta);
    bool saw_fmt_log = false;
    for (const auto &l : logs) {
        saw_fmt_log |= (l.find("formatter_fallback") != std::string::npos);
        DAEMON_CHECK(l.find("delta_replay") == std::string::npos);
    }
    DAEMON_CHECK(saw_fmt_log);

    // Incremental reconnect (last_seen_seq > 0) after resize still delivers deltas cleanly.
    logs.clear();
    auto incr = store.handlePaneAttach(
        proto::PaneAttachFrame{std::string(kTestPaneUuid1), seq1, GHOSTTY_VT_VERSION,
                               proto::kCodecBitRaw, std::string(kTestClientInst1), false, 0},
        kReservedDesktopDeviceId, true);
    bool saw_incr_delta = false;
    for (const auto &f : incr.direct_replies) {
        if (const auto *d = std::get_if<proto::PaneDeltaFrame>(&f)) {
            const std::string s(d->data.begin(), d->data.end());
            saw_incr_delta |= (s.find("AFTER_RESIZE_LINE") != std::string::npos);
        }
    }
    DAEMON_CHECK(saw_incr_delta);
}

inline void testPosixPtySpawnStripsInheritedLinesAndColumns() {
#ifndef _WIN32
    struct EnvRestore {
        std::optional<std::string> old_lines;
        std::optional<std::string> old_cols;
        EnvRestore() {
            if (const char *v = std::getenv("LINES")) old_lines = v;
            if (const char *v = std::getenv("COLUMNS")) old_cols = v;
        }
        ~EnvRestore() {
            if (old_lines) ::setenv("LINES", old_lines->c_str(), 1);
            else ::unsetenv("LINES");
            if (old_cols) ::setenv("COLUMNS", old_cols->c_str(), 1);
            else ::unsetenv("COLUMNS");
        }
    } guard;

    ::setenv("LINES", "99", 1);
    ::setenv("COLUMNS", "222", 1);

    auto run_env_probe = [](std::vector<std::pair<std::string, std::string>> extra_env) {
        auto pty = createPlatformPtyHost();
        PtyLaunchSpec spec;
        spec.program = "/bin/sh";
        spec.argv = {"/bin/sh", "-c",
                     "printf 'L=<%s> C=<%s> M=<%s>\\n' \"$LINES\" \"$COLUMNS\" \"$GU_MARK\""};
        spec.env = std::move(extra_env);
        spec.cols = 80;
        spec.rows = 24;
        DAEMON_CHECK(pty->spawn(spec).ok());
        std::string out;
        for (int i = 0; i < 60; ++i) {
            uint8_t buf[512];
            const auto r = pty->readNonBlocking(buf, sizeof(buf));
            if (r.bytes_read > 0) out.append(reinterpret_cast<char *>(buf), r.bytes_read);
            if (pty->pollExit().exited) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        return out;
    };

    const std::string stripped = run_env_probe({{"GU_MARK", "kept"}});
    DAEMON_CHECK(stripped.find("L=<> C=<> M=<kept>") != std::string::npos);

    const std::string explicit_ov =
        run_env_probe({{"LINES", "55"}, {"COLUMNS", "111"}, {"GU_MARK", "ov"}});
    DAEMON_CHECK(explicit_ov.find("L=<55> C=<111> M=<ov>") != std::string::npos);
#endif
}

inline void testWindowScopedMobileVisibilityAndRemoteIsolation() {
    constexpr std::string_view kPaneC = "11111111-2222-4333-8444-555555555553";
    auto is_scope_err = [](const SessionActionResult &r) {
        if (r.direct_replies.size() != 1u) return false;
        const auto *e = std::get_if<proto::ErrorFrame>(&r.direct_replies[0]);
        return e != nullptr && e->code == proto::ErrorCode::InvalidArgument &&
               e->reason == "pane_not_in_handoff_scope";
    };

    // 1. Standalone unscoped store (!has_scoped_layout_) remains backward-compatible.
    std::vector<MockPtyHost *> mocks;
    DaemonSessionStore store(nullptr, [&]() -> std::unique_ptr<IPtyHost> {
        auto m = std::make_unique<MockPtyHost>();
        mocks.push_back(m.get());
        return m;
    });
    DAEMON_CHECK(store.spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    DAEMON_CHECK(store.spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid2), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    DAEMON_CHECK(store.isPaneRemoteVisible(kTestPaneUuid1));
    DAEMON_CHECK(store.isPaneRemoteVisible(kTestPaneUuid2));
    DAEMON_CHECK_EQ(store.buildRemoteWorkspaceState().panes.size(), 2u);

    // 2. Scope Window A (paneA) using default tab metadata -> paneB excluded from remote view.
    proto::LocalWorkspaceLayoutFrame win_a{{
        proto::TabLayoutEntry{std::string(proto::kDefaultTabId),
                              std::string(proto::kDefaultTabTitle), 0u,
                              {std::string(kTestPaneUuid1)}},
    }};
    auto scoped_local = store.applyLocalWorkspaceLayout(win_a);
    DAEMON_CHECK(scoped_local.has_value() && scoped_local->panes.size() == 2u);
    DAEMON_CHECK(store.isPaneRemoteVisible(kTestPaneUuid1));
    DAEMON_CHECK(!store.isPaneRemoteVisible(kTestPaneUuid2));
    const auto scoped_remote = store.buildRemoteWorkspaceState();
    DAEMON_CHECK_EQ(scoped_remote.panes.size(), 1u);
    DAEMON_CHECK_EQ(scoped_remote.panes[0].pane_id, std::string(kTestPaneUuid1));
    DAEMON_CHECK_EQ(store.buildWorkspaceState().panes.size(), 2u);

    // Remote attach/input/lease on out-of-scope paneB fail closed with pane_not_in_handoff_scope.
    DAEMON_CHECK(is_scope_err(store.handlePaneAttach(
        proto::PaneAttachFrame{std::string(kTestPaneUuid2), 0, GHOSTTY_VT_VERSION,
                               proto::kCodecBitRaw, std::string(kTestClientInst1), false, 0},
        "mob-scope", false)));
    DAEMON_CHECK(is_scope_err(store.handlePaneInput(
        proto::PaneInputFrame{std::string(kTestPaneUuid2), std::string(kTestClientInst1),
                              1, {'x'}},
        proto::LeaseHolder::Mobile, "mob-scope")));
    DAEMON_CHECK(is_scope_err(store.handleLeaseAcquire(
        proto::LeaseAcquireFrame{std::string(kTestPaneUuid2), 1, 60, 24, true},
        proto::LeaseHolder::Mobile, "mob-scope")));
    DAEMON_CHECK(mocks[1]->written_bytes.empty() && mocks[1]->resize_history.empty());
    // Local desktop IPC attach/input on paneB continues working normally.
    auto loc_att = store.handlePaneAttach(
        proto::PaneAttachFrame{std::string(kTestPaneUuid2), 0, GHOSTTY_VT_VERSION,
                               proto::kCodecBitRaw, std::string(kTestClientInst2), false, 0},
        kReservedDesktopDeviceId, true);
    DAEMON_CHECK(!loc_att.direct_replies.empty() &&
                 !std::holds_alternative<proto::ErrorFrame>(loc_att.direct_replies[0]));

    // Terminating paneA empties pane_tabs_ without reverting has_scoped_layout_ -> 0 remote panes!
    DAEMON_CHECK(store.terminatePane(
        proto::LocalTerminatePaneFrame{std::string(kTestPaneUuid1), 15}).direct_replies.empty());
    DAEMON_CHECK(store.buildRemoteWorkspaceState().panes.empty());
    DAEMON_CHECK_EQ(store.buildWorkspaceState().panes.size(), 1u);
    DAEMON_CHECK_EQ(store.buildWorkspaceState().panes[0].pane_id, std::string(kTestPaneUuid2));
    DAEMON_CHECK(!store.isPaneRemoteVisible(kTestPaneUuid2));
    DAEMON_CHECK(is_scope_err(store.handleLeaseAcquire(
        proto::LeaseAcquireFrame{std::string(kTestPaneUuid2), 1, 60, 24, true},
        proto::LeaseHolder::Mobile, "mob-scope")));

    // 3. Full DaemonServer + RelayBridge end-to-end window-scope isolation.
    WorkspaceDaemonFixture fx("gu-scope-srv", 'a', "dev-scope");
    MockPtyHost *pty_a = nullptr;
    MockPtyHost *pty_b = nullptr;
    DAEMON_CHECK(fx.server->sessionStore().spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    pty_a = fx.raw_pty;
    DAEMON_CHECK(fx.server->sessionStore().spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid2), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    pty_b = fx.raw_pty;
    DAEMON_CHECK(pty_a != nullptr && pty_b != nullptr);
    DAEMON_CHECK(fx.server->sessionStore().applyLocalWorkspaceLayout(win_a).has_value());
    DAEMON_CHECK(fx.server->relayBridge()->startHandoff().ok());

    auto ws = fx.sockets[0];
    proto::NoisePeerSession mob(proto::NoiseRole::Initiator, fx.mob_kp, {fx.host_kp.public_key});
    completeIkHandshake(*fx.server, *ws, mob, fx.host_kp.public_key);
    injectEncrypted(*ws, mob, proto::PingFrame{11});
    fx.server->runOnce(0);
    auto init_frames = decryptOutboundFrames(*ws, mob);
    DAEMON_CHECK_EQ(init_frames.size(), 2u);
    if (!init_frames.empty()) {
        const auto *w = std::get_if<proto::WorkspaceStateFrame>(&init_frames[0]);
        DAEMON_CHECK(w != nullptr && w->panes.size() == 1u &&
                     w->panes[0].pane_id == std::string(kTestPaneUuid1));
    }

    // Out-of-scope title/fg_process mutation & Window B spawn never leak paneB or paneC to mobile.
    LocalIpcTestClient loc;
    DAEMON_CHECK(loc.connectTo(fx.server->socketPath()));
    fx.server->runOnce(10);
    pty_b->fg_process = "secret-editor";
    pty_b->pushOutput("\x1b]0;WindowBTitle\x07");
    fx.server->runOnce(0);
    DAEMON_CHECK(decryptOutboundFrames(*ws, mob).empty());

    DAEMON_CHECK(loc.sendFrame(proto::LocalSpawnPaneFrame{
        std::string(kPaneC), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}));
    for (int i = 0; i < 5; ++i) fx.server->runOnce(10);
    for (const auto &f : decryptOutboundFrames(*ws, mob)) {
        if (const auto *w = std::get_if<proto::WorkspaceStateFrame>(&f)) {
            DAEMON_CHECK_EQ(w->panes.size(), 1u);
            DAEMON_CHECK_EQ(w->panes[0].pane_id, std::string(kTestPaneUuid1));
        } else if (const auto *ls = std::get_if<proto::LeaseStateFrame>(&f)) {
            DAEMON_CHECK_EQ(ls->pane_id, std::string(kTestPaneUuid1));
        }
    }

    // Rejected remote PaneAttach/LeaseAcquire/PaneInput on paneB must fail closed and NOT leak deltas.
    injectEncrypted(*ws, mob, proto::PaneAttachFrame{
        std::string(kTestPaneUuid2), 0, GHOSTTY_VT_VERSION, proto::kCodecBitRaw,
        std::string(kTestClientInst1), false, 0});
    injectEncrypted(*ws, mob, proto::LeaseAcquireFrame{std::string(kTestPaneUuid2), 1, 60, 24, true});
    injectEncrypted(*ws, mob, proto::PaneInputFrame{
        std::string(kTestPaneUuid2), std::string(kTestClientInst1), 1, {'z'}});
    fx.server->runOnce(0);
    auto rej = decryptOutboundFrames(*ws, mob);
    DAEMON_CHECK_EQ(rej.size(), 3u);
    for (const auto &f : rej) {
        const auto *e = std::get_if<proto::ErrorFrame>(&f);
        DAEMON_CHECK(e != nullptr && e->code == proto::ErrorCode::InvalidArgument &&
                     e->reason == "pane_not_in_handoff_scope");
    }
    pty_b->pushOutput("PRIVATE_WINDOW_B_DATA\r\n");
    fx.server->runOnce(0);
    DAEMON_CHECK(decryptOutboundFrames(*ws, mob).empty());

    // Terminating paneA over local IPC broadcasts 0-pane WorkspaceState to mobile.
    DAEMON_CHECK(loc.sendFrame(proto::LocalTerminatePaneFrame{std::string(kTestPaneUuid1), 15}));
    for (int i = 0; i < 5; ++i) fx.server->runOnce(10);
    bool saw_empty_remote_ws = false;
    for (const auto &f : decryptOutboundFrames(*ws, mob)) {
        if (const auto *w = std::get_if<proto::WorkspaceStateFrame>(&f)) {
            saw_empty_remote_ws |= w->panes.empty();
        }
    }
    DAEMON_CHECK(saw_empty_remote_ws);
}

inline void testResizeReplayEnvAndWindowScope() {
    testNoOpResizeGuardAndHasResized();
    testPostResizeAttachSendsSnapshotAndTelemetry();
    testPosixPtySpawnStripsInheritedLinesAndColumns();
    testWindowScopedMobileVisibilityAndRemoteIsolation();
}

} // namespace ghostty_union::daemon::test
