#include "ghostty_union_daemon/DaemonAutostart.h"

#include <string>
#include <vector>

#include "ghostty_union_daemon/PtyHost.h"
#include "ghostty_union_proto/PairingUri.h"

namespace ghostty_union::daemon {

namespace {

std::string escapeSystemdArg(std::string_view raw) {
    std::string out;
    out.reserve(raw.size() + 8);
    for (const char ch : raw) {
        if (ch == '\\') {
            out += "\\\\";
        } else if (ch == '"') {
            out += "\\\"";
        } else if (ch == '%') {
            out += "%%";
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

std::string escapeXml(std::string_view raw) {
    std::string out;
    out.reserve(raw.size() + 8);
    for (const char ch : raw) {
        switch (ch) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out.push_back(ch); break;
        }
    }
    return out;
}

bool isAbsoluteExecPath(std::string_view p) noexcept {
    if (p.empty()) return false;
    if (p.front() == '/') return true;
    if (p.size() >= 3 &&
        ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) &&
        p[1] == ':' && (p[2] == '\\' || p[2] == '/')) {
        return true;
    }
    if (p.size() >= 3 && p[0] == '\\' && p[1] == '\\' && p[2] != '\\') {
        return true;
    }
    return false;
}

proto::Result<void> validateCommonInputs(std::string_view exec_path,
                                         std::string_view direct_listen) {
    if (auto ok = validateAutostartExecPath(exec_path); !ok) return ok.error();
    if (!direct_listen.empty()) {
        if (auto dok = proto::validateDirectEndpoint(direct_listen); !dok) {
            return dok.error();
        }
    }
    return {};
}

} // namespace

AutostartPlatform currentAutostartPlatform() noexcept {
    return platformAutostartBackend().platform();
}

std::string_view autostartPlatformName(AutostartPlatform platform) noexcept {
    switch (platform) {
        case AutostartPlatform::LinuxSystemd: return "systemd-user";
        case AutostartPlatform::MacOsLaunchAgent: return "launchd-agent";
        case AutostartPlatform::WindowsRunKey: return "windows-run-key";
    }
    return "unknown";
}

proto::Result<void> validateAutostartExecPath(std::string_view exec_path) {
    if (exec_path.empty()) {
        return {proto::ErrorCode::InvalidArgument, "executable path must not be empty"};
    }
    if (exec_path.size() > 4096) {
        return {proto::ErrorCode::InvalidArgument, "executable path exceeds 4096 bytes"};
    }
    for (const unsigned char ch : exec_path) {
        if (ch < 0x20 || ch == 0x7F) {
            return {proto::ErrorCode::InvalidArgument,
                    "executable path contains control character"};
        }
    }
    if (!isAbsoluteExecPath(exec_path)) {
        return {proto::ErrorCode::InvalidArgument, "executable path must be absolute"};
    }
    return {};
}

proto::Result<std::string> renderSystemdUserUnit(std::string_view exec_path,
                                                 std::string_view direct_listen) {
    if (auto ok = validateCommonInputs(exec_path, direct_listen); !ok) return ok.error();
    std::string exec_start = "\"" + escapeSystemdArg(exec_path) + "\" --foreground";
    if (!direct_listen.empty()) {
        exec_start += " --direct-listen \"" + escapeSystemdArg(direct_listen) + "\"";
    }
    std::string unit;
    unit += "[Unit]\n";
    unit += "Description=Ghostty Union persistent terminal session daemon\n";
    unit += "After=network-online.target\n";
    unit += "Wants=network-online.target\n\n";
    unit += "[Service]\n";
    unit += "Type=simple\n";
    unit += "ExecStart=" + exec_start + "\n";
    unit += "Restart=on-failure\n";
    unit += "RestartSec=3\n";
    unit += "Environment=XDG_RUNTIME_DIR=%t\n\n";
    unit += "[Install]\n";
    unit += "WantedBy=default.target\n";
    return unit;
}

proto::Result<std::string> renderMacOsLaunchAgentPlist(std::string_view exec_path,
                                                       std::string_view direct_listen) {
    if (auto ok = validateCommonInputs(exec_path, direct_listen); !ok) return ok.error();
    std::string plist;
    plist += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    plist += "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
             "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n";
    plist += "<plist version=\"1.0\">\n";
    plist += "<dict>\n";
    plist += "  <key>Label</key>\n";
    plist += "  <string>" + std::string(kMacOsLaunchAgentLabel) + "</string>\n";
    plist += "  <key>ProgramArguments</key>\n";
    plist += "  <array>\n";
    plist += "    <string>" + escapeXml(exec_path) + "</string>\n";
    plist += "    <string>--foreground</string>\n";
    if (!direct_listen.empty()) {
        plist += "    <string>--direct-listen</string>\n";
        plist += "    <string>" + escapeXml(direct_listen) + "</string>\n";
    }
    plist += "  </array>\n";
    plist += "  <key>RunAtLoad</key>\n";
    plist += "  <true/>\n";
    plist += "  <key>KeepAlive</key>\n";
    plist += "  <dict>\n";
    plist += "    <key>SuccessfulExit</key>\n";
    plist += "    <false/>\n";
    plist += "  </dict>\n";
    plist += "  <key>ProcessType</key>\n";
    plist += "  <string>Background</string>\n";
    plist += "</dict>\n";
    plist += "</plist>\n";
    return plist;
}

proto::Result<std::string> renderWindowsRunCommand(std::string_view exec_path,
                                                   std::string_view direct_listen) {
    if (auto ok = validateCommonInputs(exec_path, direct_listen); !ok) return ok.error();
    std::vector<std::string> argv;
    argv.emplace_back(exec_path);
    argv.emplace_back("--foreground");
    if (!direct_listen.empty()) {
        argv.emplace_back("--direct-listen");
        argv.emplace_back(direct_listen);
    }
    return buildWindowsCommandLine(exec_path, argv);
}

proto::Result<std::string> resolveCurrentExecutablePath(std::string_view argv0) {
    return platformAutostartBackend().resolveExecutablePath(argv0);
}

proto::Result<std::string> defaultAutostartArtifactPath(std::string_view target_dir_override) {
    return platformAutostartBackend().defaultArtifactPath(target_dir_override);
}

proto::Result<AutostartStatus> installDaemonAutostart(const AutostartOptions &opts) {
    return platformAutostartBackend().install(opts);
}

proto::Result<AutostartStatus> uninstallDaemonAutostart(const AutostartOptions &opts) {
    return platformAutostartBackend().uninstall(opts);
}

proto::Result<AutostartStatus> queryDaemonAutostartStatus(const AutostartOptions &opts) {
    return platformAutostartBackend().queryStatus(opts);
}

} // namespace ghostty_union::daemon
