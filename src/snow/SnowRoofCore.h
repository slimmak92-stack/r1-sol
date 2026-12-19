#pragma once
#include <cstdint>

namespace snowroof {

constexpr int kPts = 8;

struct P3 { float x, y, z; };
struct Picks { int n; float step, next, acc; P3 at[kPts]; };

inline float Draw(uint32_t h) { return (static_cast<float>(h >> 8) + 0.5f) * (1.0f / 16777216.0f); }
inline float Frac(float v) { return v - static_cast<float>(static_cast<int>(v)); }

inline void Begin(Picks& p, float total, uint32_t h) {
    p.n = 0;
    p.acc = 0.0f;
    p.step = total > 0.0f ? total / kPts : 0.0f;
    p.next = p.step * (0.05f + 0.9f * Draw(h));
}

inline void Offer(Picks& p, float w, uint32_t hs, uint32_t ht, const P3& a, const P3& b, const P3& c) {
    if (!(w > 0.0f) || !(p.step > 0.0f)) return;
    p.acc += w;
    const float s0 = Draw(hs), t0 = Draw(ht);
    while (p.n < kPts && p.next < p.acc) {
        float s = Frac(s0 + 0.7548777f * p.n), t = Frac(t0 + 0.5698403f * p.n);
        if (s + t > 1.0f) {
            s = 1.0f - s;
            t = 1.0f - t;
        }
        p.at[p.n++] = { a.x + s * (b.x - a.x) + t * (c.x - a.x), a.y + s * (b.y - a.y) + t * (c.y - a.y), a.z + s * (b.z - a.z) + t * (c.z - a.z) };
        p.next += p.step;
    }
}

enum Vote { V_OPEN, V_DRY, V_ASK };

inline Vote Tally(int hits, int misses, int pts) {
    if (pts <= 0) return V_OPEN;
    const int need = pts >= 4 ? pts - 1 : pts;
    if (hits >= need) return V_DRY;
    if (misses > pts - need) return V_OPEN;
    return V_ASK;
}

static_assert(kPts == 8, "Nth's order is for 8 points");
inline int Nth(int i, int n) {
    static const int kOrder[kPts] = { 0, 4, 2, 6, 1, 5, 3, 7 };
    return n == kPts ? kOrder[i] : i;
}

constexpr int kQuick = 3;
inline bool Quick(int hits, int misses, int pts) { return pts > kQuick && hits >= kQuick && misses == 0; }

}
