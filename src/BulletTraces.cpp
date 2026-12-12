// Bullet traces for GTA San Andreas 1.0 US (no plugin-sdk, raw addresses).
//
// Based on the AndroidModLoader "GTASA_BulletTracers" mod (RusJJ): same trace styles, same per-weapon values, same
// "tracer travels from the muzzle to the impact point" animation. Ported to PC (raw addresses + safetyhook, chabar.ini).
//   Style=0  SA   (default) thin camera-facing ribbon, no texture, the bright head flies from muzzle to impact and fades
//   Style=1  VC   Vice City smoke prism (needs models\VCBulletTrails.txd, "smoketrail"; untextured if the TXD is missing)
//   Style=2  CTW  Chinatown Wars style: a short bright streak flies along the shot
// (The Android "III" style needs a texture we do not have on PC and is left out.)
//
// Hooks: CBulletTraces::AddTrace(start, end, weaponType, shooter) 0x726AF0, the size/life/alpha overload 0x723750 (optional)
// and CBulletTraces::Render 0x723C10. Traces are clipped at the camera near plane before drawing: a RenderWare Im3D
// triangle with a vertex behind the camera is dropped or drawn as garbage, and the muzzle end sits right at the camera.
// Render states are saved and put back, so the HUD / minimap draws that follow are untouched.
#include "BulletTraces.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "GameSites.h"
#include "gta_min.h"
#include "IniParse.h"

