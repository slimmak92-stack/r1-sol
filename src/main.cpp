// chabar.asi - segmented health/armour bar under player nametags
// GTA SA 1.0 US + SA-MP 0.3.7-R1 / 0.3.7-R3-1
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d9.h>
#include <MinHook.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <intrin.h>
#include <wingdi.h>
#include <cstring>
#include <cstdlib>

#include "EarlyPatches.h"
#include "FpsFixes.h"
#include "SampDamageFix.h"
#include "LightPools.h"
#include "Dirt.h"
#include "ReloadRing.h"
#include "ScreenFx.h"
#include "Labels.h"
#include "RemoveCap.h"
#include "ChatLogs.h"
#include "Watchdog.h"
#include "CodsmpGuard.h"
#include "ClientFixes.h"
#include "StockGuards.h"
#include "AddonFix.h"
#include "AlphaFix.h"
#include "spike_abi.h"

namespace {

// 15x15 alpha bitmap of the typing bubble (speech bubble with three dots).
constexpr int kBubbleW = 15, kBubbleH = 15;
constexpr uint8_t kBubbleAlpha[kBubbleW * kBubbleH] = {
      0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
      0,   0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,   0,   0,
      0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,   0,
      0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,   0,
      0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,   0,
      0, 255, 255, 255,   0,   0, 255,   0,   0, 255,   0,   0, 255, 255,   0,
      0, 255, 255, 255,   0,   0, 255,   0,   0, 255,   0,   0, 255, 255,   0,
      0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,   0,
      0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,   0,
      0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,   0,
      0,   0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,   0,   0,
      0,   0,   0,   0, 255, 255,   0,   0,   0,   0,   0,   0,   0,   0,   0,
      0,   0,   0, 255, 255,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
      0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
      0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0
};


// ================= CONFIG (tune here) =================
constexpr float kDotOuter   = 6.0f;   // black frame circle diameter (px): 6 px tall, joins into one continuous frame (matches the reference)
constexpr float kDotInner   = 4.2f;   // coloured body of each circle (px)
constexpr float kDotHi      = 3.0f;   // bright highlight disc inside each circle (px)
constexpr float kHiShift    = 0.5f;   // px the highlight sits to the RIGHT of centre
constexpr float kDotCore    = 1.5f;   // near-black centre of each circle (px)
constexpr float kCoreShift  = -0.6f;  // px the dark centre sits to the LEFT of centre (reference: dark pixel, then bright pixel)
constexpr float kStep       = 4.0f;   // distance between circle centres (px): 20 x 4 = an 80 px bar
constexpr float kBaseY      = 25.0f;  // bar offset below nametag point (px), leaves a gap under the name; fine-tune with chabar.ini [bar] OffsetY

constexpr float kFadeStart  = 25.0f;  // fully visible up to here (meters)
constexpr float kFadeEnd    = 50.0f;  // invisible from here (meters)
constexpr float kScaleNear  = 0.75f;  // size at close range
constexpr float kScaleFar   = 0.55f;  // size at kFadeEnd
constexpr float kScaleFrom  = 10.0f;  // meters where shrinking begins

// colors (RGB): green health, white armour laid over it from the left
// each circle = body (mid) + highlight (hi) + dark centre (lo); colours sampled from the reference screenshot
constexpr DWORD kHealthMid   = 0x3A5F25; // body of a full health circle
constexpr DWORD kHealthHi    = 0x6F9455; // highlight of a full health circle
constexpr DWORD kHealthLo    = 0x021A02; // dark centre of a full health circle
constexpr DWORD kEmptyMid    = 0x1B2A14; // lost health
constexpr DWORD kEmptyHi     = 0x2C3C21;
constexpr DWORD kEmptyLo     = 0x000A00;
constexpr DWORD kArmourMid   = 0x78B078; // armour laid over the health from the left
constexpr DWORD kArmourHi    = 0xB0E6B0;
constexpr DWORD kArmourLo    = 0x2B4F2B;
constexpr DWORD kTrailFill   = 0xFFE9C8; // pale "just lost" trail
constexpr DWORD kOutline     = 0x000000;

// drain animation
constexpr float kTrailHold   = 0.35f; // seconds the trail stays before draining
constexpr float kTrailSpeed  = 5.0f;  // drain speed (higher = faster)
constexpr float kTrailMinHps = 12.0f; // minimum drain speed (hp per second)
constexpr float kMatchRadius = 4.0f;  // meters, to re-identify a player between frames

// Keep cursor visible when a SA-MP dialog opens and avoid D3D9 state churn during dialogs
constexpr bool kEnsureDialogCursor = true;
constexpr bool kHideHealthbarsOnDialog = false;

// nametag font (SA-MP R1). Same as /fontsize -3 but ONLY for the nametag font, chat stays normal.
// SA-MP does fontsize*2, so -3 = 6 px smaller. Do NOT also type /fontsize -3.
constexpr bool kShrinkNametagFont = true;
constexpr int  kNametagFontShrink = 6;   // -3

// typing bubble (TypingBubble.h bitmap drawn above a player's nametag)
constexpr float kBubbleScale    = 1.0f;  // bitmap size multiplier (1.0 = drawn 1:1, 15px, like samp's hourglass glyph)
constexpr float kBubblePad      = 2.0f;  // px of black box around the bubble (samp hourglass style)
constexpr float kBubbleY        = 0.0f;  // extra px UP from the health-bar row (chabar.ini [bubble] OffsetY)
constexpr float kBubbleX        = 0.0f;  // extra px to the RIGHT of its default spot, left of the bar (OffsetX)
constexpr float kBubbleBob      = 0.0f;  // up/down wobble (px), 0 = still
constexpr float kBubbleHoldSec  = 0.6f;  // stays visible this long after the last "typing" mark
constexpr bool  kBubbleDebugAll = false; // true = draw above EVERY player, to test the look
// ======================================================

constexpr uintptr_t kGameDevicePtr   = 0xC97C28;
constexpr uintptr_t kCalcScreenCoors = 0x70CE30;
constexpr DWORD kEP_R1 = 0x31DF13, kEP_R3_1 = 0xCC4D0;
constexpr DWORD kOff_R1 = 0x689C0, kOff_R3_1 = 0x6C930;

// SA-MP CDialog** pointer offsets and iIsOpen offset
constexpr DWORD kDialogPtr_R1 = 0x21A0B8, kDialogPtr_R3_1 = 0x26E898;
constexpr DWORD kDialogOpenOff = 0x28;

constexpr DWORD kFVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
constexpr int kSquares = 20;              // segments in the bar
constexpr float kPerDot = 100.0f / kSquares; // health/armour points per segment

struct Vec3 { float x, y, z; };
struct TLVertex { float x, y, z, rhw; D3DCOLOR color; };
using CalcScreenCoors_t = bool(__cdecl*)(const Vec3*, Vec3*, float*, float*, bool, bool);

size_t g_n = 0;
HMODULE g_self = nullptr;
uintptr_t g_sampBase = 0;
DWORD g_sampEp = 0;
HANDLE g_initThread = nullptr;
volatile LONG g_running = 1;
bool g_hooked = false;
bool g_mhInit = false;
bool g_dialogCursorShown = false;

void Log(const char* fmt, ...) {
    char path[MAX_PATH];
    if (!GetModuleFileNameA(g_self, path, MAX_PATH)) return;
    char* dot = strrchr(path, '.');
    if (dot) strcpy_s(dot, path + MAX_PATH - dot, ".log");
    FILE* f = nullptr;
    if (fopen_s(&f, path, "a") != 0 || !f) return;
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
    fputc('\n', f); fclose(f);
}

void LogLine(const char* line) { Log("%s", line); }

bool g_bubbleAll = false;
float g_bubbleY = kBubbleY, g_bubbleX = kBubbleX;
bool g_showArmour = false;           // chabar.ini [bar] ShowArmour=1 paints armour pale over the health (default off: bar looks like the reference)
float g_barX = 0.0f, g_barY = 0.0f; // nudge the whole health bar (px at close range)
struct Modules {
    bool early = true, fps = true, damage = true, light = true, ring = true, dirt = true, labels = true, screenfx = true;
    bool rbcap = true, codsmp = true, watchdog = true, chatlogs = false;
    bool clientfixes = true, alphafix = true;
    bool stockguards = true, addonfix = true;
} g_mod;
bool g_lightCars = false;                 // [lightpools] CarHeadlights (off until verified in game)
volatile LONG g_beat = 0;                 // EndScene call count: the Watchdog's "the game loop is alive" heartbeat
volatile LONG g_beatLive = 0;             // 1 once the EndScene hook that feeds g_beat is installed
volatile LONG g_chatBusy = 0;             // serialises chatlogs::Tick (monitor thread) and chatlogs::Flush (detach)
HANDLE g_monThread = nullptr;
bool g_testDraw = false;

void LoadIni() {
    char path[MAX_PATH];
    if (!GetModuleFileNameA(g_self, path, MAX_PATH)) return;
    char* dot = strrchr(path, '.');
    if (dot) strcpy_s(dot, path + MAX_PATH - dot, ".ini");
    g_mod.early  = GetPrivateProfileIntA("modules", "EarlyPatches", 1, path) != 0;
    g_mod.fps    = GetPrivateProfileIntA("modules", "FpsFixes", 1, path) != 0;
    g_mod.damage = GetPrivateProfileIntA("modules", "SampDamageFix", 1, path) != 0;
    g_mod.dirt = GetPrivateProfileIntA("modules", "Dirt", 1, path) != 0;
    g_mod.light = GetPrivateProfileIntA("modules", "LightPools", 1, path) != 0;
    g_mod.ring = GetPrivateProfileIntA("modules", "ReloadRing", 1, path) != 0;
    g_mod.screenfx = GetPrivateProfileIntA("modules", "ScreenFx", 1, path) != 0;
    g_mod.labels = GetPrivateProfileIntA("modules", "Labels", 1, path) != 0;
    g_mod.rbcap = GetPrivateProfileIntA("modules", "RemoveCap", 1, path) != 0;
    g_mod.codsmp = GetPrivateProfileIntA("modules", "CodsmpGuard", 1, path) != 0;
    g_mod.watchdog = GetPrivateProfileIntA("modules", "Watchdog", 1, path) != 0;
    g_mod.chatlogs = GetPrivateProfileIntA("modules", "ChatLogs", 0, path) != 0;
    g_lightCars = GetPrivateProfileIntA("lightpools", "CarHeadlights", 0, path) != 0;
    g_mod.clientfixes = GetPrivateProfileIntA("modules", "ClientFixes", 1, path) != 0;
    g_mod.alphafix = GetPrivateProfileIntA("modules", "AlphaFix", 1, path) != 0;
    g_mod.stockguards = GetPrivateProfileIntA("modules", "StockGuards", 1, path) != 0;
    g_mod.addonfix = GetPrivateProfileIntA("modules", "AddonFix", 1, path) != 0;
    {
        stockguards::Options o;
        o.tasks = GetPrivateProfileIntA("stockguards", "TaskSlots", 1, path) != 0;
        o.pedCollision = GetPrivateProfileIntA("stockguards", "PedCollision", 1, path) != 0;
        o.hitColModels = GetPrivateProfileIntA("stockguards", "HitColModels", 1, path) != 0;
        o.fxTexture = GetPrivateProfileIntA("stockguards", "FxTexture", 1, path) != 0;
        o.animNodes = GetPrivateProfileIntA("stockguards", "AnimNodes", 1, path) != 0;
        stockguards::Configure(o);
    }
    clientfixes::Configure(GetPrivateProfileIntA("clientfixes", "PedOcclusion", 1, path) != 0,
                           GetPrivateProfileIntA("clientfixes", "HideClassButtons", 0, path) != 0);
    labels::SetHideTyping(GetPrivateProfileIntA("labels", "HideTyping", 0, path) != 0);
    screenfx::Configure(GetPrivateProfileIntA("screenfx", "CRT", 1, path) != 0,
                        GetPrivateProfileIntA("screenfx", "CRTStrength", 100, path),
                        GetPrivateProfileIntA("screenfx", "FilmGrain", 1, path) != 0,
                        GetPrivateProfileIntA("screenfx", "GrainStrength", 25, path));
    g_testDraw = GetPrivateProfileIntA("debug", "TestDraw", 0, path) != 0;
    g_bubbleY = (float)(int)GetPrivateProfileIntA("bubble", "OffsetY", (int)kBubbleY, path);
    g_bubbleX = (float)(int)GetPrivateProfileIntA("bubble", "OffsetX", (int)kBubbleX, path);
    g_barX = (float)(int)GetPrivateProfileIntA("bar", "OffsetX", 0, path);
    g_barY = (float)(int)GetPrivateProfileIntA("bar", "OffsetY", 0, path);
    g_showArmour = GetPrivateProfileIntA("bar", "ShowArmour", 0, path) != 0;
    g_bubbleAll = GetPrivateProfileIntA("bubble", "ShowAll", kBubbleDebugAll ? 1 : 0, path) != 0;
    fpsfixes::g_disableSiren = GetPrivateProfileIntA("fpsfixes", "DisableSiren", 1, path) != 0;
    GetPrivateProfileStringA("fpsfixes", "SkipGroups", "", fpsfixes::g_skip, sizeof fpsfixes::g_skip, path);
    Log("chabar: ini early=%d fps=%d damage=%d siren-off=%d skip='%s'", g_mod.early, g_mod.fps, g_mod.damage,
        (int)fpsfixes::g_disableSiren, fpsfixes::g_skip);
    Log("chabar: ini rbcap=%d codsmp=%d watchdog=%d chatlogs=%d light-cars=%d clientfixes=%d alphafix=%d", g_mod.rbcap,
        g_mod.codsmp, g_mod.watchdog, g_mod.chatlogs, (int)g_lightCars, g_mod.clientfixes, g_mod.alphafix);
    Log("chabar: ini stockguards=%d addonfix=%d", g_mod.stockguards, g_mod.addonfix);
}

LONG CALLBACK CrashLog(PEXCEPTION_POINTERS p) {
    static volatile LONG n = 0;
    const DWORD c = p->ExceptionRecord->ExceptionCode;
    if (c != EXCEPTION_ACCESS_VIOLATION && c != EXCEPTION_ILLEGAL_INSTRUCTION && c != EXCEPTION_PRIV_INSTRUCTION
        && c != EXCEPTION_STACK_OVERFLOW && c != EXCEPTION_INT_DIVIDE_BY_ZERO) return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&n) > 30) return EXCEPTION_CONTINUE_SEARCH;
    const CONTEXT* x = p->ContextRecord;
    const uintptr_t eip = x->Eip;
    HMODULE mod = nullptr; char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(eip), &mod) && mod) GetModuleFileNameA(mod, name, MAX_PATH);
    const char* base = strrchr(name, '\\'); base = base ? base + 1 : name;
    uintptr_t ret[3] = {};
    for (int i = 0; i < 3; ++i) SafeRead(reinterpret_cast<const void*>(x->Esp + i * 4), ret[i]);
    Log("CRASHLOG: code %08X eip=%08X (%s+0x%X) access-addr=%08X", c, (unsigned)eip, base, (unsigned)(eip - (uintptr_t)mod),
        p->ExceptionRecord->NumberParameters > 1 ? (unsigned)p->ExceptionRecord->ExceptionInformation[1] : 0u);
    Log("CRASHLOG: eax=%08X ebx=%08X ecx=%08X edx=%08X esi=%08X edi=%08X ebp=%08X esp=%08X",
        (unsigned)x->Eax, (unsigned)x->Ebx, (unsigned)x->Ecx, (unsigned)x->Edx, (unsigned)x->Esi, (unsigned)x->Edi,
        (unsigned)x->Ebp, (unsigned)x->Esp);
    Log("CRASHLOG: stack top %08X %08X %08X", (unsigned)ret[0], (unsigned)ret[1], (unsigned)ret[2]);
    return EXCEPTION_CONTINUE_SEARCH;
}

