#pragma once

#include <string>
#include <string_view>

namespace ghostty_union::platform_fs {

std::string escapeJsonString(std::string_view raw);

std::string parseOsc7Path(std::string_view raw, bool allow_kitty_scheme = true);

} // namespace ghostty_union::platform_fs
