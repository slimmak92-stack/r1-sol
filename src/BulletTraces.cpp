// Bullet traces for GTA San Andreas 1.0 US (no plugin-sdk, raw addresses).
//
// Port of "VC-IIIBulletTraces 1.0" (TheArtemMaps, plugin-sdk): the Vice City smoke trail behind every bullet.
// What is kept from the original, 1:1:
//   * the same two redirected game functions: CBulletTraces::AddTrace(start, end, weaponType, shooter) at 0x726AF0 and
//     CBulletTraces::AddTrace(start, end, thickness, life, visibility) at 0x723750
//   * the same render point: right after the call at 0x726AD0 (the original's "movingThingsEvent")
//   * the same per-weapon lifetime / visibility (deagle + shotguns 1000 ms / 200, rifles + smgs + pistol 2000 ms / 220,
//     anything else 750 ms / 150), the same pool logic (a trace born while 5 / 10 others live gets 1/2 / 1/4 of the life),
//     the same growth (thickness 0 -> Thickness over the life, alpha fades out) and the same "skip your own shot in a
//     first-person / sniper / rocket camera while standing still" rule
//   * the same prism: 4 fins (up, down, left, right) in 3 parts (fade-in, body, fade-out), the smoke texture tiling along it
// What is different (on purpose):
//   * the original fills a RwIm3D vertex list and keeps the game's render state; here the prism is drawn with the game's D3D9
//     device (the way Crosshair / ScreenFx draw) and every state it touches -- render, texture stage 0, sampler 0, FVF /
//     declaration, shaders, stream 0, indices, world matrix -- is saved first and put back after. No RenderWare call at all.
//   * the three parts of the prism go out as one indexed draw for all live traces.
//   * the original's index list is overwritten in Init() with a strip that replaces one fin; the real VC fin layout is used.
//   * the smoke texture ("smoketrail" of VCBulletTrails.txd) is read from the TXD file if present and otherwise from a copy
//     embedded in this ASI (VCSmokeTexture.h), then uploaded as a managed D3D9 texture. No TXD slot, no RwTextureRead,
//     no change to the game's current texture dictionary.
// Everything runs on the game thread. If anything here ever faults it switches itself off for the session.
#include "BulletTraces.h"

#include <windows.h>
#include <d3d9.h>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "GameSites.h"
#include "gta_min.h"
#include "IniParse.h"
#include "VCSmokeTexture.h"

