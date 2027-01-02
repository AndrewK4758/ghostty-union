#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/Error.h"

namespace ghostty_union::platform_fs {

inline constexpr size_t kMaxRelayEnvFileBytes = 64u * 1024u;

struct RelayEnvData {
    std::string relay_url;
    proto::SecureBytes admission_key; // 32 raw bytes
};

proto::Result<std::optional<RelayEnvData>> loadRelayEnvStrict(
    std::string_view path,
    bool allow_loopback_ws = false,
    bool require_relay_url = true);

} // namespace ghostty_union::platform_fs
