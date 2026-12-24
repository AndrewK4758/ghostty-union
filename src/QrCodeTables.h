#pragma once

#include "QrCodeEncoder.h"

#include <array>
#include <vector>

namespace GhosttyUnionHandoff::Detail {

struct VersionSpec {
    int ecPerBlock;
    int g1Blocks;
    int g1Data;
    int g2Blocks;
    int g2Data;
};

// ISO/IEC 18004 Table 9 for versions 1..15.
inline constexpr std::array<VersionSpec, 15> kEccMediumSpecs = {{
    {10, 1, 16, 0, 0},  {16, 1, 28, 0, 0},  {26, 1, 44, 0, 0},
    {18, 2, 32, 0, 0},  {24, 2, 43, 0, 0},  {16, 4, 27, 0, 0},
    {18, 4, 31, 0, 0},  {22, 2, 38, 2, 39}, {22, 3, 36, 2, 37},
    {26, 4, 43, 1, 44}, {30, 1, 50, 4, 51}, {22, 6, 36, 2, 37},
    {22, 8, 37, 1, 38}, {24, 4, 40, 5, 41}, {24, 5, 41, 5, 42},
}};

inline constexpr std::array<VersionSpec, 15> kEccLowSpecs = {{
    {7,  1, 19,  0, 0},   {10, 1, 34,  0, 0},   {15, 1, 55,  0, 0},
    {20, 1, 80,  0, 0},   {26, 1, 108, 0, 0},   {18, 2, 68,  0, 0},
    {20, 2, 78,  0, 0},   {24, 2, 97,  0, 0},   {30, 2, 116, 0, 0},
    {18, 2, 68,  2, 69},  {20, 4, 81,  0, 0},   {24, 2, 92,  2, 93},
    {26, 4, 107, 0, 0},   {30, 3, 115, 1, 116}, {22, 5, 87,  1, 88},
}};

inline std::vector<int> alignmentCenters(int version) {
    switch (version) {
    case 1:  return {};
    case 2:  return {6, 18};
    case 3:  return {6, 22};
    case 4:  return {6, 26};
    case 5:  return {6, 30};
    case 6:  return {6, 34};
    case 7:  return {6, 22, 38};
    case 8:  return {6, 24, 42};
    case 9:  return {6, 26, 46};
    case 10: return {6, 28, 50};
    case 11: return {6, 30, 54};
    case 12: return {6, 32, 58};
    case 13: return {6, 34, 62};
    case 14: return {6, 26, 46, 66};
    case 15: return {6, 26, 48, 70};
    default: return {};
    }
}

inline const VersionSpec &specFor(int version, QrEccLevel ecc) {
    return (ecc == QrEccLevel::Low) ? kEccLowSpecs[static_cast<size_t>(version - 1)]
                                    : kEccMediumSpecs[static_cast<size_t>(version - 1)];
}

inline int totalDataBytes(const VersionSpec &s) noexcept {
    return s.g1Blocks * s.g1Data + s.g2Blocks * s.g2Data;
}

} // namespace GhosttyUnionHandoff::Detail