namespace bullettraces {
namespace {

// ---- game sites (gta_sa.exe 1.0 US; the first three are the addresses the original plugin patches) ----
constexpr uintptr_t kFnAddTraceWeapon = 0x726AF0;   // CBulletTraces::AddTrace(CVector*, CVector*, int weaponType, CEntity*), cdecl
constexpr uintptr_t kFnAddTraceSized  = 0x723750;   // CBulletTraces::AddTrace(CVector*, CVector*, float, uint life, uchar vis), cdecl
constexpr uintptr_t kSiteRender       = 0x726AD0;   // `call` whose return is the original's render point, void(), cdecl
constexpr uintptr_t kGameDevicePtr    = 0xC97C28;   // IDirect3DDevice9* (same as main.cpp)

constexpr uintptr_t kActiveCamIdx = 0xB6F081, kCamArray = 0xB6F1A8;   // same as Crosshair.cpp; word 0 of CCam = camera mode
constexpr int kCamStride = 0x238;
constexpr uintptr_t kPlayerInFocus = 0xB7CD74, kPlayers = 0xB7CD98;   // CWorld::PlayerInFocus, CWorld::Players[] (stride 0x190)
constexpr int kPlayersStride = 0x190, kPedVehicle = 0x58C, kPhysMoveSpeed = 0x44;

// eWeaponType (plugin-sdk)
enum : int {
    WEAPON_PISTOL = 22, WEAPON_PISTOL_SILENCED = 23, WEAPON_DESERT_EAGLE = 24, WEAPON_SHOTGUN = 25, WEAPON_SAWNOFF = 26,
    WEAPON_SPAS12 = 27, WEAPON_MICRO_UZI = 28, WEAPON_MP5 = 29, WEAPON_AK47 = 30, WEAPON_M4 = 31, WEAPON_TEC9 = 32,
    WEAPON_COUNTRYRIFLE = 33, WEAPON_SNIPERRIFLE = 34, WEAPON_MINIGUN = 38,
};

// eCamMode of the first-person style modes the original checks (M16_1STPERSON, CAMERA, SNIPER, M16_1STPERSON_RUNABOUT,
// ROCKETLAUNCHER, ROCKETLAUNCHER_RUNABOUT, SNIPER_RUNABOUT, HELICANNON_1STPERSON)
bool IsFirstPersonMode(uint16_t m) {
    switch (m) {
        case 34: case 46: case 7: case 42: case 8: case 40: case 39: case 45: return true;
        default: return false;
    }
}

// ---- config ([bullettraces] in chabar.ini) ----
constexpr int kMaxTraces = 256;
struct Config {
    int   count = kMaxTraces;                       // pool size 1..256 (the original's Count)
    float thickness = 1.0f;                         // metres the trail spreads to over its life (the original's Thickness)
    char  txd[MAX_PATH] = "models\\VCBulletTrails.txd";   // optional: used when the file exists, else the embedded copy
};
Config g_cfg;
void (*g_log)(const char*) = nullptr;

struct Vec3 { float x, y, z; };

struct Trace {                                       // CBulletTrace
    Vec3 a, b;
    bool inUse;
    uint32_t created, life;
    float thickness;
    uint8_t vis;
};
Trace g_traces[kMaxTraces];                          // zero-initialised: nothing in use

SafetyHookInline g_hookAddWeapon{}, g_hookAddSized{};
using VoidFn = void(__cdecl*)();
VoidFn g_origRender = nullptr;                       // what the call at kSiteRender called before we took it
bool g_disabled = false;                             // set if the draw ever faults
int g_dbgAdds = 0, g_dbgDraws = 0;

template <typename T> bool Peek(uintptr_t a, T& out) { return SafeRead(reinterpret_cast<const void*>(a), out); }

// ---- adding traces ----------------------------------------------------------------------------------------------
void ExpireTraces(uint32_t now) {                    // CBulletTraces::Update
    for (int i = 0; i < g_cfg.count; ++i)
        if (g_traces[i].inUse && now - g_traces[i].created >= g_traces[i].life) g_traces[i].inUse = false;
}

bool Finite3(const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// CBulletTraces::AddTrace(start, end, thickness, lifeTime, visibility)
void AddTraceCore(const Vec3& start, const Vec3& end, uint32_t lifeTime, uint8_t visibility) {
    if (!Finite3(start) || !Finite3(end)) return;
    const uint32_t now = CTimer::m_snTimeInMilliseconds;
    ExpireTraces(now);
    int enabled = 0, slot = -1;
    for (int i = 0; i < g_cfg.count; ++i) {
        if (g_traces[i].inUse) ++enabled;
        else if (slot < 0) slot = i;
    }
    if (slot < 0) return;                            // pool full: dropped, like the original
    uint32_t life = lifeTime;
    if (enabled >= 10) life = lifeTime / 4;
    else if (enabled >= 5) life = lifeTime / 2;
    if (life == 0) life = 1;                         // never divide by a zero life in the renderer
    Trace& t = g_traces[slot];
    t.a = start;
    t.b = end;
    t.inUse = true;
    t.created = now;
    t.vis = visibility;
    t.thickness = g_cfg.thickness;
    t.life = life;
}

bool LocalPed(uintptr_t& ped) {                      // FindPlayerPed()
    uint8_t idx = 0;
    if (!Peek(kPlayerInFocus, idx) || idx > 1) return false;
    return Peek(kPlayers + static_cast<uintptr_t>(idx) * kPlayersStride, ped) && ped;
}

// true = drop this trace: your own shot, in a first-person style camera, while you (or your car) stand still.
bool SuppressOwnShot(void* shooter) {
    uintptr_t ped = 0;
    if (!LocalPed(ped)) return false;
    uintptr_t veh = 0;
    Peek(ped + kPedVehicle, veh);
    const uintptr_t sh = reinterpret_cast<uintptr_t>(shooter);
    if (sh != ped && !(veh && sh == veh)) return false;
    uint8_t cam = 0;
    uint16_t mode = 0;
    if (!Peek(kActiveCamIdx, cam) || cam >= 3 || !Peek(kCamArray + static_cast<uintptr_t>(cam) * kCamStride, mode)) return false;
    if (!IsFirstPersonMode(mode)) return false;
    Vec3 speed{};
    if (!Peek((veh ? veh : ped) + kPhysMoveSpeed, speed)) return false;
    return std::sqrt(speed.x * speed.x + speed.y * speed.y + speed.z * speed.z) < 0.05f;
}

// CBulletTraces::AddTrace2 -- the game calls this for every shot (also for other players' shots in SA-MP).
void __cdecl HookAddTraceWeapon(const Vec3* start, const Vec3* end, int weaponType, void* shooter) {
    Vec3 s{}, e{};
    if (!start || !end || !SafeRead(start, s) || !SafeRead(end, e)) return;
    if (SuppressOwnShot(shooter)) return;
    uint32_t life;
    uint8_t vis;
    switch (weaponType) {
        case WEAPON_DESERT_EAGLE: case WEAPON_SHOTGUN: case WEAPON_SPAS12: case WEAPON_SAWNOFF:
            life = 1000; vis = 200; break;
        case WEAPON_M4: case WEAPON_AK47: case WEAPON_SNIPERRIFLE: case WEAPON_MINIGUN: case WEAPON_COUNTRYRIFLE:
        case WEAPON_MP5: case WEAPON_TEC9: case WEAPON_PISTOL: case WEAPON_MICRO_UZI:
            life = 2000; vis = 220; break;
        default:
            life = 750; vis = 150; break;
    }
    if (g_dbgAdds < 4) {
        ++g_dbgAdds;
        gamesites::Logf(g_log, "bullettraces: trace #%d weapon=%d life=%u vis=%u", g_dbgAdds, weaponType, life, static_cast<unsigned>(vis));
    }
    AddTraceCore(s, e, life, vis);
}

// The size overload: the original ignores the thickness (uses its own) and keeps the caller's life and visibility.
void __cdecl HookAddTraceSized(const Vec3* start, const Vec3* end, float /*thickness*/, uint32_t lifeTime, uint8_t visibility) {
    Vec3 s{}, e{};
    if (!start || !end || !SafeRead(start, s) || !SafeRead(end, e)) return;
    AddTraceCore(s, e, lifeTime, visibility);
}

// ---- smoke texture ----------------------------------------------------------------------------------------------
IDirect3DTexture9* g_tex = nullptr;                  // managed pool: survives a device Reset
IDirect3DDevice9* g_texDev = nullptr;                // device g_tex belongs to
IDirect3DDevice9* g_texFailedDev = nullptr;          // device a build already failed on (do not retry every frame)

struct TexData {
    uint32_t fmt = 0, w = 0, h = 0, levels = 0;
    const uint8_t* data[16] = {};
    uint32_t size[16] = {};
};

bool Rd32(const uint8_t* p, size_t n, size_t off, uint32_t& v) {
    if (off > n || n - off < 4) return false;
    std::memcpy(&v, p + off, 4);
    return true;
}

// RenderWare TXD, D3D9 native texture, DXT1/3/5 only (what VCBulletTrails.txd holds). Every length is checked.
//   0x16 TXD { 0x01 struct(count,device); 0x15 texture native { 0x01 struct { platform(4) filter(4) name[32] mask[32]
//   rasterFormat(4) d3dFormat(4) width(2) height(2) depth(1) mips(1) type(1) flags(1) [levels: size(4) + data] } ... } }
bool ParseTxd(const uint8_t* p, size_t n, TexData& out) {
    uint32_t type = 0, size = 0;
    if (!Rd32(p, n, 0, type) || type != 0x16) return false;
    size_t off = 12;                                            // inside the dictionary
    if (!Rd32(p, n, off, type) || !Rd32(p, n, off + 4, size) || type != 0x01 || size > n) return false;
    off += 12 + static_cast<size_t>(size);                      // skip the dictionary struct
    if (!Rd32(p, n, off, type) || type != 0x15) return false;   // first texture
    off += 12;
    if (!Rd32(p, n, off, type) || !Rd32(p, n, off + 4, size) || type != 0x01 || size < 88) return false;
    const size_t b = off + 12, end = b + static_cast<size_t>(size);
    if (end > n) return false;
    uint32_t platform = 0, rasterFormat = 0, d3dFormat = 0;
    if (!Rd32(p, n, b, platform) || platform != 9) return false;          // 9 = D3D9
    if (!Rd32(p, n, b + 72, rasterFormat) || !Rd32(p, n, b + 76, d3dFormat)) return false;
    if (rasterFormat & 0x2000) return false;                              // palettised: not what we ship
    uint32_t blockBytes = 0;
    if (d3dFormat == static_cast<uint32_t>(D3DFMT_DXT1)) blockBytes = 8;
    else if (d3dFormat == static_cast<uint32_t>(D3DFMT_DXT3) || d3dFormat == static_cast<uint32_t>(D3DFMT_DXT5)) blockBytes = 16;
    else return false;
    uint16_t w = 0, h = 0;
    std::memcpy(&w, p + b + 80, 2);
    std::memcpy(&h, p + b + 82, 2);
    const uint32_t levels = p[b + 85];
    if (w < 4 || h < 4 || w > 2048 || h > 2048 || levels < 1 || levels > 16) return false;
    size_t at = b + 88;
    out = TexData{};
    for (uint32_t i = 0; i < levels; ++i) {
        uint32_t sz = 0;
        if (!Rd32(p, n, at, sz) || at + 4 > end || sz > end - (at + 4)) return false;
        const uint32_t lw = (w >> i) ? (w >> i) : 1u, lh = (h >> i) ? (h >> i) : 1u;
        const uint32_t want = ((lw + 3) / 4) * ((lh + 3) / 4) * blockBytes;
        if (sz != want) return false;
        out.data[i] = p + at + 4;
        out.size[i] = sz;
        at += 4 + static_cast<size_t>(sz);
    }
    out.fmt = d3dFormat; out.w = w; out.h = h; out.levels = levels;
    return true;
}

IDirect3DTexture9* MakeTexture(IDirect3DDevice9* dev, const TexData& t) {
    IDirect3DTexture9* tex = nullptr;
    if (FAILED(dev->CreateTexture(t.w, t.h, t.levels, 0, static_cast<D3DFORMAT>(t.fmt), D3DPOOL_MANAGED, &tex, nullptr)) || !tex) return nullptr;
    const uint32_t blockBytes = t.fmt == static_cast<uint32_t>(D3DFMT_DXT1) ? 8u : 16u;
    for (uint32_t i = 0; i < t.levels; ++i) {
        const uint32_t lw = (t.w >> i) ? (t.w >> i) : 1u, lh = (t.h >> i) ? (t.h >> i) : 1u;
        const uint32_t rowBytes = ((lw + 3) / 4) * blockBytes, rows = (lh + 3) / 4;
        D3DLOCKED_RECT lr{};
        if (FAILED(tex->LockRect(i, &lr, nullptr, 0)) || !lr.pBits || static_cast<uint32_t>(lr.Pitch) < rowBytes) { tex->Release(); return nullptr; }
        for (uint32_t r = 0; r < rows; ++r)
            std::memcpy(static_cast<uint8_t*>(lr.pBits) + static_cast<size_t>(r) * lr.Pitch, t.data[i] + static_cast<size_t>(r) * rowBytes, rowBytes);
        tex->UnlockRect(i);
    }
    return tex;
}

void ResolveTxdPath(char* out, size_t cap) {
    out[0] = '\0';
    if (!g_cfg.txd[0]) return;
    if (g_cfg.txd[1] == ':' || g_cfg.txd[0] == '\\' || g_cfg.txd[0] == '/') { strncpy_s(out, cap, g_cfg.txd, _TRUNCATE); return; }
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    char* slash = strrchr(exe, '\\');
    if (slash) slash[1] = '\0';
    _snprintf_s(out, cap, _TRUNCATE, "%s%s", exe, g_cfg.txd);
}

bool ReadWholeFile(const char* path, std::vector<uint8_t>& out) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    const DWORD size = GetFileSize(f, nullptr);
    bool ok = false;
    if (size != INVALID_FILE_SIZE && size >= 64 && size <= (8u << 20)) {
        out.resize(size);
        DWORD got = 0;
        ok = ReadFile(f, out.data(), size, &got, nullptr) && got == size;
    }
    CloseHandle(f);
    return ok;
}

IDirect3DTexture9* BuildTexture(IDirect3DDevice9* dev) {
    char path[MAX_PATH];
    ResolveTxdPath(path, sizeof path);
    if (path[0] && GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
        std::vector<uint8_t> file;
        TexData td;
        if (ReadWholeFile(path, file) && ParseTxd(file.data(), file.size(), td)) {
            if (IDirect3DTexture9* t = MakeTexture(dev, td)) {
                gamesites::Logf(g_log, "bullettraces: smoke texture loaded from %s", path);
                return t;
            }
        }
        gamesites::Logf(g_log, "bullettraces: %s is not a usable DXT TXD -- using the embedded texture", path);
    }
    TexData td;
    if (!ParseTxd(kEmbeddedTxd, sizeof kEmbeddedTxd, td)) return nullptr;
    IDirect3DTexture9* t = MakeTexture(dev, td);
    if (t) gamesites::Logf(g_log, "bullettraces: smoke texture ready (embedded %ux%u)", td.w, td.h);
    return t;
}

bool EnsureTexture(IDirect3DDevice9* dev) {
    if (g_tex && g_texDev == dev) return true;
    if (g_tex) { g_tex->Release(); g_tex = nullptr; }
    if (g_texFailedDev == dev) return false;
    g_texDev = dev;
    g_tex = BuildTexture(dev);
    if (!g_tex) {
        g_texFailedDev = dev;
        gamesites::Logf(g_log, "bullettraces: could not create the smoke texture -- trails are not drawn");
        return false;
    }
    return true;
}

// ---- geometry ---------------------------------------------------------------------------------------------------
struct Vtx { float x, y, z; DWORD color; float u, v; };      // D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1
static_assert(sizeof(Vtx) == 24, "Vtx layout");
constexpr DWORD kFvf = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1;

// 4 rings (start, start + 1/8, end - 1/8, end) of 5 vertices (centre, up, +side, down, -side), 3 parts between them.
constexpr int kRings = 4, kPerRing = 5, kTraceVerts = kRings * kPerRing;
constexpr int kTraceIdx = (kRings - 1) * 4 * 12;             // 3 parts x 4 fins x (2 triangles x 2 windings x 3)
Vtx g_verts[kMaxTraces * kTraceVerts];
uint16_t g_idx[kMaxTraces * kTraceIdx];
uint16_t g_idxTemplate[kTraceIdx];
bool g_idxBuilt = false;

// Every fin is written in both windings: the cull mode stays CCW, so exactly one of each pair is drawn and a fin is
// visible from both sides without being blended twice.
void BuildIndexTemplate() {
    int n = 0;
    for (int s = 0; s < kRings - 1; ++s)
        for (int f = 1; f <= 4; ++f) {
            const uint16_t c0 = static_cast<uint16_t>(s * kPerRing), o0 = static_cast<uint16_t>(c0 + f);
            const uint16_t c1 = static_cast<uint16_t>(c0 + kPerRing), o1 = static_cast<uint16_t>(c1 + f);
            g_idxTemplate[n++] = c0; g_idxTemplate[n++] = c1; g_idxTemplate[n++] = o1;
            g_idxTemplate[n++] = c0; g_idxTemplate[n++] = o1; g_idxTemplate[n++] = o0;
            g_idxTemplate[n++] = c0; g_idxTemplate[n++] = o1; g_idxTemplate[n++] = c1;
            g_idxTemplate[n++] = c0; g_idxTemplate[n++] = o0; g_idxTemplate[n++] = o1;
        }
    g_idxBuilt = (n == kTraceIdx);
}

Vec3 Lerp7(const Vec3& a, const Vec3& b) {                   // (7a + b) / 8
    return { (7.0f * a.x + b.x) * 0.125f, (7.0f * a.y + b.y) * 0.125f, (7.0f * a.z + b.z) * 0.125f };
}

// CBulletTraces::Render for one trace. false = nothing to draw for it this frame.
bool BuildTrace(const Trace& t, uint32_t now, Vtx* out) {
    const float life = static_cast<float>(t.life);
    float alive = static_cast<float>(now - t.created);
    if (alive >= life) return false;
    const float k = alive / life;                            // 0 -> 1 over the life
    const float th = t.thickness * k;                        // the trail spreads out as it ages
    const int alpha = static_cast<int>(static_cast<float>(t.vis) * (1.0f - k));   // and fades
    if (th < 1e-4f || alpha <= 0) return false;

    const Vec3 s = t.a, e = t.b;
    const float dx = e.x - s.x, dy = e.y - s.y, dz = e.z - s.z;
    if (dx * dx + dy * dy + dz * dz < 1e-6f) return false;
    const float xy = std::sqrt(dx * dx + dy * dy);
    const float px = xy > 1e-4f ? dy / xy * th : th;         // horizontal sideways offset (a vertical shot: along X)
    const float py = xy > 1e-4f ? -dx / xy * th : 0.0f;

    const Vec3 ring[kRings] = { s, Lerp7(s, e), Lerp7(e, s), e };
    const int ringAlpha[kRings] = { 0, alpha, alpha, 0 };    // fade in, body, fade out
    const float ringV[kRings] = { 0.0f, 2.0f, 12.0f, 14.0f };   // the original's V values: smoke tiles 10x along the body
    for (int r = 0; r < kRings; ++r) {
        const Vec3& c = ring[r];
        const DWORD col = (static_cast<DWORD>(ringAlpha[r]) << 24) | 0x00FFFFFFu;
        const Vec3 p[kPerRing] = { c, { c.x, c.y, c.z + th }, { c.x + px, c.y + py, c.z }, { c.x, c.y, c.z - th }, { c.x - px, c.y - py, c.z } };
        for (int i = 0; i < kPerRing; ++i) {
            Vtx& v = out[r * kPerRing + i];
            v.x = p[i].x; v.y = p[i].y; v.z = p[i].z;
            v.color = col;
            v.u = i == 0 ? 0.0f : 1.0f;
            v.v = ringV[r];
        }
    }
    return true;
}

// ---- device state -----------------------------------------------------------------------------------------------
// Saves every state the draw touches and puts it back. UP draws leave stream 0 and the index buffer unbound, and the game's
// RenderWare layer caches both, so they are restored too. If a state cannot be read nothing is changed and `ok` is false.
struct StateGuard {
    static constexpr D3DRENDERSTATETYPE kRS[] = {
        D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_BLENDOP, D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ZFUNC,
        D3DRS_CULLMODE, D3DRS_LIGHTING, D3DRS_FOGENABLE, D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE, D3DRS_SCISSORTESTENABLE,
        D3DRS_SPECULARENABLE, D3DRS_COLORWRITEENABLE, D3DRS_FILLMODE};
    static constexpr D3DTEXTURESTAGESTATETYPE kTSS[] = {
        D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2,
        D3DTSS_TEXCOORDINDEX, D3DTSS_TEXTURETRANSFORMFLAGS};
    static constexpr D3DSAMPLERSTATETYPE kSS[] = {
        D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER, D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV};
    static constexpr int kNumRS = sizeof kRS / sizeof kRS[0], kNumTSS = sizeof kTSS / sizeof kTSS[0], kNumSS = sizeof kSS / sizeof kSS[0];

