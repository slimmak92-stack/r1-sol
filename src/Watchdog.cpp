#include "Watchdog.h"

#include <windows.h>
#include <intrin.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "spike_abi.h"

namespace watchdog {
namespace {

constexpr uintptr_t kGameState  = 0xC8D4C0;
constexpr uintptr_t kMenuActive = 0xBA67A4;
constexpr uintptr_t kGameWindow = 0xC97C1C;
constexpr uintptr_t kD3dDevice  = 0xC97C28;
constexpr DWORD  kFirstMs   = 10000;
constexpr int    kMaxSnaps  = 5;
constexpr int    kMaxTotal  = 30;
constexpr size_t kStackCopy = 16 * 1024;
constexpr int    kMaxFrames = 16;
constexpr int    kMaxMods   = 192;

struct Mod { uintptr_t base, size; char name[40]; };
Mod     g_mods[kMaxMods];
int     g_modCount = 0;
uint8_t g_stack[kStackCopy];
CONTEXT g_ctx;
char    g_fields[128] = "";
volatile unsigned long g_awayAt = 0;

DWORD  g_lastPoll  = 0;
long   g_lastFires = -1;
DWORD  g_movedAt   = 0;
int    g_snaps     = 0;
int    g_total     = 0;
bool   g_toldIdle  = false;
HANDLE g_main      = nullptr;
bool   g_startDone = false, g_winSaid = false, g_devSaid = false;
int    g_startState = -2;

const char* StateName(int s) {
    static const char* const kNames[10] = { "logo", "intro", "initial", "logo2", "title", "menu-loading", "menu-loaded",
                                            "menu", "loading", "in-game" };
    return s >= 0 && s < 10 ? kNames[s] : "?";
}

void ReadModules() {
    g_modCount = 0;
    uint32_t ldr = 0, link = 0;
    if (!SafeRead(reinterpret_cast<const void*>(__readfsdword(0x30) + 0x0C), ldr) || !ldr) return;
    const uint32_t head = ldr + 0x0C;
    if (!SafeRead(reinterpret_cast<const void*>(head), link)) return;
    for (int guard = 0; link && link != head && g_modCount < kMaxMods && guard < 1024; guard++) {
        const uint32_t e = link;
        uint32_t base = 0, size = 0, len = 0, buf = 0;
        if (!SafeRead(reinterpret_cast<const void*>(e), link) || !SafeRead(reinterpret_cast<const void*>(e + 0x18), base)
            || !SafeRead(reinterpret_cast<const void*>(e + 0x20), size) || !SafeRead(reinterpret_cast<const void*>(e + 0x2C), len)
            || !SafeRead(reinterpret_cast<const void*>(e + 0x30), buf)) break;
        wchar_t w[64] = {};
        const size_t wn = (len & 0xFFFF) / sizeof(wchar_t);
        if (!base || !buf || !wn || wn >= 64 || !SafeCopy(reinterpret_cast<const void*>(buf), w, wn * sizeof(wchar_t))) continue;
        Mod& m = g_mods[g_modCount];
        m.base = base;
        m.size = size;
        size_t k = 0;
        for (; k < wn && k < sizeof m.name - 1; k++) m.name[k] = (w[k] > 0x20 && w[k] < 0x7F && w[k] != '+') ? static_cast<char>(w[k]) : '_';
        m.name[k] = '\0';
        if ((_strnicmp(m.name, "mod-", 4) == 0 || _strnicmp(m.name, "boot-", 5) == 0) && k > 4 && _stricmp(m.name + k - 4, ".dll") == 0)
            strcpy_s(m.name, sizeof m.name, "SOLS.asi");
        g_modCount++;
    }
}

const Mod* ModOf(uintptr_t a) {
    for (int i = 0; i < g_modCount; i++)
        if (a >= g_mods[i].base && a < g_mods[i].base + g_mods[i].size) return &g_mods[i];
    return nullptr;
}

bool HasModule(const char* name) {
    for (int i = 0; i < g_modCount; i++) if (_stricmp(g_mods[i].name, name) == 0) return true;
    return false;
}

int Put(char* out, size_t cap, uintptr_t a) {
    const Mod* m = ModOf(a);
    return m ? _snprintf_s(out, cap, _TRUNCATE, " %s+0x%X", m->name, static_cast<unsigned>(a - m->base))
             : _snprintf_s(out, cap, _TRUNCATE, " unknown+0x%08X", static_cast<unsigned>(a));
}

bool CallBefore(uintptr_t v) {
    uint8_t b[7];
    if (v < 0x10007 || !SafeCopy(reinterpret_cast<const void*>(v - 7), b, sizeof b)) return false;
    return b[2] == 0xE8
        || (b[5] == 0xFF && (b[6] & 0x38) == 0x10)
        || (b[4] == 0xFF && (b[5] & 0x38) == 0x10)
        || (b[1] == 0xFF && (b[2] & 0x38) == 0x10)
        || (b[0] == 0xFF && (b[1] & 0x38) == 0x10);
}

bool OpenMain(HWND w) {
    if (g_main) return true;
    DWORD pid = 0;
    const DWORD tid = GetWindowThreadProcessId(w, &pid);
    if (!tid || pid != GetCurrentProcessId() || tid == GetCurrentThreadId()) return false;
    g_main = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    return g_main != nullptr;
}

size_t Capture() {
    std::memset(&g_ctx, 0, sizeof g_ctx);
    g_ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    if (SuspendThread(g_main) == static_cast<DWORD>(-1)) return 0;
    size_t n = 0;
    if (GetThreadContext(g_main, &g_ctx)) {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(reinterpret_cast<const void*>(g_ctx.Esp), &mbi, sizeof mbi) == sizeof mbi && mbi.State == MEM_COMMIT
            && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) && (mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE))) {
            const uintptr_t end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
            n = end > g_ctx.Esp ? end - g_ctx.Esp : 0;
            if (n > kStackCopy) n = kStackCopy;
            std::memcpy(g_stack, reinterpret_cast<const void*>(g_ctx.Esp), n);
        }
    }
    ResumeThread(g_main);
    return n;
}

