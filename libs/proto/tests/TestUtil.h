#pragma once

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ghostty_union::proto::test {

inline int g_failures = 0;

inline void recordFailure(const char *file, int line, const char *expr,
                          std::string_view detail = {}) {
    ++g_failures;
    std::cerr << "[FAIL] " << file << ":" << line << " (" << expr << ")";
    if (!detail.empty()) {
        std::cerr << " -- " << detail;
    }
    std::cerr << "\n";
}

#define PROTO_CHECK(cond)                                                     \
    do {                                                                      \
        if (!(cond)) {                                                        \
            ::ghostty_union::proto::test::recordFailure(__FILE__, __LINE__,   \
                                                        #cond);               \
            return;                                                           \
        }                                                                     \
    } while (0)

#define PROTO_CHECK_MSG(cond, msg)                                            \
    do {                                                                      \
        if (!(cond)) {                                                        \
            ::ghostty_union::proto::test::recordFailure(__FILE__, __LINE__,   \
                                                        #cond, (msg));        \
            return;                                                           \
        }                                                                     \
    } while (0)

#define PROTO_CHECK_EQ(lhs, rhs)                                              \
    do {                                                                      \
        const auto _l = (lhs);                                                \
        const auto _r = (rhs);                                                \
        if (!(_l == _r)) {                                                    \
            ::ghostty_union::proto::test::recordFailure(__FILE__, __LINE__,   \
                                                        #lhs " == " #rhs);    \
            return;                                                           \
        }                                                                     \
    } while (0)

inline uint8_t hexNibble(char ch) {
    if (ch >= '0' && ch <= '9') return static_cast<uint8_t>(ch - '0');
    if (ch >= 'a' && ch <= 'f') return static_cast<uint8_t>(10 + (ch - 'a'));
    if (ch >= 'A' && ch <= 'F') return static_cast<uint8_t>(10 + (ch - 'A'));
    std::abort();
}

inline std::vector<uint8_t> fromHex(std::string_view hex) {
    if (hex.size() % 2 != 0) std::abort();
    std::vector<uint8_t> out(hex.size() / 2);
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<uint8_t>((hexNibble(hex[2 * i]) << 4) |
                                      hexNibble(hex[2 * i + 1]));
    }
    return out;
}

template <size_t N>
inline std::array<uint8_t, N> arrayFromHex(std::string_view hex) {
    auto v = fromHex(hex);
    if (v.size() != N) std::abort();
    std::array<uint8_t, N> out{};
    for (size_t i = 0; i < N; ++i) out[i] = v[i];
    return out;
}

inline std::string toHex(std::span<const uint8_t> bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const uint8_t b : bytes) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0x0Fu]);
    }
    return out;
}

} // namespace ghostty_union::proto::test
