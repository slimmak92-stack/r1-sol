// Reload ring - own implementation (GTA SA 1.0 US memory layout, no plugin-sdk).
//
// Design:
//   * Progress is a time estimate: reload length is learned per weapon (moving average of what we measured),
//     seeded from the weapon's own timer. The ring never completes before the game says the reload is over;
//     it is eased toward the estimate so it moves smoothly instead of stepping.
//   * The ring is one triangle strip per layer (outline, track, fill) with a 1 px feathered rim for
//     anti-aliasing; the fill can blend between two colours around the circle.
//   * On a finished reload the ring pops outward and fades (FlashColor). A cancelled reload (weapon switch,
//     death) just disappears.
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
    float radius = 15.0f, thickness = 4.2f, outline = 1.4f;   // px at 1080p
    float opacity = 1.0f;
    DWORD fillStart = 0xFFFFFF, fillEnd = 0xFFFFFF, track = 0x464646, flashColor = 0xFFFFFF;
    bool  centerDot = true, flash = true, smooth = true;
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

    // returns true on the frame a reload just finished normally
    bool Update(const Reload& r, uint32_t now, bool alive) {
        const uint32_t dtMs = lastFrameMs && now > lastFrameMs ? now - lastFrameMs : 16;
        lastFrameMs = now;
        bool finished = false;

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
                const float a = g_cfg.smooth ? Clamp(dtMs * 0.014f, 0.0f, 1.0f) : 1.0f;
                shown += (target - shown) * a;
            }
        } else if (on) {
            const uint32_t took = now - startMs;
            // finished normally = still alive, same weapon still selected, and it took a plausible time
            finished = alive && r.curType == type && took > 150 && took < 10000;
            if (finished) {
                // learn: average with the previous measurement so one hitch doesn't skew it; ignore outliers
                const uint32_t old = learned[type];
                if (!old) learned[type] = took;
                else if (took * 10 > old * 6 && took < old * 2) learned[type] = (old + took) / 2;
            }
            on = false; shown = 0.0f; target = 0.0f;
        }
        return finished;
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

    void Quad(float a0, float a1, float rA, float rB, DWORD cA0, DWORD cB0, DWORD cA1, DWORD cB1) {
        const float c0 = std::cos(a0), s0 = std::sin(a0), c1 = std::cos(a1), s1 = std::sin(a1);
        const Vtx p0{cx + c0 * rA, cy + s0 * rA, 0, 1, cA0}, q0{cx + c0 * rB, cy + s0 * rB, 0, 1, cB0};
        const Vtx p1{cx + c1 * rA, cy + s1 * rA, 0, 1, cA1}, q1{cx + c1 * rB, cy + s1 * rB, 0, 1, cB1};
        v.insert(v.end(), { p0, q0, q1, p0, q1, p1 });
    }

    // Arc from angle a0 over `sweep` radians, between radii rIn..rOut, with feathered rims.
    // colour(t) gives the RGB at fraction t (0..1) of the FULL circle; alpha is applied here.
    template <typename F>
    void Arc(float a0, float sweep, float rIn, float rOut, float feather, float alpha, F colour) {
        if (sweep <= 0.0f) return;
        const int segs = std::max(2, static_cast<int>(std::ceil(sweep * rOut / 3.0f)));   // ~3 px chords
        for (int i = 0; i < segs; ++i) {
            const float s0 = sweep * i / segs, s1 = sweep * (i + 1) / segs;
            const DWORD k0 = colour(s0 / kTau), k1 = colour(s1 / kTau);
            const DWORD in0 = WithAlpha(k0, alpha), in1 = WithAlpha(k1, alpha);
            const DWORD cl0 = WithAlpha(k0, 0.0f), cl1 = WithAlpha(k1, 0.0f);
            Quad(a0 + s0, a0 + s1, rIn, rOut, in0, in0, in1, in1);
            if (feather > 0.0f) {
                Quad(a0 + s0, a0 + s1, rIn - feather, rIn, cl0, in0, cl1, in1);
                Quad(a0 + s0, a0 + s1, rOut, rOut + feather, in0, cl0, in1, cl1);
            }
        }
    }

    void Disc(float r, float feather, DWORD rgb, float alpha) {
        constexpr int kSeg = 28;
        const DWORD c = WithAlpha(rgb, alpha), clear = WithAlpha(rgb, 0.0f);
        for (int i = 0; i < kSeg; ++i) {
            const float a0 = kTau * i / kSeg, a1 = kTau * (i + 1) / kSeg;
            v.push_back({cx, cy, 0, 1, c});
            v.push_back({cx + std::cos(a0) * r, cy + std::sin(a0) * r, 0, 1, c});
            v.push_back({cx + std::cos(a1) * r, cy + std::sin(a1) * r, 0, 1, c});
            if (feather > 0.0f) Quad(a0, a1, r, r + feather, c, clear, c, clear);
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
uint32_t g_flashStart = 0;
constexpr uint32_t kFlashMs = 260;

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
    c.radius     = ReadFloat(ini, "Radius", c.radius, 6.0f, 80.0f);
    c.thickness  = ReadFloat(ini, "Thickness", c.thickness, 1.0f, 20.0f);
    c.outline    = ReadFloat(ini, "Outline", c.outline, 0.0f, 6.0f);
    c.opacity    = ReadFloat(ini, "Opacity", 100.0f, 5.0f, 100.0f) / 100.0f;
    c.fillStart  = ReadHex(ini, "FillColor", c.fillStart);
    c.fillEnd    = ReadHex(ini, "FillColorEnd", c.fillStart);   // same as start unless set
    c.track      = ReadHex(ini, "TrackColor", c.track);
    c.flashColor = ReadHex(ini, "FlashColor", c.flashColor);
    c.centerDot  = GetPrivateProfileIntA("reloadring", "CenterDot", 1, ini) != 0;
    c.flash      = GetPrivateProfileIntA("reloadring", "Flash", 1, ini) != 0;
    c.smooth     = GetPrivateProfileIntA("reloadring", "Smooth", 1, ini) != 0;
    g_cfg = c;
}

void Draw(IDirect3DDevice9* dev) {
    if (!dev) return;
    const uint32_t now = CTimer::m_snTimeInMilliseconds;

    Reload r;
    float shown = 0.0f;
    bool finished = false;

    if (g_test) {   // looping fake reload, no game reads
        const uint32_t t = GetTickCount() % 3200;
        r.active = t < 2600;
        shown = r.active ? static_cast<float>(t) / 2600.0f : 0.0f;
        static bool wasOn = false;
        finished = wasOn && !r.active;
        wasOn = r.active;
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
        finished = g_track.Update(r, now, alive);
        shown = g_track.shown;
    }

    if (finished && g_cfg.flash) g_flashStart = now;
    const bool flashing = g_cfg.flash && g_flashStart && now - g_flashStart < kFlashMs;
    if (!r.active && !flashing) return;

    D3DVIEWPORT9 vp{};
    if (FAILED(dev->GetViewport(&vp)) || !vp.Width || !vp.Height) return;

    const float scale = vp.Height / 1080.0f, px = scale < 1.0f ? 1.0f : scale;
    const float rIn = g_cfg.radius * scale, rOut = rIn + g_cfg.thickness * px;
    const float edge = g_cfg.outline * px, feather = 1.0f * px;

    Mesh m;
    Centre(vp, m.cx, m.cy);
    m.v.reserve(4096);

    if (r.active) {
        const float a = g_cfg.opacity;
        // black outline, dark track, then the coloured fill
        if (edge > 0.0f) m.Arc(kTop, kTau, rIn - edge, rOut + edge, feather, a, [](float) { return DWORD(0x000000); });
        m.Arc(kTop, kTau, rIn, rOut, 0.0f, a, [](float) { return g_cfg.track; });
        m.Arc(kTop, kTau * Clamp(shown, 0.0f, 1.0f), rIn, rOut, 0.0f, a,
              [](float t) { return Mix(g_cfg.fillStart, g_cfg.fillEnd, Clamp(t, 0.0f, 1.0f)); });
        if (g_cfg.centerDot) {
            m.Disc(3.2f * px, feather, 0x000000, a);
            m.Disc(1.8f * px, 0.0f, g_cfg.fillStart, a);
        }
    } else {
        // completion pop: ring grows a little and fades out
        const float t = Clamp(float(now - g_flashStart) / kFlashMs, 0.0f, 1.0f);
        const float grow = 7.0f * px * (1.0f - (1.0f - t) * (1.0f - t));
        const float alpha = g_cfg.opacity * (1.0f - t);
        m.Arc(kTop, kTau, rIn + grow, rOut + grow, feather, alpha, [](float) { return g_cfg.flashColor; });
    }
    Submit(dev, m.v);
}

}  // namespace reloadring
