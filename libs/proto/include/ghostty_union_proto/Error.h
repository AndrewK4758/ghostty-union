#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace ghostty_union::proto {

enum class ErrorCode : uint16_t {
    Ok = 0,
    MalformedFrame = 1,
    FrameTooLarge = 2,
    UnknownFrameType = 3,
    UnsupportedCodec = 4,
    DecompressionLimitExceeded = 5,
    ChecksumMismatch = 6,
    HandshakeRequired = 7,
    AuthRejected = 8,
    CryptoFailure = 9,
    NonceExhausted = 10,
    InvalidState = 11,
    InvalidArgument = 12,
    InvalidUri = 13,
    Expired = 14,
    SnapshotDecodeFailed = 15,
    InternalError = 16,
};

struct Error {
    ErrorCode code{ErrorCode::Ok};
    std::string message;

    [[nodiscard]] bool ok() const noexcept { return code == ErrorCode::Ok; }
};

template <typename T>
class Result {
public:
    Result(T value) : value_(std::move(value)) {}
    Result(Error error) : error_(std::move(error)) {}
    Result(ErrorCode code, std::string msg = {})
        : error_{code, std::move(msg)} {}

    [[nodiscard]] bool ok() const noexcept { return value_.has_value(); }
    [[nodiscard]] explicit operator bool() const noexcept { return ok(); }

    [[nodiscard]] const T &value() const & { return *value_; }
    [[nodiscard]] T &value() & { return *value_; }
    [[nodiscard]] T &&value() && { return std::move(*value_); }

    [[nodiscard]] const Error &error() const noexcept { return error_; }
    [[nodiscard]] ErrorCode code() const noexcept { return error_.code; }

private:
    std::optional<T> value_;
    Error error_{};
};

template <>
class Result<void> {
public:
    Result() = default;
    Result(Error error) : error_(std::move(error)) {}
    Result(ErrorCode code, std::string msg = {})
        : error_{code, std::move(msg)} {}

    [[nodiscard]] bool ok() const noexcept { return error_.ok(); }
    [[nodiscard]] explicit operator bool() const noexcept { return ok(); }
    [[nodiscard]] const Error &error() const noexcept { return error_; }
    [[nodiscard]] ErrorCode code() const noexcept { return error_.code; }

private:
    Error error_{};
};

enum class EventCategory : uint8_t {
    AuthRejected = 0,
    CodecLimitExceeded = 1,
    ResyncPathSelected = 2,
};

struct ProtocolEvent {
    EventCategory category{EventCategory::AuthRejected};
    std::string name;
    std::string detail;
};

using ProtocolEventCallback = std::function<void(const ProtocolEvent &)>;

inline std::string_view errorCodeName(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::Ok: return "ok";
        case ErrorCode::MalformedFrame: return "malformed_frame";
        case ErrorCode::FrameTooLarge: return "frame_too_large";
        case ErrorCode::UnknownFrameType: return "unknown_frame_type";
        case ErrorCode::UnsupportedCodec: return "unsupported_codec";
        case ErrorCode::DecompressionLimitExceeded: return "decompression_limit_exceeded";
        case ErrorCode::ChecksumMismatch: return "checksum_mismatch";
        case ErrorCode::HandshakeRequired: return "handshake_required";
        case ErrorCode::AuthRejected: return "auth_rejected";
        case ErrorCode::CryptoFailure: return "crypto_failure";
        case ErrorCode::NonceExhausted: return "nonce_exhausted";
        case ErrorCode::InvalidState: return "invalid_state";
        case ErrorCode::InvalidArgument: return "invalid_argument";
        case ErrorCode::InvalidUri: return "invalid_uri";
        case ErrorCode::Expired: return "expired";
        case ErrorCode::SnapshotDecodeFailed: return "snapshot_decode_failed";
        case ErrorCode::InternalError: return "internal_error";
    }
    return "unknown";
}

} // namespace ghostty_union::proto
