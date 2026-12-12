// Custom crosshair (GTA SA 1.0 US memory layout, no plugin-sdk).
//
// Styles: 0 = cross with a gap, 1 = dot, 2 = circle, 3 = cross + dot, 4 = T (no top arm).
// The gap can widen with movement speed and kick out for a moment when you fire ([crosshair] Dynamic).
// HideStock=1 (default) hides the stock 3rd-person crosshair with a signature-checked 6-byte patch (see Install()).
#include "Crosshair.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "gta_min.h"
#include "spike_abi.h"

namespace crosshair {
namespace {

namespace game {
// Camera mode: the stock CHud::DrawCrossHairs (0x58E020 in gta_sa.exe 1.0 US) reads the word at
// 0xB6F1A8 + activeCam * 0x238 and draws its aim crosshair for modes 53, 55 and 65 (7 is the sniper scope).
constexpr uintptr_t kActiveCamIdx = 0xB6F081, kCamArray = 0xB6F1A8;
constexpr uintptr_t kCrosshairX = 0xB6EC14, kCrosshairY = 0xB6EC10;
constexpr int kPedHealth = 0x540, kPedWeapons = 0x5A0, kPedSlot = 0x718, kPedMoveSpeed = 0x44;
constexpr int kWeaponStride = 0x1C, kWeaponSlots = 13, kWepType = 0x00, kWepState = 0x04;
constexpr int kCamStride = 0x238, kCamMode = 0x00;
// Stock crosshair skip: at 0x58E21E the game has `je 0x58E4A6` (0F 84 82 02 00 00), taken when no aim crosshair is wanted.
constexpr uintptr_t kStockSkipAt = 0x58E21E;
constexpr int kStateFiring = 1;
constexpr int kModeSniper = 7;                      // the scope has its own overlay
constexpr int kFirstGun = 22;                       // weapon types below this are fists / melee / thrown
}

struct Config {
    int   style = 0;
    int   mode = 0;                                 // 0 = only while aiming, 1 = always (screen centre when not aiming)
    float length = 7.0f, thickness = 2.0f, gap = 4.0f, outline = 1.0f, dotSize = 2.0f, radius = 9.0f;   // px at 1080p
    float opacity = 1.0f;
    float dynamic = 6.0f;                           // extra gap (px at 1080p) at sprint speed; 0 = fixed crosshair
    DWORD color = 0xFFFFFF, outlineColor = 0x000000, fireColor = 0xFF5050;
    bool  gunsOnly = true;                          // hide with fists / melee / thrown weapons (ignored once the stock crosshair is hidden)
    bool  hideStock = true;                         // patch the stock aim crosshair out (see Install)
};
Config g_cfg;
bool g_test = false;
bool g_stockHidden = false;
void (*g_log)(const char*) = nullptr;

float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
template <typename T> bool Peek(uintptr_t a, T& out) { return SafeRead(reinterpret_cast<const void*>(a), out); }

// Local player ped, found the way the game's own FindPlayerPed (0x56E210 in gta_sa.exe 1.0 US) does:
// CWorld::Players[PlayerInFocus].m_pPed -> [0xB7CD98 + [0xB7CD74] * 0x190].
bool LocalPed(uintptr_t& ped) {
    uint8_t idx = 0;
    if (!Peek(0xB7CD74, idx) || idx > 1) return false;
    return Peek(0xB7CD98 + static_cast<uintptr_t>(idx) * 0x190, ped) && ped;
}

DWORD ReadHex(const char* ini, const char* key, DWORD def) {
    char b[32] = {};
    GetPrivateProfileStringA("crosshair", key, "", b, sizeof b, ini);
    if (!b[0]) return def;
    const char* p = b[0] == '#' ? b + 1 : b;
    char* end = nullptr;
    const unsigned long v = std::strtoul(p, &end, 16);
    return (end && end != p) ? static_cast<DWORD>(v & 0xFFFFFF) : def;
}
float ReadFloat(const char* ini, const char* key, float def, float lo, float hi) {
    char b[32] = {};
    GetPrivateProfileStringA("crosshair", key, "", b, sizeof b, ini);
    return b[0] ? Clamp(static_cast<float>(std::atof(b)), lo, hi) : def;
}

// ---- geometry --------------------------------------------------------------------------------------------
struct Vtx { float x, y, z, rhw; DWORD c; };
constexpr float kTau = 6.2831853f;

DWORD Argb(DWORD rgb, float a) { return (static_cast<DWORD>(Clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f) << 24) | (rgb & 0xFFFFFF); }

struct Mesh {
    std::vector<Vtx> v;
    void Rect(float x0, float y0, float x1, float y1, DWORD c) {
        const Vtx a{x0, y0, 0, 1, c}, b{x1, y0, 0, 1, c}, d{x1, y1, 0, 1, c}, e{x0, y1, 0, 1, c};
        v.insert(v.end(), { a, b, d, a, d, e });
    }
    void Ring(float cx, float cy, float rIn, float rOut, float feather, DWORD rgb, float alpha) {
        const int segs = std::max(16, static_cast<int>(std::ceil(kTau * rOut / 3.0f)));
        const DWORD c = Argb(rgb, alpha), clear = Argb(rgb, 0.0f);
        auto pt = [&](float a, float r, DWORD col) { return Vtx{cx + std::cos(a) * r, cy + std::sin(a) * r, 0, 1, col}; };
        for (int i = 0; i < segs; ++i) {
            const float a0 = kTau * i / segs, a1 = kTau * (i + 1) / segs;
            v.insert(v.end(), { pt(a0, rIn, c), pt(a0, rOut, c), pt(a1, rOut, c), pt(a0, rIn, c), pt(a1, rOut, c), pt(a1, rIn, c) });
            if (feather > 0.0f) {
                v.insert(v.end(), { pt(a0, rOut, c), pt(a0, rOut + feather, clear), pt(a1, rOut + feather, clear),
                                    pt(a0, rOut, c), pt(a1, rOut + feather, clear), pt(a1, rOut, c) });
                v.insert(v.end(), { pt(a0, rIn - feather, clear), pt(a0, rIn, c), pt(a1, rIn, c),
                                    pt(a0, rIn - feather, clear), pt(a1, rIn, c), pt(a1, rIn - feather, clear) });
            }
        }
    }
    void Disc(float cx, float cy, float r, float feather, DWORD rgb, float alpha) {
        constexpr int kSeg = 24;
        const DWORD c = Argb(rgb, alpha), clear = Argb(rgb, 0.0f);
        for (int i = 0; i < kSeg; ++i) {
            const float a0 = kTau * i / kSeg, a1 = kTau * (i + 1) / kSeg;
            const Vtx p0{cx + std::cos(a0) * r, cy + std::sin(a0) * r, 0, 1, c}, p1{cx + std::cos(a1) * r, cy + std::sin(a1) * r, 0, 1, c};
            v.insert(v.end(), { Vtx{cx, cy, 0, 1, c}, p0, p1 });
            if (feather > 0.0f) {
                const Vtx q0{cx + std::cos(a0) * (r + feather), cy + std::sin(a0) * (r + feather), 0, 1, clear};
                const Vtx q1{cx + std::cos(a1) * (r + feather), cy + std::sin(a1) * (r + feather), 0, 1, clear};
                v.insert(v.end(), { p0, q0, q1, p0, q1, p1 });
            }
        }
    }
};

// Same idea as the reload ring: aim crosshair in the aim camera modes, otherwise screen centre.
// Returns false in sniper mode. `aiming` tells whether the aim crosshair position was used.
bool Centre(const D3DVIEWPORT9& vp, float& x, float& y, bool& aiming) {
    x = vp.Width * 0.5f; y = vp.Height * 0.5f; aiming = false;
    uint8_t cam = 0; uint16_t mode = 0; float fx = 0, fy = 0;
    if (!Peek(game::kActiveCamIdx, cam) || cam >= 3) return true;
    if (!Peek(game::kCamArray + cam * game::kCamStride + game::kCamMode, mode)) return true;
    if (mode == game::kModeSniper) return false;
    if (mode != 53 && mode != 55 && mode != 65) return true;
    aiming = true;
    if (Peek(game::kCrosshairX, fx) && Peek(game::kCrosshairY, fy) && fx > 0.05f && fx < 0.95f && fy > 0.05f && fy < 0.95f) {
        x = vp.Width * fx; y = vp.Height * fy;
    }
    return true;
}

struct Local { bool ok = false, firing = false; float speed = 0.0f; int type = 0; };
Local ReadLocal() {
    Local l;
    uintptr_t ped = 0; float hp = 0; uint8_t slot = 0;
    if (!LocalPed(ped) || !ped || !Peek(ped + game::kPedHealth, hp) || hp <= 0.0f) return l;
    if (!Peek(ped + game::kPedSlot, slot) || slot >= game::kWeaponSlots) return l;
    const uintptr_t w = ped + game::kPedWeapons + slot * game::kWeaponStride;
    int32_t type = 0, state = 0;
    if (!Peek(w + game::kWepType, type) || !Peek(w + game::kWepState, state)) return l;
    float mx = 0, my = 0;
    if (Peek(ped + game::kPedMoveSpeed, mx) && Peek(ped + game::kPedMoveSpeed + 4, my)) l.speed = std::sqrt(mx * mx + my * my);
    l.type = type; l.firing = state == game::kStateFiring; l.ok = true;
    return l;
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

float g_spread = 0.0f, g_kick = 0.0f;   // eased extra gap (fraction 0..1+) and fire kick (0..1)
uint32_t g_lastMs = 0;

}  // namespace

void SetTest(bool on) { g_test = on; }

// Turns the stock aim crosshair off: the `je 0x58E4A6` at 0x58E21E becomes `jmp 0x58E4A6` (+ nop), i.e. the same
// path the game takes when it decides no aim crosshair is wanted. The sniper scope and rocket overlays take a
// different path and stay. Only written if the 6 bytes are exactly the expected ones.
void Install(void (*log)(const char* line)) {
    g_log = log;
    if (!g_cfg.hideStock) return;
    auto say = [&](const char* m) { if (g_log) g_log(m); };
    static const uint8_t expect[6] = { 0x0F, 0x84, 0x82, 0x02, 0x00, 0x00 };
    static const uint8_t patch[6]  = { 0xE9, 0x83, 0x02, 0x00, 0x00, 0x90 };   // jmp 0x58E4A6 (0x58E21E + 5 + 0x283)
    uint8_t cur[6] = {};
    void* at = reinterpret_cast<void*>(game::kStockSkipAt);
    if (!SafeCopy(at, cur, 6)) { say("crosshair: cannot read the stock crosshair code, not hiding it"); return; }
    if (std::memcmp(cur, patch, 6) == 0) { g_stockHidden = true; say("crosshair: stock crosshair already hidden"); return; }
    if (std::memcmp(cur, expect, 6) != 0) { say("crosshair: bytes at 0x58E21E differ (other exe or already patched), stock crosshair left alone"); return; }
    DWORD old = 0;
    if (!VirtualProtect(at, 6, PAGE_EXECUTE_READWRITE, &old)) { say("crosshair: VirtualProtect failed, stock crosshair left alone"); return; }
    std::memcpy(at, patch, 6);
    VirtualProtect(at, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 6);
    g_stockHidden = true;
    say("crosshair: stock crosshair hidden");
}

void LoadConfig(const char* ini) {
    Config c;
    c.style     = std::min(4, std::max(0, static_cast<int>(GetPrivateProfileIntA("crosshair", "Style", 0, ini))));
    c.mode      = GetPrivateProfileIntA("crosshair", "Mode", 0, ini) ? 1 : 0;
    c.length    = ReadFloat(ini, "Length", c.length, 1.0f, 60.0f);
    c.thickness = ReadFloat(ini, "Thickness", c.thickness, 1.0f, 12.0f);
    c.gap       = ReadFloat(ini, "Gap", c.gap, 0.0f, 40.0f);
    c.outline   = ReadFloat(ini, "Outline", c.outline, 0.0f, 4.0f);
    c.dotSize   = ReadFloat(ini, "DotSize", c.dotSize, 1.0f, 12.0f);
    c.radius    = ReadFloat(ini, "Radius", c.radius, 2.0f, 60.0f);
    c.opacity   = ReadFloat(ini, "Opacity", 100.0f, 5.0f, 100.0f) / 100.0f;
    c.dynamic   = ReadFloat(ini, "Dynamic", c.dynamic, 0.0f, 40.0f);
    c.color        = ReadHex(ini, "Color", c.color);
    c.outlineColor = ReadHex(ini, "OutlineColor", c.outlineColor);
    c.fireColor    = ReadHex(ini, "FireColor", c.color);   // same as Color unless set
    c.gunsOnly  = GetPrivateProfileIntA("crosshair", "GunsOnly", 1, ini) != 0;
    c.hideStock = GetPrivateProfileIntA("crosshair", "HideStock", 1, ini) != 0;
    g_cfg = c;
}

void Draw(IDirect3DDevice9* dev) {
    if (!dev) return;
    const uint32_t now = CTimer::m_snTimeInMilliseconds;
    const float dt = g_lastMs && now > g_lastMs ? Clamp((now - g_lastMs) / 1000.0f, 0.0f, 0.1f) : 0.016f;
    g_lastMs = now;

    D3DVIEWPORT9 vp{};
    if (FAILED(dev->GetViewport(&vp)) || !vp.Width || !vp.Height) return;

    float cx = vp.Width * 0.5f, cy = vp.Height * 0.5f;
    float moveT = 0.0f; bool firing = false;
    if (g_test) {
        const float t = static_cast<float>(GetTickCount() % 4000) / 4000.0f;
        moveT = t < 0.5f ? t * 2.0f : 0.0f; firing = t > 0.75f && t < 0.8f;
    } else {
        bool aiming = false;
        if (!Centre(vp, cx, cy, aiming)) return;
        const Local l = ReadLocal();
        if (!l.ok) return;
        // with the stock crosshair hidden, ours must cover every weapon the stock one did
        if (g_cfg.gunsOnly && !g_stockHidden && l.type < game::kFirstGun) return;
        if (!aiming && g_cfg.mode == 0) return;
        moveT = Clamp(l.speed / 0.1f, 0.0f, 1.5f);   // ~0.1 units/frame is a sprint
        firing = l.firing;
    }

    // ease the dynamic gap: opens fast, closes slower
    const float target = moveT;
    g_spread += (target - g_spread) * Clamp(dt * (target > g_spread ? 18.0f : 8.0f), 0.0f, 1.0f);
    if (firing) g_kick = 1.0f;
    g_kick = std::max(0.0f, g_kick - dt * 6.0f);

    const float scale = vp.Height / 1080.0f, px = scale < 1.0f ? 1.0f : scale;
    const float thick = std::max(1.0f, std::floor(g_cfg.thickness * px + 0.5f));
    const float len = std::max(1.0f, std::floor(g_cfg.length * px + 0.5f));
    const float gap = std::floor((g_cfg.gap + g_cfg.dynamic * (g_spread + g_kick * 0.8f)) * px + 0.5f);
    const float ol = std::floor(g_cfg.outline * px + 0.5f);
    const float a = g_cfg.opacity;
    const DWORD col = g_kick > 0.0f ? g_cfg.fireColor : g_cfg.color;
    const DWORD cMain = Argb(col, a), cOut = Argb(g_cfg.outlineColor, a);
    cx = std::floor(cx) + 0.5f; cy = std::floor(cy) + 0.5f;   // keep 1 px lines crisp

    Mesh m;
    m.v.reserve(2048);
    const float h = thick * 0.5f;
    auto arm = [&](float x0, float y0, float x1, float y1) {   // outline first, then the colour on top
        if (ol > 0.0f) m.Rect(std::min(x0, x1) - ol, std::min(y0, y1) - ol, std::max(x0, x1) + ol, std::max(y0, y1) + ol, cOut);
    };
    auto armFill = [&](float x0, float y0, float x1, float y1) { m.Rect(std::min(x0, x1), std::min(y0, y1), std::max(x0, x1), std::max(y0, y1), cMain); };

    const bool cross = g_cfg.style == 0 || g_cfg.style == 3 || g_cfg.style == 4;
    if (cross) {
        const float in = gap, out = gap + len;
        struct Arm { float x0, y0, x1, y1; } arms[4] = {
            { cx - out, cy - h, cx - in, cy + h },   // left
            { cx + in,  cy - h, cx + out, cy + h },  // right
            { cx - h, cy + in,  cx + h, cy + out },  // bottom
            { cx - h, cy - out, cx + h, cy - in },   // top
        };
        const int count = g_cfg.style == 4 ? 3 : 4;   // T style drops the top arm
        for (int i = 0; i < count; ++i) arm(arms[i].x0, arms[i].y0, arms[i].x1, arms[i].y1);
        for (int i = 0; i < count; ++i) armFill(arms[i].x0, arms[i].y0, arms[i].x1, arms[i].y1);
    }
    if (g_cfg.style == 1 || g_cfg.style == 3) {
        const float r = std::max(1.0f, g_cfg.dotSize * px);
        if (ol > 0.0f) m.Disc(cx, cy, r + ol, px, g_cfg.outlineColor, a);
        m.Disc(cx, cy, r, 0.0f, col, a);
    }
    if (g_cfg.style == 2) {
        const float r0 = g_cfg.radius * px + gap - g_cfg.gap * px, r1 = r0 + thick;
        if (ol > 0.0f) m.Ring(cx, cy, r0 - ol, r1 + ol, px, g_cfg.outlineColor, a);
        m.Ring(cx, cy, r0, r1, 0.0f, col, a);
    }
    Submit(dev, m.v);
}

}  // namespace crosshair
