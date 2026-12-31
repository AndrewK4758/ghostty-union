#include "QrCodeEncoder.h"
#include "QrCodeTables.h"

#include <QPainter>

#include <algorithm>
#include <cstdlib>

namespace GhosttyUnionHandoff {

using Detail::VersionSpec;
using Detail::alignmentCenters;
using Detail::specFor;
using Detail::totalDataBytes;

namespace {

uint8_t gfMul(uint8_t a, uint8_t b) noexcept {
    uint8_t p = 0;
    for (int i = 0; i < 8; ++i) {
        if (b & 1u) {
            p ^= a;
        }
        const bool hi = (a & 0x80u) != 0;
        a = static_cast<uint8_t>(a << 1);
        if (hi) {
            a ^= 0x1Du; // x^8 + x^4 + x^3 + x^2 + 1 (0x11D)
        }
        b >>= 1;
    }
    return p;
}

std::vector<uint8_t> rsGenerator(int degree) {
    std::vector<uint8_t> gen(static_cast<size_t>(degree), 0);
    gen.back() = 1;
    uint8_t root = 1;
    for (int i = 0; i < degree; ++i) {
        for (size_t j = 0; j < gen.size(); ++j) {
            gen[j] = gfMul(gen[j], root);
            if (j + 1 < gen.size()) {
                gen[j] ^= gen[j + 1];
            }
        }
        root = gfMul(root, 0x02u);
    }
    return gen;
}

std::vector<uint8_t> rsRemainder(const std::vector<uint8_t> &data, const std::vector<uint8_t> &gen) {
    std::vector<uint8_t> rem(gen.size(), 0);
    for (const uint8_t byte : data) {
        const uint8_t factor = byte ^ rem[0];
        rem.erase(rem.begin());
        rem.push_back(0);
        for (size_t j = 0; j < gen.size(); ++j) {
            rem[j] ^= gfMul(gen[j], factor);
        }
    }
    return rem;
}

void appendBits(std::vector<uint8_t> &bits, uint32_t value, int count) {
    for (int i = count - 1; i >= 0; --i) {
        bits.push_back(static_cast<uint8_t>((value >> i) & 1u));
    }
}

std::vector<uint8_t> buildDataCodewords(const QByteArray &payload, int version, int capBytes) {
    std::vector<uint8_t> bits;
    bits.reserve(static_cast<size_t>(capBytes) * 8u);
    appendBits(bits, 0b0100u, 4); // Byte mode
    appendBits(bits, static_cast<uint32_t>(payload.size()), version <= 9 ? 8 : 16);
    for (const char ch : payload) {
        appendBits(bits, static_cast<uint8_t>(ch), 8);
    }
    const size_t capBits = static_cast<size_t>(capBytes) * 8u;
    const size_t term = std::min<size_t>(4u, capBits - bits.size());
    appendBits(bits, 0u, static_cast<int>(term));
    while ((bits.size() % 8u) != 0u) {
        bits.push_back(0u);
    }
    std::vector<uint8_t> cw;
    cw.reserve(static_cast<size_t>(capBytes));
    for (size_t i = 0; i < bits.size(); i += 8u) {
        uint8_t b = 0;
        for (size_t k = 0; k < 8u; ++k) {
            b = static_cast<uint8_t>((b << 1) | bits[i + k]);
        }
        cw.push_back(b);
    }
    constexpr uint8_t kPad[2] = {0xECu, 0x11u};
    size_t padIdx = 0;
    while (static_cast<int>(cw.size()) < capBytes) {
        cw.push_back(kPad[padIdx++ & 1u]);
    }
    return cw;
}

std::vector<uint8_t> interleaveWithEcc(const std::vector<uint8_t> &dataCw, const VersionSpec &spec) {
    const std::vector<uint8_t> gen = rsGenerator(spec.ecPerBlock);
    const int totalBlocks = spec.g1Blocks + spec.g2Blocks;
    std::vector<std::vector<uint8_t>> dataBlocks;
    std::vector<std::vector<uint8_t>> eccBlocks;
    dataBlocks.reserve(static_cast<size_t>(totalBlocks));
    eccBlocks.reserve(static_cast<size_t>(totalBlocks));

    size_t offset = 0;
    int maxData = 0;
    for (int i = 0; i < totalBlocks; ++i) {
        const int len = (i < spec.g1Blocks) ? spec.g1Data : spec.g2Data;
        maxData = std::max(maxData, len);
        std::vector<uint8_t> blk(dataCw.begin() + static_cast<std::ptrdiff_t>(offset),
                                 dataCw.begin() + static_cast<std::ptrdiff_t>(offset + len));
        offset += static_cast<size_t>(len);
        eccBlocks.push_back(rsRemainder(blk, gen));
        dataBlocks.push_back(std::move(blk));
    }

    std::vector<uint8_t> out;
    out.reserve(dataCw.size() + static_cast<size_t>(totalBlocks * spec.ecPerBlock));
    for (int col = 0; col < maxData; ++col) {
        for (int b = 0; b < totalBlocks; ++b) {
            if (col < static_cast<int>(dataBlocks[static_cast<size_t>(b)].size())) {
                out.push_back(dataBlocks[static_cast<size_t>(b)][static_cast<size_t>(col)]);
            }
        }
    }
    for (int col = 0; col < spec.ecPerBlock; ++col) {
        for (int b = 0; b < totalBlocks; ++b) {
            out.push_back(eccBlocks[static_cast<size_t>(b)][static_cast<size_t>(col)]);
        }
    }
    return out;
}

class Builder {
public:
    explicit Builder(int version)
        : size(4 * version + 17),
          modules(static_cast<size_t>(size * size), 0),
          isFunc(static_cast<size_t>(size * size), 0) {}