namespace bullettraces {
namespace {

// ---- game sites (gta_sa.exe 1.0 US) ----
constexpr uintptr_t kFnAddTrace   = 0x726AF0;   // CBulletTraces::AddTrace(CVector*, CVector*, int weaponType, CEntity*), cdecl
constexpr uintptr_t kFnAddTraceSz = 0x723750;   // CBulletTraces::AddTrace(CVector*, CVector*, float thickness, uint life, uchar vis), cdecl
constexpr uintptr_t kFnRender     = 0x723C10;   // CBulletTraces::Render(), cdecl

constexpr uintptr_t kRwRenderStateSet = 0x7FC2D0, kRwRenderStateGet = 0x7FC320;
constexpr uintptr_t kTheCamera = 0xB6F028;      // CCamera; CPlaceable::m_matrix pointer at +0x14 -> CMatrix {right, top @0x10, at @0x20, pos @0x30}
constexpr uintptr_t kRwIm3DTransform  = 0x7EF450;
constexpr uintptr_t kRwIm3DRenderIdx  = 0x7EF550;
constexpr uintptr_t kRwIm3DEnd        = 0x7EF520;
constexpr uintptr_t kRwTextureRead    = 0x7F3AC0;
constexpr uintptr_t kRwTexDictGetCurrent = 0x7F3A90, kRwTexDictSetCurrent = 0x7F3A70;

constexpr uintptr_t kTxdFind = 0x731850, kTxdAdd = 0x731C80, kTxdSetCurrent = 0x7319C0, kTxdLoadFile = 0x7320B0;

constexpr uintptr_t kActiveCamIdx = 0xB6F081, kCamArray = 0xB6F1A8;   // same as Crosshair.cpp
constexpr int kCamStride = 0x238;
constexpr int kPedVehicle = 0x58C, kPhysMoveSpeed = 0x44;

// RenderWare enum values (rwplcore.h)
enum : uint32_t {
    rwRS_TEXTURERASTER = 1, rwRS_TEXTUREADDRESS = 2, rwRS_ZTESTENABLE = 6, rwRS_ZWRITEENABLE = 8, rwRS_TEXTUREFILTER = 9,
    rwRS_SRCBLEND = 10, rwRS_DESTBLEND = 11, rwRS_VERTEXALPHAENABLE = 12, rwRS_FOGENABLE = 14,
    rwFILTER_LINEAR = 2,
    rwBLEND_SRCALPHA = 5, rwBLEND_INVSRCALPHA = 6,
    rwTEXADDR_WRAP = 1,
    rwPRIM_TRILIST = 3, rwIM3D_VERTEXUV = 1, rwIM3D_VERTEXRGBA = 16,
};

// RxObjSpace3DVertex / RwIm3DVertex (36 bytes)
struct Vec3 { float x, y, z; };
struct Im3DVertex { Vec3 pos; Vec3 normal; uint32_t color; float u, v; };
static_assert(sizeof(Im3DVertex) == 36, "RwIm3DVertex layout");

using RenderStateSet_t = void (__cdecl*)(uint32_t state, uint32_t value);
using RenderStateGet_t = void (__cdecl*)(uint32_t state, void* out);
using Im3DTransform_t  = void* (__cdecl*)(Im3DVertex*, uint32_t, void*, uint32_t);
using Im3DRenderIdx_t  = int (__cdecl*)(int primType, uint16_t* indices, int numIndices);
using Im3DEnd_t        = int (__cdecl*)();
using TextureRead_t    = void* (__cdecl*)(const char* name, const char* mask);
using GetDict_t        = void* (__cdecl*)();
using SetDict_t        = void* (__cdecl*)(void*);
using TxdFind_t        = int (__cdecl*)(const char*);
using TxdSet_t         = void (__cdecl*)(int);
using TxdLoad_t        = bool (__cdecl*)(int, const char*);

// ---- config -------------------------------------------------------------------------------------------------------
enum Style { kStyleSA = 0, kStyleVC = 1, kStyleCTW = 2 };
constexpr int kMaxTraces = 64;                  // 64 is enough (same as the Android mod)
struct Config {
    int   style = kStyleSA;
    int   count = kMaxTraces;                   // pool size, 1..64
    float thickness = 1.0f;                     // multiplier on the per-weapon thickness
    float life = 1.0f;                          // multiplier on the per-weapon lifetime
    char  txd[MAX_PATH] = "models\\VCBulletTrails.txd";
};
Config g_cfg;
void (*g_log)(const char*) = nullptr;

struct Trace {
    Vec3 a{}, b{};
    bool inUse = false;
    uint32_t created = 0, life = 1;
    float size = 0.01f;
    uint8_t opaque = 100;                       // CTW: streak length in metres
};
Trace g_traces[kMaxTraces];

SafetyHookInline g_hookAdd{}, g_hookAddSz{}, g_hookRender{};
void* g_raster = nullptr;                       // RwRaster* of "smoketrail" (null = draw untextured)
bool  g_texTried = false;

template <typename T> bool Peek(uintptr_t a, T& out) { return SafeRead(reinterpret_cast<const void*>(a), out); }

// ---- texture ------------------------------------------------------------------------------------------------------
void ResolveTxdPath(char* out, size_t cap) {
    if (g_cfg.txd[1] == ':' || g_cfg.txd[0] == '\\' || g_cfg.txd[0] == '/') { strncpy_s(out, cap, g_cfg.txd, _TRUNCATE); return; }
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    char* slash = strrchr(exe, '\\');
    if (slash) slash[1] = '\0';
    _snprintf_s(out, cap, _TRUNCATE, "%s%s", exe, g_cfg.txd);
}

void LoadTexture() {
    g_texTried = true;
    char path[MAX_PATH];
    ResolveTxdPath(path, sizeof path);
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
        gamesites::Logf(g_log, "bullettraces: '%s' not found -- trails are drawn without the smoke texture", path);
        return;
    }
    int slot = reinterpret_cast<TxdFind_t>(kTxdFind)("VCBulletTrails");
    if (slot < 0) slot = reinterpret_cast<TxdFind_t>(kTxdAdd)("VCBulletTrails");
    if (slot < 0) { gamesites::Logf(g_log, "bullettraces: could not allocate a TXD slot"); return; }
    // Remember the RenderWare current dictionary and put it back afterwards. (The game's Push/PopCurrentTxd keep a single
    // saved slot and can leave the current dictionary null, which crashed the next texture lookup.)
    void* const oldDict = reinterpret_cast<GetDict_t>(kRwTexDictGetCurrent)();
    if (reinterpret_cast<TxdLoad_t>(kTxdLoadFile)(slot, path)) {
        reinterpret_cast<TxdSet_t>(kTxdSetCurrent)(slot);
        void* tex = reinterpret_cast<TextureRead_t>(kRwTextureRead)("smoketrail", nullptr);
        if (tex) g_raster = *reinterpret_cast<void**>(tex);   // RwTexture::raster is the first member
    }
    if (oldDict) reinterpret_cast<SetDict_t>(kRwTexDictSetCurrent)(oldDict);
    gamesites::Logf(g_log, g_raster ? "bullettraces: smoketrail texture loaded from %s" : "bullettraces: no 'smoketrail' texture in %s -- untextured", path);
}

// ---- per-weapon values (from SABulletTrails_Weapons.ini / VCBulletTrails_Weapons.ini of the Android mod) ---------------
struct WepVals { float size; uint32_t life; uint8_t vis; };
bool SAVals(int w, WepVals& v) {
    switch (w) {
        case 22: case 23: case 28: case 32: v = { 0.010f, 750, 75 }; return true;
        case 24:                            v = { 0.015f, 1000, 100 }; return true;
        case 25:                            v = { 0.013f, 2000, 100 }; return true;
        case 26: case 27:                   v = { 0.013f, 1000, 100 }; return true;
        case 29:                            v = { 0.010f, 950, 75 }; return true;
        case 30: case 31:                   v = { 0.017f, 1000, 110 }; return true;
        case 33: case 34:                   v = { 0.017f, 2000, 110 }; return true;
        case 38:                            v = { 0.017f, 8000, 110 }; return true;
    }
    return false;
}
bool VCVals(int w, WepVals& v) {
    switch (w) {
        case 22: v = { 0.5f, 750, 75 }; return true;
        case 23: v = { 0.1f, 750, 75 }; return true;
        case 24: v = { 1.175f, 1000, 100 }; return true;
        case 25: v = { 1.175f, 2000, 100 }; return true;
        case 26: case 27: v = { 0.175f, 1000, 100 }; return true;
        case 28: case 32: v = { 1.1f, 750, 75 }; return true;
        case 29: v = { 1.5f, 950, 75 }; return true;
        case 30: case 31: v = { 1.25f, 2000, 110 }; return true;
        case 33: v = { 1.25f, 3000, 110 }; return true;
        case 34: case 38: v = { 0.5f, 2000, 110 }; return true;
    }
    return false;
}

// ---- adding traces ------------------------------------------------------------------------------------------------
void AddTraceRaw(const Vec3& a, const Vec3& b, float size, uint32_t lifeMs, uint8_t opaque) {
    const int n = g_cfg.count;
    int active = 0, slot = -1, oldest = 0;
    uint32_t oldestAge = 0;
    const uint32_t now = CTimer::m_snTimeInMilliseconds;
    for (int i = 0; i < n; ++i) {
        if (!g_traces[i].inUse) { if (slot < 0) slot = i; continue; }
        ++active;
        const uint32_t age = now - g_traces[i].created;
        if (age >= oldestAge) { oldestAge = age; oldest = i; }
    }
    if (slot < 0) slot = oldest;                    // pool full: replace the oldest trace

    uint32_t life = lifeMs;                         // the more traces are alive, the shorter the new ones live (VC behaviour)
    if (g_cfg.style != kStyleCTW) {
        if (active >= 10) life = lifeMs / 4;
        else if (active >= 5) life = lifeMs / 2;
    }
    Trace& t = g_traces[slot];
    t.a = a; t.b = b;
    t.inUse = true;
    t.created = now;
    t.life = std::max<uint32_t>(life, 1);
    t.size = size;
    t.opaque = opaque;
}

// Same decision tree as CBulletTraces::AddTraceAfterLogic of the Android mod.
void AddTraceForWeapon(const Vec3& a, const Vec3& b, int weapon) {
    WepVals v{};
    switch (g_cfg.style) {
        case kStyleCTW: {
            const float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
            const uint32_t maxTime = static_cast<uint32_t>(13.0f * std::sqrt(dx * dx + dy * dy + dz * dz));
            uint8_t len = 2;
            switch (weapon) {
                case 24: case 25: case 26: case 27: len = 3; break;
                case 30: case 31: case 33: case 34: case 38: len = 4; break;
            }
            AddTraceRaw(a, b, 0.012f * g_cfg.thickness, static_cast<uint32_t>(maxTime * g_cfg.life), len);
            return;
        }
        case kStyleVC:
            if (!VCVals(weapon, v)) {
                switch (weapon) {
                    case 24: case 25: case 26: case 27: v = { 0.7f, 1000, 200 }; break;
                    case 33: case 34: case 30: case 31: case 38: v = { 1.0f, 2000, 220 }; break;
                    default: v = { 0.4f, 750, 150 }; break;
                }
            }
            break;
        default:
            if (!SAVals(weapon, v)) v = { 0.01f, 300, 70 };
            break;
    }
    AddTraceRaw(a, b, v.size * g_cfg.thickness, static_cast<uint32_t>(v.life * g_cfg.life), v.vis);
}

bool LocalPed(uintptr_t& ped) {
    uint8_t idx = 0;
    if (!Peek(0xB7CD74, idx) || idx > 1) return false;
    return Peek(0xB7CD98 + static_cast<uintptr_t>(idx) * 0x190, ped) && ped;
}

// First-person camera modes of eCamMode (plugin-sdk): the local player's own traces are skipped there while standing still,
// so the trail does not sit in front of the scope / gun.
bool IsFirstPersonMode(uint16_t m) {
    switch (m) {
        case 34: case 46: case 7: case 42: case 8: case 40: case 39: case 45: return true;
        default: return false;
    }
}

// Camera position + forward vector (from TheCamera's matrix). false = not available this frame.
bool CamBasis(Vec3& pos, Vec3& fwd) {
    uintptr_t m = 0;
    if (!Peek(kTheCamera + 0x14, m) || !m) return false;
    return Peek(m + 0x30, pos) && Peek(m + 0x20, fwd);
}
float DotCam(const Vec3& p, const Vec3& cp, const Vec3& cf) {
    return (p.x - cp.x) * cf.x + (p.y - cp.y) * cf.y + (p.z - cp.z) * cf.z;
}
// Cut the segment at the camera near plane (like the VC original). The muzzle end of a trail sits right at / behind the
// camera, and a RenderWare Im3D triangle with a vertex behind the camera is drawn as garbage or dropped whole -- that is
// what made the trails vanish and the screen speckle. false = whole segment is behind the camera.
bool ClipToCamera(Vec3& a, Vec3& b) {
    Vec3 cp{}, cf{};
    if (!CamBasis(cp, cf)) return true;
    const float sa = DotCam(a, cp, cf) - 0.7f, sb = DotCam(b, cp, cf) - 0.7f;
    if (sa < 0.0f && sb < 0.0f) return false;
    if (sa < 0.0f) { const float k = -sa / (sb - sa); a = { a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k }; }
    else if (sb < 0.0f) { const float k = -sb / (sa - sb); b = { b.x + (a.x - b.x) * k, b.y + (a.y - b.y) * k, b.z + (a.z - b.z) * k }; }
    return true;
}

int g_dbgAdds = 0, g_dbgDraws = 0;

void __cdecl HookAddTrace(const Vec3* start, const Vec3* end, int weaponType, void* shooter) {
    if (!start || !end) return;
    if (g_dbgAdds < 8) {
        ++g_dbgAdds;
        gamesites::Logf(g_log, "bullettraces: AddTrace #%d weapon=%d from (%.1f %.1f %.1f) to (%.1f %.1f %.1f)", g_dbgAdds, weaponType,
                        start->x, start->y, start->z, end->x, end->y, end->z);
    }
    uintptr_t ped = 0;
    if (LocalPed(ped)) {
        uintptr_t veh = 0;
        Peek(ped + kPedVehicle, veh);
        const uintptr_t sh = reinterpret_cast<uintptr_t>(shooter);
        if (sh == ped || (veh && sh == veh)) {
            uint8_t cam = 0; uint16_t mode = 0;
            if (Peek(kActiveCamIdx, cam) && cam < 3 && Peek(kCamArray + cam * kCamStride, mode) && IsFirstPersonMode(mode)) {
                Vec3 sp{};
                if (Peek((veh ? veh : ped) + kPhysMoveSpeed, sp) && std::sqrt(sp.x * sp.x + sp.y * sp.y + sp.z * sp.z) < 0.05f) return;
            }
        }
    }
    AddTraceForWeapon(*start, *end, weaponType);
}

// The size/life/alpha overload: the Android mod ignores the stock numbers and uses its own table (as for a micro uzi).
void __cdecl HookAddTraceSz(const Vec3* start, const Vec3* end, float, uint32_t, uint8_t) {
    if (!start || !end) return;
    AddTraceForWeapon(*start, *end, 28);
}

// ---- rendering ----------------------------------------------------------------------------------------------------
// VC smoke prism: 4 rings (start fade, start+1/8, end-1/8, end fade) x 5 verts (centre, up, right, down, left).
constexpr int kRings = 4, kVertsPerRing = 5, kVcVerts = kRings * kVertsPerRing;
constexpr int kVcIndices = (kRings - 1) * 4 * 6 * 2;   // every fin is written twice (both windings), so no cull-mode change is needed
uint16_t g_vcIndices[kVcIndices];
Im3DVertex g_vcVerts[kVcVerts];

// SA / CTW ribbon: 6 verts (two rows of: centre, +side, -side), drawn double sided (second set of indices = reversed).
const uint16_t kRibbonIdxSrc[12] = { 4, 1, 3, 1, 0, 3, 0, 2, 3, 3, 2, 5 };
uint16_t g_ribbonIndices[24];
Im3DVertex g_ribbonVerts[6];
bool g_indicesBuilt = false;

void BuildIndices() {
    int n = 0;
    for (int s = 0; s < kRings - 1; ++s)
        for (int f = 1; f <= 4; ++f) {
            const uint16_t c0 = static_cast<uint16_t>(s * kVertsPerRing), r0 = static_cast<uint16_t>(c0 + f);
            const uint16_t c1 = static_cast<uint16_t>(c0 + kVertsPerRing), r1 = static_cast<uint16_t>(c1 + f);
            g_vcIndices[n++] = c0; g_vcIndices[n++] = r0; g_vcIndices[n++] = r1;
            g_vcIndices[n++] = c0; g_vcIndices[n++] = r1; g_vcIndices[n++] = c1;
            g_vcIndices[n++] = c0; g_vcIndices[n++] = r1; g_vcIndices[n++] = r0;
            g_vcIndices[n++] = c0; g_vcIndices[n++] = c1; g_vcIndices[n++] = r1;
        }
    for (int i = 0; i < 12; i += 3) {
        g_ribbonIndices[i] = kRibbonIdxSrc[i]; g_ribbonIndices[i + 1] = kRibbonIdxSrc[i + 1]; g_ribbonIndices[i + 2] = kRibbonIdxSrc[i + 2];
        g_ribbonIndices[12 + i] = kRibbonIdxSrc[i]; g_ribbonIndices[12 + i + 1] = kRibbonIdxSrc[i + 2]; g_ribbonIndices[12 + i + 2] = kRibbonIdxSrc[i + 1];
    }
    g_indicesBuilt = true;
}

Vec3 Lerp(const Vec3& a, const Vec3& b, float k) { return { a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k }; }
void Submit(Im3DVertex* v, int nv, uint16_t* idx, int ni, uint32_t flags) {
    if (reinterpret_cast<Im3DTransform_t>(kRwIm3DTransform)(v, nv, nullptr, flags)) {
        reinterpret_cast<Im3DRenderIdx_t>(kRwIm3DRenderIdx)(rwPRIM_TRILIST, idx, ni);
        reinterpret_cast<Im3DEnd_t>(kRwIm3DEnd)();
    }
}
uint32_t Argb(uint32_t a, uint32_t r, uint32_t g, uint32_t b) { return (a << 24) | (r << 16) | (g << 8) | b; }

void DrawVC(const Trace& t, uint32_t now) {
    Vec3 A = t.a, B = t.b;
    if (!ClipToCamera(A, B)) return;
    const float age = static_cast<float>(now - t.created);
    const float life = static_cast<float>(t.life);
    const float k = std::min(1.0f, std::max(0.0f, age / life));
    const float th = t.size * (0.12f + 0.88f * k);                       // thin at first (never zero), spreads out as it ages
    const float alphaF = static_cast<float>(t.opaque) * (1.0f - k);      // and fades away
    const uint32_t alpha = static_cast<uint32_t>(std::min(255.0f, std::max(0.0f, alphaF)));

    const float dx = B.x - A.x, dy = B.y - A.y, dz = B.z - A.z;
    if (dx * dx + dy * dy + dz * dz < 1e-4f) return;
    const float xy = std::sqrt(dx * dx + dy * dy);
    const float px = xy > 1e-4f ? dy / xy * th : th, py = xy > 1e-4f ? -dx / xy * th : 0.0f;

    const Vec3 ring[kRings] = { A, Lerp(A, B, 0.125f), Lerp(A, B, 0.875f), B };
    const uint32_t ringAlpha[kRings] = { 0, alpha, alpha, 0 };
    const float ringV[kRings] = { 0.0f, 2.0f, 12.0f, 14.0f };            // smoke texture tiles along the trail
    for (int r = 0; r < kRings; ++r) {
        const Vec3& c = ring[r];
        const uint32_t col = (ringAlpha[r] << 24) | 0x00FFFFFF;
        const Vec3 p[kVertsPerRing] = { c, { c.x, c.y, c.z + th }, { c.x + px, c.y + py, c.z }, { c.x, c.y, c.z - th }, { c.x - px, c.y - py, c.z } };
        for (int i = 0; i < kVertsPerRing; ++i) {
            Im3DVertex& v = g_vcVerts[r * kVertsPerRing + i];
            v.pos = p[i]; v.normal = { 0, 0, 0 }; v.color = col;
            v.u = i == 0 ? 0.0f : 1.0f; v.v = ringV[r];
        }
    }
    Submit(g_vcVerts, kVcVerts, g_vcIndices, kVcIndices, rwIM3D_VERTEXUV);
}

// SA: bright head flies from the muzzle to the impact point; ribbon from the head to the end, fading with t.
// CTW: a short opaque streak (opaque = length in metres) flies along the shot.
void DrawRibbon(const Trace& t, uint32_t now, bool ctw) {
    const float tt = 1.0f - static_cast<float>(now - t.created) / static_cast<float>(t.life);
    if (tt <= 0.0f) return;
    Vec3 cp{}, cf{};
    CamBasis(cp, cf);
    const float dx = t.b.x - t.a.x, dy = t.b.y - t.a.y, dz = t.b.z - t.a.z;
    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len < 1e-3f) return;
    const Vec3 dir = { dx / len, dy / len, dz / len };
    Vec3 toStart = { t.a.x - cp.x, t.a.y - cp.y, t.a.z - cp.z };
    const float tl = std::sqrt(toStart.x * toStart.x + toStart.y * toStart.y + toStart.z * toStart.z);
    if (tl > 1e-4f) { toStart.x /= tl; toStart.y /= tl; toStart.z /= tl; }
    Vec3 up = { toStart.y * dir.z - toStart.z * dir.y, toStart.z * dir.x - toStart.x * dir.z, toStart.x * dir.y - toStart.y * dir.x };
    const float ul = std::sqrt(up.x * up.x + up.y * up.y + up.z * up.z);
    if (ul < 1e-5f) return;                                              // looking straight along the shot
    const float sz = t.size * tt / ul;
    const Vec3 side = { up.x * sz, up.y * sz, up.z * sz };