IDirect3DDevice9* GetDevice() { return *reinterpret_cast<IDirect3DDevice9**>(kGameDevicePtr); }

bool IsSampDialogOpen() {
    if (!g_sampBase) return false;
    const DWORD ptrOff = (g_sampEp == kEP_R1) ? kDialogPtr_R1 : (g_sampEp == kEP_R3_1) ? kDialogPtr_R3_1 : 0;
    if (!ptrOff) return false;
    uintptr_t dialog = 0;
    int isOpen = 0;
    return SafeRead(reinterpret_cast<const void*>(g_sampBase + ptrOff), dialog) && dialog
        && SafeRead(reinterpret_cast<const void*>(dialog + kDialogOpenOff), isOpen) && isOpen != 0;
}

void SyncDialogCursorState(bool dialogOpen) {
    if (!kEnsureDialogCursor) return;
    if (dialogOpen) {
        if (!g_dialogCursorShown) {
            while (ShowCursor(TRUE) < 0) {}
            g_dialogCursorShown = true;
        }
        SetCursor(LoadCursorA(nullptr, IDC_ARROW));
    } else if (g_dialogCursorShown) {
        g_dialogCursorShown = false;
    }
}

// ---- typing bubble ----
struct TypingMark { Vec3 pos{}; double until = 0; };
std::array<TypingMark, 32> g_typing{};

