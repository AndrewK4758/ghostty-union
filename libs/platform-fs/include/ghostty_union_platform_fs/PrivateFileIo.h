#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "ghostty_union_proto/Error.h"

namespace ghostty_union::platform_fs {

enum class PrivateFileMode : uint8_t {
    Exact0600,
    NoGroupOrOther,
};

enum class AtomicWriteOutcome : uint8_t {
    Written,
    AlreadyExisted,
};

std::string trimAscii(std::string_view sv);

proto::Result<void> ensureSecureOwnerDir(std::string_view dir_path,
                                          bool tighten_existing_mode = false);

proto::Result<std::optional<std::string>> readStrictPrivateFile(
    std::string_view path,
    size_t max_bytes,
    PrivateFileMode mode = PrivateFileMode::Exact0600);

proto::Result<AtomicWriteOutcome> atomicWritePrivateFile(
    std::string_view path,
    std::span<const uint8_t> bytes,
    bool fail_if_exists_via_link = false);

bool verifyUnixPeerUidMatchesSelf(int fd) noexcept;

} // namespace ghostty_union::platform_fs