    IDirect3DDevice9* d;
    bool ok = false;
    DWORD rs[kNumRS]{}, tss[kNumTSS]{}, ss[kNumSS]{}, colorOp1 = 0, fvf = 0;
    D3DMATRIX world{};
    IDirect3DBaseTexture9* tex = nullptr;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    IDirect3DVertexDeclaration9* decl = nullptr;
    IDirect3DVertexBuffer9* vb = nullptr;
    IDirect3DIndexBuffer9* ib = nullptr;
    UINT vbOffset = 0, vbStride = 0;

    explicit StateGuard(IDirect3DDevice9* dev) : d(dev) {
        for (int i = 0; i < kNumRS; ++i) if (FAILED(d->GetRenderState(kRS[i], &rs[i]))) return;
        for (int i = 0; i < kNumTSS; ++i) if (FAILED(d->GetTextureStageState(0, kTSS[i], &tss[i]))) return;
        for (int i = 0; i < kNumSS; ++i) if (FAILED(d->GetSamplerState(0, kSS[i], &ss[i]))) return;
        if (FAILED(d->GetTextureStageState(1, D3DTSS_COLOROP, &colorOp1))) return;
        if (FAILED(d->GetTransform(D3DTS_WORLD, &world))) return;
        if (FAILED(d->GetTexture(0, &tex))) { tex = nullptr; return; }
        if (FAILED(d->GetFVF(&fvf))) { release(); return; }
        d->GetVertexShader(&vs);                                  // null when none is set
        d->GetPixelShader(&ps);
        if (FAILED(d->GetVertexDeclaration(&decl))) decl = nullptr;
        if (FAILED(d->GetStreamSource(0, &vb, &vbOffset, &vbStride))) { vb = nullptr; vbOffset = vbStride = 0; }
        if (FAILED(d->GetIndices(&ib))) ib = nullptr;
        ok = true;

        static const D3DMATRIX kIdentity = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        d->SetVertexShader(nullptr);
        d->SetPixelShader(nullptr);
        d->SetTransform(D3DTS_WORLD, &kIdentity);                 // view + projection stay the camera's, like the game's own draws
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        d->SetRenderState(D3DRS_ZENABLE, TRUE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        d->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
        d->SetRenderState(D3DRS_LIGHTING, FALSE);
        d->SetRenderState(D3DRS_FOGENABLE, FALSE);
        d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        d->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
        d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        d->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP); // V runs 0..14: the smoke tiles along the trail
    }

