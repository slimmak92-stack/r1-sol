#include "Snow.h"

#include <plugin.h>
#include "CCamera.h"
#include "CFont.h"
#include "CMenuManager.h"
#include "CSprite2d.h"
#include "CTimer.h"
#include "RenderWare.h"
#include "common.h"

#include <windows.h>
#include <d3d9.h>
#include <intrin.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <vector>

#include "SnowParts.h"

namespace snow {
namespace {

constexpr uintptr_t kDevice = 0xC97C28, kWindow = 0xC97C1C;
constexpr int kRing = 8, kStamps = 4, kVariants = 6, kRounds = 5, kLines = 14;
constexpr double kWindowMs = 2000.0, kSlotMs = 1500.0, kSettleMs = 400.0, kWarmMs = 120000.0, kStillMs = 1000.0;

struct Variant { const char* name; unsigned mask; };
const Variant kVariant[kVariants] = {
    { "no snow", 0 },
    { "all snow", M_ALL },
    { "sky only", M_SKY },
    { "ground only", M_GROUND },
    { "flakes only", M_FALL },
    { "frost only", M_LENS },
};
const char* const kSlotName[P_SLOTS] = { "sky", "texture build", "shape scan", "texture swap", "roof rays", "flakes", "frost" };

struct Gpu {
    IDirect3DQuery9* disjoint;
    IDirect3DQuery9* freq;
    IDirect3DQuery9* stamp[kStamps];
    bool pending, drop, snow;
    int tag, round;
};

struct Set { std::vector<float> frame, work, gpu, snow; };
struct Result { Set all; float roundWork[kRounds], roundGpu[kRounds]; std::vector<float> nowWork, nowGpu; };

int    g_mode = 0;
Gpu    g_gpu[kRing]{};
int    g_gpuNext = 0, g_gpuNow = -1, g_gpuLost = 0;
bool   g_gpuBad = false, g_begun = false, g_ended = false, g_snowOpen = false;
double g_beginAt = 0.0, g_windowAt = 0.0;
float  g_work = 0.0f;
ULONG64 g_cycles = 0, g_tsc0 = 0;
double g_tscAt = 0.0;
float  g_slot[P_SLOTS]{}, g_slotSum[P_SLOTS]{}, g_slotMax[P_SLOTS]{};
int    g_frames = 0;
Set    g_set;
char   g_line[kLines][128]{};
int    g_lines = 0;

enum Stage { T_NONE, T_WARM, T_RUN };
Stage  g_stage = T_NONE;
Result g_result[kVariants];
int    g_round = 0, g_at = 0, g_tag = -1;
double g_stageAt = 0.0, g_slotAt = 0.0, g_quietAt = 0.0;
CVector g_home, g_look;
bool   g_moved = false, g_left = false, g_changed = false, g_still = false;
State  g_homeState{};

float Pick(std::vector<float>& v, float at) {
    if (v.empty()) return 0.0f;
    const size_t i = std::min(v.size() - 1, static_cast<size_t>(at * static_cast<float>(v.size())));
    std::nth_element(v.begin(), v.begin() + i, v.end());
    return v[i];
}

float Mean(const std::vector<float>& v) {
    double s = 0.0;
    for (const float x : v) s += x;
    return v.empty() ? 0.0f : static_cast<float>(s / v.size());
}

void Line(const char* fmt, ...) {
    if (g_lines >= kLines) return;
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(g_line[g_lines], sizeof(g_line[0]), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_lines++;
}

void Clear(Set& s) {
    s.frame.clear();
    s.work.clear();
    s.gpu.clear();
    s.snow.clear();
}

void Kill(IDirect3DQuery9*& q) {
    if (q) q->Release();
    q = nullptr;
}

void DropGpu() {
    for (Gpu& g : g_gpu) {
        Kill(g.disjoint);
        Kill(g.freq);
        for (IDirect3DQuery9*& q : g.stamp) Kill(q);
        g = Gpu{};
    }
    g_gpuNow = -1;
    g_snowOpen = false;
}

bool Front() {
    return GetForegroundWindow() == *reinterpret_cast<HWND*>(kWindow) && !FrontEndMenuManager.m_bMenuActive;
}

IDirect3DDevice9* Device() {
    IDirect3DDevice9* d = *reinterpret_cast<IDirect3DDevice9**>(kDevice);
    return d && d->TestCooperativeLevel() == D3D_OK ? d : nullptr;
}

bool Ready(Gpu& g, IDirect3DDevice9* d) {
    if (g.disjoint) return true;
    bool ok = SUCCEEDED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &g.disjoint)) && SUCCEEDED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &g.freq));
    for (IDirect3DQuery9*& q : g.stamp) ok = ok && SUCCEEDED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &q));
    if (!ok) {
        g_gpuBad = true;
        DropGpu();
    }
    return ok;
}

