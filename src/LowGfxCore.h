#pragma once

#include <cstdint>
#include <cstring>

namespace lowgfx {

constexpr float kLodMetersPerScale = 750.0f, kLodScaleMax = 1.8f;
constexpr int   kLodCapMinPct = 50;

inline float LodTarget(int meters, float menu, int capPct) {
    float want = menu;
    if (meters > 0) {
        want = meters / kLodMetersPerScale;
        if (want > kLodScaleMax) want = kLodScaleMax;
        if (want < menu) want = menu;
    }
    if (capPct > 0) {
        const float cap = capPct < kLodCapMinPct ? kLodCapMinPct / 100.0f : capPct / 100.0f;
        if (want > cap) want = cap;
    }
    return want;
}

constexpr size_t  kGrassLen = 6;
constexpr uint8_t kGrassOn[kGrassLen]  = { 0x0F, 0x84, 0x30, 0x03, 0x00, 0x00 };
constexpr uint8_t kGrassOff[kGrassLen] = { 0x90, 0xE9, 0x30, 0x03, 0x00, 0x00 };

enum GrassStep { kGrassNone, kGrassWrite, kGrassForeign };

inline GrassStep Grass(bool off, bool& isOff, const uint8_t* mem, const uint8_t*& bytes) {
    if (off == isOff) return kGrassNone;
    isOff = off;
    if (std::memcmp(mem, off ? kGrassOn : kGrassOff, kGrassLen) != 0) return kGrassForeign;
    bytes = off ? kGrassOff : kGrassOn;
    return kGrassWrite;
}

}
