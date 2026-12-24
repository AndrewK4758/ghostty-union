#include "relay_log.h"
#include "relay_server.h"
#include "relay_types.h"

#include <csignal>
#include <cstdlib>
#include <limits>
#include <sodium.h>
#include <string>

namespace {

ghostty_union::relay::RelayServer* g_server = nullptr;

void handleStopSignal(int) noexcept {
    if (g_server != nullptr) {
        g_server->requestStop();
    }
}

bool isAsciiDigits(const char* raw) noexcept {
    if (raw == nullptr || raw[0] == '\0') return false;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(raw); *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') return false;
    }
    return true;
}

bool parsePort(const char* raw, uint16_t& out) noexcept {
    if (raw == nullptr || raw[0] == '\0') {
        out = ghostty_union::relay::kDefaultPort;
        return true;
    }
    if (!isAsciiDigits(raw)) return false;
    char* end = nullptr;
    const unsigned long val = std::strtoul(raw, &end, 10);
    if (end == raw || *end != '\0' || val == 0 || val > 65535) {
        return false;
    }
    out = static_cast<uint16_t>(val);
    return true;
}

bool parseIdleSeconds(const char* raw, int64_t& out) noexcept {
    using namespace ghostty_union::relay;
    if (raw == nullptr || raw[0] == '\0') {
        out = kDefaultIdleUnmatchedSeconds;
        return true;
    }
    if (!isAsciiDigits(raw)) return false;
    char* end = nullptr;
    const long long val = std::strtoll(raw, &end, 10);
    if (end == raw || *end != '\0' || val < kMinIdleUnmatchedSeconds || val > kMaxIdleUnmatchedSeconds) {
        return false;
    }
    out = static_cast<int64_t>(val);
    return true;
}

} // namespace

int main() {
    using namespace ghostty_union::relay;
    RelayLogger logger;
    if (sodium_init() < 0) {
        logger.emit("relay.start_failed", "UNSOUND_CONDITION", "sodium_init_failed");
        return 1;
    }
    std::signal(SIGPIPE, SIG_IGN);

    const char* raw_key = std::getenv("RELAY_ADMISSION_KEY");
    if (raw_key == nullptr || !isLowerHex(raw_key, kAdmissionKeyHexLen)) {
        logger.emit("relay.start_failed", "UNSOUND_CONDITION", "invalid_admission_key_env");
        return 1;
    }

    RelayConfig cfg;
    cfg.bind_host = "0.0.0.0";
    cfg.admission_key = raw_key;
    if (!parsePort(std::getenv("PORT"), cfg.port)) {
        wipeString(cfg.admission_key);
        logger.emit("relay.start_failed", "UNSOUND_CONDITION", "invalid_port_env");
        return 1;
    }
    if (!parseIdleSeconds(std::getenv("RELAY_IDLE_UNMATCHED_SECONDS"), cfg.idle_unmatched_seconds)) {
        wipeString(cfg.admission_key);
        logger.emit("relay.start_failed", "UNSOUND_CONDITION", "invalid_idle_timeout_env");
        return 1;
    }

    RelayServer server(std::move(cfg));
    g_server = &server;
    std::signal(SIGTERM, handleStopSignal);
    std::signal(SIGINT, handleStopSignal);

    if (!server.start()) {
        g_server = nullptr;
        return 1;
    }
    server.run();
    g_server = nullptr;
    return 0;
}
