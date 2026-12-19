// LowGfx: caps the world LOD scale and can switch grass off. The decision logic is LowGfxCore.h (pure, no game access).
// Both game addresses come from chabar.ini because they are not in any file I was given -- nothing is patched until
// they are set, and the grass site is only written if its bytes are exactly the ones LowGfxCore.h expects.
#include "LowGfx.h"
#include "LowGfxCore.h"
#include "GameSites.h"
#include "IniParse.h"

#include <windows.h>

namespace lowgfx {
namespace {

struct Cfg {
    bool grassOff = false;
    int lodMeters = 0;         // 0 = follow the menu scale
    int lodCapPct = 0;         // 0 = no cap, else 50..100
    uintptr_t grassSite = 0;   // address of the 6-byte `jz near` in the grass render
    uintptr_t lodScale = 0;    // address of the float LOD distance scale the game reads
} g_cfg;

void (*g_log)(const char*) = nullptr;
bool g_isOff = false;
float g_menuScale = 1.0f;
bool g_haveMenu = false;

bool Addr(const char* ini, const char* key, uintptr_t& out) {
    char v[32] = {};
    GetPrivateProfileStringA("lowgfx", key, "", v, sizeof v, ini);
    uint32_t a = 0;
    if (!v[0] || !iniparse::ParseUnsigned(v, a)) return false;
    out = a;
    return true;
}

DWORD WINAPI Worker(LPVOID) {
    for (;;) {
        Sleep(500);
        if (g_cfg.lodScale && (g_cfg.lodMeters > 0 || g_cfg.lodCapPct > 0)) {
            float cur = 0.0f;
            if (SafeRead(reinterpret_cast<const void*>(g_cfg.lodScale), cur) && cur > 0.0f && cur < 10.0f) {
                if (!g_haveMenu) { g_menuScale = cur; g_haveMenu = true; }
                const float want = LodTarget(g_cfg.lodMeters, g_menuScale, g_cfg.lodCapPct);
                if (want != cur) SafeCopy(&want, reinterpret_cast<void*>(g_cfg.lodScale), sizeof want);
            }
        }
        if (g_cfg.grassSite) {
            const uint8_t* mem = reinterpret_cast<const uint8_t*>(g_cfg.grassSite);
            uint8_t cur[kGrassLen] = {};
            if (SafeCopy(mem, cur, kGrassLen)) {
                const uint8_t* bytes = nullptr;
                switch (Grass(g_cfg.grassOff, g_isOff, cur, bytes)) {
                case kGrassWrite:
                    spike::execute_while_frozen([&] { gamesites::WriteCode(g_cfg.grassSite, bytes, kGrassLen); },
                                                [](spike::ThreadId, spike::ThreadHandle, spike::ThreadContext) {});
                    gamesites::Logf(g_log, "lowgfx: grass %s", g_cfg.grassOff ? "off" : "on");
                    break;
                case kGrassForeign:
                    gamesites::Logf(g_log, "lowgfx: bytes at 0x%X are not the expected grass branch -- left alone", static_cast<unsigned>(g_cfg.grassSite));
                    g_cfg.grassSite = 0;
                    break;
                default: break;
                }
            }
        }
    }
}

}  // namespace

void LoadConfig(const char* ini) {
    g_cfg.grassOff = GetPrivateProfileIntA("lowgfx", "GrassOff", 0, ini) != 0;
    g_cfg.lodMeters = static_cast<int>(GetPrivateProfileIntA("lowgfx", "LodMeters", 0, ini));
    g_cfg.lodCapPct = static_cast<int>(GetPrivateProfileIntA("lowgfx", "LodCapPercent", 0, ini));
    Addr(ini, "GrassSite", g_cfg.grassSite);
    Addr(ini, "LodScaleAddr", g_cfg.lodScale);
}

bool Install(void (*log)(const char* line)) {
    g_log = log;
    const bool lod = g_cfg.lodScale && (g_cfg.lodMeters > 0 || g_cfg.lodCapPct > 0);
    const bool grass = g_cfg.grassSite != 0;
    if (!lod && !grass) {
        gamesites::Logf(log, "lowgfx: nothing to do (set GrassSite / LodScaleAddr in chabar.ini [lowgfx])");
        return false;
    }
    g_isOff = false;   // the game starts with grass on
    HANDLE h = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    if (h) CloseHandle(h);
    gamesites::Logf(log, "lowgfx: on (lod %s, grass site %s)", lod ? "yes" : "no", grass ? "yes" : "no");
    return h != nullptr;
}

}  // namespace lowgfx
