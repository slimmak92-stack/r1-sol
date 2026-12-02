// Ported from SOLS.asi Main.cpp (CityDragSet, SwimCapSet / SwimResistanceCapped, EnsureCameraObjectHook). SOLS switched the first two from
// server flags (no_city_drag, swim_cap) each frame; here chabar.ini decides once at start-up.
#include "GameTweaks.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "GameSites.h"

namespace gametweaks {
namespace {

using gamesites::Logf;

gamesites::LogFn g_log = nullptr;
Options g_opt{};

// ---- city drag --------------------------------------------------------------------------------------------------------------
constexpr uintptr_t kFnExtraAirResistance = 0x72DDD0;   // CCullZones::DoExtraAirResistanceForPlayer
const uint8_t kAirResStock[3] = { 0xA1, 0xB8, 0x7A };
const uint8_t kAirResOff[3]   = { 0x31, 0xC0, 0xC3 };   // xor eax,eax / ret

void InstallCityDrag() {
    if (gamesites::HeadIs(kFnExtraAirResistance, kAirResOff, sizeof kAirResOff)) {
        Logf(g_log, "city drag: already off (another mod, or an earlier run)");
        return;
    }
    if (!gamesites::HeadIs(kFnExtraAirResistance, kAirResStock, sizeof kAirResStock)) {
        Logf(g_log, "city drag: CCullZones::DoExtraAirResistanceForPlayer is not the 1.0 US code -- left alone");
        return;
    }
    Logf(g_log, gamesites::WriteCode(kFnExtraAirResistance, kAirResOff, sizeof kAirResOff)
        ? "city drag: off -- cars keep their top speed on the streets GTA slows" : "city drag: patch FAILED");
}

// ---- swim cap -----------------------------------------------------------------------------------------------------------------
constexpr uintptr_t kSwimCallSite     = 0x68B4AB;   // the call to the swim resistance function
constexpr uintptr_t kFnSwimResistance = 0x68A1D0;   // thiscall(task, ped)
volatile LONG g_swimSaid = 0;

void __fastcall SwimResistanceCapped(void* task, void*, void* ped) {
    reinterpret_cast<void(__thiscall*)(void*, void*)>(kFnSwimResistance)(task, ped);
    if (ped != *reinterpret_cast<void* const*>(gamesites::kPlayerPed)) return;
    if (*reinterpret_cast<const uint16_t*>(reinterpret_cast<uintptr_t>(task) + 0xA) == 5) return;
    float* v = reinterpret_cast<float*>(reinterpret_cast<uintptr_t>(ped) + 0x44);   // m_vecMoveSpeed
    const float h = std::sqrt(v[0] * v[0] + v[1] * v[1]);
    if (!(h > g_opt.swimCapStep)) return;
    v[0] *= g_opt.swimCapStep / h;
    v[1] *= g_opt.swimCapStep / h;
    if (InterlockedExchange(&g_swimSaid, 1) == 0)
        Logf(g_log, "swim cap: %.0f km/h brought down to %.0f", h * 180.0f, g_opt.swimCapStep * 180.0f);
}

void InstallSwimCap() {
    uintptr_t target = 0;
    if (!gamesites::ReadCallTarget(kSwimCallSite, target) || target != kFnSwimResistance) {
        Logf(g_log, "swim cap: the call at %08X is not the stock call to %08X (target %08X) -- left alone",
             static_cast<unsigned>(kSwimCallSite), static_cast<unsigned>(kFnSwimResistance), static_cast<unsigned>(target));
        return;
    }
    if (gamesites::WriteCallTarget(kSwimCallSite, reinterpret_cast<uintptr_t>(&SwimResistanceCapped)))
        Logf(g_log, "swim cap: on -- the player swims at most %.0f km/h", g_opt.swimCapStep * 180.0f);
    else
        Logf(g_log, "swim cap: patch FAILED");
}

// ---- camera and big objects ---------------------------------------------------------------------------------------------------
constexpr uintptr_t kFnCameraIgnoreObject  = 0x563F40;   // CWorld::CameraToIgnoreThisObject, cdecl(CEntity*)
constexpr uintptr_t kFnCamVehicleModeCases = 0x50CDE0;   // CCamera::CameraVehicleModeSpecialCases(CVehicle*), thiscall
constexpr uintptr_t kCamCollideWithObjects = 0x8A5B15;   // CCollision::bCamCollideWithObjects
constexpr uintptr_t kFrameCounter          = 0xB7CB4C;   // CTimer::m_FrameCounter
constexpr float     kCamObjectMinRadius    = 2.0f;       // SOLS.asi: a 3.2 m wall piece (19353) is 2.37
SafetyHookInline g_camIgnoreHook{}, g_camVehModeHook{};
volatile uint32_t g_camFastFrame = 0xFFFFFFFF;

bool BigStillObject(const uint8_t* ent) {
    if ((ent[0x36] & 7) != 4 || !(ent[0x1C] & 1)) return false;                    // an object, bUsesCollision
    if (*reinterpret_cast<void* const*>(ent + 0xFC)) return false;                  // CPhysical::m_pAttachedTo
    const float* v = reinterpret_cast<const float*>(ent + 0x44);                    // CPhysical::m_vecMoveSpeed
    if (v[0] != 0.0f || v[1] != 0.0f || v[2] != 0.0f) return false;
    const int16_t model = *reinterpret_cast<const int16_t*>(ent + 0x22);
    if (model < 0) return false;
    const uint8_t* mi = reinterpret_cast<const uint8_t*>(gamesites::ModelInfoTable()[model]);
    const uint8_t* cm = mi ? *reinterpret_cast<uint8_t* const*>(mi + 0x14) : nullptr;
    return cm && *reinterpret_cast<const float*>(cm + 0x24) >= kCamObjectMinRadius;   // CColModel bounding sphere radius
}

bool __cdecl HookCameraIgnoreObject(uint8_t* ent) {
    if (g_camIgnoreHook.original<bool(__cdecl*)(uint8_t*)>()(ent)) return true;     // object.dat: skip it
    bool big = false;
    __try {
        if (g_camFastFrame != *reinterpret_cast<const uint32_t*>(kFrameCounter)) return false;   // on foot or slow: SA's rule
        big = BigStillObject(ent);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    static volatile LONG s_said = 0;
    if (big && InterlockedExchange(&s_said, 1) == 0)
        Logf(g_log, "camera: a fast car's camera tests big objects now (first: model %d)", static_cast<int>(*reinterpret_cast<const int16_t*>(ent + 0x22)));
    return !big;
}

void __fastcall HookCamVehicleModeCases(void* cam, void*, void* veh) {
    g_camVehModeHook.original<void(__thiscall*)(void*, void*)>()(cam, veh);
    __try {
        volatile bool* objects = reinterpret_cast<volatile bool*>(kCamCollideWithObjects);
        if (!*objects && static_cast<bool>(g_camIgnoreHook)) {
            g_camFastFrame = *reinterpret_cast<const uint32_t*>(kFrameCounter);
            *objects = true;     // the ignore hook lets only big still objects through this frame
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void InstallCameraObjects() {
    static const uint8_t kExpectIgnore[5]  = { 0x56, 0x8B, 0x74, 0x24, 0x08 };
    static const uint8_t kExpectVehMode[8] = { 0x8B, 0x54, 0x24, 0x04, 0xC6, 0x05, 0x15, 0x5B };
    if (!gamesites::HeadIs(kFnCameraIgnoreObject, kExpectIgnore, sizeof kExpectIgnore)
        || !gamesites::HeadIs(kFnCamVehicleModeCases, kExpectVehMode, sizeof kExpectVehMode)) {
        Logf(g_log, "camera: CWorld::CameraToIgnoreThisObject / CCamera::CameraVehicleModeSpecialCases are not the 1.0 US code -- left alone");
        return;
    }
    g_camIgnoreHook = safetyhook::create_inline(reinterpret_cast<void*>(kFnCameraIgnoreObject), reinterpret_cast<void*>(&HookCameraIgnoreObject));
    if (static_cast<bool>(g_camIgnoreHook))
        g_camVehModeHook = safetyhook::create_inline(reinterpret_cast<void*>(kFnCamVehicleModeCases), reinterpret_cast<void*>(&HookCamVehicleModeCases));
    if (static_cast<bool>(g_camIgnoreHook) && !static_cast<bool>(g_camVehModeHook)) g_camIgnoreHook.reset();   // half a pair would never arm
    Logf(g_log, "camera: big-object hooks %s", static_cast<bool>(g_camVehModeHook) ? "ok" : "FAILED");
}

}  // namespace

void Configure(const Options& o) { g_opt = o; }

void Install(void (*log)(const char* line)) {
    static bool s_tried = false;
    if (s_tried) return;
    s_tried = true;
    g_log = log;
    if (g_opt.noCityDrag)       InstallCityDrag();
    if (g_opt.swimCap)          InstallSwimCap();
    if (g_opt.cameraBigObjects) InstallCameraObjects();
}

}  // namespace gametweaks