uint32_t StackAt(uintptr_t a) {
    uint32_t v = 0;
    std::memcpy(&v, g_stack + (a - g_ctx.Esp), sizeof v);
    return v;
}

void Snapshot(DWORD stillMs, long fires, void (*log)(const char*)) {
    const size_t n = Capture();
    ReadModules();
    char line[1000];
    size_t used = 0;
    auto add = [&](int w) { if (w > 0) used += static_cast<size_t>(w); };
    add(_snprintf_s(line, sizeof line, _TRUNCATE, "hang: the game loop stopped %lu s ago (fires %ld,%s) eip", stillMs / 1000, fires, g_fields));
    add(Put(line + used, sizeof line - used, g_ctx.Eip));

    uintptr_t seen[kMaxFrames];
    int count = 0;
    add(_snprintf_s(line + used, sizeof line - used, _TRUNCATE, " | frames"));
    const uintptr_t lo = g_ctx.Esp, hi = g_ctx.Esp + n;
    uintptr_t ebp = g_ctx.Ebp;
    for (int i = 0; i < kMaxFrames / 2 && count < kMaxFrames; i++) {
        if (ebp < lo || ebp + 8 > hi || (ebp & 3)) break;
        const uint32_t next = StackAt(ebp), ret = StackAt(ebp + 4);
        if (!ModOf(ret)) break;
        seen[count++] = ret;
        add(Put(line + used, sizeof line - used, ret));
        if (next <= ebp) break;
        ebp = next;
    }
    add(_snprintf_s(line + used, sizeof line - used, _TRUNCATE, " | scan"));
    for (uintptr_t p = lo; p + 4 <= hi && count < kMaxFrames; p += 4) {
        const uint32_t v = StackAt(p);
        if (!ModOf(v) || !CallBefore(v)) continue;
        bool dup = false;
        for (int k = 0; k < count && !dup; k++) dup = seen[k] == v;
        if (dup) continue;
        seen[count++] = v;
        add(Put(line + used, sizeof line - used, v));
    }
    if (!n) add(_snprintf_s(line + used, sizeof line - used, _TRUNCATE, " (stack not readable)"));
    log(line);
}