    Vec3 head = { t.b.x - dx * tt, t.b.y - dy * tt, t.b.z - dz * tt };   // currPosOnTrace
    Vec3 tail = t.b;
    if (ctw) tail = { head.x + dir.x * t.opaque, head.y + dir.y * t.opaque, head.z + dir.z * t.opaque };
    // cut the ribbon at the near plane (head end first); skip when it is all behind the camera
    if (!ClipToCamera(head, tail)) return;

    const Vec3 pos[6] = { head, { head.x + side.x, head.y + side.y, head.z + side.z }, { head.x - side.x, head.y - side.y, head.z - side.z },
                          tail, { tail.x + side.x, tail.y + side.y, tail.z + side.z }, { tail.x - side.x, tail.y - side.y, tail.z - side.z } };
    const uint32_t tailAlpha = ctw ? 255u : static_cast<uint32_t>(std::min(255.0f, tt * static_cast<float>(t.opaque)));
    const uint32_t r = ctw ? 255 : 255, g = 255, b = ctw ? 255 : 128;     // SA ribbon is pale yellow (255,255,128)
    for (int i = 0; i < 6; ++i) {
        Im3DVertex& v = g_ribbonVerts[i];
        v.pos = pos[i]; v.normal = { 0, 0, 0 }; v.u = 0; v.v = 0;
        v.color = Argb(i == 3 ? tailAlpha : 0, r, g, b);
    }
    // Same transform flag as the VC prism (UV + colour): the RGBA-only flag of the Android mod left the d3d vertex/texcoord state
    // changed and the grain overlay then drew as vertical streaks across the screen.
    Submit(g_ribbonVerts, 6, g_ribbonIndices, 24, rwIM3D_VERTEXUV);
}

