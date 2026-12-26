#pragma once

#include "TerminalBackend.h"

#include <QByteArray>
#include <QRandomGenerator>
#include <QString>

#include <cstring>
#include <vector>

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/WireFrames.h"

namespace GhosttyUnionTabsTest {

inline uint32_t readBe32(const uint8_t *p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

inline std::vector<ghostty_union::proto::FrameVariant> drainDecodedFrames(QByteArray &rx) {
    using namespace ghostty_union::proto;
    std::vector<FrameVariant> out;
    while (rx.size() >= static_cast<qsizetype>(kInnerHeaderBytes)) {
        const auto *hdr = reinterpret_cast<const uint8_t *>(rx.constData());
        const uint32_t len = readBe32(hdr + 1);
        const qsizetype total = static_cast<qsizetype>(kInnerHeaderBytes + len);
        if (rx.size() < total) break;
        auto dec = decodeFrame(std::span<const uint8_t>(hdr, static_cast<size_t>(total)));
        rx.remove(0, total);
        if (dec.ok()) out.push_back(std::move(dec.value()));
    }
    return out;
}

inline QString randomB64Key() {
    ghostty_union::proto::Key32 k{};
    for (size_t i = 0; i < k.size(); i += 4) {
        const quint32 r = QRandomGenerator::system()->generate();
        std::memcpy(k.data() + i, &r, 4);
    }
    auto enc = ghostty_union::proto::base64UrlEncodeNoPad(k);
    return enc ? QString::fromStdString(enc.value()) : QString();
}

class FakeLeaseBackend final : public GhosttyUnionHandoff::TerminalBackend {
public:
    explicit FakeLeaseBackend(QString paneId, QObject *parent = nullptr)
        : TerminalBackend(parent), m_paneId(std::move(paneId)) {}

    Kind kind() const noexcept override { return Kind::DaemonBacked; }
    bool start(const GhosttyUnionHandoff::ShellLaunchPlan &,
               const QString &pid,
               const QString &,
               uint16_t,
               uint16_t) override {
        m_paneId = pid;
        return true;
    }
    void stop(bool) override {}
    bool isActive() const noexcept override { return true; }
    void writeBytes(const uint8_t *, size_t) override {}
    void resize(uint16_t, uint16_t, uint32_t, uint32_t) override {}
    QString foregroundCwd() const override { return QStringLiteral("/tmp"); }
    bool isEchoOffCanonical() const override { return false; }
    bool isMobileLeased() const noexcept override { return m_mobileLeased; }
    uint64_t leaseEpoch() const noexcept override { return m_epoch; }
    void requestAcquireLease(uint16_t, uint16_t, bool force) override {
        ++acquireCalls;
        lastForce = force;
    }

    void setMobileLeased(bool leased) {
        m_mobileLeased = leased;
        ++m_epoch;
        Q_EMIT leaseStateChanged(leased, m_epoch, 80, 24,
                                 leased ? QStringLiteral("phone-1") : QString());
    }

    QString m_paneId;
    bool m_mobileLeased = false;
    uint64_t m_epoch = 1;
    int acquireCalls = 0;
    bool lastForce = false;
};

} // namespace GhosttyUnionTabsTest
