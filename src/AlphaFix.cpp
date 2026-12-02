
#include "AlphaFix.h"
#include "AlphaFixCore.h"

#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "spike_abi.h"

namespace alphafix {
namespace {

constexpr uintptr_t kFnRenderScene = 0x53DF40;
constexpr uintptr_t kFnRenderWater = 0x6EF650;
constexpr uintptr_t kFnDrawIndexed = 0x7FA320;
constexpr uintptr_t kFnDraw        = 0x7FA360;
constexpr uintptr_t kFnGetRs       = 0x7FC320;
constexpr uintptr_t kFnSetRs       = 0x7FC2D0;

const uint8_t kSceneHead[9] = { 0xD9, 0x05, 0x2C, 0x13, 0xC8, 0x00, 0x83, 0xEC, 0x08 };
const uint8_t kWaterHead[7] = { 0x83, 0xEC, 0x5C, 0x53, 0x55, 0x56, 0x57 };
const uint8_t kDrawIndexedHead[9] = { 0xE8, 0xDB, 0x1E, 0x00, 0x00, 0x8B, 0x54, 0x24, 0x18 };
const uint8_t kDrawHead[9]        = { 0xE8, 0x9B, 0x1E, 0x00, 0x00, 0x8B, 0x54, 0x24, 0x0C };

constexpr uint32_t kRsZEnable = 7, kRsZWrite = 14, kRsZFunc = 23, kRsAlphaTest = 15, kRsSrcBlend = 19, kRsDestBlend = 20,
                   kRsAlphaRef = 24, kRsAlphaFunc = 25, kRsBlend = 27;

using SceneFn       = void(__cdecl*)();
using DrawIndexedFn = void(__cdecl*)(uint32_t, int32_t, uint32_t, uint32_t, uint32_t, uint32_t);
using DrawFn        = void(__cdecl*)(uint32_t, uint32_t, uint32_t);
using GetRsFn       = void(__cdecl*)(uint32_t, void*);
using SetRsFn       = void(__cdecl*)(uint32_t, uint32_t);

const GetRsFn RsGet = reinterpret_cast<GetRsFn>(kFnGetRs);
const SetRsFn RsSet = reinterpret_cast<SetRsFn>(kFnSetRs);

SafetyHookInline g_sceneHook{}, g_waterHook{}, g_drawIndexedHook{}, g_drawHook{};
void (*g_log)(const char* line) = nullptr;

bool  g_on = false;
DWORD g_since = 0;
bool  g_counted = false;
uint32_t g_draws = 0, g_splits = 0;

uint32_t Rs(uint32_t state) {
    uint32_t v = 0;
    RsGet(state, &v);
    return v;
}

bool Split(States& s) {
    if (!g_on) return false;
    g_draws++;
    s.blend = Rs(kRsBlend);
    if (!s.blend) return false;
    s.alphaTest = Rs(kRsAlphaTest); s.zEnable = Rs(kRsZEnable); s.zWrite = Rs(kRsZWrite);
    s.srcBlend = Rs(kRsSrcBlend); s.destBlend = Rs(kRsDestBlend); s.alphaFunc = Rs(kRsAlphaFunc); s.alphaRef = Rs(kRsAlphaRef);
    if (!ShouldSplit(s)) return false;
    g_splits++;
    return true;
}

void PassSolid()  { RsSet(kRsAlphaFunc, kCmpGreaterEqual); RsSet(kRsAlphaRef, kSolid); }
constexpr uint32_t kCmpLessEqual = 4;
void PassSoft(const States& s, uint32_t zFunc) {
    RsSet(kRsAlphaFunc, s.alphaFunc); RsSet(kRsAlphaRef, s.alphaRef); RsSet(kRsZWrite, FALSE);
    if (zFunc == kCmpLessEqual) RsSet(kRsZFunc, kCmpLess);
}
void Restore(const States& s, uint32_t zFunc) { RsSet(kRsZWrite, s.zWrite); RsSet(kRsZFunc, zFunc); }

void __cdecl HookDrawIndexed(uint32_t prim, int32_t base, uint32_t minIndex, uint32_t verts, uint32_t start, uint32_t count) {
    const auto draw = g_drawIndexedHook.original<DrawIndexedFn>();
    States s{};
    if (!Split(s)) { draw(prim, base, minIndex, verts, start, count); return; }
    const uint32_t zFunc = Rs(kRsZFunc);
    PassSolid(); draw(prim, base, minIndex, verts, start, count);
    PassSoft(s, zFunc); draw(prim, base, minIndex, verts, start, count);
    Restore(s, zFunc);
}

void __cdecl HookDraw(uint32_t prim, uint32_t start, uint32_t count) {
    const auto draw = g_drawHook.original<DrawFn>();
    States s{};
    if (!Split(s)) { draw(prim, start, count); return; }
    const uint32_t zFunc = Rs(kRsZFunc);
    PassSolid(); draw(prim, start, count);
    PassSoft(s, zFunc); draw(prim, start, count);
    Restore(s, zFunc);
}

void __cdecl HookRenderScene() {
    g_on = true;
    g_draws = g_splits = 0;
    g_sceneHook.original<SceneFn>()();
    g_on = false;
    if (!g_counted && GetTickCount() - g_since > 10000) {
        g_counted = true;
        if (g_log) {
            char line[128];
            std::snprintf(line, sizeof line, "alphafix: %u of %u world draws went in two passes this frame", g_splits, g_draws);
            g_log(line);
        }
    }
}

void __cdecl HookRenderWater() {
    const bool on = g_on;
    g_on = false;
    g_waterHook.original<SceneFn>()();
    g_on = on;
}

bool Expect(uintptr_t at, const uint8_t* code, size_t n) {
    uint8_t now[16] = {};
    return n <= sizeof now && SafeCopy(reinterpret_cast<const void*>(at), now, n) && std::memcmp(now, code, n) == 0;
}

}

void Install(void (*log)(const char* line)) {
    static bool s_tried = false;
    if (s_tried) return;
    s_tried = true;
    g_log = log;
    const char* odd = !Expect(kFnRenderScene, kSceneHead, sizeof kSceneHead) ? "RenderScene"
                    : !Expect(kFnRenderWater, kWaterHead, sizeof kWaterHead) ? "CWaterLevel::RenderWater"
                    : !Expect(kFnDrawIndexed, kDrawIndexedHead, sizeof kDrawIndexedHead) ? "_rwD3D9DrawIndexedPrimitive"
                    : !Expect(kFnDraw, kDrawHead, sizeof kDrawHead) ? "_rwD3D9DrawPrimitive" : nullptr;
    if (odd) {
        if (log) { char line[160]; std::snprintf(line, sizeof line, "alphafix: %s is not the 1.0 US code (another mod's hook?) -- cut-out fringes left alone", odd); log(line); }
        return;
    }
    g_drawIndexedHook = safetyhook::create_inline(reinterpret_cast<void*>(kFnDrawIndexed), reinterpret_cast<void*>(&HookDrawIndexed));
    g_drawHook        = safetyhook::create_inline(reinterpret_cast<void*>(kFnDraw), reinterpret_cast<void*>(&HookDraw));
    g_waterHook       = safetyhook::create_inline(reinterpret_cast<void*>(kFnRenderWater), reinterpret_cast<void*>(&HookRenderWater));
    g_sceneHook       = safetyhook::create_inline(reinterpret_cast<void*>(kFnRenderScene), reinterpret_cast<void*>(&HookRenderScene));
    if (!g_drawIndexedHook || !g_drawHook || !g_waterHook || !g_sceneHook) {
        Uninstall();
        if (log) log("alphafix: hooks FAILED -- cut-out fringes left alone");
        return;
    }
    g_since = GetTickCount();
    if (log) log("alphafix: cut-outs drawn in two passes (no sky fringes); chabar.ini [modules] AlphaFix=0 turns it off");
}

void Uninstall() {
    g_sceneHook.reset();
    g_on = false;
    g_waterHook.reset();
    g_drawHook.reset();
    g_drawIndexedHook.reset();
}

}
