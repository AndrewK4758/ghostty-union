#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/Error.h"

namespace ghostty_union::proto {

inline bool isCanonicalUuid(std::string_view value) noexcept {
    if (value.size() != kUuidCanonicalLength) return false;
    for (size_t i = 0; i < value.size(); ++i) {
        const char ch = value[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (ch != '-') return false;
        } else if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) {
            return false;
        }
    }
    return true;
}

inline bool isLowerHex(std::string_view value, size_t expected_len) noexcept {
    if (value.size() != expected_len) return false;
    for (const char ch : value) {
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) {
            return false;
        }
    }
    return true;
}

inline bool hasAsciiControlChar(std::string_view value) noexcept {
    for (const unsigned char ch : value) {
        if (ch < 0x20 || ch == 0x7F) return true;
    }
    return false;
}

// Strict RFC 3629 UTF-8 validator: rejects overlongs, UTF-16 surrogates, and > U+10FFFF.
inline bool isValidUtf8(std::string_view value) noexcept {
    const size_t n = value.size();
    size_t i = 0;
    while (i < n) {
        const uint8_t b0 = static_cast<uint8_t>(value[i]);
        if (b0 <= 0x7Fu) {
            ++i;
            continue;
        }
        if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 1 >= n) return false;
            const uint8_t b1 = static_cast<uint8_t>(value[i + 1]);
            if ((b1 & 0xC0u) != 0x80u) return false;
            i += 2;
            continue;
        }
        if (b0 >= 0xE0u && b0 <= 0xEFu) {
            if (i + 2 >= n) return false;
            const uint8_t b1 = static_cast<uint8_t>(value[i + 1]);
            const uint8_t b2 = static_cast<uint8_t>(value[i + 2]);
            if ((b2 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xE0u) {
                if (b1 < 0xA0u || b1 > 0xBFu) return false;
            } else if (b0 == 0xEDu) {
                if (b1 < 0x80u || b1 > 0x9Fu) return false;
            } else {
                if ((b1 & 0xC0u) != 0x80u) return false;
            }
            i += 3;
            continue;
        }
        if (b0 >= 0xF0u && b0 <= 0xF4u) {
            if (i + 3 >= n) return false;
            const uint8_t b1 = static_cast<uint8_t>(value[i + 1]);
            const uint8_t b2 = static_cast<uint8_t>(value[i + 2]);
            const uint8_t b3 = static_cast<uint8_t>(value[i + 3]);
            if ((b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xF0u) {
                if (b1 < 0x90u || b1 > 0xBFu) return false;
            } else if (b0 == 0xF4u) {
                if (b1 < 0x80u || b1 > 0x8Fu) return false;
            } else {
                if ((b1 & 0xC0u) != 0x80u) return false;
            }
            i += 4;
            continue;
        }
        return false;
    }
    return true;
}

// Emits strictly valid printable UTF-8 capped at max_bytes without splitting codepoints.
inline std::string sanitizeReasonText(std::string_view raw,
                                      size_t max_bytes = kMaxErrorReasonBytes) {
    std::string out;
    out.reserve(raw.size() < max_bytes ? raw.size() : max_bytes);
    size_t i = 0;
    const size_t n = raw.size();
    while (i < n && out.size() < max_bytes) {
        const uint8_t b0 = static_cast<uint8_t>(raw[i]);
        if (b0 <= 0x7Fu) {
            if (b0 >= 0x20u && b0 != 0x7Fu) {
                out.push_back(static_cast<char>(b0));
            }
            ++i;
            continue;
        }
        size_t seq_len = 0;
        if (b0 >= 0xC2u && b0 <= 0xDFu) seq_len = 2;
        else if (b0 >= 0xE0u && b0 <= 0xEFu) seq_len = 3;
        else if (b0 >= 0xF0u && b0 <= 0xF4u) seq_len = 4;
        if (seq_len > 0 && i + seq_len <= n &&
            isValidUtf8(raw.substr(i, seq_len))) {
            if (out.size() + seq_len > max_bytes) break;
            out.append(raw.substr(i, seq_len));
            i += seq_len;
        } else {
            ++i;
        }
    }
    return out;
}

class ByteWriter {
public:
    explicit ByteWriter(size_t reserve_bytes = 0) {
        if (reserve_bytes > 0) buf_.reserve(reserve_bytes);
    }

    void writeU8(uint8_t v) { buf_.push_back(v); }

    void writeU16BE(uint16_t v) {
        buf_.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
        buf_.push_back(static_cast<uint8_t>(v & 0xFFu));
    }

    void writeU32BE(uint32_t v) {
        buf_.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
        buf_.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
        buf_.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
        buf_.push_back(static_cast<uint8_t>(v & 0xFFu));
    }

    void writeI32BE(int32_t v) { writeU32BE(static_cast<uint32_t>(v)); }

    void writeU64BE(uint64_t v) {
        for (int shift = 56; shift >= 0; shift -= 8) {
            buf_.push_back(static_cast<uint8_t>((v >> shift) & 0xFFu));
        }
    }

    void writeBytes(std::span<const uint8_t> data) {
        buf_.insert(buf_.end(), data.begin(), data.end());
    }

