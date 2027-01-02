#include "ghostty_union_platform_fs/RelayEnvParser.h"
#include "ghostty_union_platform_fs/PrivateFileIo.h"

#include "ghostty_union_proto/PairingUri.h"

namespace ghostty_union::platform_fs {

proto::Result<std::optional<RelayEnvData>> loadRelayEnvStrict(
    std::string_view path,
    bool allow_loopback_ws,
    bool require_relay_url) {
    if (auto init = proto::ensureCryptoInit(); !init) return init.error();
    auto raw = readStrictPrivateFile(path, kMaxRelayEnvFileBytes, PrivateFileMode::Exact0600);
    if (!raw) return raw.error();
    if (!raw.value().has_value()) {
        return std::optional<RelayEnvData>{std::nullopt};
    }

    std::string text = std::move(*raw.value());
    std::string pref_url, fb_url, pref_key, fb_key;
    auto wipe_all = [&]() {
        proto::secureWipeString(text);
        proto::secureWipeString(pref_key);
        proto::secureWipeString(fb_key);
    };

    size_t pos = 0;
    while (pos <= text.size()) {
        const size_t nl = text.find('\n', pos);
        const std::string_view line = (nl == std::string::npos)
            ? std::string_view(text).substr(pos)
            : std::string_view(text).substr(pos, nl - pos);
        std::string trimmed = trimAscii(line);
        if (!trimmed.empty() && trimmed[0] != '#') {
            if (trimmed.starts_with("export ")) {
                trimmed = trimAscii(std::string_view(trimmed).substr(7));
            }
            const size_t eq = trimmed.find('=');
            if (eq != std::string::npos) {
                const std::string k = trimAscii(std::string_view(trimmed).substr(0, eq));
                std::string v = trimAscii(std::string_view(trimmed).substr(eq + 1));
                if (v.size() >= 2 &&
                    ((v.front() == '"' && v.back() == '"') ||
                     (v.front() == '\'' && v.back() == '\''))) {
                    v = v.substr(1, v.size() - 2);
                }
                if (k == "GHOSTTY_UNION_RELAY_URL") pref_url = std::move(v);
                else if (k == "RELAY_URL") fb_url = std::move(v);
                else if (k == "GHOSTTY_UNION_RELAY_ADMISSION_KEY") pref_key = std::move(v);
                else if (k == "RELAY_ADMISSION_KEY") fb_key = std::move(v);
                else proto::secureWipeString(v);
            }
        }
        proto::secureWipeString(trimmed);
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }

    RelayEnvData cfg;
    cfg.relay_url = !pref_url.empty() ? std::move(pref_url) : std::move(fb_url);
    const std::string &chosen_key = !pref_key.empty() ? pref_key : fb_key;
    auto kok = proto::admitKeyFromHex(chosen_key);
    wipe_all();
    if (!kok) return kok.error();

    if (require_relay_url || !cfg.relay_url.empty()) {
        if (auto uok = proto::validateRelayUrl(cfg.relay_url, {allow_loopback_ws}); !uok) {
            return uok.error();
        }
    }
    cfg.admission_key = std::move(kok.value());
    return std::optional<RelayEnvData>{std::move(cfg)};
}

} // namespace ghostty_union::platform_fs
