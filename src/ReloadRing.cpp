// Standalone reload ring (port of core/ReloadRing.inl without plugin-sdk): GTA SA 1.0 US offsets.
#include "ReloadRing.h"

#include <windows.h>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "gta_min.h"
#include "spike_abi.h"

namespace reloadring {
namespace {

constexpr uintptr_t kPlayerPedPtr   = 0xB6F5F0;   // CPlayerPed* of the local player
constexpr uintptr_t kFnWeaponInfo   = 0x743C60;   // CWeaponInfo::GetWeaponInfo(type, skill) cdecl
constexpr int       kPedHealth = 0x540, kPedWeapons = 0x5A0, kPedSelSlot = 0x718, kWeaponSize = 0x1C;
constexpr int       kWepType = 0x00, kWepState = 0x04, kWepNextShot = 0x10, kInfoAmmoClip = 0x20;
constexpr int       kStateReloading = 2, kNumSlots = 13, kPieces = 128;

struct Vtx { float x, y, z, rhw; DWORD c; };

void (*g_log)(const char*) = nullptr;
bool g_test = false;   // chabar.ini [debug] TestDraw=1: ring always on, spinning
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char line[256];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(line);
}

template <typename T> bool Rd(uintptr_t a, T& out) { return SafeRead(reinterpret_cast<const void*>(a), out); }

// Kept free of C++ objects so __try is allowed.
int ClipSize(int type) {
    __try {
        const uintptr_t info = reinterpret_cast<uintptr_t(__cdecl*)(int, int)>(kFnWeaponInfo)(type, 1);
        uint16_t clip = 0;
        if (info && Rd(info + kInfoAmmoClip, clip)) return clip;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return 0;
}

bool Reloading(uintptr_t ped, uintptr_t& wep, int& type) {
    float hp = 0;
    uint8_t slot = 0;
    if (!Rd(ped + kPedHealth, hp) || hp <= 0.0f || !Rd(ped + kPedSelSlot, slot) || slot >= kNumSlots) return false;
    wep = ped + kPedWeapons + slot * kWeaponSize;
    int32_t state = 0;
    if (!Rd(wep + kWepType, type) || !Rd(wep + kWepState, state)) return false;
    return type > 0 && type < 47 && state == kStateReloading && ClipSize(type) > 1;
}

float Progress(uintptr_t wep, int type, bool reloading) {
    static bool s_on = false;
    static uint32_t s_from = 0, s_timerEnd = 0;
    static int s_type = -1;
    static float s_shown = 0.0f;
    static uint32_t s_lastLen[47] = {};
    const uint32_t now = CTimer::m_snTimeInMilliseconds;
    if (!reloading) {
        if (s_on && s_type > 0 && s_type < 47 && now > s_from) s_lastLen[s_type] = now - s_from;
        s_on = false;
        return 0.0f;
    }
    if (!s_on || type != s_type) {
        s_on = true; s_from = now; s_type = type; s_shown = 0.0f;
        uint32_t t = 0;
        s_timerEnd = Rd(wep + kWepNextShot, t) ? t : now;
    }
    uint32_t end = s_timerEnd > s_from ? s_timerEnd : s_from;
    if (s_lastLen[type] && s_from + s_lastLen[type] > end) end = s_from + s_lastLen[type];
    float f = end > s_from ? float(now - s_from) / float(end - s_from) : 1.0f;
    f = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
    if (f > s_shown) s_shown = f;
    return s_shown;
}

void Piece(std::vector<Vtx>& v, float cx, float cy, float a0, float a1, float r0, float r1, DWORD c) {
    const float c0 = std::cos(a0), s0 = std::sin(a0), c1 = std::cos(a1), s1 = std::sin(a1);
    const Vtx o0{cx + c0 * r1, cy + s0 * r1, 0, 1, c}, o1{cx + c1 * r1, cy + s1 * r1, 0, 1, c};
    const Vtx i0{cx + c0 * r0, cy + s0 * r0, 0, 1, c}, i1{cx + c1 * r0, cy + s1 * r0, 0, 1, c};
    v.insert(v.end(), { o0, o1, i1, o0, i1, i0 });
}

// Ring band whose inner edge is colour ci and outer edge colour co (used for 1 px feathered, anti-aliased edges).
void Band(std::vector<Vtx>& v, float cx, float cy, float a0, float a1, float r0, float r1, DWORD ci, DWORD co) {
    const float c0 = std::cos(a0), s0 = std::sin(a0), c1 = std::cos(a1), s1 = std::sin(a1);
    const Vtx o0{cx + c0 * r1, cy + s0 * r1, 0, 1, co}, o1{cx + c1 * r1, cy + s1 * r1, 0, 1, co};
    const Vtx i0{cx + c0 * r0, cy + s0 * r0, 0, 1, ci}, i1{cx + c1 * r0, cy + s1 * r0, 0, 1, ci};
    v.insert(v.end(), { o0, o1, i1, o0, i1, i0 });
}

// Filled disc with a feathered rim.
void Disc(std::vector<Vtx>& v, float cx, float cy, float r, float aa, DWORD c) {
    constexpr int kSeg = 32;
    const DWORD clear = c & 0x00FFFFFF;
    const float step = 6.2831853f / kSeg;
    for (int i = 0; i < kSeg; ++i) {
        const float a0 = step * i, a1 = step * (i + 1);
        const float c0 = std::cos(a0), s0 = std::sin(a0), c1 = std::cos(a1), s1 = std::sin(a1);
        v.insert(v.end(), { Vtx{cx, cy, 0, 1, c}, Vtx{cx + c0 * r, cy + s0 * r, 0, 1, c}, Vtx{cx + c1 * r, cy + s1 * r, 0, 1, c} });
        Band(v, cx, cy, a0, a1, r, r + aa, c, clear);
    }
}

}

void SetLog(void (*log)(const char* line)) { g_log = log; }
void SetTest(bool on) { g_test = on; }

void Draw(IDirect3DDevice9* dev) {
    if (!dev) return;
    static bool s_noPed = false, s_first = false;
    static int s_last = -1, s_lines = 0;
    bool reloading = false;
    float done = 0.0f;
    if (g_test) {
        reloading = true;
        done = static_cast<float>(GetTickCount() % 3000) / 3000.0f;
    } else {
    uintptr_t ped = 0;
    if (!Rd(kPlayerPedPtr, ped) || !ped) {
        if (!s_noPed) { s_noPed = true; Logf("reload ring: no local ped at %08X yet", static_cast<unsigned>(kPlayerPedPtr)); }
        return;
    }
    uintptr_t wep = 0;
    int type = 0;
    reloading = Reloading(ped, wep, type);
    {   // log weapon changes and every state >= 2 (reload etc.); plain idle/firing flips are skipped (they would fill the log)
        uint8_t slot = 0; int32_t t = 0, st = 0, clip = 0, total = 0;
        if (Rd(ped + kPedSelSlot, slot) && slot < kNumSlots) {
            const uintptr_t ww = ped + kPedWeapons + slot * kWeaponSize;
            if (Rd(ww + kWepType, t) && Rd(ww + kWepState, st) && Rd(ww + 0x08, clip) && Rd(ww + 0x0C, total)) {
                const int key = (t << 8) | (st >= 2 ? st : 0xFF);
                if (key != s_last && s_lines < 60) {
                    s_last = key; ++s_lines;
                    Logf("reload ring: slot %u weapon %d state %d ammo-in-clip %d total %d clip-size %d -> %s", slot, t, st, clip, total,
                         (t > 0 && t < 47) ? ClipSize(t) : -1, reloading ? "RELOADING" : "idle");
                }
            }
        }
    }
    if (reloading && !s_first) { s_first = true; Logf("reload ring: first reload seen (weapon %d), drawing", type); }
    done = Progress(wep, type, reloading);
    }
    if (!reloading) return;

    D3DVIEWPORT9 vp{};
    if (FAILED(dev->GetViewport(&vp)) || !vp.Width || !vp.Height) return;
    // Like the SOLS core: in the aim camera modes (53, 55, 65) the ring sits on the 3rd-person crosshair, otherwise screen centre.
    // Every read is checked, so wrong offsets only mean "screen centre".
    float cx = vp.Width * 0.5f, cy = vp.Height * 0.5f;
    {
        uint8_t ac = 0; uint16_t mode = 0; float mx = 0.0f, my = 0.0f;
        if (Rd(0xB6F081, ac) && ac < 3 && Rd(0xB6F1E0 + ac * 0x238 + 0x0C, mode) && (mode == 53 || mode == 55 || mode == 65)
            && Rd(0xB6EC14, mx) && Rd(0xB6EC10, my) && mx > 0.05f && mx < 0.95f && my > 0.05f && my < 0.95f) {
            cx = vp.Width * mx; cy = vp.Height * my;
        }
    }
    const float s = vp.Height / 1080.0f, k = s < 1.0f ? 1.0f : s;
    const float r0 = 15.0f * s, r1 = r0 + 4.2f * k, edge = 1.4f * k;
    const float step = 6.2831853f / kPieces, top = -1.5707963f, endA = top + 6.2831853f * done;

    const float aa = 1.0f * k;   // feather width of the outer edges
    static std::vector<Vtx> verts;
    verts.clear();
    verts.reserve(kPieces * 6 * 8 + 32 * 12);
    constexpr DWORD kBlack = 0xFF000000, kClear = 0x00000000, kTrack = 0xFF464646, kFill = 0xFFFFFFFF;
    for (int pass = 0; pass < 3; ++pass) {   // outline, track, fill
        for (int i = 0; i < kPieces; ++i) {
            const float a0 = top + step * i;
            const float stop = pass == 2 ? endA : top + 6.2831853f;
            if (a0 >= stop) break;
            const float nx = top + step * (i + 1);
            const float a1 = (i + 1 < kPieces && nx < stop) ? nx : stop;
            if (pass == 0) {
                Piece(verts, cx, cy, a0, a1, r0 - edge, r1 + edge, kBlack);
                Band(verts, cx, cy, a0, a1, r1 + edge, r1 + edge + aa, kBlack, kClear);   // soft outer edge
                Band(verts, cx, cy, a0, a1, r0 - edge - aa, r0 - edge, kClear, kBlack);   // soft inner edge
            }
            else if (pass == 1) Piece(verts, cx, cy, a0, a1, r0, r1, kTrack);
            else                Piece(verts, cx, cy, a0, a1, r0, r1, kFill);
        }
    }
    Disc(verts, cx, cy, 3.2f * k, aa, kBlack);   // centre dot with dark rim
    Disc(verts, cx, cy, 1.8f * k, 0.0f, kFill);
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

}