void DrawTrace(const Trace& t, uint32_t now) {
    if (g_cfg.style == kStyleVC) DrawVC(t, now); else DrawRibbon(t, now, g_cfg.style == kStyleCTW);
    if (g_dbgDraws < 6) {
        ++g_dbgDraws;
        gamesites::Logf(g_log, "bullettraces: draw #%d style=%d age=%u/%u ms size=%.3f vis=%u raster=%s", g_dbgDraws, g_cfg.style,
                        now - t.created, t.life, t.size, static_cast<unsigned>(t.opaque), g_raster ? "yes" : "none");
    }
}

void __cdecl HookRender() {
    const uint32_t now = CTimer::m_snTimeInMilliseconds;
    const int n = g_cfg.count;
    bool any = false;
    for (int i = 0; i < n; ++i) {                   // expire first (this replaces CBulletTraces::Update)
        Trace& t = g_traces[i];
        if (!t.inUse) continue;
        if (now - t.created >= t.life) { t.inUse = false; continue; }
        any = true;
    }
    if (!any) return;

    if (g_cfg.style == kStyleVC && !g_texTried) LoadTexture();
    if (!g_indicesBuilt) BuildIndices();

    const auto setRS = reinterpret_cast<RenderStateSet_t>(kRwRenderStateSet);
    const auto getRS = reinterpret_cast<RenderStateGet_t>(kRwRenderStateGet);
    // Remember what the game had set and put exactly that back (the HUD / minimap draw right after this).
    // Only plain on/off and blend states are saved: RwRenderStateGet of TEXTUREADDRESS / TEXTUREFILTER is lossy (the game sets U and V
    // apart), and writing that value back broke other sprites (snow streaks across the whole screen).
    static const uint32_t kSaved[] = { rwRS_TEXTURERASTER, rwRS_ZTESTENABLE, rwRS_ZWRITEENABLE,
                                       rwRS_SRCBLEND, rwRS_DESTBLEND, rwRS_VERTEXALPHAENABLE, rwRS_FOGENABLE };
    uint32_t saved[sizeof kSaved / sizeof kSaved[0]] = {};
    for (size_t i = 0; i < sizeof kSaved / sizeof kSaved[0]; ++i) getRS(kSaved[i], &saved[i]);

    // Cull mode is NOT changed: the ribbons / fins are double sided through the index lists.
    setRS(rwRS_ZTESTENABLE, 1);
    setRS(rwRS_ZWRITEENABLE, 0);
    setRS(rwRS_FOGENABLE, 0);
    setRS(rwRS_VERTEXALPHAENABLE, 1);
    setRS(rwRS_SRCBLEND, rwBLEND_SRCALPHA);
    setRS(rwRS_DESTBLEND, rwBLEND_INVSRCALPHA);
    setRS(rwRS_TEXTURERASTER, g_cfg.style == kStyleVC ? static_cast<uint32_t>(reinterpret_cast<uintptr_t>(g_raster)) : 0u);

    for (int i = 0; i < n; ++i)
        if (g_traces[i].inUse) DrawTrace(g_traces[i], now);

    for (size_t i = 0; i < sizeof kSaved / sizeof kSaved[0]; ++i) setRS(kSaved[i], saved[i]);
}

}  // namespace

