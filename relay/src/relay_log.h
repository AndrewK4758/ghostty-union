#pragma once

#include "relay_types.h"

#include <cstdint>
#include <string_view>

namespace ghostty_union::relay {

class RelayLogger {
public:
    explicit RelayLogger(LogSinkFn sink = {});

    void emit(std::string_view event,
              std::string_view seam_type = {},
              std::string_view reason = {},
              int status = 0,
              int close_code = 0,
              std::string_view room_prefix = {},
              std::string_view role = {}) const;

private:
    LogSinkFn sink_;
};

} // namespace ghostty_union::relay
