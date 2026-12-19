#include "Snow.h"

#include <plugin.h>
#include "CCamera.h"
#include "CClock.h"
#include "CColourSet.h"
#include "CGame.h"
#include "CMenuManager.h"
#include "CTimeCycle.h"
#include "CTimer.h"

#include <windows.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "SnowParts.h"

namespace snow {
namespace {

constexpr uint8_t kOp = 92, kAckFail = 0, kAckInfo = 1, kActOff = 0, kActSet = 1, kActStat = 2, kActPerf = 3;
constexpr uintptr_t kFnTimeCycleUpdate = 0x561760, kRain = 0xC81324, kWetRoads = 0xC81308, kBelowHorizon = 0xB7CB10;
constexpr float kIndoorsZ = 900.0f;
constexpr float kSlowFrame = 37.0f, kFineFrame = 34.5f, kFallBudget = 2.0f, kFallFine = 1.2f, kQualityFloor = 0.3f, kQualityLow = 0.4f;
constexpr int kHours = 8;
enum Mode : uint8_t { MODE_ON, MODE_LOW, MODE_OFF };
const char* const kModeName[] = { "on", "low", "off" };
const float kHour[kHours + 1] = { 0.0f, 5.0f, 6.0f, 7.0f, 12.0f, 19.0f, 20.0f, 22.0f, 24.0f };

struct Look { float amb[3], obj[3], top[3], bottom[3], core[3], corona[3], low[3], under[3], water[4], sun; };

const Look kClear[kHours] = {
    { { 14, 16, 34 }, { 60, 72, 120 },   { 3, 5, 16 },      { 10, 14, 34 },    { 200, 215, 255 }, { 20, 24, 40 },    { 22, 26, 44 },    { 20, 24, 40 },    { 16, 22, 38, 235 },    1.0f },
    { { 18, 20, 40 }, { 84, 92, 140 },   { 16, 22, 52 },    { 54, 58, 96 },    { 0, 0, 0 },       { 0, 0, 0 },       { 48, 50, 78 },    { 58, 60, 90 },    { 30, 40, 64, 230 },    1.0f },
    { { 24, 24, 44 }, { 126, 122, 160 }, { 62, 84, 160 },   { 196, 168, 190 }, { 255, 214, 190 }, { 255, 180, 170 }, { 150, 130, 160 }, { 170, 150, 170 }, { 60, 80, 116, 220 },   4.4f },
    { { 28, 28, 44 }, { 160, 160, 188 }, { 92, 132, 214 },  { 214, 204, 222 }, { 255, 240, 226 }, { 255, 220, 206 }, { 190, 190, 214 }, { 214, 212, 228 }, { 84, 112, 150, 215 },  5.4f },
    { { 34, 36, 50 }, { 176, 182, 204 }, { 104, 152, 228 }, { 196, 216, 244 }, { 255, 251, 246 }, { 200, 216, 255 }, { 206, 214, 234 }, { 224, 230, 244 }, { 92, 130, 172, 205 },  6.2f },
    { { 26, 24, 40 }, { 140, 132, 164 }, { 58, 74, 148 },   { 214, 150, 150 }, { 255, 196, 150 }, { 255, 140, 120 }, { 170, 120, 140 }, { 190, 140, 150 }, { 62, 72, 110, 215 },   4.6f },
    { { 20, 20, 40 }, { 92, 94, 146 },   { 24, 32, 78 },    { 96, 84, 126 },   { 224, 120, 90 },  { 200, 90, 90 },   { 80, 68, 100 },   { 86, 76, 108 },   { 30, 38, 68, 225 },    2.2f },
    { { 16, 18, 38 }, { 70, 80, 130 },   { 6, 9, 26 },      { 20, 26, 54 },    { 200, 215, 255 }, { 20, 24, 40 },    { 34, 38, 62 },    { 34, 38, 60 },    { 20, 28, 50, 232 },    1.0f },
};

const Look kStorm[kHours] = {
    { { 20, 22, 32 }, { 92, 100, 124 },  { 22, 25, 32 },    { 42, 43, 49 },    { 0, 0, 0 }, { 0, 0, 0 }, { 40, 42, 50 },    { 34, 36, 43 },    { 34, 40, 50, 225 },   1.0f },
    { { 24, 26, 34 }, { 104, 110, 130 }, { 40, 43, 52 },    { 58, 61, 70 },    { 0, 0, 0 }, { 0, 0, 0 }, { 58, 61, 70 },    { 50, 53, 62 },    { 48, 56, 68, 220 },   1.0f },
    { { 28, 30, 36 }, { 130, 134, 146 }, { 92, 97, 106 },   { 116, 120, 128 }, { 0, 0, 0 }, { 0, 0, 0 }, { 108, 112, 120 }, { 96, 100, 108 },  { 78, 88, 100, 212 },  1.0f },
    { { 32, 33, 38 }, { 152, 156, 164 }, { 142, 148, 157 }, { 164, 169, 176 }, { 0, 0, 0 }, { 0, 0, 0 }, { 152, 157, 165 }, { 134, 140, 149 }, { 104, 116, 128, 205 }, 1.0f },
    { { 36, 38, 42 }, { 172, 176, 184 }, { 176, 183, 192 }, { 196, 202, 210 }, { 0, 0, 0 }, { 0, 0, 0 }, { 186, 192, 200 }, { 166, 172, 181 }, { 124, 136, 148, 200 }, 1.0f },
    { { 32, 31, 36 }, { 138, 136, 146 }, { 112, 110, 116 }, { 138, 134, 138 }, { 0, 0, 0 }, { 0, 0, 0 }, { 126, 122, 128 }, { 110, 107, 114 }, { 86, 90, 100, 208 },  1.0f },
    { { 26, 26, 34 }, { 112, 114, 132 }, { 62, 63, 72 },    { 84, 82, 88 },    { 0, 0, 0 }, { 0, 0, 0 }, { 74, 73, 80 },    { 64, 64, 72 },    { 56, 60, 72, 216 },   1.0f },
    { { 22, 24, 32 }, { 98, 104, 126 },  { 28, 30, 38 },    { 49, 49, 56 },    { 0, 0, 0 }, { 0, 0, 0 }, { 46, 47, 55 },    { 40, 42, 50 },    { 38, 44, 55, 223 },   1.0f },
};

void (*g_log)(const char*) = nullptr;
bool      g_enabled = true;      // local on/off (ini + hotkey); there is no server gate any more
SafetyHookInline g_update{};
State     g_now{}, g_want{}, g_rate{}, g_seen{};
Mode      g_mode = MODE_ON;
bool      g_ready = false;
ULONGLONG g_last = 0;
float     g_light = 1.0f;
int       g_faults = 0;
float     g_frame = 16.0f, g_quality = 1.0f, g_qualityWant = 1.0f;
double    g_frameAt = 0.0, g_judgeAt = 0.0, g_freq = 0.0, g_clock = 0.0, g_clockAt = 0.0;

bool Live() { return g_ready && g_enabled; }
bool Any(const State& s) { return s.fall > 0.0f || s.cover > 0.0f || s.sky > 0.0f || s.frost > 0.0f; }

float Best() { return g_mode == MODE_LOW ? kQualityLow : 1.0f; }

void See() {
    g_seen = g_now;
    if (g_mode == MODE_LOW) g_seen.frost = 0.0f;
    if (g_mode == MODE_OFF) g_seen.fall = g_seen.cover = g_seen.frost = 0.0f;
}

void SetMode(uint8_t mode) {
    g_mode = mode == MODE_LOW || mode == MODE_OFF ? static_cast<Mode>(mode) : MODE_ON;
    g_quality = g_qualityWant = Best();
}

Look MixLook(const Look& a, const Look& b, float t) {
    Look r;
    const float* x = reinterpret_cast<const float*>(&a);
    const float* y = reinterpret_cast<const float*>(&b);
    float* o = reinterpret_cast<float*>(&r);
    for (size_t i = 0; i < sizeof(Look) / sizeof(float); i++) o[i] = Mix(x[i], y[i], t);
    return r;
}

Look LookAt(const Look* table, float hour) {
    int i = 0;
    while (i < kHours - 1 && hour >= kHour[i + 1]) i++;
    return MixLook(table[i], table[(i + 1) % kHours], Clamp01((hour - kHour[i]) / (kHour[i + 1] - kHour[i])));
}

void Pull(float& v, float to, float t) { v = Mix(v, to, t); }
void Pull(unsigned short& v, float to, float t) { v = static_cast<unsigned short>(Mix(static_cast<float>(v), to, t) + 0.5f); }

template <class T> void Pull3(T& r, T& g, T& b, const float* to, float t) {
    Pull(r, to[0], t);
    Pull(g, to[1], t);
    Pull(b, to[2], t);
}

void CoolFilter(float& r, float& g, float& b, float& a, float t) {
    const float grey = (r + g + b) / 3.0f;
    const float cold[3] = { grey * 0.94f, grey, grey * 1.1f };
    Pull3(r, g, b, cold, t * 0.75f);
    a *= 1.0f - 0.18f * t;
}

void Paint(CColourSet& c) {
    const float t = g_now.sky * 0.92f;
    if (t <= 0.0f) return;
    const float storm = Clamp01(g_now.fall * 1.5f);
    const float hour = CClock::ms_nGameClockHours + CClock::ms_nGameClockMinutes / 60.0f + CClock::ms_nGameClockSeconds / 3600.0f;
    const Look l = MixLook(LookAt(kClear, hour), LookAt(kStorm, hour), storm);
    float amb[3], obj[3];
    for (int i = 0; i < 3; i++) {
        amb[i] = l.amb[i] / 255.0f;
        obj[i] = l.obj[i] / 255.0f;
    }
    Pull3(c.m_fAmbientRed, c.m_fAmbientGreen, c.m_fAmbientBlue, amb, t);
    Pull3(c.m_fDirectionalRed, c.m_fDirectionalGreen, c.m_fDirectionalBlue, amb, t);
    Pull3(c.m_fAmbientRed_Obj, c.m_fAmbientGreen_Obj, c.m_fAmbientBlue_Obj, obj, t);
    Pull3(c.m_nSkyTopRed, c.m_nSkyTopGreen, c.m_nSkyTopBlue, l.top, t);
    Pull3(c.m_nSkyBottomRed, c.m_nSkyBottomGreen, c.m_nSkyBottomBlue, l.bottom, t);
    Pull3(c.m_nSunCoreRed, c.m_nSunCoreGreen, c.m_nSunCoreBlue, l.core, t);
    Pull3(c.m_nSunCoronaRed, c.m_nSunCoronaGreen, c.m_nSunCoronaBlue, l.corona, t);
    Pull3(c.m_nLowCloudsRed, c.m_nLowCloudsGreen, c.m_nLowCloudsBlue, l.low, t);
    Pull3(c.m_nFluffyCloudsBottomRed, c.m_nFluffyCloudsBottomGreen, c.m_nFluffyCloudsBottomBlue, l.under, t);
    Pull3(c.m_fWaterRed, c.m_fWaterGreen, c.m_fWaterBlue, l.water, t);
    Pull(c.m_fWaterAlpha, l.water[3], t);
    Pull(c.m_fSunSize, l.sun, t);
    Pull(c.m_fSpriteBrightness, c.m_fSpriteBrightness * 0.5f, t * storm);
    Pull(c.m_nShadowStrength, c.m_nShadowStrength * 0.35f, t * storm);
    Pull(c.m_nPoleShadowStrength, 0.0f, t * storm);
    Pull(c.m_fCloudAlpha, 40.0f, t * storm);
    const float reach = 900.0f * (1.0f - 0.45f * g_now.fall);
    Pull(c.m_fFarClip, c.m_fFarClip < reach ? c.m_fFarClip : reach, t * storm);
    Pull(c.m_fFogStart, 30.0f - 90.0f * g_now.fall, t * Clamp01(0.3f + storm));
    CoolFilter(c.m_fPostFx1Red, c.m_fPostFx1Green, c.m_fPostFx1Blue, c.m_fPostFx1Alpha, t);
    CoolFilter(c.m_fPostFx2Red, c.m_fPostFx2Green, c.m_fPostFx2Blue, c.m_fPostFx2Alpha, t);
    uint8_t* horizon = reinterpret_cast<uint8_t*>(kBelowHorizon);
    for (int i = 0; i < 3; i++) horizon[i] = static_cast<uint8_t>(Mix(horizon[i], l.bottom[i], t) + 0.5f);
}

void Dry() {
    const float keep = 1.0f - Clamp01(g_now.sky + g_now.fall);
    *reinterpret_cast<float*>(kRain) *= keep;
    *reinterpret_cast<float*>(kWetRoads) *= keep;
}

void Step(float& v, float want, float rate, float dt) {
    const float d = rate * dt;
    if (v < want) v = v + d < want ? v + d : want;
    else v = v - d > want ? v - d : want;
}

void Ramp(float dt) {
    Step(g_now.fall, g_want.fall, g_rate.fall, dt);
    Step(g_now.cover, g_want.cover, g_rate.cover, dt);
    Step(g_now.sky, g_want.sky, g_rate.sky, dt);
    Step(g_now.wind, g_want.wind, g_rate.wind, dt);
    Step(g_now.frost, g_want.frost, g_rate.frost, dt);
}

void TickQuality() {
    const double now = Ms();
    const double frame = now - g_frameAt;
    g_frameAt = now;
    if (frame <= 0.0 || frame > 250.0 || CTimer::m_UserPause || CTimer::m_CodePause) return;
    g_frame += (static_cast<float>(frame) - g_frame) * 0.04f;
    if (PerfTesting()) {
        g_quality = g_qualityWant = Best();
        return;
    }
    if (now - g_judgeAt > 500.0) {
        g_judgeAt = now;
        if (g_frame > kSlowFrame || FallMs() > kFallBudget) g_qualityWant -= 0.1f;
        else if (g_frame < kFineFrame && FallMs() < kFallFine) g_qualityWant += 0.04f;
        if (g_qualityWant < kQualityFloor) g_qualityWant = kQualityFloor;
        if (g_qualityWant > Best()) g_qualityWant = Best();
    }
    g_quality += (g_qualityWant - g_quality) * 0.05f;
}

void TickBody() {
    const ULONGLONG ms = GetTickCount64();
    const float dt = g_last ? static_cast<float>(ms - g_last) / 1000.0f : 0.0f;
    g_last = ms;
    if (!Live()) {
        if (PerfOn()) PerfSet(0);
        if (Any(g_now) || Any(g_want)) {
            g_now = g_want = g_seen = State{};
            GroundDrop();
            FallDrop();
        }
        return;
    }
    Ramp(dt > 0.5f ? 0.5f : dt);
    See();
    if (Any(g_now)) TickQuality();
    GroundTick();
    if (!Any(g_now)) return;
    const CColourSet& c = CTimeCycle::m_CurrentColours;
    const float lum = (c.m_nSkyBottomRed * 0.3f + c.m_nSkyBottomGreen * 0.59f + c.m_nSkyBottomBlue * 0.11f) / 255.0f;
    g_light += (Clamp01(0.42f + 0.75f * lum) - g_light) * 0.1f;
    if (Outside() && (PerfMask() & M_SKY)) {
        const double t0 = PerfOn() ? Ms() : 0.0;
        Paint(CTimeCycle::m_CurrentColours);
        Dry();
        if (PerfOn()) PerfAdd(P_SKY, Ms() - t0);
    }
    FallTick(CTimer::m_UserPause || CTimer::m_CodePause ? 0.0f : CTimer::ms_fTimeStep * 0.02f);
}

__declspec(noinline) void SafeTick() {
    __try { TickBody(); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        if (++g_faults == 3) {
            GroundHide();
            Logf("snow: the tick faulted three times -- snow off until the next load");
        }
    }
}

void __cdecl HookUpdate() {
    g_update.unsafe_ccall<void>();
    if (g_faults < 3) SafeTick();
}

void Ack(uint8_t code, const char* fmt, ...) {
    if (!g_log) return;
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, ap);
    va_end(ap);
    (void)code;
    g_log(msg);
}

bool Install() {
    if (static_cast<bool>(g_update)) return true;
    g_update = safetyhook::create_inline(reinterpret_cast<void*>(kFnTimeCycleUpdate), reinterpret_cast<void*>(&HookUpdate));
    const bool ground = GroundInstall();
    Logf("snow: timecycle hook %s, ground hooks %s", static_cast<bool>(g_update) ? "ok" : "FAILED", ground ? "ok" : "FAILED");
    return static_cast<bool>(g_update);
}

float RateFor(float from, float to, float seconds) {
    const float d = std::fabs(to - from);
    return seconds < 0.1f ? 1000.0f : d / seconds;
}

void SetWant(const State& s, float seconds) {
    g_want = s;
    if (seconds < 0.1f) g_now = s;
    See();
    g_rate.fall = RateFor(g_now.fall, s.fall, seconds);
    g_rate.cover = RateFor(g_now.cover, s.cover, seconds);
    g_rate.sky = RateFor(g_now.sky, s.sky, seconds);
    g_rate.wind = RateFor(g_now.wind, s.wind, seconds);
    g_rate.frost = RateFor(g_now.frost, s.frost, seconds);
}

void Stat() {
    const FallStat f = FallStats();
    const GroundStat g = GroundStats();
    Ack(kAckInfo, "stat mode %s fall %.2f cover %.2f | quality %.0f%% frame %.1f ms | flakes %d %.2f ms | shapes %d tex %d wait %d blind %d bad %d | %.1f of %.0f MB, build %.2f ms, swaps %d %.2f ms",
        kModeName[g_mode], g_now.fall, g_now.cover, g_quality * 100.0f, g_frame, f.flakes, f.ms, g.shapes, g.textures, g.waiting, g.blind, g.unreadable, g.mb, g.cap, g.ms, g.swaps, g.swapMs);
    Logf("snow: mode %s fall %.2f cover %.2f sky %.2f wind %.2f frost %.2f light %.2f outside %d faults %d quality %.2f frame %.1f ms | flakes %d cells %d rays %d open %.2f %.2f ms | shapes %d textures %d waiting %d no-triangles %d unreadable %d swaps %d %.2f ms dry %d roofs %d, %.1f of %.0f MB, build %.2f ms",
         kModeName[g_mode], g_now.fall, g_now.cover, g_now.sky, g_now.wind, g_now.frost, g_light, Outside() ? 1 : 0, g_faults, g_quality, g_frame, f.flakes, f.cells, f.rays, f.open, f.ms,
         g.shapes, g.textures, g.waiting, g.blind, g.unreadable, g.swaps, g.swapMs, g.dry, g.roofs, g.mb, g.cap, g.ms);
}

}