    Result<void> writeString16(std::string_view s, size_t max_bytes = 65535u) {
        const size_t limit = max_bytes < 65535u ? max_bytes : 65535u;
        if (s.size() > limit) {
            return Result<void>(ErrorCode::FrameTooLarge, "string exceeds field limit");
        }
        writeU16BE(static_cast<uint16_t>(s.size()));
        buf_.insert(buf_.end(), s.begin(), s.end());
        return {};
    }

    Result<void> writeUtf8String16(std::string_view s, size_t max_bytes = 65535u) {
        const size_t limit = max_bytes < 65535u ? max_bytes : 65535u;
        if (s.size() > limit) {
            return Result<void>(ErrorCode::FrameTooLarge, "string exceeds field limit");
        }
        if (!isValidUtf8(s)) {
            return Result<void>(ErrorCode::InvalidArgument, "string is not valid UTF-8");
        }
        writeU16BE(static_cast<uint16_t>(s.size()));
        buf_.insert(buf_.end(), s.begin(), s.end());
        return {};
    }

    Result<void> writeBytes32(std::span<const uint8_t> data,
                              size_t max_bytes = kMaxInnerPayloadBytes) {
        if (data.size() > max_bytes) {
            return Result<void>(ErrorCode::FrameTooLarge, "byte slice exceeds ceiling");
        }
        writeU32BE(static_cast<uint32_t>(data.size()));
        writeBytes(data);
        return {};
    }

    [[nodiscard]] const std::vector<uint8_t> &data() const noexcept { return buf_; }
    [[nodiscard]] std::vector<uint8_t> take() noexcept { return std::move(buf_); }

private:
    std::vector<uint8_t> buf_;
};

class ByteReader {
public:
    explicit ByteReader(std::span<const uint8_t> data) : data_(data) {}

    [[nodiscard]] size_t remaining() const noexcept { return data_.size() - pos_; }
    [[nodiscard]] bool eof() const noexcept { return pos_ == data_.size(); }

    Result<uint8_t> readU8() {
        if (remaining() < 1) {
            return Result<uint8_t>(ErrorCode::MalformedFrame, "truncated u8");
        }
        return data_[pos_++];
    }

    Result<uint16_t> readU16BE() {
        if (remaining() < 2) {
            return Result<uint16_t>(ErrorCode::MalformedFrame, "truncated u16");
        }
        const uint16_t v =
            (static_cast<uint16_t>(data_[pos_]) << 8) |
            static_cast<uint16_t>(data_[pos_ + 1]);
        pos_ += 2;
        return v;
    }

    Result<uint32_t> readU32BE() {
        if (remaining() < 4) {
            return Result<uint32_t>(ErrorCode::MalformedFrame, "truncated u32");
        }
        const uint32_t v =
            (static_cast<uint32_t>(data_[pos_]) << 24) |
            (static_cast<uint32_t>(data_[pos_ + 1]) << 16) |
            (static_cast<uint32_t>(data_[pos_ + 2]) << 8) |
            static_cast<uint32_t>(data_[pos_ + 3]);
        pos_ += 4;
        return v;
    }

    Result<int32_t> readI32BE() {
        auto r = readU32BE();
        if (!r) return r.error();
        return static_cast<int32_t>(r.value());
    }

    Result<uint64_t> readU64BE() {
        if (remaining() < 8) {
            return Result<uint64_t>(ErrorCode::MalformedFrame, "truncated u64");
        }
        uint64_t v = 0;
        for (size_t i = 0; i < 8; ++i) {
            v = (v << 8) | static_cast<uint64_t>(data_[pos_ + i]);
        }
        pos_ += 8;
        return v;
    }

    Result<std::span<const uint8_t>> readExact(size_t n) {
        if (remaining() < n) {
            return Result<std::span<const uint8_t>>(ErrorCode::MalformedFrame,
                                                    "truncated slice");
        }
        auto slice = data_.subspan(pos_, n);
        pos_ += n;
        return slice;
    }

    Result<std::string> readString16(size_t max_bytes = 65535u) {
        auto len = readU16BE();
        if (!len) return len.error();
        if (len.value() > max_bytes) {
            return Result<std::string>(ErrorCode::FrameTooLarge, "string exceeds limit");
        }
        auto slice = readExact(len.value());
        if (!slice) return slice.error();
        return std::string(reinterpret_cast<const char *>(slice.value().data()),
                           slice.value().size());
    }

    Result<std::string> readUtf8String16(size_t max_bytes = 65535u) {
        auto s = readString16(max_bytes);
        if (!s) return s.error();
        if (!isValidUtf8(s.value())) {
            return Result<std::string>(ErrorCode::MalformedFrame,
                                       "string is not valid UTF-8");
        }
        return s;
    }

    Result<std::vector<uint8_t>> readBytes32(size_t max_bytes = kMaxInnerPayloadBytes) {
        auto len = readU32BE();
        if (!len) return len.error();
        if (len.value() > max_bytes) {
            return Result<std::vector<uint8_t>>(ErrorCode::FrameTooLarge,
                                                "bytes exceed limit");
        }
        auto slice = readExact(len.value());
        if (!slice) return slice.error();
        return std::vector<uint8_t>(slice.value().begin(), slice.value().end());
    }

    Result<void> expectEof() const {
        if (!eof()) {
            return Result<void>(ErrorCode::MalformedFrame, "unexpected trailing bytes");
        }
        return {};
    }

private:
    std::span<const uint8_t> data_;
    size_t pos_{0};
};

} // namespace ghostty_union::proto