void LoadConfig(const char* ini) {
    g_cfg.style = std::min(2, std::max(0, static_cast<int>(GetPrivateProfileIntA("bullettraces", "Style", 0, ini))));
    const int count = static_cast<int>(GetPrivateProfileIntA("bullettraces", "Count", kMaxTraces, ini));
    g_cfg.count = std::min(kMaxTraces, std::max(1, count));
    char b[64] = {};
    GetPrivateProfileStringA("bullettraces", "Thickness", "", b, sizeof b, ini);
    float f = 1.0f;
    if (b[0] && iniparse::ParseFloatIn(b, 0.05f, 20.0f, f)) g_cfg.thickness = f;
    b[0] = 0;
    GetPrivateProfileStringA("bullettraces", "Life", "", b, sizeof b, ini);
    f = 1.0f;
    if (b[0] && iniparse::ParseFloatIn(b, 0.1f, 10.0f, f)) g_cfg.life = f;
    GetPrivateProfileStringA("bullettraces", "Txd", "models\\VCBulletTrails.txd", g_cfg.txd, sizeof g_cfg.txd, ini);
}

void Install(void (*log)(const char* line)) {
    static bool s_tried = false;
    if (s_tried) return;
    s_tried = true;
    g_log = log;
    g_hookAdd = safetyhook::create_inline(reinterpret_cast<void*>(kFnAddTrace), reinterpret_cast<void*>(&HookAddTrace));
    g_hookRender = safetyhook::create_inline(reinterpret_cast<void*>(kFnRender), reinterpret_cast<void*>(&HookRender));
    if (!g_hookAdd || !g_hookRender) {
        g_hookAdd = {}; g_hookRender = {};          // never leave one half installed
        gamesites::Logf(log, "bullettraces: hook FAILED -- stock bullet traces stay");
        return;
    }
    g_hookAddSz = safetyhook::create_inline(reinterpret_cast<void*>(kFnAddTraceSz), reinterpret_cast<void*>(&HookAddTraceSz));
    if (!g_hookAddSz) gamesites::Logf(log, "bullettraces: size overload hook skipped (stock calls of it stay)");
    gamesites::Logf(log, "bullettraces: on (style=%d count=%d thickness x%.2f life x%.2f txd='%s')", g_cfg.style, g_cfg.count, g_cfg.thickness, g_cfg.life, g_cfg.txd);
}

}  // namespace bullettraces