void Collect() {
    for (Gpu& g : g_gpu) {
        if (!g.pending) continue;
        BOOL broken = TRUE;
        UINT64 freq = 0, t[kStamps] = {};
        if (g.disjoint->GetData(&broken, sizeof(broken), 0) != S_OK || g.freq->GetData(&freq, sizeof(freq), 0) != S_OK) continue;
        bool all = true;
        for (int i = 0; i < kStamps; i++) {
            if (!g.snow && (i == 1 || i == 2)) continue;
            all = all && g.stamp[i]->GetData(&t[i], sizeof(t[i]), 0) == S_OK;
        }
        if (!all) continue;
        g.pending = false;
        if (g.drop || broken || !freq || t[3] <= t[0]) continue;
        const double ms = 1000.0 / static_cast<double>(freq);
        const float whole = static_cast<float>(static_cast<double>(t[3] - t[0]) * ms);
        const float part = g.snow && t[2] > t[1] ? static_cast<float>(static_cast<double>(t[2] - t[1]) * ms) : 0.0f;
        if (whole > 250.0f) continue;
        g_set.gpu.push_back(whole);
        g_set.snow.push_back(part);
        if (g.tag < 0 || g_stage != T_RUN) continue;
        Result& r = g_result[g.tag];
        r.all.gpu.push_back(whole);
        r.all.snow.push_back(part);
        if (g.round == g_round) r.nowGpu.push_back(whole);
    }
}

void CloseGpu(bool drop) {
    if (g_gpuNow < 0) return;
    Gpu& g = g_gpu[g_gpuNow];
    g_gpuNow = -1;
    if (g_snowOpen) g.stamp[2]->Issue(D3DISSUE_END);
    g_snowOpen = false;
    g.stamp[3]->Issue(D3DISSUE_END);
    g.freq->Issue(D3DISSUE_END);
    g.disjoint->Issue(D3DISSUE_END);
    g.pending = true;
    g.drop = drop;
    g.tag = g_tag;
    g.round = g_round;
}

void OpenGpu() {
    if (g_gpuBad) return;
    IDirect3DDevice9* d = Front() ? Device() : nullptr;
    if (!d) {
        DropGpu();
        return;
    }
    Collect();
    Gpu& g = g_gpu[g_gpuNext];
    if (g.pending) {
        g_gpuLost++;
        return;
    }
    if (!Ready(g, d)) return;
    g.snow = false;
    g.disjoint->Issue(D3DISSUE_BEGIN);
    g.stamp[0]->Issue(D3DISSUE_END);
    g_gpuNow = g_gpuNext;
    g_gpuNext = (g_gpuNext + 1) % kRing;
}

void Show(const char* text) {
    Logf("snow perf: %s", text);
}