void Logf(void (*log)(const char*), const char* fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof line, _TRUNCATE, fmt, ap);
    va_end(ap);
    log(line);
}

}

void Poll(long fires, void (*log)(const char*)) {
    const DWORD now = GetTickCount();
    if (g_lastPoll && now - g_lastPoll < 1000) return;
    g_lastPoll = now;

    HWND w = nullptr;
    int state = -1;
    uint8_t menu = 0;
    SafeRead(reinterpret_cast<const void*>(kGameWindow), w);
    SafeRead(reinterpret_cast<const void*>(kGameState), state);
    SafeRead(reinterpret_cast<const void*>(kMenuActive), menu);
    if (!g_startDone && g_startState == -2 && state == 9) g_startDone = true;
    if (!g_startDone) {
        void* dev = nullptr;
        SafeRead(reinterpret_cast<const void*>(kD3dDevice), dev);
        if (w && !g_winSaid) { g_winSaid = true; Logf(log, "watch: startup: the game window is up"); }
        if (dev && !g_devSaid) { g_devSaid = true; Logf(log, "watch: startup: the D3D device is made"); }
        if (state != g_startState) { g_startState = state; Logf(log, "watch: startup: game state %d (%s)", state, StateName(state)); }
        g_startDone = state == 9;
    }
    const bool fg = w && GetForegroundWindow() == w;
    const bool min = w && IsIconic(w);
    if (w && (!fg || min || menu)) g_awayAt = now;
    DWORD_PTR r = 0;
    const bool answers = !w || SendMessageTimeoutW(w, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 250, &r) != 0;
    ReadModules();
    const bool samp = HasModule("samp.dll");
    _snprintf_s(g_fields, sizeof g_fields, _TRUNCATE, " state=%d menu=%u sampdll=%d fg=%d min=%d pump=%s",
                state, menu, samp ? 1 : 0, fg ? 1 : 0, min ? 1 : 0, !w ? "-" : (answers ? "ok" : "stuck"));

    if (fires != g_lastFires || !g_movedAt) {
        const DWORD was = g_movedAt ? now - g_movedAt : 0;
        if (g_snaps) Logf(log, "hang: over -- the game loop runs again after %lu s", was / 1000);
        else if (g_toldIdle) Logf(log, "watch: the game loop runs again after %lu s", was / 1000);
        g_lastFires = fires;
        g_movedAt = now;
        g_snaps = 0;
        g_toldIdle = false;
        return;
    }
    const DWORD still = now - g_movedAt;
    if (still < kFirstMs) return;

    if (answers && (!w || menu || min || !fg || state != 9)) {
        if (g_toldIdle) return;
        g_toldIdle = true;
        Logf(log, "watch: the game loop has not run for %lu s, the window answers (%s%s%s%s%s; samp.dll %s)",
             still / 1000, !w ? "no game window yet, " : "", StateName(state), menu ? ", menu open" : "",
             w && !fg ? ", not in front" : "", min ? ", minimised" : "", samp ? "loaded" : "not loaded");
        return;
    }
    if (g_snaps >= kMaxSnaps || g_total >= kMaxTotal || still < (kFirstMs << g_snaps)) return;
    g_snaps++;
    g_total++;
    if (!OpenMain(w)) { Logf(log, "hang: the game loop stopped %lu s ago (fires %ld,%s) -- main thread not found", still / 1000, fires, g_fields); return; }
    Snapshot(still, fires, log);
}

const char* Fields() { return g_fields; }

unsigned long AwayAt() { return g_awayAt; }

}