// Other mods/ASIs can call this (GetProcAddress "Chabar_MarkTyping") every ~0.2s
// with the world position of a player who is typing.
double NowSec();
void MarkTyping(float x, float y, float z) {
    const double now = NowSec();
    TypingMark* slot = &g_typing[0];
    for (auto& m : g_typing) {
        const float dx = m.pos.x - x, dy = m.pos.y - y, dz = m.pos.z - z;
        if (m.until > now && dx * dx + dy * dy + dz * dz < kMatchRadius * kMatchRadius) { slot = &m; break; }
        if (m.until < slot->until) slot = &m;
    }
    slot->pos = {x, y, z};
    slot->until = now + kBubbleHoldSec;
}

bool IsTypingAt(const Vec3& p, double now) {
    for (const auto& m : g_typing) {
        if (m.until <= now) continue;
        const float dx = m.pos.x - p.x, dy = m.pos.y - p.y, dz = m.pos.z - p.z;
        if (dx * dx + dy * dy + dz * dz < kMatchRadius * kMatchRadius) return true;
    }
    return false;
}

struct TLVertexT { float x, y, z, rhw; D3DCOLOR color; float u, v; };
constexpr DWORD kFVFT = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;
std::array<TLVertexT, (kSquares * 24 + 4) * 6> g_buf{};  // pixel quads (4x4 per circle + frame), 2 triangles each