    void release() {
        if (tex) { tex->Release(); tex = nullptr; }
        if (vs) { vs->Release(); vs = nullptr; }
        if (ps) { ps->Release(); ps = nullptr; }
        if (decl) { decl->Release(); decl = nullptr; }
        if (vb) { vb->Release(); vb = nullptr; }
        if (ib) { ib->Release(); ib = nullptr; }
    }

    ~StateGuard() {
        if (!ok) { release(); return; }
        for (int i = 0; i < kNumRS; ++i) d->SetRenderState(kRS[i], rs[i]);
        for (int i = 0; i < kNumTSS; ++i) d->SetTextureStageState(0, kTSS[i], tss[i]);
        d->SetTextureStageState(1, D3DTSS_COLOROP, colorOp1);
        for (int i = 0; i < kNumSS; ++i) d->SetSamplerState(0, kSS[i], ss[i]);
        d->SetTransform(D3DTS_WORLD, &world);
        d->SetTexture(0, tex);
        d->SetStreamSource(0, vb, vbOffset, vbStride);
        d->SetIndices(ib);
        if (fvf) d->SetFVF(fvf); else d->SetVertexDeclaration(decl);
        d->SetVertexShader(vs);
        d->SetPixelShader(ps);
        release();
    }
};

// The device's view matrix is the camera the game just rendered with. An identity / non-finite one would mean the game keeps
// its camera somewhere else than D3D, and the world-space prism would land in the wrong place, so nothing is drawn then.
bool ViewUnusable(const D3DMATRIX& m) {
    const float* f = &m._11;
    bool identity = true;
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(f[i])) return true;
        const float want = (i % 5 == 0) ? 1.0f : 0.0f;
        if (std::fabs(f[i] - want) > 1e-6f) identity = false;
    }
    return identity;
}

