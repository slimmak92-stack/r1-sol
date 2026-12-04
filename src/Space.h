#pragma once
#include <cstdint>

#include <cstddef>


namespace acoustics {

// From SOLS Mixer.h (the only things Space needs from it).
constexpr int kVoices = 6, kGunVoices = 4, kAllVoices = kVoices + kGunVoices, kRoutePaths = 2, kTapPaths = 8;
struct Room { float t60 = 0.5f, t60High = 0.25f, gain = 0.0f, predelay = 0.01f; };

constexpr uint32_t kUnset = 0xFFFFFFFFu;   // "not given": never a real address or offset
// Game values that are in neither SOLS nor chabar sources (SOLS got them from plugin-sdk). Space stays off until all three are set.
struct LosLayout {
    uint32_t ignoreEntity = kUnset;   // runtime VA of CWorld::pIgnoreEntity (a CEntity*), in gta_sa.exe 1.0 US
    uint32_t normalAt     = kUnset;   // offset of the hit normal (3 floats) inside CColPoint
    uint32_t surfaceBAt   = kUnset;   // offset of m_nSurfaceTypeB (1 byte) inside CColPoint
};
struct SpaceFaults { unsigned losFaults, badHits; };

void Configure(const LosLayout& l);
// Validates everything it can, then arms the module. losHead: optional first bytes of CWorld::ProcessLineOfSight at 0x56BA00 (<= 16) to verify.
bool Init(void (*log)(const char* line), const uint8_t* losHead = nullptr, size_t losHeadLen = 0);
bool Ready();
SpaceFaults Faults();

struct Vec {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    Vec operator+(const Vec& o) const { return { x + o.x, y + o.y, z + o.z }; }
    Vec operator-(const Vec& o) const { return { x - o.x, y - o.y, z - o.z }; }
    Vec operator*(float k) const { return { x * k, y * k, z * k }; }
    float Dot(const Vec& o) const { return x * o.x + y * o.y + z * o.z; }
    float Len() const;
    Vec Unit() const;
};

struct Pose {
    uint32_t key = 0;
    Vec pos;
    void* self = nullptr;
    float radius = 45.0f;
    bool inside = false, prime = false;
    float spread = 1.0f;
};

struct Tuning { float occlusion = 1.0f, transmit = 1.0f, echo = 1.0f, route = 1.0f, reverb = 1.0f, wall = 1.0f; int rays = 20; bool idle = false; };

struct Heard { float g[3] = { 1.0f, 1.0f, 1.0f }; float vis = 1.0f; };
struct Arrival { uint32_t key = 0; Vec from; float length = 0.0f; float g[3] = {}; };

struct SpaceStat { int rays; float ms; float vis; float open; float t60; int planes; int taps; int routes; const char* material; };

void SpaceReset();
void SpaceRun(const Vec& ear, void* ignore, const Pose* poses, int count, const Tuning& tune, float maxMs);
Heard SpaceDirect(uint32_t key);
void SpaceTaps(uint32_t key, Arrival (&out)[kTapPaths]);
void SpaceRoutes(uint32_t key, Arrival (&out)[kRoutePaths]);
Room SpaceRoom();
SpaceStat SpaceStats();

}