// 16x16 anti-aliased disc, drawn bilinear-filtered so the small circles come out round instead of square.
constexpr int kDiscN = 16;
IDirect3DTexture9* g_discTex = nullptr;
IDirect3DDevice9* g_discDev = nullptr;
IDirect3DTexture9* GetDiscTex(IDirect3DDevice9* dev) {
    if (g_discTex && g_discDev == dev) return g_discTex;
    g_discTex = nullptr;   // the old device's texture is gone with it
    IDirect3DTexture9* t = nullptr;
    if (FAILED(dev->CreateTexture(kDiscN, kDiscN, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, nullptr)) || !t) return nullptr;
    D3DLOCKED_RECT lr{};
    if (FAILED(t->LockRect(0, &lr, nullptr, 0))) { t->Release(); return nullptr; }
    const float c = (kDiscN - 1) * 0.5f, r = kDiscN * 0.5f - 0.5f;
    for (int y = 0; y < kDiscN; ++y) {
        auto* row = reinterpret_cast<DWORD*>(static_cast<BYTE*>(lr.pBits) + y * lr.Pitch);
        for (int x = 0; x < kDiscN; ++x) {
            const float d = std::sqrt((x - c) * (x - c) + (y - c) * (y - c));
            const float a = std::max(0.0f, std::min(1.0f, r + 0.5f - d));
            row[x] = (DWORD(a * 255.0f + 0.5f) << 24) | 0xFFFFFF;
        }
    }
    t->UnlockRect(0);
    g_discTex = t; g_discDev = dev;
    return t;
}

IDirect3DTexture9* g_bubbleTex = nullptr;
IDirect3DDevice9* g_bubbleDev = nullptr;

IDirect3DTexture9* GetBubbleTex(IDirect3DDevice9* dev) {
    if (g_bubbleTex && g_bubbleDev == dev) return g_bubbleTex;
    g_bubbleTex = nullptr; // old device's texture is gone with it
    IDirect3DTexture9* t = nullptr;
    if (FAILED(dev->CreateTexture(kBubbleW, kBubbleH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, nullptr)) || !t) return nullptr;
    D3DLOCKED_RECT lr{};
    if (FAILED(t->LockRect(0, &lr, nullptr, 0))) { t->Release(); return nullptr; }
    for (int y = 0; y < kBubbleH; ++y) {
        auto* row = reinterpret_cast<DWORD*>(static_cast<BYTE*>(lr.pBits) + y * lr.Pitch);
        for (int x = 0; x < kBubbleW; ++x) row[x] = (DWORD(kBubbleAlpha[y * kBubbleW + x]) << 24) | 0xFFFFFF;
    }
    t->UnlockRect(0);
    g_bubbleTex = t; g_bubbleDev = dev;
    return t;
}

// Call while StateGuard is alive (it already set up alpha blending / no z / no cull).
void DrawBubble(IDirect3DDevice9* dev, float cx, float cy, DWORD alpha, float s, double now) {
    IDirect3DTexture9* tex = GetBubbleTex(dev);
    static bool s_logged = false;
    if (!s_logged) { s_logged = true; Log("chabar: typing bubble first draw (texture %s)", tex ? "ok" : "FAILED"); }
    if (!tex) return;
    const float size = kBubbleW * kBubbleScale * s;
    const float bob = kBubbleBob * std::sin((float)now * 4.0f);
    const float x0 = std::floor(cx - size * 0.5f) - 0.5f, y0 = std::floor(cy - size * 0.5f + bob) - 0.5f;

    DWORD a2 = 0, minF = 0, magF = 0;
    dev->GetTextureStageState(0, D3DTSS_ALPHAARG2, &a2);
    dev->GetSamplerState(0, D3DSAMP_MINFILTER, &minF);
    dev->GetSamplerState(0, D3DSAMP_MAGFILTER, &magF);

    // black box behind it, like samp's hourglass (StateGuard already left texturing off)
    {
        const float pad = kBubblePad * s;
        const float bx0 = x0 - pad, by0 = y0 - pad, bx1 = x0 + size + pad, by1 = y0 + size + pad;
        const D3DCOLOR bc = D3DCOLOR_ARGB((alpha * 235u) / 255u, 0, 0, 0);
        const TLVertex bv[4] = { {bx0, by0, 0, 1, bc}, {bx1, by0, 0, 1, bc}, {bx0, by1, 0, 1, bc}, {bx1, by1, 0, 1, bc} };
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, bv, sizeof(TLVertex));
    }

    dev->SetTexture(0, tex);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);

    auto quad = [&](float ox, float oy, DWORD col) {
        const TLVertexT v[4] = {
            {x0 + ox,        y0 + oy,        0, 1, col, 0, 0},
            {x0 + ox + size, y0 + oy,        0, 1, col, 1, 0},
            {x0 + ox,        y0 + oy + size, 0, 1, col, 0, 1},
            {x0 + ox + size, y0 + oy + size, 0, 1, col, 1, 1},
        };
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(TLVertexT));
    };
    quad(0.0f, 0.0f, D3DCOLOR_ARGB(alpha, 200, 200, 200)); // light grey, samp's hourglass tone

    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, a2);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, minF);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, magF);
    dev->SetTexture(0, nullptr);
    // StateGuard's destructor restores texture, FVF and the other stage states.
}

// One disc as a quad; clipX cuts it off on the right (partial fill of a circle).
void PushCircle(float cx, float cy, float diameter, D3DCOLOR c, float clipX) {
    if (g_n + 6 > g_buf.size()) return;
    const float r = diameter * 0.5f;
    float x0 = cx - r, x1 = cx + r;
    if (x0 >= clipX) return;
    float u1 = 1.0f;
    if (clipX < x1) { u1 = (clipX - x0) / diameter; x1 = clipX; }
    const float y0 = cy - r, y1 = cy + r;
    const float o = -0.5f;   // D3D9 pixel centre offset
    const TLVertexT q[4] = { {x0 + o, y0 + o, 0, 1, c, 0, 0}, {x1 + o, y0 + o, 0, 1, c, u1, 0},
                             {x0 + o, y1 + o, 0, 1, c, 0, 1}, {x1 + o, y1 + o, 0, 1, c, u1, 1} };
    g_buf[g_n++] = q[0]; g_buf[g_n++] = q[1]; g_buf[g_n++] = q[2];
    g_buf[g_n++] = q[2]; g_buf[g_n++] = q[1]; g_buf[g_n++] = q[3];
}

