#pragma once

#include <cstddef>

#include <zlib.h>

#include "ghostty_union_proto/Error.h"

namespace ghostty_union::proto::zlib_detail {

inline constexpr size_t kScratchChunkBytes = 65536;
inline constexpr int kRfc1950WindowBits = 15;

inline void emitLimit(const ProtocolEventCallback &cb, std::string detail) {
    if (cb) {
        cb(ProtocolEvent{EventCategory::CodecLimitExceeded,
                         "handoff.codec.limit_exceeded",
                         std::move(detail)});
    }
}

struct ZDeflateGuard {
    z_stream zs{};
    bool active{false};
    ~ZDeflateGuard() {
        if (active) deflateEnd(&zs);
    }
};

struct ZInflateGuard {
    z_stream zs{};
    bool active{false};
    ~ZInflateGuard() {
        if (active) inflateEnd(&zs);
    }
};

} // namespace ghostty_union::proto::zlib_detail
