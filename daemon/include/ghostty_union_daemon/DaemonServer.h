#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#include "ghostty_union_daemon/DaemonLog.h"
#include "ghostty_union_daemon/DaemonPaths.h"
#include "ghostty_union_daemon/DaemonSessionStore.h"
#include "ghostty_union_daemon/DirectListener.h"
#include "ghostty_union_daemon/LocalIpcServer.h"
#include "ghostty_union_daemon/PairedDevicesStore.h"
#include "ghostty_union_daemon/PtyHost.h"
#include "ghostty_union_daemon/RelayBridge.h"
#include "ghostty_union_daemon/RemoteFileTransfer.h"
#include "ghostty_union_daemon/RemoteTransportMux.h"
#include "ghostty_union_proto/Error.h"

namespace ghostty_union::daemon {

struct DaemonServerOptions {
    DaemonPathOverrides paths;
    uint32_t idle_timeout_minutes{kDefaultIdleTimeoutMinutes};
    size_t ring_capacity_bytes{proto::kDefaultSeqRingCapacityBytes};
    bool allow_loopback_ws{false};
    bool auto_standby_on_start{false};
    bool allow_remote_pane_manage{true};
    bool allow_remote_file_open{false};
    std::string direct_listen;
    PtyHostFactory pty_factory;
    WsConnectionFactory ws_factory;
    UtcClockFn clock_fn;
    SteadyClockFn steady_clock_fn;
    LogSink log_sink;
};

class DaemonServer {
public:
    explicit DaemonServer(DaemonServerOptions opts = {});
    ~DaemonServer();

    DaemonServer(const DaemonServer &) = delete;
    DaemonServer &operator=(const DaemonServer &) = delete;

    proto::Result<void> start();
    void runOnce(int poll_timeout_ms = 50);
    void run(std::atomic<bool> &stop_flag);
    void notifySystemWake();
    void stop() noexcept;

    [[nodiscard]] const std::string &socketPath() const noexcept { return ipc_.socketPath(); }
    [[nodiscard]] DaemonSessionStore &sessionStore() noexcept { return sessions_; }
    [[nodiscard]] LocalIpcServer &ipcServer() noexcept { return ipc_; }
    [[nodiscard]] RelayBridge *relayBridge() noexcept { return relay_.get(); }
    [[nodiscard]] DirectListener *directListener() noexcept { return direct_.get(); }
    [[nodiscard]] const DaemonLogger &logger() const noexcept { return logger_; }

private:
    void handleLocalFrame(uint64_t client_id, const proto::FrameVariant &frame);
    void handleRemoteFrame(const std::string &device_id, const proto::FrameVariant &frame);
    void handlePairControl(uint64_t client_id, const proto::LocalPairControlFrame &req);
    void applyActionResult(uint64_t local_client_id,
                           const std::string &remote_device_id,
                           const SessionActionResult &res);
    void broadcastFrameToPeers(const proto::FrameVariant &frame);
    bool sendFrameToRemoteDevice(std::string_view device_id, const proto::FrameVariant &frame);
    [[nodiscard]] int64_t nowUtcSeconds() const noexcept;
    void fanOutPtyOutputs();
    void reloadPairedDevicesFromDisk();
    void reloadRelayEnvFromDisk();

    DaemonServerOptions opts_;
    DaemonLogger logger_;
    DaemonSessionStore sessions_;
    LocalIpcServer ipc_;
    std::unique_ptr<RelayBridge> relay_;
    std::unique_ptr<DirectListener> direct_;
    RemoteTransportMux remote_mux_;
    RemoteFileTransferManager file_transfers_;

    std::string paired_devices_path_;
    std::string relay_env_path_;
    std::string host_key_path_;
    std::string direct_listen_addr_;
    bool allow_remote_pane_manage_{true};
    bool allow_remote_file_open_{false};
    uint64_t manual_stop_client_id_{0};
    bool started_{false};
};

} // namespace ghostty_union::daemon
