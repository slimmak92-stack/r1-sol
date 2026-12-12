#pragma once
// Pure helpers for the vehicle grime texture: no game memory, no Windows, checkable with tools/dirtgrunge_selftest.cpp.
// Some vehicle.txd files ship "vehiclegrunge256" as a solid white square (no dirt at all). The Dirt module then has
// nothing to rebuild the grime levels from, so it generates this tileable dirt pattern instead.
#include <cstdint>

namespace dirt {

// True when every pixel is (near) white: the texture carries no dirt. px is B,G,R,X per pixel.
inline bool IsBlankGrunge(const uint8_t* px, int w, int h) {
    if (!px || w <= 0 || h <= 0) return true;
    for (int i = 0; i < w * h; ++i)
        if (px[i * 4] < 250 || px[i * 4 + 1] < 250 || px[i * 4 + 2] < 250) return false;
    return true;
}

namespace grunge_detail {

inline uint32_t Hash(uint32_t x, uint32_t y, uint32_t seed) {
    uint32_t h = x * 374761393u + y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

inline float Smooth(float t) { return t * t * (3.0f - 2.0f * t); }

// Value noise on a wrapping lattice of `period` cells, so the 256x256 texture tiles without seams.
inline float Noise(float fx, float fy, int period, uint32_t seed) {
    const float x = fx * period, y = fy * period;
    const int x0 = static_cast<int>(x), y0 = static_cast<int>(y);
    const float tx = Smooth(x - x0), ty = Smooth(y - y0);
    auto cell = [&](int cx, int cy) {
        return (Hash(static_cast<uint32_t>(cx % period), static_cast<uint32_t>(cy % period), seed) & 0xFFFFu) / 65535.0f;
    };
    const float a = cell(x0, y0), b = cell(x0 + 1, y0), c = cell(x0, y0 + 1), d = cell(x0 + 1, y0 + 1);
    return (a + (b - a) * tx) + ((c + (d - c) * tx) - (a + (b - a) * tx)) * ty;
}

}  // namespace grunge_detail

// Fills a w*h B,G,R,X buffer with tileable brownish-grey dirt: 255 = clean, lower = dirtier.
// The Dirt module blends it from white (level 0) to this full pattern (level 15).
inline void GenerateGrunge(uint8_t* px, int w, int h) {
    using namespace grunge_detail;
    if (!px || w <= 0 || h <= 0) return;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float fx = static_cast<float>(x) / w, fy = static_cast<float>(y) / h;
            // big blotches + mid streaks + fine speckle
            float n = 0.50f * Noise(fx, fy, 4, 11) + 0.28f * Noise(fx, fy, 8, 23) + 0.14f * Noise(fx, fy, 16, 37)
                    + 0.08f * Noise(fx, fy, 64, 53);
            // push contrast so some areas stay clean and some are caked
            float v = (n - 0.30f) / 0.45f;
            v = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
            v = Smooth(v);
            const float grey = 235.0f - 165.0f * v;          // 235 (light film) .. 70 (thick dirt)
            uint8_t* p = px + (y * w + x) * 4;
            p[0] = static_cast<uint8_t>(grey * 0.80f);       // B
            p[1] = static_cast<uint8_t>(grey * 0.90f);       // G
            p[2] = static_cast<uint8_t>(grey);               // R (brownish tint)
            p[3] = 255;
        }
    }
}

}  // namespace dirt
