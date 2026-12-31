#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "ghostty_union_proto/Error.h"

namespace ghostty_union::daemon::detail {

std::string trimAscii(std::string_view sv);

proto::Result<std::optional<std::string>> readStrictPrivateFile(
    std::string_view path,
    size_t max_bytes);

} // namespace ghostty_union::daemon::detail