inline float Clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
inline DWORD WithA(DWORD a, DWORD rgb) { return (a << 24) | rgb; }

// One solid rectangle. Uses the centre texel of the disc texture (fully opaque white), so it shares the disc draw call.
void PushRect(float x0, float y0, float x1, float y1, D3DCOLOR c) {
    if (g_n + 6 > g_buf.size()) return;
    const float o = -0.5f;
    const TLVertexT q[4] = { {x0 + o, y0 + o, 0, 1, c, 0.5f, 0.5f}, {x1 + o, y0 + o, 0, 1, c, 0.5f, 0.5f},
                             {x0 + o, y1 + o, 0, 1, c, 0.5f, 0.5f}, {x1 + o, y1 + o, 0, 1, c, 0.5f, 0.5f} };
    g_buf[g_n++] = q[0]; g_buf[g_n++] = q[1]; g_buf[g_n++] = q[2];
    g_buf[g_n++] = q[2]; g_buf[g_n++] = q[1]; g_buf[g_n++] = q[3];
}

// 4x4 pixel sprite of one circle, read off the reference screenshot (health colours). Row 0 = top.
// Per circle: dark centre column, bright column, two body columns; top/bottom rows are lighter (round rim).
constexpr DWORD kSprite[4][4] = {
    { 0x25420A, 0x49682F, 0x7A995F, 0x77955C },
    { 0x001F00, 0x638F53, 0x335F23, 0x335F23 },
    { 0x001D00, 0x669155, 0x315D20, 0x386427 },
    { 0x234006, 0x4D682F, 0x7D985F, 0x7E9A62 },
};

inline DWORD Scale(DWORD rgb, float k) {
    const int r = std::min(255, int(((rgb >> 16) & 255) * k)), g = std::min(255, int(((rgb >> 8) & 255) * k)), b = std::min(255, int((rgb & 255) * k));
    return (DWORD(r) << 16) | (DWORD(g) << 8) | DWORD(b);
}
// armour (only with [bar] ShowArmour=1): same sprite lightened toward pale green; dark centres stay dark
inline DWORD Armour(DWORD rgb) {
    const float R = float((rgb >> 16) & 255), G = float((rgb >> 8) & 255), B = float(rgb & 255), L = (R + G + B) / 3.0f;
    const int r = std::min(255, int(R + L * 0.5f)), g = std::min(255, int(G + L * 0.6f)), b = std::min(255, int(B + L * 0.5f));
    return (DWORD(r) << 16) | (DWORD(g) << 8) | DWORD(b);
}

void PushBar(float cx0, float y, float hp, float hpShown, float ar, float arShown, DWORD alpha, float s) {
    if (!g_showArmour) { ar = 0.0f; arShown = 0.0f; }
    const float p = s;                                   // one sprite pixel on screen
    const float step = 4.0f * p;
    const float startX = std::floor(cx0 - step * kSquares * 0.5f);
    const float top = std::floor(y - 2.0f * p);
    const float fr = std::max(1.0f, std::floor(p + 0.5f));  // frame thickness
    const DWORD trailA = (alpha * 217u) / 255u;
    // rounded black frame, one 4 px bump per circle: the top/bottom rows are darker where circles meet and
    // see-through over the middle of each circle, which is what makes the row read as separate round dots
    static constexpr unsigned kEdgeA[4] = { 217u, 128u, 128u, 224u };   // alpha (0-255) of the frame row, per column of a circle
    const float botY = top + 4.0f * p;
    for (int i = 0; i < kSquares; ++i) {
        for (int j = 0; j < 4; ++j) {
            const float x0 = std::floor(startX + step * i + j * p), x1 = std::floor(startX + step * i + (j + 1) * p);
            const DWORD ea = (alpha * kEdgeA[j]) / 255u;
            PushRect(x0, top - fr, x1, top, WithA(ea, kOutline));
            PushRect(x0, botY, x1, botY + fr, WithA(ea, kOutline));
        }
    }
    const DWORD sideA = (alpha * 210u) / 255u;   // rounded ends: no corner pixels
    PushRect(startX - fr, top, startX, botY, WithA(sideA, kOutline));
    PushRect(startX + step * kSquares, top, startX + step * kSquares + fr, botY, WithA(sideA, kOutline));
    for (int i = 0; i < kSquares; ++i) {
        for (int j = 0; j < 4; ++j) {
            const float colFrac = (j + 0.5f) / 4.0f;
            auto covers = [&](float amount) { return amount / kPerDot - i >= colFrac; };
            const bool hasAr = covers(ar), hasHp = covers(hp);
            const bool trailAr = !hasAr && covers(arShown), trailHp = !hasHp && !hasAr && covers(hpShown);
            const float x0 = std::floor(startX + step * i + j * p), x1 = std::floor(startX + step * i + (j + 1) * p);
            for (int r = 0; r < 4; ++r) {
                const DWORD base = kSprite[r][j];
                DWORD col; DWORD a = alpha;
                if (hasAr)        col = Armour(base);
                else if (trailAr || trailHp) { col = kTrailFill; a = trailA; }
                else if (hasHp)   col = base;
                else              col = Scale(base, 0.30f);
                PushRect(x0, std::floor(top + r * p), x1, std::floor(top + (r + 1) * p), WithA(a, col));
            }
        }
    }
}

struct Tracked {
    Vec3 pos{}; float hp = 0, ar = 0, hpShown = 0, arShown = 0, holdHp = 0, holdAr = 0;
    double lastT = 0; unsigned lastFrame = 0; bool used = false;
};
std::array<Tracked, 64> g_tr{};
unsigned g_frame = 1;
double g_lastCallT = 0;

double NowSec() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER q; QueryPerformanceFrequency(&q); return q; }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

