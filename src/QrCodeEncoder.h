#pragma once

#include <QColor>
#include <QRectF>
#include <QString>

#include <cstdint>
#include <vector>

class QPainter;

namespace GhosttyUnionHandoff {

enum class QrEccLevel : uint8_t {
    Low = 0,    // Format indicator 01
    Medium = 1, // Format indicator 00
};

struct QrMatrix {
    int version = 0;       // 1..15
    int size = 0;          // 4 * version + 17
    int mask = 0;          // 0..7
    QrEccLevel ecc = QrEccLevel::Medium;
    std::vector<uint8_t> modules; // size * size, 1 = dark, 0 = light

    [[nodiscard]] bool isValid() const noexcept {
        return version >= 1 && version <= 15 &&
               size == 4 * version + 17 &&
               modules.size() == static_cast<size_t>(size * size);
    }

    [[nodiscard]] bool at(int x, int y) const noexcept {
        if (x < 0 || y < 0 || x >= size || y >= size) {
            return false;
        }
        return modules[static_cast<size_t>(y * size + x)] != 0;
    }

    void wipe() noexcept {
        volatile uint8_t *p = modules.data();
        for (size_t i = 0; i < modules.size(); ++i) {
            p[i] = 0;
        }
        modules.clear();
        version = 0;
        size = 0;
        mask = 0;
    }
};

/**
 * Pure-C++ ISO/IEC 18004 Byte-mode QR Code encoder (versions 1..15).
 * Uses ECC Medium by default and falls back to ECC Low if payload exceeds ECC-M capacity.
 * Returns an invalid QrMatrix (version == 0) if the payload is empty or exceeds capacity.
 */
[[nodiscard]] QrMatrix encodeQrByteMode(const QByteArray &payload,
                                        QrEccLevel preferredEcc = QrEccLevel::Medium);

[[nodiscard]] QrMatrix encodeQrText(const QString &text,
                                    QrEccLevel preferredEcc = QrEccLevel::Medium);

/**
 * Computes the 15-bit BCH(15,5) QR format information word masked with 0x5412.
 */
[[nodiscard]] uint16_t qrFormatInfoBits(QrEccLevel ecc, int mask) noexcept;

/**
 * Computes the 18-bit BCH(18,6) QR version information word for versions 7..40.
 */
[[nodiscard]] uint32_t qrVersionInfoBits(int version) noexcept;

/**
 * Paints `matrix` centered within `bounds` with an integer module scale and a mandatory
 * 4-module quiet zone around all four edges.
 */
void paintQrCode(QPainter &painter,
                 const QRectF &bounds,
                 const QrMatrix &matrix,
                 const QColor &darkColor = QColor(0x11, 0x10, 0x16),
                 const QColor &lightColor = QColor(0xFA, 0xF9, 0xF5));

} // namespace GhosttyUnionHandoff
