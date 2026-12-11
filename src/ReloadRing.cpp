// Reload ring - own implementation (GTA SA 1.0 US memory layout, no plugin-sdk).
//
// Design:
//   * Progress is a time estimate: reload length is learned per weapon (moving average of what we measured),
//     seeded from the weapon's own timer. The ring never completes before the game says the reload is over.
//     It runs on a real-time clock and is eased with frame-time independent exponential smoothing.
//   * Look (defaults = the original ring): white progress arc, grey track, black outline, smooth round arc
//     ends, short fade in/out. Track/border colours and opacities are configurable.
//   * Quality: 64-128 segments per full circle (scaled with ring size), every rim gets a narrow alpha ramp
//     (anti-aliasing without MSAA), unit-circle tables are precomputed, and the whole ring is ONE indexed
//     draw call built in reused buffers (no per-frame allocation).
#include "ReloadRing.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "gta_min.h"
#include "spike_abi.h"

namespace reloadring {
namespace {

// ---- game memory (GTA SA 1.0 US) ------------------------------------------------------------------------
namespace game {
constexpr uintptr_t kGetWeaponInfo  = 0x743C60;   // CWeaponInfo* (type, skill) cdecl
constexpr uintptr_t kActiveCamIdx   = 0xB6F081;   // which of the 3 CCam slots is active
constexpr uintptr_t kCamArray       = 0xB6F1A8;   // camera mode word of CCam[3] (read by the stock CHud::DrawCrossHairs at 0x58E020)
constexpr uintptr_t kCrosshairX     = 0xB6EC14;   // 3rd-person crosshair, 0..1 of screen
constexpr uintptr_t kCrosshairY     = 0xB6EC10;

constexpr int kPedHealth = 0x540, kPedWeapons = 0x5A0, kPedSlot = 0x718;
constexpr int kWeaponStride = 0x1C, kWeaponSlots = 13;
constexpr int kWepType = 0x00, kWepState = 0x04, kWepClip = 0x08, kWepTotal = 0x0C, kWepTimer = 0x10;
constexpr int kInfoClipSize = 0x20;
constexpr int kCamStride = 0x238, kCamMode = 0x00;
constexpr int kStateReloading = 2;
constexpr int kMaxWeaponType = 47;
}

// ---- config ----------------------------------------------------------------------------------------------
struct Config {
    float radius = 13.0f, thickness = 3.5f, border = 1.0f;    // px at 1080p, before Scale
    float scale = 1.0f;                                       // overall size multiplier (1 = ~36 px across at 1080p)
    float opacity = 1.0f;                                     // whole ring
    DWORD fillStart = 0xFFFFFF, fillEnd = 0xFFFFFF;           // progress arc colour (RRGGBB), blended start -> end
    DWORD track = 0x464646, borderCol = 0x000000;             // grey track, black outline
    float trackAlpha = 1.0f, borderAlpha = 1.0f;
    float softness = 1.0f;                                    // AA ramp width in px (0 = hard, 1 = clean, 2 = soft)
    bool  smooth = true, fade = true;
};
Config g_cfg;
bool   g_test = false;
void (*g_log)(const char*) = nullptr;

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char line[256];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(line, sizeof line, _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(line);
}

float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

DWORD ReadHex(const char* ini, const char* key, DWORD def) {
    char buf[32] = {};
    GetPrivateProfileStringA("reloadring", key, "", buf, sizeof buf, ini);
    if (!buf[0]) return def;
    const char* p = buf[0] == '#' ? buf + 1 : buf;
    char* end = nullptr;
    const unsigned long v = std::strtoul(p, &end, 16);
    return (end && end != p) ? static_cast<DWORD>(v & 0xFFFFFF) : def;
}

float ReadFloat(const char* ini, const char* key, float def, float lo, float hi) {
    char buf[32] = {};
    GetPrivateProfileStringA("reloadring", key, "", buf, sizeof buf, ini);
    return buf[0] ? Clamp(static_cast<float>(std::atof(buf)), lo, hi) : def;
}

// ---- safe memory access ----------------------------------------------------------------------------------
template <typename T> bool Peek(uintptr_t addr, T& out) { return SafeRead(reinterpret_cast<const void*>(addr), out); }

// Local player ped, found the way the game's own FindPlayerPed (0x56E210 in gta_sa.exe 1.0 US) does:
// CWorld::Players[PlayerInFocus].m_pPed -> [0xB7CD98 + [0xB7CD74] * 0x190].
bool LocalPed(uintptr_t& ped) {
    uint8_t idx = 0;
    if (!Peek(0xB7CD74, idx) || idx > 1) return false;
    return Peek(0xB7CD98 + static_cast<uintptr_t>(idx) * 0x190, ped) && ped;
}

// No C++ objects in here so __try is legal.
int MagazineSize(int type) {
    __try {
        const uintptr_t info = reinterpret_cast<uintptr_t(__cdecl*)(int, int)>(game::kGetWeaponInfo)(type, 1);
        uint16_t size = 0;
        if (info && Peek(info + game::kInfoClipSize, size)) return size;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return 0;
}

struct Reload {
    bool      active = false;
    uintptr_t weapon = 0;   // address of the CWeapon record
    int       type = 0;      // weapon being reloaded
    int       curType = 0;   // weapon currently selected (0 if unknown); differs from `type` after a weapon switch
};

// Is the local player alive and in the reload state with a magazine weapon?
bool ReadLocal(uintptr_t& ped, Reload& out) {
    out = Reload{};
    if (!LocalPed(ped) || !ped) return false;
    float hp = 0; uint8_t slot = 0;
    if (!Peek(ped + game::kPedHealth, hp) || hp <= 0.0f) return true;       // dead: ped fine, not reloading
    if (!Peek(ped + game::kPedSlot, slot) || slot >= game::kWeaponSlots) return true;
    const uintptr_t w = ped + game::kPedWeapons + slot * game::kWeaponStride;
    int32_t type = 0, state = 0;
    if (!Peek(w + game::kWepType, type) || !Peek(w + game::kWepState, state)) return true;
    out.curType = type;
    if (type > 0 && type < game::kMaxWeaponType && state == game::kStateReloading && MagazineSize(type) > 1) {
        out.active = true; out.weapon = w; out.type = type;
    }
    return true;
}

// ---- progress model --------------------------------------------------------------------------------------
// Real-time clock in ms (QueryPerformanceCounter). The game's own timer only changes once per game frame
// and stops while paused; running the ring on this clock is what keeps the fill from hitching.
uint32_t RealMs() {
    static LARGE_INTEGER freq{};
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return static_cast<uint32_t>(c.QuadPart * 1000 / freq.QuadPart);
}

struct Tracker {
    bool     on = false;
    bool     finishedNormally = false;   // true for the one update on which a reload completed
    int      type = 0;
    uint32_t startMs = 0, expectMs = 0, lastFrameMs = 0;   // all on the RealMs clock
    float    shown = 0.0f, target = 0.0f;
    uint32_t learned[game::kMaxWeaponType] = {};           // measured full reload length per weapon (ms)

    // gameNow: game timer (only used to read the weapon's own reload timer). now: RealMs().
    void Update(const Reload& r, uint32_t gameNow, uint32_t now, bool alive) {
        finishedNormally = false;
        const uint32_t dtMs = lastFrameMs && now > lastFrameMs ? now - lastFrameMs : 16;
        lastFrameMs = now;

        if (r.active) {
            if (!on || r.type != type) {            // new reload (or weapon switched mid-reload): restart cleanly
                on = true; type = r.type; startMs = now; shown = 0.0f;
                uint32_t timer = 0, guess = 1500;
                if (Peek(r.weapon + game::kWepTimer, timer) && timer > gameNow && timer - gameNow < 8000) guess = timer - gameNow;
                expectMs = learned[type] ? learned[type] : guess;
                expectMs = std::min<uint32_t>(std::max<uint32_t>(expectMs, 300), 8000);
            }
            target = Clamp(float(now - startMs) / float(expectMs), 0.0f, 0.97f);   // never "done" until the game says so
            if (target > shown) {
                // frame-time independent easing: same feel at 30 or 240 fps
                const float a = g_cfg.smooth ? 1.0f - std::exp(-float(dtMs) / 40.0f) : 1.0f;
                shown += (target - shown) * a;
            }
        } else if (on) {
            const uint32_t took = now - startMs;
            // finished normally = still alive, same weapon still selected, and it took a plausible time
            const bool finished = alive && r.curType == type && took > 150 && took < 10000;
            if (finished) {
                const uint32_t old = learned[type];   // average with the previous run so one hitch doesn't skew it
                if (!old) learned[type] = took;
                else if (took * 10 > old * 6 && took < old * 2) learned[type] = (old + took) / 2;
            }
            finishedNormally = finished;
            on = false; shown = 0.0f; target = 0.0f;
        }
    }
};

// ---- geometry --------------------------------------------------------------------------------------------
struct Vtx { float x, y, z, rhw; DWORD c; };
constexpr float kTau = 6.2831853f, kTop = -1.5707963f;
constexpr int kMaxSeg = 128, kMaxCap = 48;

DWORD WithAlpha(DWORD rgb, float a) {
    const DWORD v = static_cast<DWORD>(Clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f);
    return (v << 24) | (rgb & 0xFFFFFF);
}
DWORD Mix(DWORD a, DWORD b, float t) {
    auto ch = [&](int sh) { return static_cast<DWORD>(((a >> sh) & 255) + (((int)((b >> sh) & 255) - (int)((a >> sh) & 255)) * t)); };
    return (ch(16) << 16) | (ch(8) << 8) | ch(0);
}

// Unit-circle lookup tables. Rebuilt only when the segment count changes (resolution / size change), so the
// render loop does no trigonometry except for the single end point of the progress arc.
struct Tables {
    int   segs = 0, capN = 0;
    float step = 0.0f;
    float c[kMaxSeg + 1] = {}, s[kMaxSeg + 1] = {};   // angle kTop + i*step, i = 0..segs (clockwise from 12 o'clock)
    float cc[kMaxCap] = {}, cs[kMaxCap] = {};         // rim of the round end caps
    void Build(int nSeg, int nCap) {
        segs = nSeg; capN = nCap; step = kTau / nSeg;
        for (int i = 0; i <= nSeg; ++i) { const float a = kTop + step * i; c[i] = std::cos(a); s[i] = std::sin(a); }
        for (int i = 0; i < nCap; ++i)  { const float a = kTau * i / nCap;  cc[i] = std::cos(a); cs[i] = std::sin(a); }
    }
};
Tables g_tab;

// One indexed triangle list for the whole ring (track, borders, fill, caps) => a single draw call.
// The buffers are reused every frame (clear() keeps the capacity), so nothing is allocated in the render loop.
struct Mesh {
    std::vector<Vtx>      v;
    std::vector<uint16_t> idx;
    float cx = 0, cy = 0;

    void Clear() { v.clear(); idx.clear(); }

    // Arc from 12 o'clock, clockwise, `sweep` radians, between radii rIn..rOut.
    // `aa` = width (px) of the anti-aliasing ramp. The ramp is centred on each rim, so the ring keeps its size.
    // colour(t) gives RGB at fraction t (0..1) of the full circle; alpha is applied here.
    template <typename F>
    void Arc(float sweep, float rIn, float rOut, float aa, float alpha, F colour) {
        if (sweep <= 0.0f || rOut <= rIn) return;
        const bool  full = sweep >= kTau - 1e-4f;
        const float h = std::min(aa * 0.5f, (rOut - rIn) * 0.5f);
        const float rad[4] = { rIn - h, rIn + h, rOut - h, rOut + h };    // ramp, solid, ramp
        const float al[4]  = { 0.0f, 1.0f, 1.0f, 0.0f };

        const int   n   = full ? g_tab.segs : std::min(g_tab.segs, static_cast<int>(sweep / g_tab.step));
        const float rem = full ? 0.0f : sweep - n * g_tab.step;
        const int   pts = n + 1 + (rem > 1e-4f ? 1 : 0);
        const uint16_t base = static_cast<uint16_t>(v.size());

        for (int i = 0; i < pts; ++i) {   // four vertices (one per radial level) per angular sample
            float co, si, t;
            if (i <= n) { co = g_tab.c[i]; si = g_tab.s[i]; t = i * g_tab.step / kTau; }
            else        { const float a = kTop + sweep; co = std::cos(a); si = std::sin(a); t = sweep / kTau; }
            const DWORD rgb = colour(t);
            for (int l = 0; l < 4; ++l) v.push_back(Vtx{ cx + co * rad[l], cy + si * rad[l], 0, 1, WithAlpha(rgb, alpha * al[l]) });
        }
        for (int i = 0; i + 1 < pts; ++i)
            for (int b = 0; b < 3; ++b) {
                if (rad[b + 1] - rad[b] <= 1e-4f) continue;
                const uint16_t a = static_cast<uint16_t>(base + i * 4 + b), c = static_cast<uint16_t>(a + 4);
                idx.insert(idx.end(), { a, uint16_t(a + 1), uint16_t(c + 1), a, uint16_t(c + 1), c });
            }
    }

    // Filled disc with a feathered rim (used for the round caps of the progress arc).
    void Disc(float x, float y, float r, float aa, DWORD rgb, float alpha) {
        const float h = std::min(aa * 0.5f, r * 0.5f), rin = r - h, rout = r + h;
        const int   n = g_tab.capN;
        const uint16_t base = static_cast<uint16_t>(v.size());
        v.push_back(Vtx{ x, y, 0, 1, WithAlpha(rgb, alpha) });
        for (int i = 0; i < n; ++i) {
            v.push_back(Vtx{ x + g_tab.cc[i] * rin,  y + g_tab.cs[i] * rin,  0, 1, WithAlpha(rgb, alpha) });
            v.push_back(Vtx{ x + g_tab.cc[i] * rout, y + g_tab.cs[i] * rout, 0, 1, WithAlpha(rgb, 0.0f) });
        }
        for (int i = 0; i < n; ++i) {
            const int j = (i + 1) % n;
            const uint16_t ii = static_cast<uint16_t>(base + 1 + 2 * i), oi = static_cast<uint16_t>(ii + 1);
            const uint16_t ij = static_cast<uint16_t>(base + 1 + 2 * j), oj = static_cast<uint16_t>(ij + 1);
            idx.insert(idx.end(), { base, ii, ij,  ii, oi, oj,  ii, oj, ij });
        }
    }
};
Mesh g_mesh;

// Where to centre the ring: the aim crosshair in the aim camera modes, otherwise the screen centre.
// Every read is checked, so wrong data just means "screen centre".
void Centre(const D3DVIEWPORT9& vp, float& x, float& y) {
    x = vp.Width * 0.5f; y = vp.Height * 0.5f;
    uint8_t cam = 0; uint16_t mode = 0; float fx = 0, fy = 0;
    if (!Peek(game::kActiveCamIdx, cam) || cam >= 3) return;
    if (!Peek(game::kCamArray + cam * game::kCamStride + game::kCamMode, mode)) return;
    if (mode != 53 && mode != 55 && mode != 65) return;
    if (!Peek(game::kCrosshairX, fx) || !Peek(game::kCrosshairY, fy)) return;
    if (fx > 0.05f && fx < 0.95f && fy > 0.05f && fy < 0.95f) { x = vp.Width * fx; y = vp.Height * fy; }
}

// ---- D3D state: set what we need, put back what the game had -------------------------------------------------
// Saving the ~20 states we touch is much cheaper than creating a full state block every frame.
// If a device refuses the Get* calls (pure device) we fall back to a state block.
const D3DRENDERSTATETYPE kRS[]   = { D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_CULLMODE, D3DRS_LIGHTING, D3DRS_ALPHATESTENABLE,
                                     D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_BLENDOP, D3DRS_FOGENABLE,
                                     D3DRS_STENCILENABLE, D3DRS_SCISSORTESTENABLE, D3DRS_COLORWRITEENABLE, D3DRS_SRGBWRITEENABLE,
                                     D3DRS_SEPARATEALPHABLENDENABLE,
                                     D3DRS_SHADEMODE, D3DRS_FILLMODE, D3DRS_DITHERENABLE, D3DRS_SPECULARENABLE };
const DWORD kRSval[]             = { FALSE, FALSE, D3DCULL_NONE, FALSE, FALSE,
                                     TRUE, D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, D3DBLENDOP_ADD, FALSE,
                                     FALSE, FALSE, 0xF, FALSE,
                                     FALSE,
                                     // The game can leave flat shading / dither on. Flat shading gives every triangle ONE vertex alpha,
                                     // which kills the soft anti-aliasing ramp on every edge (hard, stair-stepped ring). Force smooth.
                                     D3DSHADE_GOURAUD, D3DFILL_SOLID, FALSE, FALSE };
constexpr int kNumRS = sizeof(kRS) / sizeof(kRS[0]);

struct StageState { DWORD stage; D3DTEXTURESTAGESTATETYPE type; DWORD value; };
const StageState kTS[] = { { 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1 }, { 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE },
                           { 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1 }, { 0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE },
                           { 1, D3DTSS_COLOROP, D3DTOP_DISABLE } };
constexpr int kNumTS = sizeof(kTS) / sizeof(kTS[0]);

struct Saved {
    DWORD rs[kNumRS] = {}, ts[kNumTS] = {}, fvf = 0;
    IDirect3DBaseTexture9* tex = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DVertexDeclaration9* decl = nullptr;
    IDirect3DVertexBuffer9* vb = nullptr; UINT vbOff = 0, vbStride = 0;
    IDirect3DIndexBuffer9* ib = nullptr;

    bool Capture(IDirect3DDevice9* d) {
        for (int i = 0; i < kNumRS; ++i) if (FAILED(d->GetRenderState(kRS[i], &rs[i]))) return false;
        for (int i = 0; i < kNumTS; ++i) if (FAILED(d->GetTextureStageState(kTS[i].stage, kTS[i].type, &ts[i]))) return false;
        d->GetTexture(0, &tex); d->GetPixelShader(&ps); d->GetVertexShader(&vs);
        d->GetVertexDeclaration(&decl); d->GetFVF(&fvf);
        d->GetStreamSource(0, &vb, &vbOff, &vbStride); d->GetIndices(&ib);
        return true;
    }
    void Restore(IDirect3DDevice9* d) {
        for (int i = 0; i < kNumRS; ++i) d->SetRenderState(kRS[i], rs[i]);
        for (int i = 0; i < kNumTS; ++i) d->SetTextureStageState(kTS[i].stage, kTS[i].type, ts[i]);
        d->SetTexture(0, tex); d->SetPixelShader(ps); d->SetVertexShader(vs);
        if (decl) d->SetVertexDeclaration(decl); else d->SetFVF(fvf);
        d->SetStreamSource(0, vb, vbOff, vbStride); d->SetIndices(ib);
        if (tex) tex->Release();
        if (ps) ps->Release();
        if (vs) vs->Release();
        if (decl) decl->Release();
        if (vb) vb->Release();
        if (ib) ib->Release();
    }
};

void Submit(IDirect3DDevice9* dev, const Mesh& m) {
    if (m.idx.empty()) return;
    Saved sv;
    IDirect3DStateBlock9* sb = nullptr;
    if (!sv.Capture(dev)) {
        if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) return;
        sb->Capture();
    }
    for (int i = 0; i < kNumRS; ++i) dev->SetRenderState(kRS[i], kRSval[i]);
    for (int i = 0; i < kNumTS; ++i) dev->SetTextureStageState(kTS[i].stage, kTS[i].type, kTS[i].value);
    dev->SetTexture(0, nullptr);
    dev->SetPixelShader(nullptr);
    dev->SetVertexShader(nullptr);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    dev->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, static_cast<UINT>(m.v.size()), static_cast<UINT>(m.idx.size() / 3),
                                m.idx.data(), D3DFMT_INDEX16, m.v.data(), sizeof(Vtx));
    if (sb) { sb->Apply(); sb->Release(); }
    else    sv.Restore(dev);
}

// ---- state ----------------------------------------------------------------------------------------------
Tracker  g_track;
float    g_fade = 0.0f;        // 0..1 visibility, eased so the ring fades in/out instead of popping
float    g_lastShown = 0.0f;   // progress kept for the fade-out
uint32_t g_lastReal = 0;

void LogWeaponOnce(uintptr_t ped, const Reload& r) {
    static int lastKey = -1, lines = 0;
    uint8_t slot = 0; int32_t type = 0, state = 0, clip = 0, total = 0;
    if (!Peek(ped + game::kPedSlot, slot) || slot >= game::kWeaponSlots) return;
    const uintptr_t w = ped + game::kPedWeapons + slot * game::kWeaponStride;
    if (!Peek(w + game::kWepType, type) || !Peek(w + game::kWepState, state) ||
        !Peek(w + game::kWepClip, clip) || !Peek(w + game::kWepTotal, total)) return;
    const int key = (type << 8) | (state >= 2 ? state : 0xFF);   // only weapon changes and non-idle states
    if (key == lastKey || lines >= 40) return;
    lastKey = key; ++lines;
    Logf("reload ring: slot %u weapon %d state %d clip %d total %d mag-size %d -> %s", slot, type, state, clip, total,
         (type > 0 && type < game::kMaxWeaponType) ? MagazineSize(type) : -1, r.active ? "RELOADING" : "idle");
}

}  // namespace