void Window(double now) {
    if (now - g_windowAt < kWindowMs) return;
    g_windowAt = now;
    if (!g_frames || g_set.frame.empty()) return;
    const float frame = Mean(g_set.frame), p99 = Pick(g_set.frame, 0.99f), worst = *std::max_element(g_set.frame.begin(), g_set.frame.end());
    const float work = Mean(g_set.work), work99 = Pick(g_set.work, 0.99f), gpu = Mean(g_set.gpu), gpu99 = Pick(g_set.gpu, 0.99f), part = Mean(g_set.snow);
    float cpu = 0.0f;
    for (int i = 0; i < P_SLOTS; i++) cpu += g_slotSum[i] / g_frames;
    const GroundStat g = GroundStats();
    const FallStat f = FallStats();
    if (g_stage == T_NONE) {
        g_lines = 0;
        Line("SNOW PERF, %d frames, quality %.0f", g_frames, Quality() * 100.0f);
        Line("frame %.2f ms, %.0f fps, 1 percent low %.0f fps, worst %.1f ms", frame, 1000.0f / frame, p99 > 0.0f ? 1000.0f / p99 : 0.0f, worst);
        Line("cpu work %.2f ms, p99 %.2f, waiting %.2f", work, work99, frame > work ? frame - work : 0.0f);
        if (g_gpuBad) Line("gpu: this card gives no timestamps");
        else Line("gpu frame %.2f ms, p99 %.2f, flakes and frost %.2f, lost %d", gpu, gpu99, part, g_gpuLost);
        Line("snow cpu total %.3f ms, %.1f percent of the work", cpu, work > 0.0f ? cpu * 100.0f / work : 0.0f);
        for (int i = 0; i < P_SLOTS; i++) Line("   %s %.3f ms, worst %.2f", kSlotName[i], g_slotSum[i] / g_frames, g_slotMax[i]);
        Line("flakes %d, swaps %d, textures %d, waiting %d, %.1f of %.0f MB", f.flakes, g.swaps, g.textures, g.waiting, g.mb, g.cap);
    }
    char text[480];
    _snprintf_s(text, sizeof(text), _TRUNCATE,
        "n %d quality %.0f%% | frame %.2f p99 %.2f max %.1f ms | cpu work %.2f p99 %.2f | gpu %.2f p99 %.2f snow %.2f lost %d%s | snow cpu %.3f: sky %.3f build %.3f (max %.2f) shapes %.3f (max %.2f) swap %.3f roofs %.3f flakes %.3f frost %.3f | flakes %d swaps %d tex %d wait %d %.1f/%.0f MB",
        g_frames, Quality() * 100.0f, frame, p99, worst, work, work99, gpu, gpu99, part, g_gpuLost, g_gpuBad ? " (no gpu timer)" : "", cpu,
        g_slotSum[P_SKY] / g_frames, g_slotSum[P_BUILD] / g_frames, g_slotMax[P_BUILD], g_slotSum[P_SHAPE] / g_frames, g_slotMax[P_SHAPE],
        g_slotSum[P_SWAP] / g_frames, g_slotSum[P_ROOF] / g_frames, g_slotSum[P_FLAKES] / g_frames, g_slotSum[P_LENS] / g_frames,
        f.flakes, g.swaps, g.textures, g.waiting, g.mb, g.cap);
    Show(text);
    Clear(g_set);
    for (int i = 0; i < P_SLOTS; i++) g_slotSum[i] = g_slotMax[i] = 0.0f;
    g_frames = 0;
    g_gpuLost = 0;
}

float Spread(const float* v) {
    float lo = v[0], hi = v[0];
    for (int i = 1; i < kRounds; i++) {
        lo = std::min(lo, v[i]);
        hi = std::max(hi, v[i]);
    }
    return (hi - lo) * 0.5f;
}

void Finish() {
    g_stage = T_NONE;
    g_tag = -1;
    const Result& base = g_result[0];
    Set none = base.all;
    const float work0 = Pick(none.work, 0.5f), gpu0 = Pick(none.gpu, 0.5f), frame0 = Pick(none.frame, 0.5f);
    const float noiseW = Spread(base.roundWork), noiseG = Spread(base.roundGpu);
    const bool gpuOk = none.gpu.size() > 60;
    const bool valid = g_still && !g_moved && !g_left && !g_changed && none.work.size() > 60;
    const char* why = valid ? "ok" : !g_still ? "NOT VALID (the snow never settled)" : g_changed ? "NOT VALID (the snow changed)"
        : g_moved ? "NOT VALID (the camera moved)" : g_left ? "NOT VALID (menu or lost focus)" : "NOT VALID (too few frames)";
    g_lines = 0;
    Line("SNOW TEST %s", why);
    Line("no snow: cpu %.2f ms, gpu %.2f ms, noise cpu %.2f gpu %.2f", work0, gpu0, noiseW, noiseG);
    float allW = 0.0f, allG = 0.0f;
    for (int i = 1; i < kVariants; i++) {
        Set s = g_result[i].all;
        const float w = Pick(s.work, 0.5f) - work0, g = Pick(s.gpu, 0.5f) - gpu0;
        if (i == 1) {
            allW = w;
            allG = g;
        }
        Line("%s: cpu %+.2f ms%s, gpu %+.2f ms%s", kVariant[i].name, w, std::fabs(w) <= noiseW ? " (noise)" : "", g, std::fabs(g) <= noiseG ? " (noise)" : "");
    }
    for (int i = 0; i < kVariants; i++) {
        Set s = g_result[i].all;
        char text[300];
        _snprintf_s(text, sizeof(text), _TRUNCATE, "test %s: n %zu frame med %.2f p99 %.2f | cpu work med %.2f p99 %.2f | gpu med %.2f p99 %.2f flakes+frost %.2f ms",
            kVariant[i].name, s.work.size(), Pick(s.frame, 0.5f), Pick(s.frame, 0.99f), Pick(s.work, 0.5f), Pick(s.work, 0.99f), Pick(s.gpu, 0.5f), Pick(s.gpu, 0.99f), Mean(s.snow));
        Show(text);
    }
    const bool capped = frame0 - std::max(work0, gpu0) > 2.0f;
    char text[220];
    _snprintf_s(text, sizeof(text), _TRUNCATE, "perf test %s: snow costs cpu %+.2f ms (noise %.2f), gpu %+.2f ms (noise %.2f)%s, without snow cpu %.2f gpu %.2f, frame %.1f ms%s",
        why, allW, noiseW, allG, noiseG, gpuOk ? "" : " no gpu timer", work0, gpu0, frame0, capped ? " (fps capped)" : "");
    Show(text);
    Reply(text);
    if (capped) Line("the fps is capped, so judge by the ms, not the fps");
}