void DrawTraces() {
    const uint32_t now = CTimer::m_snTimeInMilliseconds;
    ExpireTraces(now);
    if (!g_idxBuilt) BuildIndexTemplate();
    if (!g_idxBuilt) return;

    int nTraces = 0;
    for (int i = 0; i < g_cfg.count; ++i) {
        if (!g_traces[i].inUse) continue;
        if (!BuildTrace(g_traces[i], now, &g_verts[nTraces * kTraceVerts])) continue;
        uint16_t* idx = &g_idx[nTraces * kTraceIdx];
        const uint16_t base = static_cast<uint16_t>(nTraces * kTraceVerts);
        for (int j = 0; j < kTraceIdx; ++j) idx[j] = static_cast<uint16_t>(g_idxTemplate[j] + base);
        ++nTraces;
    }
    if (nTraces == 0) return;

    IDirect3DDevice9* dev = nullptr;
    if (!Peek(kGameDevicePtr, dev) || !dev) return;
    D3DMATRIX view{};
    if (FAILED(dev->GetTransform(D3DTS_VIEW, &view)) || ViewUnusable(view)) {
        static bool s_warned = false;
        if (!s_warned) { s_warned = true; gamesites::Logf(g_log, "bullettraces: the device has no camera view matrix here -- trails not drawn"); }
        return;
    }
    if (!EnsureTexture(dev)) return;

    StateGuard guard(dev);
    if (!guard.ok) return;
    dev->SetTexture(0, g_tex);
    dev->SetFVF(kFvf);
    const HRESULT hr = dev->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, static_cast<UINT>(nTraces * kTraceVerts),
                                                   static_cast<UINT>(nTraces * kTraceIdx / 3), g_idx, D3DFMT_INDEX16, g_verts, sizeof(Vtx));
    if (g_dbgDraws < 3) {
        ++g_dbgDraws;
        gamesites::Logf(g_log, "bullettraces: draw #%d traces=%d hr=0x%08X", g_dbgDraws, nTraces, static_cast<unsigned>(hr));
    }
}