void StepTrail(float cur, float& prev, float& shown, float& hold, float dt) {
    if (cur < prev - 0.01f) { hold = kTrailHold; if (shown < prev) shown = prev; }
    prev = cur;
    if (cur >= shown) { shown = cur; hold = 0; return; }
    if (hold > 0) { hold -= dt; return; }
    float d = shown - cur;
    float v = std::max(d * kTrailSpeed, kTrailMinHps);
    shown = std::max(cur, shown - v * dt);
}

Tracked& GetTracked(const Vec3& p, float hp, float ar, double now) {
    if (now - g_lastCallT > 0.0015) ++g_frame;
    g_lastCallT = now;
    Tracked* best = nullptr; float bd = kMatchRadius * kMatchRadius;
    Tracked* free_ = nullptr;
    for (auto& t : g_tr) {
        if (!t.used || now - t.lastT > 2.0) { if (!free_) free_ = &t; continue; }
        if (t.lastFrame == g_frame) continue;
        float dx = t.pos.x - p.x, dy = t.pos.y - p.y, dz = t.pos.z - p.z;
        float d = dx * dx + dy * dy + dz * dz;
        if (d < bd) { bd = d; best = &t; }
    }
    if (!best) {
        if (!free_) { free_ = &g_tr[0]; for (auto& t : g_tr) if (t.lastT < free_->lastT) free_ = &t; }
        *free_ = Tracked{}; free_->used = true; free_->hp = free_->hpShown = hp; free_->ar = free_->arShown = ar;
        free_->lastT = now; best = free_;
    }
    float dt = (float)std::min(0.1, std::max(0.0, now - best->lastT));
    best->pos = p; best->lastT = now; best->lastFrame = g_frame;
    StepTrail(hp, best->hp, best->hpShown, best->holdHp, dt);
    StepTrail(ar, best->ar, best->arShown, best->holdAr, dt);
    return *best;
}

struct StateGuard {
    IDirect3DDevice9* d;
    static constexpr D3DRENDERSTATETYPE kRS[11] = {
        D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_ZENABLE, D3DRS_ZWRITEENABLE,
        D3DRS_CULLMODE, D3DRS_LIGHTING, D3DRS_FOGENABLE, D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE,
        D3DRS_SCISSORTESTENABLE};
    static constexpr D3DTEXTURESTAGESTATETYPE kTSS[4] = {
        D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1};
    DWORD rs[11]{}, tss[4]{}, fvf = 0;
    IDirect3DBaseTexture9* tex = nullptr;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;

    explicit StateGuard(IDirect3DDevice9* dev) : d(dev) {
        for (int i = 0; i < 11; ++i) d->GetRenderState(kRS[i], &rs[i]);
        for (int i = 0; i < 4; ++i) d->GetTextureStageState(0, kTSS[i], &tss[i]);
        d->GetTexture(0, &tex); d->GetFVF(&fvf); d->GetVertexShader(&vs); d->GetPixelShader(&ps);
        d->SetVertexShader(nullptr); d->SetPixelShader(nullptr); d->SetTexture(0, nullptr);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        d->SetRenderState(D3DRS_ZENABLE, FALSE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        d->SetRenderState(D3DRS_LIGHTING, FALSE);
        d->SetRenderState(D3DRS_FOGENABLE, FALSE);
        d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        d->SetFVF(kFVF);
    }
    ~StateGuard() {
        for (int i = 0; i < 11; ++i) d->SetRenderState(kRS[i], rs[i]);
        for (int i = 0; i < 4; ++i) d->SetTextureStageState(0, kTSS[i], tss[i]);
        d->SetTexture(0, tex); if (tex) tex->Release();
        d->SetFVF(fvf);
        d->SetVertexShader(vs); if (vs) vs->Release();
        d->SetPixelShader(ps); if (ps) ps->Release();
    }
};

void __fastcall Hooked_DrawHealthBar(void*, void*, Vec3* pos, float health, float armour, float dist) {
    lightpools::Set(g_mod.light, g_lightCars, &LogLine); // runs on the game thread; polls itself every 250 ms
    const bool dialogOpen = IsSampDialogOpen();
    SyncDialogCursorState(dialogOpen);
    if (dialogOpen && kHideHealthbarsOnDialog) return;
    if (!pos || !std::isfinite(dist) || dist >= kFadeEnd) return;

    float t = (dist <= kFadeStart) ? 1.0f : 1.0f - (dist - kFadeStart) / (kFadeEnd - kFadeStart);
    t = std::max(0.0f, std::min(1.0f, t));
    const DWORD a = static_cast<DWORD>(t * 255.0f);
    if (a == 0) return;

    float k = (dist <= kScaleFrom) ? 0.0f : (dist - kScaleFrom) / (kFadeEnd - kScaleFrom);
    k = std::max(0.0f, std::min(1.0f, k));
    const float s = kScaleNear + (kScaleFar - kScaleNear) * k;

    IDirect3DDevice9* dev = GetDevice();
    if (!dev) return;

    Vec3 world{pos->x, pos->y, dist * 0.047499999f + pos->z + 0.2f};
    Vec3 scr{};
    float w = 0.0f, h = 0.0f;
    if (!reinterpret_cast<CalcScreenCoors_t>(kCalcScreenCoors)(&world, &scr, &w, &h, false, true)) return;

    D3DVIEWPORT9 vp{};
    if (FAILED(dev->GetViewport(&vp))) return;
    if (scr.x < 0 || scr.y < 0 || scr.x > (float)vp.Width || scr.y > (float)vp.Height) return;

    health = std::max(0.0f, std::min(health, 100.0f));
    armour = std::max(0.0f, std::min(armour, 100.0f));
    if (health <= 0.0f && armour <= 0.0f) return;

    const double now = NowSec();
    Tracked& tr = GetTracked(*pos, health, armour, now);

    g_n = 0;
    PushBar(scr.x + g_barX * s, scr.y + (kBaseY + g_barY) * s, health, tr.hpShown, armour, tr.arShown, a, s);
    if (g_n == 0) return;

    StateGuard guard(dev);
    IDirect3DTexture9* disc = GetDiscTex(dev);
    if (!disc) return;
    {
        DWORD a2 = 0, minF = 0, magF = 0;
        dev->GetTextureStageState(0, D3DTSS_ALPHAARG2, &a2);
        dev->GetSamplerState(0, D3DSAMP_MINFILTER, &minF);
        dev->GetSamplerState(0, D3DSAMP_MAGFILTER, &magF);
        dev->SetTexture(0, disc);
        dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        dev->SetFVF(kFVFT);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(g_n / 3), g_buf.data(), sizeof(TLVertexT));
        // back to what the typing bubble's black box expects (texturing off, alpha from the vertex colour)
        dev->SetTexture(0, nullptr);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, a2);
        dev->SetSamplerState(0, D3DSAMP_MINFILTER, minF);
        dev->SetSamplerState(0, D3DSAMP_MAGFILTER, magF);
        dev->SetFVF(kFVF);
    }

    if (g_bubbleAll || IsTypingAt(*pos, now))
    {
        // small icon in the health-bar row, just left of the bar (like SA-MP's hourglass)
        const float isz = (kBubbleW * kBubbleScale + 2.0f * kBubblePad) * s;
        const float barLeft = scr.x + g_barX * s - kStep * s * kSquares * 0.5f;
        DrawBubble(dev, barLeft - isz * 0.5f - 3.0f * s + g_bubbleX * s,
                   scr.y + (kBaseY + g_barY) * s - g_bubbleY * s, a, s, now);
    }
}