const State& Now() { return g_seen; }
float Light() { return g_light; }
float Quality() { return g_quality; }
float Air() { return static_cast<float>(std::fmod(g_clock + (Ms() - g_clockAt) / 1000.0, 7200.0)); }

void Reply(const char* text) { Ack(kAckInfo, "%s", text); }

double Ms() {
    LARGE_INTEGER t;
    if (g_freq == 0.0) {
        QueryPerformanceFrequency(&t);
        g_freq = 1000.0 / static_cast<double>(t.QuadPart);
    }
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * g_freq;
}

int Floor(double v) {
    const int i = static_cast<int>(v);
    return i > v ? i - 1 : i;
}

float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
float Mix(float a, float b, float t) { return a + (b - a) * t; }

uint32_t Hash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    return x ^ (x >> 16);
}

float Unit(uint32_t h) { return static_cast<float>(h >> 8) * (1.0f / 16777216.0f); }

bool Outside() { return CGame::currArea == 0 && TheCamera.GetPosition().z < kIndoorsZ; }

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(line);
}

void Init(void (*log)(const char*)) { g_log = log; }
void SetEnabled(bool on) { g_enabled = on; }
bool Enabled() { return g_enabled; }

// Values are 0..1. `seconds` is the fade time, `mode` 0 = on, 1 = low, 2 = off.
void Apply(const State& want, float seconds, int mode) {
    State s;
    s.fall = Clamp01(want.fall);
    s.cover = Clamp01(want.cover);
    s.sky = Clamp01(want.sky);
    s.wind = Clamp01(want.wind);
    s.frost = Clamp01(want.frost);
    if (!g_ready && !Any(s)) return;
    if (!g_ready) g_ready = Install();
    if (!g_ready) {
        Ack(kAckFail, "snow off: the timecycle hook failed");
        return;
    }
    if (mode != g_mode) SetMode(static_cast<uint8_t>(mode));
    g_clock = 0.0;               // no server clock any more: the wind phase runs on local time
    g_clockAt = Ms();
    SetWant(s, seconds);
    Logf("snow: set %.2f %.2f %.2f %.2f %.2f in %.0f s, mode %s", s.fall, s.cover, s.sky, s.wind, s.frost, seconds, kModeName[g_mode]);
}

