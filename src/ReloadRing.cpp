// Reload ring - own implementation (GTA SA 1.0 US memory layout, no plugin-sdk).
//
// Design:
//   * Progress is a time estimate: reload length is learned per weapon (moving average of what we measured),
//     seeded from the weapon's own timer. The ring never completes before the game says the reload is over;
//     it is eased toward the estimate so it moves smoothly instead of stepping.
//   * The ring is built from three layers (outline, track, fill). Every edge - rims and the two ends of the
//     fill arc - gets a narrow anti-aliasing ramp centred on the edge, so it stays smooth without MSAA.
//   * Small-ring quality: fine ~1.2 px tessellation, whole-pixel thickness, 1 px coverage ramp on every edge.
//   * Crispness: sizes are snapped to whole pixels and the ring is placed so its edges fall on pixel boundaries
//     at the four compass points (D3D9 pixel centres sit on integer coordinates, so the centre is an integer
//     and the radii are n + 0.5). EdgeSoftness sets the width of the AA ramp (0 = hard edges).
//   * When a reload ends the ring simply disappears (no finishing effect).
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
    float radius = 14.0f, thickness = 3.0f, outline = 1.0f;   // px at 1080p, before Scale
    float scale = 1.0f;                                       // overall size multiplier (1 = ~36 px across at 1080p, 2 = ~72 px)
    float opacity = 1.0f;
    DWORD fillStart = 0xFFFFFF, fillEnd = 0xFFFFFF, track = 0x464646;
    float softness = 1.25f;  // AA ramp width in px (0 = hard, ~1.25 = clean on diagonals)
    bool  snap = false;      // snap size and position to the pixel grid (crisper axis edges, but uneven ring weight)
    bool  smooth = true;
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
struct Tracker {
    bool     on = false;
    int      type = 0;
    uint32_t startMs = 0, expectMs = 0;
    float    shown = 0.0f, target = 0.0f;
    uint32_t lastFrameMs = 0;
    uint32_t learned[game::kMaxWeaponType] = {};   // measured full reload length per weapon (ms)

    // Advances the progress model and learns the reload length when a reload finishes normally.
    void Update(const Reload& r, uint32_t now, bool alive) {
        const uint32_t dtMs = lastFrameMs && now > lastFrameMs ? now - lastFrameMs : 16;
        lastFrameMs = now;

        if (r.active) {
            if (!on || r.type != type) {
                on = true; type = r.type; startMs = now; shown = 0.0f;
                uint32_t timer = 0;
                uint32_t guess = 1500;
                if (Peek(r.weapon + game::kWepTimer, timer) && timer > now && timer - now < 8000) guess = timer - now;
                expectMs = learned[type] ? learned[type] : guess;
                expectMs = std::min<uint32_t>(std::max<uint32_t>(expectMs, 300), 8000);
            }
            const float f = float(now - startMs) / float(expectMs);
            target = Clamp(f, 0.0f, 0.97f);   // never "done" until the game says so
            if (target > shown) {
                const float a = g_cfg.smooth ? 1.0f - std::exp(-float(dtMs) / 45.0f) : 1.0f;   // frame-rate independent
                shown += (target - shown) * a;
            }
        } else if (on) {
            const uint32_t took = now - startMs;
            // finished normally = still alive, same weapon still selected, and it took a plausible time
            const bool finished = alive && r.curType == type && took > 150 && took < 10000;
            if (finished) {
                // learn: average with the previous measurement so one hitch doesn't skew it; ignore outliers
                const uint32_t old = learned[type];
                if (!old) learned[type] = took;
                else if (took * 10 > old * 6 && took < old * 2) learned[type] = (old + took) / 2;
            }
            on = false; shown = 0.0f; target = 0.0f;
        }
    }
};

// ---- geometry --------------------------------------------------------------------------------------------
struct Vtx { float x, y, z, rhw; DWORD c; };
constexpr float kTau = 6.2831853f, kTop = -1.5707963f;

