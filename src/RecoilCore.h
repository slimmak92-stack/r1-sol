#pragma once
// Pure recoil maths for Recoil.cpp (no game access, checked natively by tools/recoil_selftest.cpp).
// Ported from the supplied Recoil.inl: same springs, same kick table, same constants. Angles are in degrees.
#include <cstdint>

namespace recoilcore {

struct Spring { float x = 0.0f, v = 0.0f; };

constexpr float kKickW = 22.0f, kShakeW = 70.0f, kShakeZ = 0.22f, kClimbW = 7.0f, kKickMax = 8.0f;
constexpr float kE = 2.71828f;
constexpr float kDriverLift = 1.5f, kDriverShake = 2.0f;

struct Kick { float lift, shake, climb; };

inline Kick KickFor(int type) {
    switch (type) {
        case 22: return { 1.3f, 0.45f, 0.0f };   case 23: return { 1.0f, 0.35f, 0.0f };    // pistols
        case 24: return { 2.6f, 0.9f, 0.0f };                                              // Deagle
        case 25: return { 2.8f, 1.2f, 0.0f };    case 26: return { 3.0f, 1.3f, 0.0f };     // shotguns
        case 27: return { 2.0f, 0.9f, 0.0f };
        case 28: case 32: return { 0.35f, 0.3f, 0.25f };                                   // Uzi, TEC-9
        case 29: return { 0.35f, 0.28f, 0.22f };                                           // MP5
        case 30: return { 0.55f, 0.4f, 0.3f };   case 31: return { 0.5f, 0.35f, 0.25f };   // AK, M4
        case 33: return { 2.0f, 0.8f, 0.0f };    case 34: return { 2.4f, 0.9f, 0.0f };     // rifle, sniper
        case 38: return { 0.2f, 0.35f, 0.15f };                                            // minigun
    }
    return { 0.0f, 0.0f, 0.0f };
}

struct State {
    Spring kickP, kickY, shakeP, shakeY, climb;
    uint32_t rng = 0x9E3779B9u;
    float appliedP = 0.0f, appliedY = 0.0f;   // what has already been pushed into the camera
};

inline float Rand(State& s) {                  // -1..1
    s.rng ^= s.rng << 13; s.rng ^= s.rng >> 17; s.rng ^= s.rng << 5;
    return static_cast<float>(static_cast<int>(s.rng % 201u) - 100) / 100.0f;
}

// One shot. `scale` = strength * steadiness (1.0 = as in the table).
inline void OnShot(State& s, int weaponType, bool driver, float scale) {
    Kick k = KickFor(weaponType);
    if (driver) { k.lift *= kDriverLift; k.shake *= kDriverShake; k.climb *= kDriverLift; }
    k.lift *= scale; k.shake *= scale; k.climb *= scale;
    if (k.lift > 0.0f) {
        s.kickP.v += k.lift * kKickW * kE;
        s.kickY.v += k.lift * kKickW * kE * Rand(s) / 3.0f;
    }
    if (k.shake > 0.0f) {
        s.shakeP.v += k.shake * kShakeW * (0.6f + 0.4f * (Rand(s) + 1.0f) * 0.5f);
        s.shakeY.v += k.shake * kShakeW * 0.6f * Rand(s);
    }
    if (k.climb > 0.0f) s.climb.v += k.climb * kClimbW * kE;
}

inline void StepOne(Spring& sp, float w, float zeta, float dt) {
    const float a = -w * w * sp.x - 2.0f * zeta * w * sp.v;
    sp.v += a * dt;
    sp.x += sp.v * dt;
    if (sp.x > kKickMax) { sp.x = kKickMax; if (sp.v > 0.0f) sp.v = 0.0f; }
    if (sp.x < -kKickMax) { sp.x = -kKickMax; if (sp.v < 0.0f) sp.v = 0.0f; }
}

// Fixed small substeps: the shake spring (w = 70) is unstable with a plain 20-100 ms step.
inline void Step(State& s, float dt) {
    if (dt <= 0.0f) return;
    if (dt > 0.1f) dt = 0.1f;
    constexpr float kSub = 0.004f;
    while (dt > 0.0f) {
        const float h = dt < kSub ? dt : kSub;
        StepOne(s.kickP, kKickW, 1.0f, h);
        StepOne(s.kickY, kKickW, 1.0f, h);
        StepOne(s.shakeP, kShakeW, kShakeZ, h);
        StepOne(s.shakeY, kShakeW, kShakeZ, h);
        StepOne(s.climb, kClimbW, 1.0f, h);
        dt -= h;
    }
}

inline float Pitch(const State& s) { return s.kickP.x + s.shakeP.x + s.climb.x; }
inline float Yaw(const State& s) { return s.kickY.x + s.shakeY.x; }

}  // namespace recoilcore
