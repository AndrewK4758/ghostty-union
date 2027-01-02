#include "ghostty_union_net_ws/WsCrypto.h"

#include <cstring>

namespace ghostty_union::net_ws {

namespace {

uint32_t rotl32(uint32_t x, unsigned n) noexcept {
    return (x << n) | (x >> (32 - n));
}

int b64Value(unsigned char c) noexcept {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return 26 + (c - 'a');
    if (c >= '0' && c <= '9') return 52 + (c - '0');
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

} // namespace

bool isValidWsKeyBase64(std::string_view key) noexcept {
    if (key.size() != 24 || key[22] != '=' || key[23] != '=') {
        return false;
    }
    for (size_t i = 0; i < 22; ++i) {
        if (b64Value(static_cast<unsigned char>(key[i])) < 0) {
            return false;
        }
    }
    return (b64Value(static_cast<unsigned char>(key[21])) & 0x0F) == 0;
}

void encodeBase64(const uint8_t *in, size_t len, char *out) noexcept {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i = 0;
    size_t o = 0;
    while (i + 3 <= len) {
        const uint32_t v = (static_cast<uint32_t>(in[i]) << 16) |
                           (static_cast<uint32_t>(in[i + 1]) << 8) |
                           static_cast<uint32_t>(in[i + 2]);
        out[o++] = kAlphabet[(v >> 18) & 0x3F];
        out[o++] = kAlphabet[(v >> 12) & 0x3F];
        out[o++] = kAlphabet[(v >> 6) & 0x3F];
        out[o++] = kAlphabet[v & 0x3F];
        i += 3;
    }
    if (i + 2 == len) {
        const uint32_t v = (static_cast<uint32_t>(in[i]) << 16) |
                           (static_cast<uint32_t>(in[i + 1]) << 8);
        out[o++] = kAlphabet[(v >> 18) & 0x3F];
        out[o++] = kAlphabet[(v >> 12) & 0x3F];
        out[o++] = kAlphabet[(v >> 6) & 0x3F];
        out[o++] = '=';
    } else if (i + 1 == len) {
        const uint32_t v = static_cast<uint32_t>(in[i]) << 16;
        out[o++] = kAlphabet[(v >> 18) & 0x3F];
        out[o++] = kAlphabet[(v >> 12) & 0x3F];
        out[o++] = '=';
        out[o++] = '=';
    }
}

std::array<uint8_t, 20> sha1ForWsAccept(std::string_view data) noexcept {
    uint32_t h0 = 0x67452301u;
    uint32_t h1 = 0xEFCDAB89u;
    uint32_t h2 = 0x98BADCFEu;
    uint32_t h3 = 0x10325476u;
    uint32_t h4 = 0xC3D2E1F0u;

    std::array<uint8_t, 128> tail{};
    size_t pos = 0;
    uint32_t w[80]{};
    auto process_block = [&](const uint8_t *block) noexcept {
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(block[i * 4 + 3]);
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }
        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0, k = 0;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999u;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1u;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCu;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6u;
            }
            const uint32_t temp = rotl32(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotl32(b, 30);
            b = a;
            a = temp;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    };

    while (pos + 64 <= data.size()) {
        process_block(reinterpret_cast<const uint8_t *>(data.data() + pos));
        pos += 64;
    }
    const size_t rem = data.size() - pos;
    if (rem > 0) std::memcpy(tail.data(), data.data() + pos, rem);
    tail[rem] = 0x80;
    const size_t total_padded = (rem < 56) ? 64 : 128;
    const uint64_t bit_len = static_cast<uint64_t>(data.size()) * 8u;
    for (int i = 0; i < 8; ++i) {
        tail[total_padded - 1 - i] = static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFFu);
    }
    process_block(tail.data());
    if (total_padded == 128) process_block(tail.data() + 64);

    std::array<uint8_t, 20> out{};
    const uint32_t words[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        out[i * 4] = static_cast<uint8_t>((words[i] >> 24) & 0xFFu);
        out[i * 4 + 1] = static_cast<uint8_t>((words[i] >> 16) & 0xFFu);
        out[i * 4 + 2] = static_cast<uint8_t>((words[i] >> 8) & 0xFFu);
        out[i * 4 + 3] = static_cast<uint8_t>(words[i] & 0xFFu);
    }
    return out;
}

bool computeWsAccept(std::string_view client_key_b64, char out[28]) noexcept {
    static constexpr std::string_view kGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    if (!isValidWsKeyBase64(client_key_b64)) return false;
    char combined[24 + 36];
    std::memcpy(combined, client_key_b64.data(), 24);
    std::memcpy(combined + 24, kGuid.data(), kGuid.size());
    const auto digest = sha1ForWsAccept(std::string_view(combined, sizeof(combined)));
    encodeBase64(digest.data(), digest.size(), out);
    return true;
}

} // namespace ghostty_union::net_ws