using EndScene_t = HRESULT(__stdcall*)(IDirect3DDevice9*);
EndScene_t g_origEndScene = nullptr;
IDirect3DDevice9* g_hookDev = nullptr;   // device whose vtable was hooked. SA-MP later swaps the game's device
                                         // pointer for its proxy, which then calls EndScene on THIS one.
HRESULT __stdcall HookEndScene(IDirect3DDevice9* dev) {
    static bool s_logged = false;
    if (dev == GetDevice() || dev == g_hookDev) {
        if (!s_logged) { s_logged = true; Log("chabar: EndScene hook running"); }
        InterlockedIncrement(&g_beat);
        if (g_mod.ring) reloadring::Draw(dev);
        if (g_mod.screenfx) screenfx::Draw(dev);
    }
    return g_origEndScene(dev);
}

constexpr DWORD kOff_FontHeight_R1 = 0xB3C60;
using FontHeight_t = int(__cdecl*)();
FontHeight_t g_origFontHeight = nullptr;

int __cdecl Hooked_FontHeight() {
    int h = g_origFontHeight();
    if (!kShrinkNametagFont) return h;
    return std::max(6, h - kNametagFontShrink);
}

bool HookFontHeight(uintptr_t base) {
    const uintptr_t addr = base + kOff_FontHeight_R1;
    static const unsigned char sig[10] = {0xA1, 0x44, 0x70, 0xC1, 0x00, 0x3D, 0x00, 0x04, 0x00, 0x00};
    for (int i = 0; i < 1500 && InterlockedCompareExchange(&g_running, 1, 1); ++i) {
        unsigned char cur[sizeof(sig)];
        if (SafeCopy(reinterpret_cast<void*>(addr), cur, sizeof(cur)) && memcmp(cur, sig, sizeof(sig)) == 0) {
            MH_STATUS st = MH_CreateHook(reinterpret_cast<LPVOID>(addr), reinterpret_cast<LPVOID>(&Hooked_FontHeight),
                                         reinterpret_cast<LPVOID*>(&g_origFontHeight));
            if (st == MH_OK) st = MH_EnableHook(reinterpret_cast<LPVOID>(addr));
            Log("chabar: nametag font height hook: %s", MH_StatusToString(st));
            return st == MH_OK;
        }
        Sleep(20);
    }
    Log("chabar: font height signature not found (not R1?)");
    return false;
}