void StartSlot(double now) {
    g_slotAt = now;
    g_tag = -1;
}

void EndRound() {
    for (int i = 0; i < kVariants; i++) {
        Result& r = g_result[i];
        r.roundWork[g_round] = Pick(r.nowWork, 0.5f);
        r.roundGpu[g_round] = Pick(r.nowGpu, 0.5f);
        r.nowWork.clear();
        r.nowGpu.clear();
    }
}

int VariantNow() { return g_round & 1 ? kVariants - 1 - g_at : g_at; }

void TestTick(double now) {
    if (g_stage == T_NONE) return;
    const State& s = Now();
    const bool same = s.fall == g_homeState.fall && s.cover == g_homeState.cover && s.sky == g_homeState.sky && s.wind == g_homeState.wind && s.frost == g_homeState.frost;
    if (g_stage == T_RUN && (!Front() || CTimer::m_UserPause)) g_left = true;
    if (g_stage == T_RUN && !same) g_changed = true;
    if (g_stage == T_WARM) {
        g_homeState = s;
        if (!same || GroundWaiting() > 0) g_quietAt = now;
        g_still = now - g_quietAt >= kStillMs && now - g_stageAt >= kStillMs * 2.0;
        if (!g_still && now - g_stageAt < kWarmMs) return;
        g_stage = T_RUN;
        g_home = TheCamera.GetPosition();
        g_look = TheCamera.GetForward();
        g_round = g_at = 0;
        StartSlot(now);
        return;
    }
    const CVector p = TheCamera.GetPosition() - g_home, l = TheCamera.GetForward();
    if (p.x * p.x + p.y * p.y + p.z * p.z > 1.0f || l.x * g_look.x + l.y * g_look.y + l.z * g_look.z < 0.997f) g_moved = true;
    if (now - g_slotAt > kSlotMs) {
        StartSlot(now);
        if (++g_at >= kVariants) {
            g_at = 0;
            EndRound();
            if (++g_round >= kRounds) {
                g_round = kRounds - 1;
                Finish();
                return;
            }
        }
    }
    const int v = VariantNow();
    g_tag = now - g_slotAt > kSettleMs && GroundWaiting() == 0 ? v : -1;
    g_lines = 0;
    Line("SNOW TEST %d of %d: stand still, do not turn", g_round * kVariants + g_at + 1, kRounds * kVariants);
    Line("now measuring: %s", kVariant[v].name);
}

void Push(double now) {
    if (!g_begun || !g_ended) return;
    const float frame = static_cast<float>(now - g_beginAt);
    if (frame <= 0.0f || frame > 250.0f || !Front()) return;
    g_set.frame.push_back(frame);
    g_set.work.push_back(g_work);
    g_frames++;
    for (int i = 0; i < P_SLOTS; i++) {
        g_slotSum[i] += g_slot[i];
        g_slotMax[i] = std::max(g_slotMax[i], g_slot[i]);
    }
    if (g_stage != T_RUN || g_tag < 0) return;
    Result& r = g_result[g_tag];
    r.all.frame.push_back(frame);
    r.all.work.push_back(g_work);
    r.nowWork.push_back(g_work);
}