void SetLog(void (*log)(const char* line)) { g_log = log; }
void SetTest(bool on) { g_test = on; }

void LoadConfig(const char* ini) {
    Config c;
    c.scale       = ReadFloat(ini, "Scale", c.scale, 0.25f, 8.0f);
    c.radius      = ReadFloat(ini, "Radius", c.radius, 3.0f, 80.0f);
    c.thickness   = ReadFloat(ini, "Thickness", c.thickness, 0.5f, 20.0f);
    c.border      = ReadFloat(ini, "Outline", c.border, 0.0f, 6.0f);
    c.opacity     = ReadFloat(ini, "Opacity", 100.0f, 5.0f, 100.0f) / 100.0f;
    c.fillStart   = ReadHex(ini, "FillColor", c.fillStart);
    c.fillEnd     = ReadHex(ini, "FillColorEnd", c.fillStart);   // same as start unless set
    c.track       = ReadHex(ini, "TrackColor", c.track);
    c.trackAlpha  = ReadFloat(ini, "TrackOpacity", 100.0f, 0.0f, 100.0f) / 100.0f;
    c.borderCol   = ReadHex(ini, "BorderColor", c.borderCol);
    c.borderAlpha = ReadFloat(ini, "BorderOpacity", 100.0f, 0.0f, 100.0f) / 100.0f;
    c.smooth      = GetPrivateProfileIntA("reloadring", "Smooth", 1, ini) != 0;
    c.fade        = GetPrivateProfileIntA("reloadring", "Fade", 1, ini) != 0;
    c.softness    = ReadFloat(ini, "EdgeSoftness", c.softness, 0.0f, 2.0f);
    g_cfg = c;
}