    void setFunc(int x, int y, bool dark) {
        if (x < 0 || y < 0 || x >= size || y >= size) return;
        const size_t idx = static_cast<size_t>(y * size + x);
        modules[idx] = dark ? 1u : 0u;
        isFunc[idx] = 1u;
    }

    void drawFinder(int ox, int oy) {
        for (int dy = -1; dy <= 7; ++dy) {
            for (int dx = -1; dx <= 7; ++dx) {
                const int x = ox + dx;
                const int y = oy + dy;
                if (x < 0 || y < 0 || x >= size || y >= size) continue;
                const bool inBorder = (dx == 0 || dx == 6 || dy == 0 || dy == 6);
                const bool inCore = (dx >= 2 && dx <= 4 && dy >= 2 && dy <= 4);
                const bool inside = (dx >= 0 && dx <= 6 && dy >= 0 && dy <= 6);
                setFunc(x, y, inside && (inBorder || inCore));
            }
        }
    }

    void drawAlignment(int cx, int cy) {
        for (int dy = -2; dy <= 2; ++dy) {
            for (int dx = -2; dx <= 2; ++dx) {
                const int d = std::max(std::abs(dx), std::abs(dy));
                setFunc(cx + dx, cy + dy, d != 1);
            }
        }
    }

    void drawFunctionPatterns(int version) {
        drawFinder(0, 0);
        drawFinder(size - 7, 0);
        drawFinder(0, size - 7);
        for (int i = 8; i < size - 8; ++i) {
            const bool dark = (i % 2) == 0;
            setFunc(i, 6, dark);
            setFunc(6, i, dark);
        }
        const auto centers = alignmentCenters(version);
        for (size_t i = 0; i < centers.size(); ++i) {
            for (size_t j = 0; j < centers.size(); ++j) {
                const bool isFinderCorner =
                    (i == 0 && j == 0) ||
                    (i == 0 && j == centers.size() - 1) ||
                    (i == centers.size() - 1 && j == 0);
                if (!isFinderCorner) {
                    drawAlignment(centers[i], centers[j]);
                }
            }
        }
        // Reserve format info strips + mandatory dark module.
        for (int i = 0; i <= 8; ++i) {
            if (i != 6) {
                setFunc(8, i, false);
                setFunc(i, 8, false);
            }
        }
        for (int i = 0; i < 8; ++i) {
            setFunc(size - 1 - i, 8, false);
            if (i < 7) setFunc(8, size - 1 - i, false);
        }
        setFunc(8, size - 8, true);
        if (version >= 7) {
            const uint32_t vbits = qrVersionInfoBits(version);
            for (int i = 0; i < 18; ++i) {
                const bool dark = ((vbits >> i) & 1u) != 0;
                setFunc(size - 11 + (i % 3), i / 3, dark);
                setFunc(i / 3, size - 11 + (i % 3), dark);
            }
        }
    }

    void placeCodewords(const std::vector<uint8_t> &codewords) {
        size_t bitIdx = 0;
        const size_t totalBits = codewords.size() * 8u;
        bool upward = true;
        for (int right = size - 1; right >= 1; right -= 2) {
            if (right == 6) right = 5;
            for (int step = 0; step < size; ++step) {
                const int y = upward ? (size - 1 - step) : step;
                for (int dx = 0; dx < 2; ++dx) {
                    const int x = right - dx;
                    const size_t idx = static_cast<size_t>(y * size + x);
                    if (isFunc[idx]) continue;
                    bool dark = false;
                    if (bitIdx < totalBits) {
                        dark = ((codewords[bitIdx >> 3] >> (7 - (bitIdx & 7))) & 1u) != 0;
                        ++bitIdx;
                    }
                    modules[idx] = dark ? 1u : 0u;
                }
            }
            upward = !upward;
        }
    }

