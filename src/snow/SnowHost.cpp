// Own glue between chabar.asi and the snow module: ini, hotkey, render hook. No server link of any kind.
#include "Snow.h"
#include "../GameSites.h"

#include <windows.h>
#include <cstdlib>

namespace snow {
namespace {

struct Cfg {
    bool enabled = true;
    float fall = 0.60f, cover = 0.40f, sky = 0.70f, wind = 0.30f, frost = 0.20f;
    float fadeSeconds = 5.0f;
    int mode = 0;          // 0 on, 1 low, 2 off
    int toggleKey = 0;     // virtual-key code, 0 = none
} g_cfg;

void (*g_log)(const char*) = nullptr;
using VoidFn = void(__cdecl*)();
VoidFn g_prevRender = nullptr;
constexpr uintptr_t kSiteRender = 0x726AD0;   // same `call` BulletTraces uses; we chain to whoever owns it

float Pct(const char* ini, const char* key, int def) {
    int v = static_cast<int>(GetPrivateProfileIntA("snow", key, def, ini));
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    return v / 100.0f;
}

void PollKey() {
    static bool down = false;
    if (!g_cfg.toggleKey) return;
    const bool now = (GetAsyncKeyState(g_cfg.toggleKey) & 0x8000) != 0 && (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    if (now && !down) {
        SetEnabled(!Enabled());
        gamesites::Logf(g_log, "snow: %s (hotkey)", Enabled() ? "on" : "off");
    }
    down = now;
}

void __cdecl HookRender() {
    FrameBegin();
    if (g_prevRender) g_prevRender();
    PollKey();
    Render();
    FrameEnd();
}

}  // namespace

void Configure(const char* ini, void (*log)(const char*)) {
    g_log = log;
    Init(log);
    g_cfg.enabled = GetPrivateProfileIntA("snow", "Enabled", 1, ini) != 0;
    g_cfg.fall = Pct(ini, "Fall", 60);
    g_cfg.cover = Pct(ini, "Cover", 40);
    g_cfg.sky = Pct(ini, "Sky", 70);
    g_cfg.wind = Pct(ini, "Wind", 30);
    g_cfg.frost = Pct(ini, "Frost", 20);
    g_cfg.fadeSeconds = static_cast<float>(GetPrivateProfileIntA("snow", "FadeSeconds", 5, ini));
    g_cfg.mode = static_cast<int>(GetPrivateProfileIntA("snow", "Mode", 0, ini));   // 0 on, 1 low, 2 off
    char key[16] = {};
    GetPrivateProfileStringA("snow", "ToggleKey", "0", key, sizeof key, ini);       // e.g. 0x4E (N): Ctrl+N toggles
    g_cfg.toggleKey = static_cast<int>(std::strtol(key, nullptr, 0));
    SetEnabled(g_cfg.enabled);
}

bool Start() {
    uintptr_t target = 0;
    if (!gamesites::ReadCallTarget(kSiteRender, target)) {
        gamesites::Logf(g_log, "snow: 0x%X is not the expected call (not gta_sa.exe 1.0 US?) -- snow not started", static_cast<unsigned>(kSiteRender));
        return false;
    }
    State s{ g_cfg.fall, g_cfg.cover, g_cfg.sky, g_cfg.wind, g_cfg.frost };
    Apply(s, g_cfg.fadeSeconds, g_cfg.mode);          // installs the timecycle + ground hooks
    g_prevRender = reinterpret_cast<VoidFn>(target);
    if (!gamesites::WriteCallTarget(kSiteRender, reinterpret_cast<uintptr_t>(&HookRender))) {
        g_prevRender = nullptr;
        gamesites::Logf(g_log, "snow: could not patch the render call -- snow not started");
        return false;
    }
    gamesites::Logf(g_log, "snow: on (fall %.2f cover %.2f sky %.2f wind %.2f frost %.2f, mode %d)", s.fall, s.cover, s.sky, s.wind, s.frost, g_cfg.mode);
    return true;
}

}  // namespace snow
