#include <atomic>
#include <csignal>
#include <iostream>
#include <string>
#include <string_view>

#include <sodium.h>

#include "ghostty_union_daemon/DaemonAutostart.h"
#include "ghostty_union_daemon/DaemonServer.h"

namespace {

std::atomic<bool> g_stop_requested{false};

void handleSignal(int /*signum*/) noexcept {
    g_stop_requested.store(true, std::memory_order_relaxed);
}

void printAutostartStatus(const ghostty_union::daemon::AutostartStatus &st) {
    std::cout << "status=" << (st.installed ? "installed" : "not_installed") << '\n'
              << "platform=" << ghostty_union::daemon::autostartPlatformName(st.platform) << '\n'
              << "path=" << st.artifact_path << '\n';
    if (!st.detail.empty()) {
        std::cout << "detail=" << st.detail << '\n';
    }
}

void printUsage() {
    std::cout
        << "Usage: ghostty-uniond [options]\n"
        << "  --socket <path>          Override Local IPC socket path\n"
        << "  --paired-devices <path>  Override read-only paired-devices.json path\n"
        << "  --relay-env <path>       Override read-only relay.env path\n"
        << "  --host-key <path>        Override daemon host identity key path\n"
        << "  --direct-listen <h:p>    Optional direct LAN/WireGuard Noise_IK bind address\n"
        << "  --no-auto-standby        Do not connect to relay standby on startup\n"
        << "  --install-autostart      Install native login autostart for ghostty-uniond\n"
        << "  --uninstall-autostart    Remove native login autostart for ghostty-uniond\n"
        << "  --autostart-status       Query native login autostart status\n"
        << "  --exec <path>            Override daemon binary path for --install-autostart\n"
        << "  --version                Print daemon version\n"
        << "  --help                   Show this help message\n";
}

} // namespace

int main(int argc, char **argv) {
    ghostty_union::daemon::DaemonServerOptions opts;
    opts.auto_standby_on_start = true;
    enum class AutostartAction { None, Install, Uninstall, Status };
    AutostartAction autostart_action = AutostartAction::None;
    std::string autostart_exec_override;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            printUsage();
            return 0;
        }
        if (arg == "--version" || arg == "-v") {
            std::cout << "ghostty-uniond " << GHOSTTY_UNION_DAEMON_VERSION << '\n';
            return 0;
        }
        if (arg == "--foreground") {
            continue;
        }
        if (arg == "--install-autostart") {
            autostart_action = AutostartAction::Install;
            continue;
        }
        if (arg == "--uninstall-autostart") {
            autostart_action = AutostartAction::Uninstall;
            continue;
        }
        if (arg == "--autostart-status") {
            autostart_action = AutostartAction::Status;
            continue;
        }
        auto needValue = [&](std::string &dst) -> bool {
            if (i + 1 >= argc) {
                std::cerr << "ghostty-uniond: missing value for " << arg << '\n';
                return false;
            }
            dst = argv[++i];
            return true;
        };
        if (arg == "--socket") {
            if (!needValue(opts.paths.socket_path)) return 2;
        } else if (arg == "--paired-devices") {
            if (!needValue(opts.paths.paired_devices_path)) return 2;
        } else if (arg == "--relay-env") {
            if (!needValue(opts.paths.relay_env_path)) return 2;
        } else if (arg == "--host-key") {
            if (!needValue(opts.paths.host_key_path)) return 2;
        } else if (arg == "--direct-listen") {
            if (!needValue(opts.direct_listen)) return 2;
        } else if (arg == "--exec") {
            if (!needValue(autostart_exec_override)) return 2;
        } else if (arg == "--no-auto-standby") {
            opts.auto_standby_on_start = false;
        } else {
            std::cerr << "ghostty-uniond: unknown option: " << arg << '\n';
            return 2;
        }
    }

    if (autostart_action != AutostartAction::None) {
        ghostty_union::daemon::AutostartOptions aopts;
        aopts.direct_listen = opts.direct_listen;
        if (!autostart_exec_override.empty()) {
            aopts.executable_path = autostart_exec_override;
        } else if (argc > 0 && argv[0] != nullptr) {
            if (auto resolved = ghostty_union::daemon::resolveCurrentExecutablePath(argv[0]);
                resolved.ok()) {
                aopts.executable_path = std::move(resolved.value());
            }
        }
        if (autostart_action == AutostartAction::Install) {
            auto r = ghostty_union::daemon::installDaemonAutostart(aopts);
            if (!r) {
                std::cerr << "ghostty-uniond: autostart install failed: "
                          << r.error().message << '\n';
                return 1;
            }
            printAutostartStatus(r.value());
            return 0;
        }
        if (autostart_action == AutostartAction::Uninstall) {
            auto r = ghostty_union::daemon::uninstallDaemonAutostart(aopts);
            if (!r) {
                std::cerr << "ghostty-uniond: autostart uninstall failed: "
                          << r.error().message << '\n';
                return 1;
            }
            printAutostartStatus(r.value());
            return 0;
        }
        auto r = ghostty_union::daemon::queryDaemonAutostartStatus(aopts);
        if (!r) {
            std::cerr << "ghostty-uniond: autostart status failed: "
                      << r.error().message << '\n';
            return 1;
        }
        printAutostartStatus(r.value());
        return 0;
    }

    if (sodium_init() < 0) {
        std::cerr << "ghostty-uniond: libsodium initialization failed\n";
        return 1;
    }

#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN);
#endif
    std::signal(SIGINT, handleSignal);
    std::signal(SIGTERM, handleSignal);

    ghostty_union::daemon::DaemonServer server(std::move(opts));
    auto start_res = server.start();
    if (!start_res) {
        std::cerr << "ghostty-uniond: startup failed: "
                  << start_res.error().message << '\n';
        return 1;
    }

    server.run(g_stop_requested);
    return 0;
}
