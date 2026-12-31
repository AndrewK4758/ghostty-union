#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "ghostty_union_proto/Error.h"

namespace ghostty_union::daemon {

inline constexpr size_t kMaxWsClientSendQueueBytes = 4u * 1024u * 1024u;
inline constexpr uint16_t kWsCloseNormal = 1000;
inline constexpr uint16_t kWsCloseGoingAway = 1001;
inline constexpr uint16_t kWsCloseProtocolError = 1002;
inline constexpr uint16_t kWsCloseUnsupportedData = 1003;
inline constexpr uint16_t kWsCloseMessageTooBig = 1009;
inline constexpr uint16_t kWsCloseRoleReplaced = 4001;
inline constexpr uint16_t kWsCloseSlowReader = 4002;

enum class WsConnState : uint8_t {
    Disconnected = 0,
    Connecting = 1,
    Open = 2,
    Closed = 3,
};

struct WsConnectParams {
    std::string relay_url;     // wss://... (or loopback ws:// when allow_loopback_ws)
    std::string room_id;       // 32 lowercase hex
    std::string room_token;    // 64 lowercase hex
    std::string bearer_hex;    // 64 lowercase hex (wiped after use)
    std::string role{"host"};  // "host" or "client"
    bool allow_loopback_ws{false};
};

struct WsEvent {
    enum class Kind : uint8_t {
        Opened,
        BinaryMessage,
        Pong,
        Closed,
    };
    Kind kind{Kind::Closed};
    std::vector<uint8_t> payload;
    uint16_t close_code{0};
    int http_status{0};
    bool codec_limit_exceeded{false};
    std::string detail;
};

class IWsConnection {
public:
    virtual ~IWsConnection() = default;

    virtual proto::Result<void> connect(WsConnectParams params) = 0;
    virtual bool sendBinary(std::span<const uint8_t> payload) = 0;
    virtual bool sendPing(std::span<const uint8_t> payload = {}) = 0;
    virtual void close(uint16_t code = kWsCloseNormal, std::string_view reason = {}) = 0;
    virtual void step() = 0;
    virtual std::vector<WsEvent> drainEvents() = 0;

    [[nodiscard]] virtual WsConnState state() const noexcept = 0;
    [[nodiscard]] virtual int pollFd() const noexcept = 0;
    [[nodiscard]] virtual bool wantRead() const noexcept = 0;
    [[nodiscard]] virtual bool wantWrite() const noexcept = 0;
};

using WsConnectionFactory = std::function<std::unique_ptr<IWsConnection>()>;

std::unique_ptr<IWsConnection> createOpenSslWsConnection();

} // namespace ghostty_union::daemon