void Draw(IDirect3DDevice9* dev) {
    if (!dev) return;
    const uint32_t gameNow = CTimer::m_snTimeInMilliseconds;
    const uint32_t real = RealMs();
    const float dt = Clamp((real - g_lastReal) * 0.001f, 0.0f, 0.1f);   // seconds since the last frame
    g_lastReal = real;

    Reload r;
    float shown = 0.0f;

    if (g_test) {   // looping fake reload, no game reads
        const uint32_t t = GetTickCount() % 3200;
        r.active = t < 2600;
        shown = r.active ? static_cast<float>(t) / 2600.0f : 0.0f;
    } else {
        uintptr_t ped = 0;
        static bool noPedLogged = false;
        if (!ReadLocal(ped, r)) {
            g_fade = 0.0f;
            if (!noPedLogged) { noPedLogged = true; Logf("reload ring: no local ped yet"); }
            return;
        }
        LogWeaponOnce(ped, r);
        float hp = 0;
        const bool alive = Peek(ped + game::kPedHealth, hp) && hp > 0.0f;
        g_track.Update(r, gameNow, real, alive);
        shown = g_track.shown;
        if (g_track.finishedNormally) g_lastShown = 1.0f;   // fade out as a full ring
    }

    // visibility: ease in quickly, out a little slower; reset cleanly on finish or cancel
    const float fadeTarget = r.active ? 1.0f : 0.0f;
    if (r.active) g_lastShown = shown;
    g_fade = g_cfg.fade ? g_fade + (fadeTarget - g_fade) * (1.0f - std::exp(-dt * (r.active ? 40.0f : 22.0f))) : fadeTarget;
    if (!r.active && g_fade < 0.02f) { g_fade = 0.0f; return; }
    const float progress = Clamp(r.active ? shown : g_lastShown, 0.0f, 1.0f);

    D3DVIEWPORT9 vp{};
    if (FAILED(dev->GetViewport(&vp)) || !vp.Width || !vp.Height) return;

    // ---- size (everything scales with screen height, tuned at 1080p) ----
    const float res = vp.Height / 1080.0f, px = res < 1.0f ? 1.0f : res;
    const float k = g_cfg.scale;
    const float rIn   = g_cfg.radius * res * k;
    const float thick = std::max(1.0f, g_cfg.thickness * res * k);
    const float bw    = g_cfg.border > 0.0f ? std::max(1.0f, g_cfg.border * res * k) : 0.0f;
    const float rOut  = rIn + thick, rMid = rIn + thick * 0.5f;
    const float aa    = g_cfg.softness * px;

    // segment count scales with the ring size: 64..128 per full circle (~1.3 px chords)
    const int segs = std::min(kMaxSeg, std::max(64, static_cast<int>(std::ceil(kTau * (rOut + bw) / 1.3f))));
    const int capN = std::min(kMaxCap, std::max(16, static_cast<int>(std::ceil(kTau * thick * 0.5f))));
    if (g_tab.segs != segs || g_tab.capN != capN) g_tab.Build(segs, capN);

    Mesh& m = g_mesh;
    if (m.v.capacity() == 0) { m.v.reserve(2048); m.idx.reserve(12288); }
    m.Clear();
    Centre(vp, m.cx, m.cy);

    const float a = g_cfg.opacity * g_fade;
    // 1) translucent dark track
    m.Arc(kTau, rIn, rOut, aa, a * g_cfg.trackAlpha, [](float) { return g_cfg.track; });
    // 2) hairline border just outside both rims (keeps the track readable on bright and dark backgrounds)
    if (bw > 0.0f && g_cfg.borderAlpha > 0.0f) {
        m.Arc(kTau, rOut, rOut + bw, aa, a * g_cfg.borderAlpha, [](float) { return g_cfg.borderCol; });
        m.Arc(kTau, rIn - bw, rIn, aa, a * g_cfg.borderAlpha, [](float) { return g_cfg.borderCol; });
    }
    // 3) progress arc with round caps (cap centres travel along the ring's centre line)
    if (progress > 0.0f) {
        const float sweep = kTau * progress;
        auto col = [](float t) { return Mix(g_cfg.fillStart, g_cfg.fillEnd, Clamp(t, 0.0f, 1.0f)); };
        m.Arc(sweep, rIn, rOut, aa, a, col);
        if (sweep < kTau - 1e-3f) {
            const float ang = kTop + sweep;
            m.Disc(m.cx, m.cy - rMid, thick * 0.5f, aa, col(0.0f), a);                                        // start cap at 12 o'clock
            m.Disc(m.cx + std::cos(ang) * rMid, m.cy + std::sin(ang) * rMid, thick * 0.5f, aa, col(progress), a);   // end cap
        }
    }
    Submit(dev, m);
}

}  // namespace reloadring