// Kept free of C++ objects so __try is allowed: RemoveCap reads samp.dll code bytes directly.
bool SafeInstallRemoveCap(uintptr_t sampBase) {
    __try { rbcap::Install(sampBase, &LogLine); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void ChatLogsTick() {
    if (InterlockedCompareExchange(&g_chatBusy, 1, 0) != 0) return;
    chatlogs::Tick(true, &LogLine);   // chabar.ini [modules] ChatLogs=1 is the arming switch (SOLS armed it from its server check)
    InterlockedExchange(&g_chatBusy, 0);
}

// Background duties ported from SOLS.asi's worker thread: the CreateFileA guard, the hang watchdog, the chat log copy.
DWORD WINAPI MonitorThread(LPVOID) {
    const DWORD start = GetTickCount();
    DWORD lastGuard = 0, lastAddon = 0;
    while (InterlockedCompareExchange(&g_running, 1, 1)) {
        const DWORD now = GetTickCount();
        // SOLS rescans every 200 ms for the first minute (other ASIs load late), then it stops; every 2 s afterwards is cheap.
        if (g_mod.codsmp && (now - start < 60000 || now - lastGuard >= 2000)) { codsmpguard::Install(&LogLine); lastGuard = now; }
        if (g_mod.watchdog && InterlockedCompareExchange(&g_beatLive, 1, 1)) watchdog::Poll(InterlockedCompareExchange(&g_beat, 0, 0), &LogLine);
        // samp.dll is found later than this thread starts; g_sampBase stays 0 until then. AddonFix::Poll answers true once it has nothing more to watch for.
        if (g_mod.addonfix && g_sampBase && now - lastAddon >= 2000) { if (addonfix::Poll(g_sampBase, &LogLine)) g_mod.addonfix = false; lastAddon = now; }
        if (g_mod.chatlogs) ChatLogsTick();
        Sleep(200);
    }
    return 0;
}

DWORD WINAPI InitThread(LPVOID) {
    Log("chabar: init thread start");
    LoadIni();
    AddVectoredExceptionHandler(1, CrashLog);
    if (MH_Initialize() != MH_OK) { Log("chabar: MH_Initialize failed"); return 0; }
    g_mhInit = true;

    if (g_mod.codsmp || g_mod.watchdog || g_mod.chatlogs || g_mod.addonfix) g_monThread = CreateThread(nullptr, 0, MonitorThread, nullptr, 0, nullptr);

    if (g_mod.early) earlypatches::Run(&LogLine);

    HMODULE samp = nullptr;
    while (InterlockedCompareExchange(&g_running, 1, 1)) {
        samp = GetModuleHandleA("samp.dll");
        if (samp) break;
        Sleep(2);
    }
    if (!samp) { Log("chabar: samp.dll not found"); return 0; }

    auto base = reinterpret_cast<uintptr_t>(samp);
    const LONG ntOff = *reinterpret_cast<LONG*>(base + 0x3C);
    const DWORD ep = *reinterpret_cast<DWORD*>(base + ntOff + 0x28);
    g_sampBase = base;
    g_sampEp = ep;
    Log("chabar: samp.dll entry point 0x%X", ep);

    DWORD off = 0;
    if (ep == kEP_R1) off = kOff_R1;
    else if (ep == kEP_R3_1) off = kOff_R3_1;
    else { Log("chabar: unsupported SA-MP version"); return 0; }

    // Fixes for the game and samp.dll's ComputeDamageResponse hook (R1 addresses).
    for (int i = 0; g_mod.fps && i < 50 && InterlockedCompareExchange(&g_running, 1, 1); ++i) {
        if (fpsfixes::Install(&LogLine)) break;
        Sleep(100);
    }
    if (g_mod.damage && ep == kEP_R1) sampdamagefix::Install(&LogLine);
    if (g_mod.dirt) {
        char p[MAX_PATH]; GetModuleFileNameA(g_self, p, MAX_PATH);
        if (char* dot = strrchr(p, '.')) strcpy_s(dot, p + MAX_PATH - dot, ".ini");
        char rate[32];
        GetPrivateProfileStringA("dirt", "Rate", "1.0", rate, sizeof rate, p);
        dirt::Configure((float)atof(rate), GetPrivateProfileIntA("dirt", "RemoteCars", 1, p) != 0);
        char mpl[32];
        GetPrivateProfileStringA("dirt", "MetresPerLevel", "400", mpl, sizeof mpl, p);
        dirt::ConfigureDrive(GetPrivateProfileIntA("dirt", "DriveBuildup", 1, p) != 0, (float)atof(mpl));
        dirt::ConfigureRemap(GetPrivateProfileIntA("dirt", "RemapFix", 1, p) != 0);
        for (int i = 0; i < 50 && InterlockedCompareExchange(&g_running, 1, 1); ++i) {
            if (dirt::Install(&LogLine)) break;
            Sleep(100);
        }
    }
    
    // Waits up to 30 s for samp.dll to be unpacked, so it runs after the fixes above.
    if (ep == kEP_R1) HookFontHeight(base);

    while (InterlockedCompareExchange(&g_running, 1, 1) && !GetDevice()) Sleep(100);
    Sleep(1000);

    MH_STATUS st = MH_CreateHook(reinterpret_cast<LPVOID>(base + off), reinterpret_cast<LPVOID>(&Hooked_DrawHealthBar), nullptr);
    if (st != MH_OK) { Log("chabar: MH_CreateHook failed: %s", MH_StatusToString(st)); return 0; }
    st = MH_EnableHook(reinterpret_cast<LPVOID>(base + off));
    if (st != MH_OK) { Log("chabar: MH_EnableHook failed: %s", MH_StatusToString(st)); return 0; }
    g_hooked = true;
    Log("chabar: hook OK at samp.dll+0x%X", off);

    // samp.dll is certainly unpacked here; Labels checks its own signature and logs if it does not match.
    if (g_mod.labels) labels::Install(base, &LogLine, &MarkTyping);
    // RemoveBuilding list: offsets are samp 0.3.DL R1 only; Install() also checks the code bytes and the image size.
    if (g_mod.rbcap) {
        if (ep != kEP_R1) Log("chabar: rbcap: not installed (its offsets are for the R1 entry point 0x%X, this is 0x%X)", kEP_R1, ep);
        else if (!SafeInstallRemoveCap(base)) Log("chabar: rbcap: install faulted while reading samp.dll -- not installed");
    }

    // Game-code patches, each signature-checked inside Install(); ClientFixes also checks samp.dll code bytes (0.3.DL R1).
    if (g_mod.clientfixes) clientfixes::Install(base, &LogLine);
    if (g_mod.alphafix) alphafix::Install(&LogLine);
    // Ported from SOLS.asi (raw GTA SA 1.0 US addresses, each signature-checked inside Install()).
    if (g_mod.stockguards) stockguards::Install(&LogLine);

    reloadring::SetTest(g_testDraw);
    reloadring::SetLog(&LogLine);
    if (g_mod.ring || g_mod.watchdog) {
        IDirect3DDevice9* dev = GetDevice();
        void** vt = dev ? *reinterpret_cast<void***>(dev) : nullptr;
        g_hookDev = dev;
        if (vt && MH_CreateHook(vt[42], reinterpret_cast<LPVOID>(&HookEndScene), reinterpret_cast<LPVOID*>(&g_origEndScene)) == MH_OK
            && MH_EnableHook(vt[42]) == MH_OK) { InterlockedExchange(&g_beatLive, 1); Log("chabar: EndScene hook OK"); }
        else Log("chabar: EndScene hook FAILED (reload ring and hang watchdog unavailable)");
    }
    return 0;
}

} // namespace

// ---- export (GetProcAddress "Chabar_MarkTyping" from another ASI/CLEO plugin) ----
// extern "C" + __stdcall decorates the symbol as _Name@N, so it is exported under its plain name.
#pragma comment(linker, "/EXPORT:Chabar_MarkTyping=_Chabar_MarkTyping@12")

// Call about every 0.2 s with the world position of a player who is typing.
extern "C" void __stdcall Chabar_MarkTyping(float x, float y, float z) { MarkTyping(x, y, z); }

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = hModule;
        DisableThreadLibraryCalls(hModule);
        g_initThread = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
    } else if (reason == DLL_PROCESS_DETACH) {
        InterlockedExchange(&g_running, 0);
        if (g_mod.chatlogs && InterlockedCompareExchange(&g_chatBusy, 1, 0) == 0) { chatlogs::Flush(); InterlockedExchange(&g_chatBusy, 0); }
        labels::Uninstall();
        screenfx::Release();
        if (g_mhInit) { MH_DisableHook(MH_ALL_HOOKS); MH_Uninitialize(); g_mhInit = false; g_hooked = false; }
        if (g_initThread) { CloseHandle(g_initThread); g_initThread = nullptr; }
        if (g_monThread) { CloseHandle(g_monThread); g_monThread = nullptr; }
    }
    return TRUE;
}