void DrawLines() {
    const float w = static_cast<float>(RsGlobal.maximumWidth), h = static_cast<float>(RsGlobal.maximumHeight);
    const float sy = h / 1080.0f * 1.05f, lineH = 21.0f * sy, x = w * 0.016f, y0 = h * 0.30f;
    CFont::SetBackground(false, false);
    CFont::SetProportional(true);
    CFont::SetJustify(false);
    CFont::SetOrientation(ALIGN_LEFT);
    CFont::SetFontStyle(FONT_SUBTITLES);
    CFont::SetWrapx(w);
    CFont::SetScale(sy * 0.5f, sy);
    CFont::SetEdge(0);
    CFont::SetDropShadowPosition(1);
    CFont::SetDropColor(CRGBA(0, 0, 0, 200));
    float wide = 0.0f;
    for (int i = 0; i < g_lines; i++) wide = std::max(wide, CFont::GetStringWidth(g_line[i], true));
    CSprite2d::DrawRect(CRect(x - 6.0f, y0 - 4.0f, x + wide + 8.0f, y0 + g_lines * lineH + 4.0f), CRGBA(0, 0, 0, 165));
    for (int i = 0; i < g_lines; i++) {
        CFont::SetColor(i == 0 ? CRGBA(255, 235, 160, 255) : CRGBA(235, 235, 235, 240));
        CFont::PrintString(x, y0 + i * lineH, g_line[i]);
    }
    CFont::DrawFonts();
}

void BeginBody() {
    const double now = Ms();
    Push(now);
    Window(now);
    TestTick(now);
    CloseGpu(true);
    g_beginAt = now;
    g_begun = true;
    g_ended = false;
    if (!QueryThreadCycleTime(GetCurrentThread(), &g_cycles)) g_cycles = 0;
    for (float& s : g_slot) s = 0.0f;
    OpenGpu();
    g_beginAt = Ms();
}

void EndBody() {
    if (!g_begun || g_ended) return;
    const double span = Ms() - g_beginAt, age = Ms() - g_tscAt;
    ULONG64 used = 0;
    g_work = static_cast<float>(span);
    if (g_cycles && age > 100.0 && QueryThreadCycleTime(GetCurrentThread(), &used)) {
        const double busy = static_cast<double>(used - g_cycles) * age / static_cast<double>(__rdtsc() - g_tsc0);
        if (busy < span) g_work = static_cast<float>(busy);
    }
    g_ended = true;
    CloseGpu(false);
    if (g_lines && Front()) DrawLines();
}

void Fault() {
    g_mode = 0;
    g_stage = T_NONE;
    g_tag = -1;
    Logf("snow perf: faulted -- off");
}

}

unsigned PerfMask() { return g_mode && g_stage == T_RUN ? kVariant[VariantNow()].mask : M_ALL; }
bool PerfTesting() { return g_mode && g_stage != T_NONE; }
bool PerfOn() { return g_mode != 0; }

void PerfAdd(PerfSlot s, double ms) {
    if (g_mode) g_slot[s] += static_cast<float>(ms);
}

void PerfFrameBegin() {
    if (!g_mode) return;
    __try { BeginBody(); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Fault(); }
}

void PerfFrameEnd() {
    if (!g_mode) return;
    __try { EndBody(); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Fault(); }
}

void PerfGpuOpen() {
    if (!g_mode || g_gpuNow < 0 || g_snowOpen) return;
    g_gpu[g_gpuNow].stamp[1]->Issue(D3DISSUE_END);
    g_gpu[g_gpuNow].snow = true;
    g_snowOpen = true;
}

void PerfGpuClose() {
    if (!g_mode || g_gpuNow < 0 || !g_snowOpen) return;
    g_gpu[g_gpuNow].stamp[2]->Issue(D3DISSUE_END);
    g_snowOpen = false;
}

void PerfSet(int mode) {
    DropGpu();
    g_mode = mode ? 1 : 0;
    g_stage = T_NONE;
    g_tag = -1;
    g_begun = g_ended = g_moved = g_left = g_changed = g_still = false;
    g_tsc0 = __rdtsc();
    g_tscAt = Ms();
    g_gpuBad = false;
    g_gpuLost = g_frames = g_lines = 0;
    g_windowAt = Ms();
    Clear(g_set);
    for (int i = 0; i < P_SLOTS; i++) g_slot[i] = g_slotSum[i] = g_slotMax[i] = 0.0f;
    for (Result& r : g_result) r = Result{};
    if (mode != 2) return;
    g_stage = T_WARM;
    g_stageAt = g_quietAt = g_windowAt;
    Line("SNOW TEST: waiting for the snow to settle, stand still outdoors and do not turn");
}

}
