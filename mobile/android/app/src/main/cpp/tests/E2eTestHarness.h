#pragma once

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "ghostty_union_daemon/PtyHost.h"

namespace ghostty_union::android_e2e_test {

struct TempDir {
    std::string dir;
    TempDir() {
        std::string tmpl = "/tmp/gu-and-e2e-XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        if (char *res = ::mkdtemp(buf.data())) dir = res;
    }
    ~TempDir() {
        if (!dir.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    }
};

inline bool writePrivateFile(const std::string &path, std::string_view content) {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    ofs.close();
    return ::chmod(path.c_str(), 0600) == 0;
}

inline std::string makePairedJson(const std::string &dev_id,
                                  const std::string &dev_name,
                                  const std::string &pub_b64,
                                  const std::string &sec_b64,
                                  const std::string &relay_url) {
    return "{\"version\":1,\"revision\":1,\"devices\":[{\"device_id\":\"" + dev_id +
           "\",\"device_name\":\"" + dev_name +
           "\",\"static_pubkey_b64url\":\"" + pub_b64 +
           "\",\"room_derivation_secret_b64url\":\"" + sec_b64 +
           "\",\"relay_url\":\"" + relay_url + "\"}]}";
}

class EchoMockPty : public daemon::IPtyHost {
public:
    proto::Result<void> spawn(const daemon::PtyLaunchSpec &cfg) override {
        cols_ = cfg.cols;
        rows_ = cfg.rows;
        alive_ = true;
        out_.assign({'R', 'E', 'A', 'D', 'Y', '_', 'P', 'R', 'O', 'M', 'P', 'T', '\r', '\n'});
        return {};
    }
    int pollFd() const noexcept override { return -1; }
    daemon::PtyReadResult readNonBlocking(uint8_t *buf, size_t max_bytes) override {
        if (out_.empty()) return {0, false, true};
        const size_t n = std::min(max_bytes, out_.size());
        std::memcpy(buf, out_.data(), n);
        out_.erase(out_.begin(), out_.begin() + static_cast<std::ptrdiff_t>(n));
        return {n, false, false};
    }
    proto::Result<size_t> writeBytes(std::span<const uint8_t> data) override {
        written_.insert(written_.end(), data.begin(), data.end());
        out_.insert(out_.end(), data.begin(), data.end());
        return data.size();
    }
    proto::Result<void> resize(uint16_t cols, uint16_t rows) override {
        cols_ = cols;
        rows_ = rows;
        return {};
    }
    void terminate(int) override { alive_ = false; }
    daemon::PtyExitStatus pollExit() override { return {false, 0}; }
    bool isAlive() const noexcept override { return alive_; }
    bool isPtyEof() const noexcept override { return !alive_; }
    std::string foregroundCwd() const override { return "/tmp"; }
    std::string foregroundProcessName() const override { return "agy"; }
    bool isEchoOffCanonical() const override { return false; }

    uint16_t cols_{80};
    uint16_t rows_{24};
    bool alive_{false};
    std::vector<uint8_t> out_;
    std::vector<uint8_t> written_;
};

inline std::string extractText(const std::vector<uint8_t> &packed) {
    if (packed.size() < 28) return {};
    const uint32_t count = static_cast<uint32_t>(packed[24]) |
                           (static_cast<uint32_t>(packed[25]) << 8) |
                           (static_cast<uint32_t>(packed[26]) << 16) |
                           (static_cast<uint32_t>(packed[27]) << 24);
    size_t pos = 28;
    std::string out;
    for (uint32_t i = 0; i < count && pos + 16 <= packed.size(); ++i) {
        const uint16_t ulen = static_cast<uint16_t>(packed[pos + 14]) |
                              (static_cast<uint16_t>(packed[pos + 15]) << 8);
        pos += 16;
        if (pos + ulen > packed.size()) break;
        out.append(reinterpret_cast<const char *>(packed.data() + pos), ulen);
        pos += ulen;
    }
    return out;
}

} // namespace ghostty_union::android_e2e_test
