// Vice City style bullet traces for GTA San Andreas 1.0 US (no plugin-sdk, raw addresses).
//
// Ported from BulletTrails.cpp (plugin-sdk version). What changed:
//  * The game's own CBulletTraces::AddTrace(start, end, weaponType, shooter) at 0x726AF0 and CBulletTraces::Render at 0x723C10
//    are replaced (safetyhook inline hooks), so the existing calls in the game (CWeapon::DoBulletImpact) feed this module.
//  * Settings come from chabar.ini [bullettraces] instead of VCBulletTrails.ini, and are read BEFORE they are used
//    (the old Init() cleared the pool with a Count that was still 0).
//  * The ini Thickness is applied (the old AddTrace ignored its thickness argument and always used the ini value).
//  * One draw call per trace: a 4-fin smoke prism through 4 rings (start fade, start+1/8, end-1/8, end fade), instead
//    of three overlapping draws with a shared, half overwritten index list.
//  * When the pool is full the oldest trace is replaced, rather than dropping the new one.
//  * The smoketrail texture is loaded lazily from the TXD on the first frame that has a trace (game thread, in game).
//    If the TXD is missing the trail is drawn untextured (soft alpha only) and a line is logged.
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

// ---- game sites (gta_sa.exe 1.0 US; addresses from plugin-sdk CBulletTraces.cpp / CWeapon.cpp / RenderWare.cpp / CTxdStore.cpp) ----
constexpr uintptr_t kFnAddTrace   = 0x726AF0;   // CBulletTraces::AddTrace(CVector*, CVector*, int weaponType, CEntity*), cdecl
constexpr uintptr_t kFnRender     = 0x723C10;   // CBulletTraces::Render(), cdecl

constexpr uintptr_t kRwRenderStateSet = 0x7FC2D0, kRwRenderStateGet = 0x7FC320;
constexpr uintptr_t kTheCamera = 0xB6F028;      // CCamera; CPlaceable::m_matrix pointer at +0x14 -> CMatrix {right, top @0x10, at @0x20, pos @0x30}
constexpr uintptr_t kRwIm3DTransform  = 0x7EF450;
constexpr uintptr_t kRwIm3DRenderIdx  = 0x7EF550;
constexpr uintptr_t kRwIm3DEnd        = 0x7EF520;
constexpr uintptr_t kRwTextureRead    = 0x7F3AC0;   // RwTextureRead (reads from the current dictionary), as in Utility.h
constexpr uintptr_t kRwTexDictGetCurrent = 0x7F3A90, kRwTexDictSetCurrent = 0x7F3A70;

constexpr uintptr_t kTxdFind = 0x731850, kTxdAdd = 0x731C80, kTxdSetCurrent = 0x7319C0, kTxdLoadFile = 0x7320B0;

constexpr uintptr_t kActiveCamIdx = 0xB6F081, kCamArray = 0xB6F1A8;   // same as Crosshair.cpp
constexpr int kCamStride = 0x238;
constexpr int kPedVehicle = 0x58C, kPhysMoveSpeed = 0x44;

// RenderWare enum values (rwplcore.h)
enum : uint32_t {
    rwRS_TEXTURERASTER = 1, rwRS_TEXTUREADDRESS = 2, rwRS_ZTESTENABLE = 6, rwRS_ZWRITEENABLE = 8, rwRS_TEXTUREFILTER = 9,
    rwRS_SRCBLEND = 10, rwRS_DESTBLEND = 11, rwRS_VERTEXALPHAENABLE = 12, rwRS_FOGENABLE = 14, rwRS_CULLMODE = 20,
    rwFILTER_LINEAR = 2,
    rwBLEND_SRCALPHA = 5, rwBLEND_INVSRCALPHA = 6,
    rwCULL_NONE = 1, rwCULL_BACK = 2, rwTEXADDR_WRAP = 1,
    rwPRIM_TRILIST = 3, rwIM3D_VERTEXUV = 1,
};

// RxObjSpace3DVertex / RwIm3DVertex (36 bytes)
struct Vec3 { float x, y, z; };
struct Im3DVertex { Vec3 pos; Vec3 normal; uint32_t color; float u, v; };
static_assert(sizeof(Im3DVertex) == 36, "RwIm3DVertex layout");

using RenderStateSet_t = void (__cdecl*)(uint32_t state, uint32_t value);
using Im3DTransform_t  = void* (__cdecl*)(Im3DVertex*, uint32_t, void*, uint32_t);
using Im3DRenderIdx_t  = int (__cdecl*)(int primType, uint16_t* indices, int numIndices);
using Im3DEnd_t        = int (__cdecl*)();
using RenderStateGet_t = void (__cdecl*)(uint32_t state, void* out);
using TextureRead_t    = void* (__cdecl*)(const char* name, const char* mask);
using GetDict_t        = void* (__cdecl*)();
using SetDict_t        = void* (__cdecl*)(void*);
using TxdFind_t        = int (__cdecl*)(const char*);
using TxdSet_t         = void (__cdecl*)(int);
using TxdLoad_t        = bool (__cdecl*)(int, const char*);

