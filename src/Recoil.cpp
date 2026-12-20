// Aim-camera recoil: kicks the aim camera when the local player's magazine count drops, then lets it spring back.
// Maths: RecoilCore.h (from Recoil.inl). Game offsets: plugin-sdk CCam / CCamera / CPed layouts (GTA SA 1.0 US).
// Local control only (chabar.ini [recoil]); the old server-policy gate (g_policy / HostExt) is gone.
#include "Recoil.h"
#include "RecoilCore.h"
#include "GameSites.h"

#include <windows.h>

namespace recoil {
namespace {

constexpr uintptr_t kSiteRender = 0x726AD0;     // same `call` BulletTraces uses; we chain to whoever owns it
constexpr uintptr_t kActiveCamIdx = 0xB6F081;   // CCamera::m_nActiveCam  (TheCamera 0xB6F028 + 0x59)
constexpr uintptr_t kCamBase = 0xB6F19C;        // CCamera::m_aCams       (TheCamera + 0x174)
constexpr int kCamStride = 0x238, kCamMode = 0x0C, kCamVertical = 0xAC, kCamHorizontal = 0xBC;
constexpr uintptr_t kTimeStep = 0xB7CB5C;       // CTimer::ms_fTimeStep (1.0 = 20 ms)
constexpr int kPedWeapons = 0x5A0, kPedSlot = 0x718, kPedVehicle = 0x58C, kPedMoveSpeed = 0x44;
constexpr int kWeaponStride = 0x1C, kWeaponSlots = 13, kWepType = 0x00, kWepClip = 0x08;
constexpr int kVehicleDriver = 0x460;
constexpr float kDegToRad = 0.017453292f;

struct Cfg {
    bool enabled = true;
    float strength = 1.0f, still = 0.8f, pitchSign = 1.0f;
    bool driverBoost = true;
} g_cfg;

void (*g_log)(const char*) = nullptr;
using VoidFn = void(__cdecl*)();
VoidFn g_prev = nullptr;
recoilcore::State g_state;
volatile bool g_faulted = false;

// Frame-to-frame shot tracking
int g_slot = -1, g_type = -1;
uint32_t g_clip = 0;

bool IsAimCam(uint16_t mode) { return mode == 7 || mode == 53 || mode == 55 || mode == 65; }   // sniper, aim, aim-from-car, aim-attached

// How steady the shooter is: standing still kicks less.
float Steadiness(uintptr_t ped) {
    float sx = 0.0f, sy = 0.0f;
    if (!SafeRead(reinterpret_cast<const void*>(ped + kPedMoveSpeed), sx) || !SafeRead(reinterpret_cast<const void*>(ped + kPedMoveSpeed + 4), sy)) return 1.0f;
    return (sx * sx + sy * sy < 0.0001f) ? g_cfg.still : 1.0f;
}

void TrackShots(uintptr_t ped) {
    uint8_t slot8 = 0;
    if (!SafeRead(reinterpret_cast<const void*>(ped + kPedSlot), slot8) || slot8 >= kWeaponSlots) { g_slot = -1; return; }
    const uintptr_t w = ped + kPedWeapons + static_cast<uintptr_t>(slot8) * kWeaponStride;
    uint32_t type = 0, clip = 0;
    if (!SafeRead(reinterpret_cast<const void*>(w + kWepType), type) || !SafeRead(reinterpret_cast<const void*>(w + kWepClip), clip)) { g_slot = -1; return; }
    const bool same = slot8 == g_slot && static_cast<int>(type) == g_type;
    const int shots = same && clip < g_clip ? static_cast<int>(g_clip - clip) : 0;
    g_slot = slot8; g_type = static_cast<int>(type); g_clip = clip;
    if (shots <= 0 || shots > 6) return;           // a bigger drop is a weapon change / reset, not shooting
    bool driver = false;
    if (g_cfg.driverBoost) {
        uintptr_t veh = 0, drv = 0;
        if (SafeRead(reinterpret_cast<const void*>(ped + kPedVehicle), veh) && veh && SafeRead(reinterpret_cast<const void*>(veh + kVehicleDriver), drv)) driver = drv == ped;
    }
    const float scale = g_cfg.strength * Steadiness(ped);
    for (int i = 0; i < (shots > 3 ? 3 : shots); i++) recoilcore::OnShot(g_state, static_cast<int>(type), driver, scale);
}

void Apply() {
    float step = 1.0f;
    if (!SafeRead(reinterpret_cast<const void*>(kTimeStep), step)) step = 1.0f;
    recoilcore::Step(g_state, step * 0.02f);
    const float p = recoilcore::Pitch(g_state), y = recoilcore::Yaw(g_state);
    uint8_t idx = 0;
    uint16_t mode = 0;
    if (!SafeRead(reinterpret_cast<const void*>(kActiveCamIdx), idx) || idx >= 3 ||
        !SafeRead(reinterpret_cast<const void*>(kCamBase + idx * kCamStride + kCamMode), mode) || !IsAimCam(mode)) {
        g_state.appliedP = p; g_state.appliedY = y;   // not aiming: nothing to push, keep the books straight
        return;
    }
    // Push only the change since last frame, so the camera rises with the kick and settles back to where the player aimed.
    const float dP = (p - g_state.appliedP) * kDegToRad * g_cfg.pitchSign, dY = (y - g_state.appliedY) * kDegToRad;
    g_state.appliedP = p; g_state.appliedY = y;
    const uintptr_t cam = kCamBase + idx * kCamStride;
    float v = 0.0f, h = 0.0f;
    if (!SafeRead(reinterpret_cast<const void*>(cam + kCamVertical), v) || !SafeRead(reinterpret_cast<const void*>(cam + kCamHorizontal), h)) return;
    v += dP; h += dY;
    SafeCopy(&v, reinterpret_cast<void*>(cam + kCamVertical), sizeof v);
    SafeCopy(&h, reinterpret_cast<void*>(cam + kCamHorizontal), sizeof h);
}

__declspec(noinline) bool SafeTick() {
    __try {
        uintptr_t ped = 0;
        if (SafeRead(reinterpret_cast<const void*>(gamesites::kLocalPed), ped) && ped) TrackShots(ped);
        else g_slot = -1;
        Apply();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void __cdecl HookRender() {
    if (g_prev) g_prev();
    if (!g_cfg.enabled || g_faulted) return;
    if (!SafeTick()) {
        g_faulted = true;
        gamesites::Logf(g_log, "recoil: the tick faulted -- recoil off for this session");
    }
}

float Pct(const char* ini, const char* key, int def, int lo, int hi) {
    int v = static_cast<int>(GetPrivateProfileIntA("recoil", key, def, ini));
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v / 100.0f;
}

}  // namespace

void LoadConfig(const char* ini) {
    g_cfg.enabled = GetPrivateProfileIntA("recoil", "Enabled", 1, ini) != 0;
    g_cfg.strength = Pct(ini, "Strength", 100, 0, 300);
    g_cfg.still = Pct(ini, "StillScale", 80, 0, 300);
    g_cfg.pitchSign = GetPrivateProfileIntA("recoil", "PitchSign", 1, ini) < 0 ? -1.0f : 1.0f;
    g_cfg.driverBoost = GetPrivateProfileIntA("recoil", "DriverBoost", 1, ini) != 0;
}

bool Install(void (*log)(const char* line)) {
    g_log = log;
    uintptr_t target = 0;
    if (!gamesites::ReadCallTarget(kSiteRender, target)) {
        gamesites::Logf(log, "recoil: 0x%X is not the expected call (not gta_sa.exe 1.0 US?) -- recoil not started", static_cast<unsigned>(kSiteRender));
        return false;
    }
    g_prev = reinterpret_cast<VoidFn>(target);
    if (!gamesites::WriteCallTarget(kSiteRender, reinterpret_cast<uintptr_t>(&HookRender))) {
        g_prev = nullptr;
        gamesites::Logf(log, "recoil: could not patch the render call -- recoil not started");
        return false;
    }
    gamesites::Logf(log, "recoil: on (strength %.0f%%, still %.0f%%, pitch sign %.0f)", g_cfg.strength * 100.0f, g_cfg.still * 100.0f, g_cfg.pitchSign);
    return true;
}

}  // namespace recoil
