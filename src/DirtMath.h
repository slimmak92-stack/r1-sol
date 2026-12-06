#pragma once
// Pure helpers for the driving-dirt buildup: no game memory, no Windows, checkable with tools/dirtmath_selftest.cpp.
#include <cmath>

namespace dirt {

// CVehicle::Render applies (int)level & 0xF, so 16.0 would wrap back to a clean car: never store above 15.
constexpr float kMaxLevel = 15.0f;
// Plausibility bounds for values read from the game (game units per time step; one unit is about one metre).
constexpr float kMaxSpeedPerStep = 10.0f;
constexpr float kMaxTimeStep = 10.0f;

inline float ClampLevel(float v) {
    if (!std::isfinite(v) || v < 0.0f) return 0.0f;
    return v > kMaxLevel ? kMaxLevel : v;
}

// Distance covered in one frame: |moveSpeed| * timeStep (that is how the game advances a position).
// Returns 0 for non-finite or absurd input, so a bad read never turns into dirt.
inline float FrameMetres(float vx, float vy, float vz, float timeStep) {
    if (!std::isfinite(vx) || !std::isfinite(vy) || !std::isfinite(vz) || !std::isfinite(timeStep)) return 0.0f;
    if (!(timeStep > 0.0f) || timeStep > kMaxTimeStep) return 0.0f;
    const float len = std::sqrt(vx * vx + vy * vy + vz * vz);
    if (len > kMaxSpeedPerStep) return 0.0f;
    return len * timeStep;
}

// Dirt levels gained for driving `metres`. metresPerLevel <= 0 turns the buildup off.
inline float DriveGain(float metres, float metresPerLevel, float rate) {
    if (!std::isfinite(metres) || metres <= 0.0f || !(metresPerLevel > 0.0f) || !std::isfinite(rate) || rate <= 0.0f) return 0.0f;
    return metres / metresPerLevel * rate;
}

}  // namespace dirt