DWORD WithAlpha(DWORD rgb, float a) {
    const DWORD v = static_cast<DWORD>(Clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f);
    return (v << 24) | (rgb & 0xFFFFFF);
}
DWORD Mix(DWORD a, DWORD b, float t) {
    auto ch = [&](int sh) { return static_cast<DWORD>(((a >> sh) & 255) + (((int)((b >> sh) & 255) - (int)((a >> sh) & 255)) * t)); };
    return (ch(16) << 16) | (ch(8) << 8) | ch(0);
}

struct Mesh {
    std::vector<Vtx> v;
    float cx = 0, cy = 0;

    // One band of the arc between two angles: radii r0..r1, with a per-vertex alpha at each of the four corners.
    void Band(float a0, float a1, float r0, float r1, DWORD c00, DWORD c01, DWORD c10, DWORD c11) {
        const float co0 = std::cos(a0), si0 = std::sin(a0), co1 = std::cos(a1), si1 = std::sin(a1);
        const Vtx p00{cx + co0 * r0, cy + si0 * r0, 0, 1, c00}, p01{cx + co0 * r1, cy + si0 * r1, 0, 1, c01};
        const Vtx p10{cx + co1 * r0, cy + si1 * r0, 0, 1, c10}, p11{cx + co1 * r1, cy + si1 * r1, 0, 1, c11};
        v.insert(v.end(), { p00, p01, p11, p00, p11, p10 });
    }

    // Arc from angle a0 over `sweep` radians between radii rIn..rOut. `aa` is the width (px) of the
    // anti-aliasing ramp; it is centred on every edge, so the arc keeps its configured size.
    // colour(t) gives the RGB at fraction t (0..1) of the FULL circle; alpha is applied here.
    template <typename F>
    void Arc(float a0, float sweep, float rIn, float rOut, float aa, float alpha, F colour) {
        if (sweep <= 0.0f) return;
        const bool full = sweep >= kTau - 1e-3f;
        const float h = std::min(aa * 0.5f, (rOut - rIn) * 0.5f);              // half ramp, radial
        const float rMid = 0.5f * (rIn + rOut);
        const float dh = full ? 0.0f : std::min(aa * 0.5f / rMid, sweep * 0.25f);  // half ramp, angular (the two ends)

        // angular samples: (angle, alpha multiplier, colour position)
        struct S { float ang, mul, t; };
        std::vector<S> smp;
        const int segs = std::max(8, static_cast<int>(std::ceil(sweep * rOut / 1.2f)));   // ~1.2 px chords: no visible facets
        if (!full) smp.push_back({ a0 - dh, 0.0f, 0.0f });
        for (int i = 0; i <= segs; ++i) {
            float ang = a0 + sweep * i / segs;
            if (!full && i == 0)    ang = a0 + dh;
            if (!full && i == segs) ang = a0 + sweep - dh;
            smp.push_back({ ang, 1.0f, sweep * i / segs / kTau });
        }
        if (!full) smp.push_back({ a0 + sweep + dh, 0.0f, sweep / kTau });

        const float rad[4]  = { rIn - h, rIn + h, rOut - h, rOut + h };
        const float band[4] = { 0.0f, 1.0f, 1.0f, 0.0f };
        for (size_t i = 0; i + 1 < smp.size(); ++i) {
            const S& p = smp[i]; const S& q = smp[i + 1];
            const DWORD kp = colour(p.t), kq = colour(q.t);
            for (int b = 0; b < 3; ++b) {
                if (rad[b + 1] - rad[b] <= 0.0f) continue;
                v.reserve(v.size() + 6);
                Band(p.ang, q.ang, rad[b], rad[b + 1],
                     WithAlpha(kp, alpha * band[b] * p.mul),     WithAlpha(kp, alpha * band[b + 1] * p.mul),
                     WithAlpha(kq, alpha * band[b] * q.mul),     WithAlpha(kq, alpha * band[b + 1] * q.mul));
            }
        }
    }
};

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

