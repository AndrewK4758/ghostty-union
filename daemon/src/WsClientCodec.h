#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ghostty_union_daemon/WsClient.h"
#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/Error.h"

struct ssl_ctx_st;
struct ssl_st;

namespace ghostty_union::daemon::ws_detail {

void closePlatformSocket(int sock) noexcept;
int dialNonBlockingTcp(const std::string &host, uint16_t port, bool &out_connected_now);
bool initVerifiedTlsSocket(int fd, const std::string &host,
                           ssl_ctx_st *&out_ctx, ssl_st *&out_ssl);

struct ParsedRelayEndpoint {
    bool use_tls{true};
    std::string host;
    uint16_t port{443};
    std::string request_target; // e.g. /v1/relay?room=...&role=host
    std::string host_header;
};

proto::Result<ParsedRelayEndpoint> parseRelayEndpoint(const WsConnectParams &params);

std::string buildWsUpgradeRequest(const ParsedRelayEndpoint &ep,
                                  const WsConnectParams &params,
                                  std::string &out_expected_accept);

struct HttpUpgradeParseResult {
    bool complete{false};
    int status_code{0};
    bool accept_valid{false};
    size_t consumed_bytes{0};
    std::string error;
};

HttpUpgradeParseResult parseHttpUpgradeResponse(std::span<const uint8_t> buf,
                                                std::string_view expected_accept);

std::vector<uint8_t> encodeMaskedClientFrame(uint8_t opcode,
                                             std::span<const uint8_t> payload);

std::vector<uint8_t> encodeMaskedCloseFrame(uint16_t code, std::string_view reason);

class WsClientFrameDecoder {
public:
    enum class StepKind : uint8_t {
        NeedMoreData,
        BinaryMessage,
        Ping,
        Pong,
        Close,
        ProtocolError,
        UnsupportedData,
        MessageTooBig,
    };

    struct Decoded {
        StepKind kind{StepKind::NeedMoreData};
        uint16_t close_code{kWsCloseNormal};
        std::vector<uint8_t> payload;
    };

    void append(std::span<const uint8_t> bytes);
    Decoded drainNext();
    void reset() noexcept;
    [[nodiscard]] size_t bufferedCapacityForTest() const noexcept { return rx_.capacity(); }
    [[nodiscard]] size_t bufferedSizeForTest() const noexcept { return rx_.rawSize(); }

private:
    void compactInputIfNeeded();

    proto::CompactingRxBuffer rx_{proto::kRelayMaxOuterWsBytes + 131072u};
    bool in_fragment_{false};
    bool rx_overflowed_{false};
    std::vector<uint8_t> frag_buf_;
};

bool isValidWsCloseCode(uint16_t code) noexcept;

} // namespace ghostty_union::daemon::ws_detail
