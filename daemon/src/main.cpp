#include <atomic>
#include <csignal>
#include <iostream>
#include <string>
#include <string_view>

#include <sodium.h>

#include "ghostty_union_daemon/DaemonServer.h"

namespace {

std::atomic<bool> g_stop_requested{false};

void handleSignal(int /*signum*/) noexcept {
    g_stop_requested.store(true, std::memory_order_relaxed);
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
        << "  --version                Print daemon version\n"
        << "  --help                   Show this help message\n";
}

} // namespace

int main(int argc, char **argv) {
    ghostty_union::daemon::DaemonServerOptions opts;
    opts.auto_standby_on_start = true;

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
        } else if (arg == "--no-auto-standby") {
            opts.auto_standby_on_start = false;
        } else {
            std::cerr << "ghostty-uniond: unknown option: " << arg << '\n';
            return 2;
        }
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