void Submit(IDirect3DDevice9* dev, const std::vector<Vtx>& verts) {
    if (verts.empty()) return;
    IDirect3DStateBlock9* sb = nullptr;
    if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) return;
    sb->Capture();
    dev->SetTexture(0, nullptr);
    dev->SetPixelShader(nullptr);
    dev->SetVertexShader(nullptr);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(verts.size() / 3), verts.data(), sizeof(Vtx));
    sb->Apply();
    sb->Release();
}

// ---- state ----------------------------------------------------------------------------------------------
Tracker  g_track;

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
    c.scale      = ReadFloat(ini, "Scale", c.scale, 0.25f, 8.0f);
    c.radius     = ReadFloat(ini, "Radius", c.radius, 3.0f, 80.0f);
    c.thickness  = ReadFloat(ini, "Thickness", c.thickness, 0.5f, 20.0f);
    c.outline    = ReadFloat(ini, "Outline", c.outline, 0.0f, 6.0f);
    c.opacity    = ReadFloat(ini, "Opacity", 100.0f, 5.0f, 100.0f) / 100.0f;
    c.fillStart  = ReadHex(ini, "FillColor", c.fillStart);
    c.fillEnd    = ReadHex(ini, "FillColorEnd", c.fillStart);   // same as start unless set
    c.track      = ReadHex(ini, "TrackColor", c.track);
    c.smooth     = GetPrivateProfileIntA("reloadring", "Smooth", 1, ini) != 0;
    c.softness   = ReadFloat(ini, "EdgeSoftness", c.softness, 0.0f, 2.0f);
    c.snap       = GetPrivateProfileIntA("reloadring", "PixelSnap", 0, ini) != 0;
    g_cfg = c;
}

void Draw(IDirect3DDevice9* dev) {
    if (!dev) return;
    const uint32_t now = CTimer::m_snTimeInMilliseconds;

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
            if (!noPedLogged) { noPedLogged = true; Logf("reload ring: no local ped yet"); }
            return;
        }
        LogWeaponOnce(ped, r);
        float hp = 0;
        const bool alive = Peek(ped + game::kPedHealth, hp) && hp > 0.0f;
        g_track.Update(r, now, alive);
        shown = g_track.shown;
    }
    if (!r.active) return;

    D3DVIEWPORT9 vp{};
    if (FAILED(dev->GetViewport(&vp)) || !vp.Width || !vp.Height) return;

    const float res = vp.Height / 1080.0f, px = res < 1.0f ? 1.0f : res;   // screen scale
    const float k = g_cfg.scale;
    float rIn = g_cfg.radius * res * k, thick = g_cfg.thickness * px * k, edge = g_cfg.outline * px * k;
    const float aa = g_cfg.softness * px;

    Mesh m;
    Centre(vp, m.cx, m.cy);
    if (g_cfg.snap) {
        // whole-pixel sizes; integer centre + radii of n + 0.5 puts the edges on pixel boundaries
        m.cx = std::floor(m.cx + 0.5f); m.cy = std::floor(m.cy + 0.5f);
        rIn = std::floor(rIn) + 0.5f;
        thick = std::max(1.0f, std::floor(thick + 0.5f));
        edge = edge > 0.0f ? std::max(1.0f, std::floor(edge + 0.5f)) : 0.0f;
    }
    const float rOut = rIn + thick;
    m.v.reserve(4096);

    const float a = g_cfg.opacity;
    // black outline, dark track, then the coloured fill; each layer anti-aliases its own edges
    // outline is a soft dark halo (feathered over ~2 px) so the ring reads on any background without a stair-stepped line
    if (edge > 0.0f) m.Arc(kTop, kTau, rIn - edge, rOut + edge, std::max(aa, 2.0f * px), a * 0.65f, [](float) { return DWORD(0x000000); });
    m.Arc(kTop, kTau, rIn, rOut, aa, a, [](float) { return g_cfg.track; });
    m.Arc(kTop, kTau * Clamp(shown, 0.0f, 1.0f), rIn, rOut, aa, a,
          [](float t) { return Mix(g_cfg.fillStart, g_cfg.fillEnd, Clamp(t, 0.0f, 1.0f)); });
    Submit(dev, m.v);
}

}  // namespace reloadring