// Kept free of C++ objects so __try is allowed.
bool SafeDraw() {
    __try { DrawTraces(); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Replaces the call at kSiteRender: the game's own function first (the original draws AFTER it), then the traces.
void __cdecl HookRender() {
    if (g_origRender) g_origRender();
    if (g_disabled) return;
    if (!SafeDraw()) {
        g_disabled = true;
        gamesites::Logf(g_log, "bullettraces: the draw faulted -- trails switched off for this session");
    }
}

// Another ASI may already own the render call (SkyGfx's neo water drops patches 0x726AD0 too), so the target can lie
// outside gta_sa.exe. Any committed executable address is accepted and chained to.
bool IsCallable(uintptr_t a) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!a || !VirtualQuery(reinterpret_cast<const void*>(a), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return false;
    return (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

}  // namespace

void LoadConfig(const char* ini) {
    const int count = static_cast<int>(GetPrivateProfileIntA("bullettraces", "Count", kMaxTraces, ini));
    g_cfg.count = count < 1 ? 1 : (count > kMaxTraces ? kMaxTraces : count);
    char b[64] = {};
    GetPrivateProfileStringA("bullettraces", "Thickness", "", b, sizeof b, ini);
    float f = 1.0f;
    if (b[0] && iniparse::ParseFloatIn(b, 0.05f, 20.0f, f)) g_cfg.thickness = f;
    GetPrivateProfileStringA("bullettraces", "Txd", "models\\VCBulletTrails.txd", g_cfg.txd, sizeof g_cfg.txd, ini);
}

void Install(void (*log)(const char* line)) {
    static bool s_tried = false;
    if (s_tried) return;
    s_tried = true;
    g_log = log;

    // The render point must be a `call` into executable code, and both AddTrace entries must be readable code: anything else
    // means this is not the 1.0 US exe (or another mod got there in a way we do not understand) -- then the stock traces stay.
    uintptr_t target = 0;
    uint8_t probe = 0;
    if (!gamesites::ReadCallTarget(kSiteRender, target) || !IsCallable(target) ||
        !Peek(kFnAddTraceWeapon, probe) || !Peek(kFnAddTraceSized, probe)) {
        gamesites::Logf(log, "bullettraces: 0x%X is not the expected call (not gta_sa.exe 1.0 US?) -- stock bullet traces stay", static_cast<unsigned>(kSiteRender));
        return;
    }
    g_hookAddWeapon = safetyhook::create_inline(reinterpret_cast<void*>(kFnAddTraceWeapon), reinterpret_cast<void*>(&HookAddTraceWeapon));
    g_hookAddSized  = safetyhook::create_inline(reinterpret_cast<void*>(kFnAddTraceSized), reinterpret_cast<void*>(&HookAddTraceSized));
    if (!g_hookAddWeapon || !g_hookAddSized) {
        g_hookAddWeapon.reset();                     // never leave one half installed
        g_hookAddSized.reset();
        gamesites::Logf(log, "bullettraces: AddTrace hook FAILED -- stock bullet traces stay");
        return;
    }
    g_origRender = reinterpret_cast<VoidFn>(target);
    if (!gamesites::WriteCallTarget(kSiteRender, reinterpret_cast<uintptr_t>(&HookRender))) {
        g_origRender = nullptr;
        g_hookAddWeapon.reset();
        g_hookAddSized.reset();
        gamesites::Logf(log, "bullettraces: could not patch the render call -- stock bullet traces stay");
        return;
    }
    gamesites::Logf(log, "bullettraces: on (count=%d thickness=%.2f txd='%s', embedded texture as fallback)", g_cfg.count, g_cfg.thickness, g_cfg.txd);
}

}  // namespace bullettraces
