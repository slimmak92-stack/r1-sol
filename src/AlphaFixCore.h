#pragma once

#include <cstdint>

namespace alphafix {

constexpr uint32_t kSolid = 250;

constexpr uint32_t kCmpLess = 2, kCmpGreater = 5, kCmpGreaterEqual = 7;
constexpr uint32_t kBlendSrcAlpha = 5, kBlendInvSrcAlpha = 6;

struct States {
    uint32_t blend, alphaTest, zEnable, zWrite, srcBlend, destBlend, alphaFunc, alphaRef;
};

inline bool ShouldSplit(const States& s) {
    return s.blend && s.alphaTest && s.zEnable && s.zWrite &&
           s.srcBlend == kBlendSrcAlpha && s.destBlend == kBlendInvSrcAlpha &&
           (s.alphaFunc == kCmpGreater || s.alphaFunc == kCmpGreaterEqual) && s.alphaRef > 0 && s.alphaRef < kSolid;
}

}
