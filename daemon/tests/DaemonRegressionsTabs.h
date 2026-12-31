#pragma once

#include "DaemonRegressionsWorkspace.h"
#include "DaemonTestUtil.h"

#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "ghostty_union_daemon/DaemonServer.h"
#include "ghostty_union_daemon/DaemonSessionStore.h"
#include "ghostty_union_daemon/PtyHost.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::daemon::test {

inline void testPosixForegroundProcessName() {
    auto unspawned = createPlatformPtyHost();
    DAEMON_CHECK(unspawned->foregroundProcessName().empty());

    auto live = createPlatformPtyHost();
    PtyLaunchSpec spec;
    spec.program = "/bin/sh";
    spec.argv = {"/bin/sh", "-c", "exec sleep 1"};
    spec.cols = 80;
    spec.rows = 24;
    DAEMON_CHECK(live->spawn(spec).ok());

    bool saw_sleep = false;
    for (int i = 0; i < 60; ++i) {
        if (live->foregroundProcessName() == "sleep") {
            saw_sleep = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    DAEMON_CHECK(saw_sleep);

    live->terminate(15);
    for (int i = 0; i < 60 && !live->pollExit().exited; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    DAEMON_CHECK(live->pollExit().exited);
    DAEMON_CHECK(live->foregroundProcessName().empty());
}

inline void testTabLayoutStoreDefaultsChangeOnlyAndCleanup() {
    std::vector<MockPtyHost *> mocks;
    DaemonSessionStore store(nullptr, [&]() -> std::unique_ptr<IPtyHost> {
        auto m = std::make_unique<MockPtyHost>();
        mocks.push_back(m.get());
        return m;
    });

    constexpr std::string_view kUnknownUuid = "99999999-2222-4333-8444-555555555559";
    DAEMON_CHECK(store.spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    DAEMON_CHECK(store.spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid2), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());

    // Unassigned panes default to tab_id="default", tab_title="Terminal", tab_index=0.
    const auto initial_ws = store.buildWorkspaceState();
    DAEMON_CHECK_EQ(initial_ws.panes.size(), 2u);
    for (const auto &p : initial_ws.panes) {
        DAEMON_CHECK_EQ(p.tab_id, std::string(proto::kDefaultTabId));
        DAEMON_CHECK_EQ(p.tab_title, std::string(proto::kDefaultTabTitle));
        DAEMON_CHECK_EQ(p.tab_index, 0u);
    }

    // Apply layout assigning pane 2 to tab_index 0 and ignoring unknown UUID; pane 1 stays default.
    proto::LocalWorkspaceLayoutFrame lay1{{
        proto::TabLayoutEntry{"tab-alpha", "Build", 0u,
                              {std::string(kTestPaneUuid2), std::string(kUnknownUuid)}},
    }};
    auto ws1 = store.applyLocalWorkspaceLayout(lay1);
    DAEMON_CHECK(ws1.has_value());
    if (ws1) {
        DAEMON_CHECK_EQ(ws1->panes.size(), 2u);
        DAEMON_CHECK_EQ(ws1->panes[0].pane_id, std::string(kTestPaneUuid2));
        DAEMON_CHECK_EQ(ws1->panes[0].tab_id, "tab-alpha");
        DAEMON_CHECK_EQ(ws1->panes[0].tab_title, "Build");
        DAEMON_CHECK_EQ(ws1->panes[0].tab_index, 0u);
        DAEMON_CHECK_EQ(ws1->panes[1].pane_id, std::string(kTestPaneUuid1));
        DAEMON_CHECK_EQ(ws1->panes[1].tab_id, "default");
        DAEMON_CHECK_EQ(ws1->panes[1].tab_title, "Terminal");
        DAEMON_CHECK_EQ(ws1->panes[1].tab_index, 0u);
    }

    // Identical layout does not trigger a redundant broadcast.
    DAEMON_CHECK(!store.applyLocalWorkspaceLayout(lay1).has_value());

    // Renaming tab_title triggers a change; repeating the same rename does not.
    lay1.tabs[0].tab_title = "Deploy";
    auto ws2 = store.applyLocalWorkspaceLayout(lay1);
    DAEMON_CHECK(ws2.has_value() && ws2->panes[0].tab_title == "Deploy");
    DAEMON_CHECK(!store.applyLocalWorkspaceLayout(lay1).has_value());

    // Terminating pane 2 prunes its tab metadata; respawning it starts back at defaults.
    DAEMON_CHECK(store.terminatePane(
        proto::LocalTerminatePaneFrame{std::string(kTestPaneUuid2), 15}).direct_replies.empty());
    DAEMON_CHECK(store.spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid2), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    const auto after_respawn = store.buildWorkspaceState();
    bool checked_respawned = false;
    for (const auto &p : after_respawn.panes) {
        if (p.pane_id == kTestPaneUuid2) {
            DAEMON_CHECK_EQ(p.tab_id, "default");
            DAEMON_CHECK_EQ(p.tab_title, "Terminal");
            DAEMON_CHECK_EQ(p.tab_index, 0u);
            checked_respawned = true;
        }
    }
    DAEMON_CHECK(checked_respawned);
}

inline void testForegroundProcessTitleAndLayoutBroadcastOverIpcAndWan() {
    WorkspaceDaemonFixture fx("gu-fg-ws", 'a', "dev-fg");
    DAEMON_CHECK(fx.server->sessionStore().spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/tmp", {}, 80, 24}).ok());
    DAEMON_CHECK(fx.raw_pty != nullptr && fx.server->relayBridge()->startHandoff().ok());

    auto ws = fx.sockets[0];
    proto::NoisePeerSession mob(proto::NoiseRole::Initiator, fx.mob_kp, {fx.host_kp.public_key});
    completeIkHandshake(*fx.server, *ws, mob, fx.host_kp.public_key);
    injectEncrypted(*ws, mob, proto::PingFrame{7});
    fx.server->runOnce(0);
    auto init_frames = decryptOutboundFrames(*ws, mob);
    DAEMON_CHECK_EQ(init_frames.size(), 2u);

    LocalIpcTestClient local_cli;
    DAEMON_CHECK(local_cli.connectTo(fx.server->socketPath()));
    fx.server->runOnce(10);

    // Steady-state ticks emit zero WORKSPACE_STATE frames to mobile or local IPC.
    for (int i = 0; i < 5; ++i) fx.server->runOnce(0);
    DAEMON_CHECK(decryptOutboundFrames(*ws, mob).empty());
    DAEMON_CHECK(!local_cli.recvFrame(30).has_value());

    // Changing foreground_process emits 1 WORKSPACE_STATE to mobile + local and 1 LocalPaneMeta to local only.
    fx.raw_pty->fg_process = "nvim";
    fx.server->runOnce(0);
    auto mob_fg = decryptOutboundFrames(*ws, mob);
    DAEMON_CHECK_EQ(mob_fg.size(), 1u);
    if (!mob_fg.empty()) {
        const auto *w = std::get_if<proto::WorkspaceStateFrame>(&mob_fg[0]);
        DAEMON_CHECK(w != nullptr && w->panes.size() == 1u &&
                     w->panes[0].foreground_process == "nvim");
    }
    bool saw_local_meta = false, saw_local_ws = false;
    for (int i = 0; i < 2; ++i) {
        auto f = local_cli.recvFrame(200);
        DAEMON_CHECK(f.has_value());
        if (!f) break;
        if (const auto *m = std::get_if<proto::LocalPaneMetaFrame>(&*f)) {
            saw_local_meta = (m->foreground_process == "nvim");
        } else if (const auto *w = std::get_if<proto::WorkspaceStateFrame>(&*f)) {
            saw_local_ws = (!w->panes.empty() && w->panes[0].foreground_process == "nvim");
        }
    }
    DAEMON_CHECK(saw_local_meta && saw_local_ws);

    // Repeating ticks while foreground_process remains "nvim" emits zero frames.
    for (int i = 0; i < 5; ++i) fx.server->runOnce(0);
    DAEMON_CHECK(decryptOutboundFrames(*ws, mob).empty());
    DAEMON_CHECK(!local_cli.recvFrame(30).has_value());

    // Changing OSC 0 title broadcasts 1 WORKSPACE_STATE; repeated identical title broadcasts 0.
    fx.raw_pty->pushOutput("\x1b]0;EditorWindow\x07");
    fx.server->runOnce(0);
    auto mob_title = decryptOutboundFrames(*ws, mob);
    DAEMON_CHECK_EQ(mob_title.size(), 1u);
    if (!mob_title.empty()) {
        const auto *w = std::get_if<proto::WorkspaceStateFrame>(&mob_title[0]);
        DAEMON_CHECK(w != nullptr && w->panes[0].title == "EditorWindow");
    }
    auto loc_title = local_cli.recvFrame(200);
    DAEMON_CHECK(loc_title.has_value() &&
                 std::holds_alternative<proto::WorkspaceStateFrame>(*loc_title));

    fx.raw_pty->pushOutput("\x1b]0;EditorWindow\x07");
    fx.server->runOnce(0);
    DAEMON_CHECK(decryptOutboundFrames(*ws, mob).empty());
    DAEMON_CHECK(!local_cli.recvFrame(30).has_value());

    // LocalWorkspaceLayout (0x86) over Local IPC broadcasts once on change and 0 on repeat.
    proto::LocalWorkspaceLayoutFrame lay{{
        proto::TabLayoutEntry{"tab-code", "Code", 1u, {std::string(kTestPaneUuid1)}},
    }};
    DAEMON_CHECK(local_cli.sendFrame(lay));
    for (int i = 0; i < 5; ++i) fx.server->runOnce(10);
    auto mob_lay = decryptOutboundFrames(*ws, mob);
    DAEMON_CHECK_EQ(mob_lay.size(), 1u);
    if (!mob_lay.empty()) {
        const auto *w = std::get_if<proto::WorkspaceStateFrame>(&mob_lay[0]);
        DAEMON_CHECK(w != nullptr && w->panes[0].tab_id == "tab-code" &&
                     w->panes[0].tab_title == "Code" && w->panes[0].tab_index == 1u);
    }
    auto loc_lay = local_cli.recvFrame(200);
    DAEMON_CHECK(loc_lay.has_value() &&
                 std::holds_alternative<proto::WorkspaceStateFrame>(*loc_lay));

    // Duplicate 0x86 produces zero broadcasts.
    DAEMON_CHECK(local_cli.sendFrame(lay));
    for (int i = 0; i < 5; ++i) fx.server->runOnce(10);
    DAEMON_CHECK(decryptOutboundFrames(*ws, mob).empty());
    DAEMON_CHECK(!local_cli.recvFrame(30).has_value());
}

inline void testInitialAttachMetadataLocalOnly() {
    WorkspaceDaemonFixture fx("gu-att-meta", 'b', "dev-att");
    DAEMON_CHECK(fx.server->sessionStore().spawnPane(proto::LocalSpawnPaneFrame{
        std::string(kTestPaneUuid1), "/bin/sh", {}, {}, "/work/proj", {}, 80, 24}).ok());
    DAEMON_CHECK(fx.raw_pty != nullptr);
    fx.raw_pty->echo_off = false;
    fx.raw_pty->fg_cwd = "/work/proj";
    fx.raw_pty->fg_process = "zsh";
    fx.server->runOnce(0); // Sync last_meta_ so pane has no pending meta diff.

    // Fresh local IPC client attaches to existing pane -> immediately receives LocalPaneMetaFrame.
    LocalIpcTestClient cli;
    DAEMON_CHECK(cli.connectTo(fx.server->socketPath()));
    fx.server->runOnce(10);
    DAEMON_CHECK(cli.sendFrame(proto::PaneAttachFrame{
        std::string(kTestPaneUuid1), 0, GHOSTTY_VT_VERSION,
        proto::kCodecBitRaw | proto::kCodecBitZlib,
        std::string(kTestClientInst1), false, 0}));
    for (int i = 0; i < 5; ++i) fx.server->runOnce(10);

    bool saw_lease = false, saw_meta = false, saw_ack = false;
    for (int i = 0; i < 10; ++i) {
        auto f = cli.recvFrame(150);
        if (!f) break;
        if (std::holds_alternative<proto::LeaseStateFrame>(*f)) {
            saw_lease = true;
        } else if (const auto *m = std::get_if<proto::LocalPaneMetaFrame>(&*f)) {
            saw_meta = true;
            DAEMON_CHECK_EQ(m->pane_id, std::string(kTestPaneUuid1));
            DAEMON_CHECK(!m->echo_off_canonical);
            DAEMON_CHECK_EQ(m->foreground_cwd, "/work/proj");
            DAEMON_CHECK_EQ(m->foreground_process, "zsh");
            DAEMON_CHECK(!m->exited);
        } else if (std::holds_alternative<proto::InputAckFrame>(*f)) {
            saw_ack = true;
        }
    }
    DAEMON_CHECK(saw_lease && saw_meta && saw_ack);

    // Also verify echo_off=true is faithfully reflected on local attach.
    fx.raw_pty->echo_off = true;
    auto direct_local = fx.server->sessionStore().handlePaneAttach(
        proto::PaneAttachFrame{std::string(kTestPaneUuid1), 0, GHOSTTY_VT_VERSION,
                               proto::kCodecBitRaw, std::string(kTestClientInst1), false, 0},
        kReservedDesktopDeviceId, true);
    bool saw_echo_off_true = false;
    for (const auto &f : direct_local.direct_replies) {
        if (const auto *m = std::get_if<proto::LocalPaneMetaFrame>(&f)) {
            saw_echo_off_true = m->echo_off_canonical;
        }
    }
    DAEMON_CHECK(saw_echo_off_true);

    // Remote WAN attach MUST NEVER emit LocalPaneMetaFrame (0x81).
    auto direct_remote = fx.server->sessionStore().handlePaneAttach(
        proto::PaneAttachFrame{std::string(kTestPaneUuid1), 0, GHOSTTY_VT_VERSION,
                               proto::kCodecBitRaw, std::string(kTestClientInst2), false, 0},
        "dev-att", false);
    for (const auto &f : direct_remote.direct_replies) {
        DAEMON_CHECK(!std::holds_alternative<proto::LocalPaneMetaFrame>(f));
    }
}

inline void testTabLayoutFgProcessAndAttachMeta() {
    testPosixForegroundProcessName();
    testTabLayoutStoreDefaultsChangeOnlyAndCleanup();
    testForegroundProcessTitleAndLayoutBroadcastOverIpcAndWan();
    testInitialAttachMetadataLocalOnly();
}

} // namespace ghostty_union::daemon::test