void Off() { SetWant(State{}, 0.0f); }

void Stats() {
    if (g_ready) Stat();
    else Ack(kAckFail, "snow off");
}

void Perf(int mode) {
    if (!g_ready || (mode == 2 && !Any(g_now))) {
        Ack(kAckInfo, "perf needs snow on");
        return;
    }
    PerfSet(mode > 2 || mode < 0 ? 0 : mode);
    Ack(kAckInfo, mode == 2 ? "perf started" : mode ? "perf on" : "perf off");
}

void Render() {
    if (!Live() || g_faults >= 3 || !Any(g_now) || FrontEndMenuManager.m_bMenuActive) return;
    PerfGpuOpen();
    __try { FallRender(); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        if (++g_faults == 3) {
            GroundHide();
            Logf("snow: the draw faulted three times -- snow off until the next load");
        }
    }
    PerfGpuClose();
}

void FrameBegin() { PerfFrameBegin(); }
void FrameEnd() { PerfFrameEnd(); }

void Shutdown() {
    g_now = g_want = g_rate = g_seen = State{};
    g_mode = MODE_ON;
    g_ready = false;
    g_last = 0;
    g_quality = g_qualityWant = 1.0f;
    g_frame = 16.0f;
    PerfSet(0);
    GroundDrop();
    FallDrop();
}

void Uninstall() {
    g_update.reset();
    GroundUninstall();
    Shutdown();
}

}