// ---- config -------------------------------------------------------------------------------------------------------
constexpr int kMaxTraces = 256;
struct Config {
    int   count = 256;                              // pool size, 1..256 (16 is cheaper)
    float thickness = 1.0f;                         // radius the trail grows to over its life (metres)
    char  txd[MAX_PATH] = "models\\VCBulletTrails.txd";
};
Config g_cfg;
void (*g_log)(const char*) = nullptr;

struct Trace {
    Vec3 a{}, b{};
    bool inUse = false;
    uint32_t created = 0, life = 1;
    float thickness = 1.0f;
    uint8_t visibility = 0;
};
Trace g_traces[kMaxTraces];

SafetyHookInline g_hookAdd{}, g_hookRender{};
void* g_raster = nullptr;                           // RwRaster* of "smoketrail" (null = draw untextured)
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

// ---- adding traces ------------------------------------------------------------------------------------------------
void AddTrace(const Vec3& a, const Vec3& b, uint32_t lifeMs, uint8_t visibility) {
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

    // The more traces are alive, the shorter the new ones live (VC behaviour)
    uint32_t life = lifeMs;
    if (active >= 10) life = lifeMs / 4;
    else if (active >= 5) life = lifeMs / 2;

    Trace& t = g_traces[slot];
    t.a = a; t.b = b;
    t.inUse = true;
    t.created = now;
    t.life = std::max<uint32_t>(life, 1);
    t.thickness = g_cfg.thickness;
    t.visibility = visibility;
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

    switch (weaponType) {
        case 24: case 25: case 27: case 26:                                  // deagle, shotgun, spas12, sawn-off
            AddTrace(*start, *end, 1000, 200); break;
        case 31: case 30: case 34: case 38: case 33: case 29: case 32: case 22: case 28:   // m4, ak47, sniper, minigun, rifle, mp5, tec9, pistol, uzi
            AddTrace(*start, *end, 2000, 220); break;
        default:
            AddTrace(*start, *end, 750, 150); break;
    }
}

// ---- rendering ----------------------------------------------------------------------------------------------------
constexpr int kRings = 4, kVertsPerRing = 5, kVerts = kRings * kVertsPerRing;   // centre, up, right, down, left
constexpr int kIndices = (kRings - 1) * 4 * 6 * 2;   // every fin is written twice (both windings), so no cull-mode change is needed
uint16_t g_indices[kIndices];
Im3DVertex g_verts[kVerts];
bool g_indicesBuilt = false;

