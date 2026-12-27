#include "ghostty_union_daemon/DaemonLog.h"

#include <cstdio>
#include <iostream>

namespace ghostty_union::daemon {

DaemonLogger::DaemonLogger(LogSink sink) : sink_(std::move(sink)) {}

void DaemonLogger::setSink(LogSink sink) { sink_ = std::move(sink); }

std::string DaemonLogger::escapeJson(std::string_view raw) {
    std::string out;
    out.reserve(raw.size() + 8);
    for (const unsigned char ch : raw) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20 || ch == 0x7F) {
                    char buf[7];
                    std::snprintf(buf, sizeof(buf), "\\u%04x",
                                  static_cast<unsigned int>(ch));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    return out;
}

void DaemonLogger::writeLine(std::string_view line) const {
    if (sink_) {
        sink_(line);
        return;
    }
    std::cout << line << '\n';
    std::cout.flush();
}

void DaemonLogger::emitSeam(std::string_view seam_type,
                            std::string_view event_name,
                            std::string_view severity,
                            std::string_view detail,
                            std::string_view branch_taken) const {
    std::string json;
    json.reserve(192);
    json += "{\"component\":\"ghostty-uniond\"";
    json += ",\"seam_type\":\"";
    json += escapeJson(seam_type);
    json += "\",\"event\":\"";
    json += escapeJson(event_name);
    json += "\",\"severity\":\"";
    json += escapeJson(severity);
    json += "\",\"detail\":\"";
    json += escapeJson(detail);
    json += "\"";
    if (!branch_taken.empty()) {
        json += ",\"branch_taken\":\"";
        json += escapeJson(branch_taken);
        json += "\"";
    }
    json += "}";
    writeLine(json);
}

void DaemonLogger::emitAuthRejected(std::string_view reason) const {
    emitSeam("UNSOUND_CONDITION", "handoff.auth.rejected", "high", reason);
}

void DaemonLogger::emitResyncPath(std::string_view branch_taken,
                                  std::string_view pane_prefix) const {
    emitSeam("RULE_DIVERGENCE", "handoff.resync.path", "info",
             pane_prefix.empty() ? "attach" : pane_prefix, branch_taken);
}

void DaemonLogger::emitCodecLimit(std::string_view reason) const {
    emitSeam("BOUNDARY_FAULT", "handoff.codec.limit_exceeded", "high", reason);
}

void DaemonLogger::emitStoreFailure(std::string_view reason) const {
    emitSeam("DELTA_AUDIT_GAP", "handoff.store.commit_failed", "high", reason);
}

void DaemonLogger::emitInfo(std::string_view event_name,
                            std::string_view detail) const {
    std::string json;
    json.reserve(128);
    json += "{\"component\":\"ghostty-uniond\",\"event\":\"";
    json += escapeJson(event_name);
    json += "\",\"detail\":\"";
    json += escapeJson(detail);
    json += "\"}";
    writeLine(json);
}

} // namespace ghostty_union::daemon
