// Trimmed from the full Labels module: only the nametag-marker part is kept.
// Dropped: head-following of self/actor labels (needed plugin-sdk CPed/CCamera), server-trust gating,
// flags, and the D3D texture path for the typing bubble (main.cpp already draws its own bubble).
#include "Labels.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "spike_abi.h"   // SafeCopy + safetyhook

namespace labels {
namespace {

// samp.dll offsets below are from the 0.3DL R1 build the original module was written for.
// The signature check in Install() refuses to hook anything that doesn't match.
constexpr uintptr_t kLabelDraw = 0x6B6D0, kLabelLos = 0x6B650, kVec3Project = 0xC7340;
constexpr uintptr_t kProjArg = 0x17EC40, kViewArg = 0x17EC00;
constexpr uintptr_t kFonts = 0x2ACA2C, kFontsMeasure = 0x6ACF0, kStripColours = 0xB5C00;
constexpr uintptr_t kDeathWindow = 0x2ACA18, kAuxMade = 0x14B, kAuxFont = 0x14F, kAuxBoxFont = 0x153, kAuxMake = 0x695F0;
const uint8_t kLabelDrawHead[11] = { 0x83, 0xEC, 0x64, 0x53, 0x56, 0x57, 0x8B, 0xF9, 0x83, 0x3F, 0x00 };
constexpr char kIconMarker[] = "{FAFA0";
constexpr uint32_t kBoxColour = 0xFF000000u, kGlyphColour = 0xFFE3E1E3u;
constexpr unsigned kIconFormat = 0x105, kCalcRect = 0x400;
constexpr int kIconGap = 2;
constexpr unsigned kDrawTextSlot = 14, kGetViewportSlot = 48;

struct Vec3 { float x, y, z; };
struct Viewport { DWORD x, y, w, h; float minZ, maxZ; };
using LabelDrawFn   = void(__thiscall*)(void* label, Vec3* pos, char* text, uint32_t argb, BOOL shadow, BOOL los);
using LosFn         = BOOL(__thiscall*)(void* label, float x, float y, float z);
using ProjectFn     = Vec3*(__stdcall*)(Vec3* out, const Vec3* v, const Viewport* vp, const void* proj, const void* view, const float* world);
using MeasureFn     = void(__thiscall*)(void* fonts, SIZE* out, const char* text, unsigned fmt);
using StripFn       = void(__cdecl*)(char* text);
using MakeAuxFn     = void(__thiscall*)(void* deathWindow);
using GetViewportFn = HRESULT(__stdcall*)(void* device, Viewport* vp);
using DrawTextFn    = int(__stdcall*)(void* font, void* sprite, const char* text, int count, RECT* rc, unsigned fmt, uint32_t colour);

SafetyHookInline g_iconHook;
uintptr_t g_samp = 0;
void (*g_log)(const char*) = nullptr;
TypingFn g_onTyping = nullptr;
volatile bool g_hideTyping = false;

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(line);
}

DrawTextFn DrawTextOf(void* font) {
    return reinterpret_cast<DrawTextFn>((*reinterpret_cast<void***>(font))[kDrawTextSlot]);
}

SIZE MeasureLine(void* fonts, const char* start) {
    const char* end = std::strchr(start, '\n');
    char buf[256];
    size_t len = end ? static_cast<size_t>(end - start) : std::strlen(start);
    if (len >= sizeof buf) len = sizeof buf - 1;
    std::memcpy(buf, start, len);
    buf[len] = '\0';
    reinterpret_cast<StripFn>(g_samp + kStripColours)(buf);
    SIZE sz = {};
    reinterpret_cast<MeasureFn>(g_samp + kFontsMeasure)(fonts, &sz, buf[0] ? buf : " ", 0);
    if (!buf[0]) sz.cx = 0;
    return sz;
}

// Hourglass glyph, left of the bar row under the nametag line that holds the marker.
void DrawAfkAt(void* label, const Vec3* pos, const char* text, const char* mark, BOOL los) {
    void* device = *reinterpret_cast<void**>(label);
    void* sprite = reinterpret_cast<void**>(label)[1];
    if (!device || !sprite) return;
    if (los && !reinterpret_cast<LosFn>(g_samp + kLabelLos)(label, pos->x, pos->y, pos->z)) return;
    Viewport vp = {};
    reinterpret_cast<GetViewportFn>((*reinterpret_cast<void***>(device))[kGetViewportSlot])(device, &vp);
    static const float kIdentity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    Vec3 s = {};
    reinterpret_cast<ProjectFn>(g_samp + kVec3Project)(&s, pos, &vp,
        reinterpret_cast<const void*>(g_samp + kProjArg), reinterpret_cast<const void*>(g_samp + kViewArg), kIdentity);
    if (!(s.z <= 1.0f)) return;

    void* fonts = *reinterpret_cast<void**>(g_samp + kFonts);
    uint8_t* dw = *reinterpret_cast<uint8_t**>(g_samp + kDeathWindow);
    if (!fonts || !dw) return;
    const char* start = mark;
    while (start > text && start[-1] != '\n') start--;
    int line = 0;
    for (const char* c = text; c < start; c++) line += (*c == '\n');
    const SIZE name = MeasureLine(fonts, start);
    if (name.cy <= 0) return;
    const char* next = std::strchr(start, '\n');
    const SIZE bar = next ? MeasureLine(fonts, next + 1) : SIZE{};
    const int barW = bar.cx > 0 ? bar.cx : name.cx;

    if (!*reinterpret_cast<BOOL*>(dw + kAuxMade)) reinterpret_cast<MakeAuxFn>(g_samp + kAuxMake)(dw);
    void* glyphFont = *reinterpret_cast<void**>(dw + kAuxFont);
    void* boxFont = *reinterpret_cast<void**>(dw + kAuxBoxFont);
    if (!glyphFont || !boxFont) return;
    RECT box = {};
    DrawTextOf(boxFont)(boxFont, nullptr, "C", 1, &box, kIconFormat | kCalcRect, kBoxColour);

    const int l = static_cast<int>(s.x) - barW / 2 - kIconGap - (box.right - box.left) / 2;
    const int t = static_cast<int>(s.y) + (line + 1) * name.cy + (box.bottom - box.top) / 2;
    RECT r = { l, t, l + 1, t + 2 };
    DrawTextOf(boxFont)(boxFont, nullptr, "C", 1, &r, kIconFormat, kBoxColour);
    RECT g = { l - 1, t - 2, l + 1, t + 2 };
    DrawTextOf(glyphFont)(glyphFont, nullptr, "E", 1, &g, kIconFormat, kGlyphColour);
}

void HandleMarker(void* label, Vec3* pos, char* text, BOOL los) {
    __try {
        const char* mark = std::strstr(text, kIconMarker);
        if (!mark || (mark[6] != '1' && mark[6] != '2') || mark[7] != '}') return;
        if (mark[6] == '2') {                       // typing: let chabar draw its own bubble
            if (!g_hideTyping && g_onTyping) g_onTyping(pos->x, pos->y, pos->z);
            return;
        }
        DrawAfkAt(label, pos, text, mark, los);     // afk
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static DWORD s_said = 0;
        if (!s_said || GetTickCount() - s_said >= 60000) {
            s_said = GetTickCount();
            Logf("labels: nametag marker handling faulted");
        }
    }
}

void __fastcall HookLabelDraw(void* label, void*, Vec3* pos, char* text, uint32_t argb, BOOL shadow, BOOL los) {
    g_iconHook.original<LabelDrawFn>()(label, pos, text, argb, shadow, los);
    if (label && pos && text) HandleMarker(label, pos, text, los);
}

}

void Install(uintptr_t sampBase, void (*log)(const char* line), TypingFn onTyping) {
    static bool s_tried = false;
    if (s_tried || !sampBase) return;
    s_tried = true;
    g_samp = sampBase;
    g_log = log;
    g_onTyping = onTyping;
    uint8_t head[sizeof kLabelDrawHead] = {};
    if (!SafeCopy(reinterpret_cast<const void*>(sampBase + kLabelDraw), head, sizeof head) || std::memcmp(head, kLabelDrawHead, sizeof head) != 0) {
        Logf("labels: samp's label text draw is not where 0.3DL R1 has it -- no hourglass / typing marker from nametags");
        return;
    }
    g_iconHook = safetyhook::create_inline(reinterpret_cast<void*>(sampBase + kLabelDraw), reinterpret_cast<void*>(&HookLabelDraw));
    Logf("labels: label text draw hook %s (afk glyph + typing marker)", static_cast<bool>(g_iconHook) ? "ok" : "FAILED");
}

void SetHideTyping(bool hide) { g_hideTyping = hide; }

void Uninstall() { g_iconHook.reset(); }

}