void BuildIndices() {
    int n = 0;
    for (int s = 0; s < kRings - 1; ++s)
        for (int f = 1; f <= 4; ++f) {              // one fin per rim point: quad (centre, rim) of ring s and s+1
            const uint16_t c0 = static_cast<uint16_t>(s * kVertsPerRing), r0 = static_cast<uint16_t>(c0 + f);
            const uint16_t c1 = static_cast<uint16_t>(c0 + kVertsPerRing), r1 = static_cast<uint16_t>(c1 + f);
            g_indices[n++] = c0; g_indices[n++] = r0; g_indices[n++] = r1;
            g_indices[n++] = c0; g_indices[n++] = r1; g_indices[n++] = c1;
            g_indices[n++] = c0; g_indices[n++] = r1; g_indices[n++] = r0;   // back faces
            g_indices[n++] = c0; g_indices[n++] = c1; g_indices[n++] = r1;
        }
    g_indicesBuilt = true;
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

void DrawTrace(const Trace& t, uint32_t now) {
    Vec3 A = t.a, B = t.b;
    if (!ClipToCamera(A, B)) return;
    const float age = static_cast<float>(now - t.created);
    const float life = static_cast<float>(t.life);
    const float k = std::min(1.0f, std::max(0.0f, age / life));
    const float th = t.thickness * (0.12f + 0.88f * k);                // thin at first (never zero), spreads out as it ages
    const float alphaF = static_cast<float>(t.visibility) * (1.0f - k);   // and fades away
    const uint32_t alpha = static_cast<uint32_t>(std::min(255.0f, std::max(0.0f, alphaF)));

    const float dx = B.x - A.x, dy = B.y - A.y, dz = B.z - A.z;
    if (dx * dx + dy * dy + dz * dz < 1e-4f) return;
    const float xy = std::sqrt(dx * dx + dy * dy);
    const float px = xy > 1e-4f ? dy / xy * th : th, py = xy > 1e-4f ? -dx / xy * th : 0.0f;   // horizontal side offset

    const Vec3 ring[kRings] = {
        A,
        { (7.0f * A.x + B.x) / 8, (7.0f * A.y + B.y) / 8, (7.0f * A.z + B.z) / 8 },
        { (7.0f * B.x + A.x) / 8, (7.0f * B.y + A.y) / 8, (7.0f * B.z + A.z) / 8 },
        B,
    };
    const uint32_t ringAlpha[kRings] = { 0, alpha, alpha, 0 };           // both ends fade to nothing
    const float ringV[kRings] = { 0.0f, 2.0f, 12.0f, 14.0f };           // smoke texture tiles along the trail

    for (int r = 0; r < kRings; ++r) {
        const Vec3& c = ring[r];
        const uint32_t col = (ringAlpha[r] << 24) | 0x00FFFFFF;
        const Vec3 p[kVertsPerRing] = {
            c, { c.x, c.y, c.z + th }, { c.x + px, c.y + py, c.z }, { c.x, c.y, c.z - th }, { c.x - px, c.y - py, c.z } };
        for (int i = 0; i < kVertsPerRing; ++i) {
            Im3DVertex& v = g_verts[r * kVertsPerRing + i];
            v.pos = p[i]; v.normal = { 0, 0, 0 }; v.color = col;
            v.u = i == 0 ? 0.0f : 1.0f; v.v = ringV[r];
        }
    }
    const bool ok = reinterpret_cast<Im3DTransform_t>(kRwIm3DTransform)(g_verts, kVerts, nullptr, rwIM3D_VERTEXUV) != nullptr;
    if (ok) {
        reinterpret_cast<Im3DRenderIdx_t>(kRwIm3DRenderIdx)(rwPRIM_TRILIST, g_indices, kIndices);
        reinterpret_cast<Im3DEnd_t>(kRwIm3DEnd)();
    }
    if (g_dbgDraws < 8 && k > 0.2f) {
        ++g_dbgDraws;
        gamesites::Logf(g_log, "bullettraces: draw #%d im3d=%s age=%.0f/%.0f ms width=%.2f alpha=%u raster=%s", g_dbgDraws, ok ? "ok" : "REFUSED",
                        age, life, th, static_cast<unsigned>(alpha), g_raster ? "yes" : "none");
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

    if (!g_texTried) LoadTexture();
    if (!g_indicesBuilt) BuildIndices();

    const auto setRS = reinterpret_cast<RenderStateSet_t>(kRwRenderStateSet);
    const auto getRS = reinterpret_cast<RenderStateGet_t>(kRwRenderStateGet);
    // Remember what the game had set and put exactly that back (other overlays draw right after this).
    static const uint32_t kSaved[] = { rwRS_TEXTURERASTER, rwRS_TEXTUREADDRESS, rwRS_ZTESTENABLE, rwRS_ZWRITEENABLE, rwRS_TEXTUREFILTER,
                                       rwRS_SRCBLEND, rwRS_DESTBLEND, rwRS_VERTEXALPHAENABLE, rwRS_FOGENABLE };
    uint32_t saved[sizeof kSaved / sizeof kSaved[0]] = {};
    for (size_t i = 0; i < sizeof kSaved / sizeof kSaved[0]; ++i) getRS(kSaved[i], &saved[i]);

    // Cull mode is NOT changed (turning it off drew the back faces of the whole world as speckle); the fins are double sided
    // through the index list instead.
    setRS(rwRS_ZTESTENABLE, 1);
    setRS(rwRS_ZWRITEENABLE, 0);
    setRS(rwRS_FOGENABLE, 0);
    setRS(rwRS_TEXTUREADDRESS, rwTEXADDR_WRAP);     // the smoke texture tiles along the trail (V goes up to 14)
    setRS(rwRS_TEXTUREFILTER, rwFILTER_LINEAR);
    setRS(rwRS_VERTEXALPHAENABLE, 1);
    setRS(rwRS_SRCBLEND, rwBLEND_SRCALPHA);
    setRS(rwRS_DESTBLEND, rwBLEND_INVSRCALPHA);
    setRS(rwRS_TEXTURERASTER, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(g_raster)));

    for (int i = 0; i < n; ++i)
        if (g_traces[i].inUse) DrawTrace(g_traces[i], now);

    for (size_t i = 0; i < sizeof kSaved / sizeof kSaved[0]; ++i) setRS(kSaved[i], saved[i]);
}

}  // namespace

void LoadConfig(const char* ini) {
    int count = static_cast<int>(GetPrivateProfileIntA("bullettraces", "Count", 256, ini));
    g_cfg.count = std::min(kMaxTraces, std::max(1, count));
    char b[64] = {};
    GetPrivateProfileStringA("bullettraces", "Thickness", "", b, sizeof b, ini);
    float th = 1.0f;
    if (b[0] && iniparse::ParseFloatIn(b, 0.001f, 20.0f, th)) g_cfg.thickness = th;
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
    gamesites::Logf(log, "bullettraces: on (count=%d thickness=%.2f txd='%s')", g_cfg.count, g_cfg.thickness, g_cfg.txd);
}

}  // namespace bullettraces