    void drawFormatInfo(QrEccLevel ecc, int mask) {
        const uint16_t bits = qrFormatInfoBits(ecc, mask);
        for (int i = 0; i <= 5; ++i) setFunc(8, i, ((bits >> i) & 1u) != 0);
        setFunc(8, 7, ((bits >> 6) & 1u) != 0);
        setFunc(8, 8, ((bits >> 7) & 1u) != 0);
        setFunc(7, 8, ((bits >> 8) & 1u) != 0);
        for (int i = 9; i < 15; ++i) setFunc(14 - i, 8, ((bits >> i) & 1u) != 0);
        for (int i = 0; i < 8; ++i) setFunc(size - 1 - i, 8, ((bits >> i) & 1u) != 0);
        for (int i = 8; i < 15; ++i) setFunc(8, size - 15 + i, ((bits >> i) & 1u) != 0);
        setFunc(8, size - 8, true);
    }

    void applyMask(int mask) {
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const size_t idx = static_cast<size_t>(y * size + x);
                if (isFunc[idx]) continue;
                bool flip = false;
                switch (mask) {
                case 0: flip = ((x + y) % 2) == 0; break;
                case 1: flip = (y % 2) == 0; break;
                case 2: flip = (x % 3) == 0; break;
                case 3: flip = ((x + y) % 3) == 0; break;
                case 4: flip = ((y / 2 + x / 3) % 2) == 0; break;
                case 5: flip = (((x * y) % 2) + ((x * y) % 3)) == 0; break;
                case 6: flip = ((((x * y) % 2) + ((x * y) % 3)) % 2) == 0; break;
                case 7: flip = ((((x + y) % 2) + ((x * y) % 3)) % 2) == 0; break;
                default: break;
                }
                if (flip) modules[idx] ^= 1u;
            }
        }
    }

    [[nodiscard]] int penalty() const {
        int score = 0;
        auto mod = [&](int x, int y) { return modules[static_cast<size_t>(y * size + x)] != 0; };
        for (int axis = 0; axis < 2; ++axis) {
            for (int i = 0; i < size; ++i) {
                bool prev = (axis == 0) ? mod(0, i) : mod(i, 0);
                int run = 1;
                for (int j = 1; j < size; ++j) {
                    const bool cur = (axis == 0) ? mod(j, i) : mod(i, j);
                    if (cur == prev) {
                        ++run;
                        if (run == 5) score += 3;
                        else if (run > 5) score += 1;
                    } else {
                        prev = cur;
                        run = 1;
                    }
                }
            }
        }
        for (int y = 0; y < size - 1; ++y) {
            for (int x = 0; x < size - 1; ++x) {
                const bool c = mod(x, y);
                if (c == mod(x + 1, y) && c == mod(x, y + 1) && c == mod(x + 1, y + 1)) score += 3;
            }
        }
        int darkCount = 0;
        for (const uint8_t m : modules) darkCount += (m != 0) ? 1 : 0;
        const int total = size * size;
        const int k = std::abs(darkCount * 20 - total * 10) / total;
        return score + k * 10;
    }

    int size;
    std::vector<uint8_t> modules;
    std::vector<uint8_t> isFunc;
};

int chooseVersion(int payloadLen, QrEccLevel ecc) noexcept {
    for (int v = 1; v <= 15; ++v) {
        const int headerBits = 4 + (v <= 9 ? 8 : 16);
        const int capBytes = totalDataBytes(specFor(v, ecc));
        if (headerBits + payloadLen * 8 <= capBytes * 8) {
            return v;
        }
    }
    return 0;
}

} // namespace

QrMatrix encodeQrByteMode(const QByteArray &payload, QrEccLevel preferredEcc) {
    if (payload.isEmpty()) return {};
    QrEccLevel ecc = preferredEcc;
    int version = chooseVersion(static_cast<int>(payload.size()), ecc);
    if (version == 0 && ecc == QrEccLevel::Medium) {
        ecc = QrEccLevel::Low;
        version = chooseVersion(static_cast<int>(payload.size()), ecc);
    }
    if (version == 0) return {};

    const VersionSpec &spec = specFor(version, ecc);
    const std::vector<uint8_t> dataCw = buildDataCodewords(payload, version, totalDataBytes(spec));
    const std::vector<uint8_t> fullCw = interleaveWithEcc(dataCw, spec);

    Builder base(version);
    base.drawFunctionPatterns(version);
    base.placeCodewords(fullCw);

    int bestMask = 0;
    int bestPenalty = 0x7FFFFFFF;
    std::vector<uint8_t> bestModules;
    for (int mask = 0; mask < 8; ++mask) {
        Builder cand = base;
        cand.applyMask(mask);
        cand.drawFormatInfo(ecc, mask);
        const int p = cand.penalty();
        if (p < bestPenalty) {
            bestPenalty = p;
            bestMask = mask;
            bestModules = std::move(cand.modules);
        }
    }
    return QrMatrix{version, base.size, bestMask, ecc, std::move(bestModules)};
}

QrMatrix encodeQrText(const QString &text, QrEccLevel preferredEcc) {
    return encodeQrByteMode(text.toUtf8(), preferredEcc);
}

} // namespace GhosttyUnionHandoff
