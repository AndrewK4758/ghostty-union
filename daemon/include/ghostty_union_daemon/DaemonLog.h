#pragma once

#include <functional>
#include <string>
#include <string_view>

namespace ghostty_union::daemon {

using LogSink = std::function<void(std::string_view)>;

class DaemonLogger {
public:
    explicit DaemonLogger(LogSink sink = {});

    void setSink(LogSink sink);

    void emitSeam(std::string_view seam_type,
                  std::string_view event_name,
                  std::string_view severity,
                  std::string_view detail,
                  std::string_view branch_taken = {}) const;

    void emitAuthRejected(std::string_view reason) const;
    void emitResyncPath(std::string_view branch_taken,
                        std::string_view pane_prefix = {}) const;
    void emitCodecLimit(std::string_view reason) const;
    void emitStoreFailure(std::string_view reason) const;
    void emitInfo(std::string_view event_name, std::string_view detail) const;

private:
    static std::string escapeJson(std::string_view raw);
    void writeLine(std::string_view line) const;

    LogSink sink_;
};

} // namespace ghostty_union::daemon
