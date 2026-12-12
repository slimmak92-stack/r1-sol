
#include "LightPools.h"


#include <windows.h>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace lightpools {
namespace {

constexpr uintptr_t kCallGenPolys = 0x70BC2C;
constexpr uintptr_t kFnGenPolys = 0x70B730;
constexpr uintptr_t kFnCastList = 0x70A470;
constexpr uintptr_t kFnShadowFree = 0x707670;
constexpr int       kStaticSize = 0x40, kMaxStatic = 4096;
constexpr uintptr_t kLeaStatic = 0x70B73E;
constexpr uintptr_t kMovStart = 0x707F41;
constexpr uintptr_t kCmpEnd = 0x707F96;
constexpr uintptr_t kSectors = 0xB7D0B8;
constexpr uintptr_t kLeaSectors = 0x70ACB2;
constexpr uintptr_t kRepeat = 0xB992B8;
constexpr uintptr_t kModelPtrsOperand = 0x408897;
constexpr uintptr_t kCurrArea = 0xB72914;
constexpr uintptr_t kEmptyBunches = 0xC403D8;
constexpr int       kMaxNodes = 192;
constexpr float     kMinThin = 2.0f, kMinLong = 6.0f;
constexpr DWORD     kPollMs = 250, kReportMs = 60000;
constexpr unsigned  kMinFreeBunches = 64;
constexpr uintptr_t kBunchTake = 0x70990A;
constexpr uintptr_t kCallCastOwn = 0x70AD6F;
constexpr uintptr_t kFnCastOwn = 0x70A630;
constexpr uintptr_t kCallCastOther = 0x70ADB8;
constexpr uintptr_t kHeadLightsTex = 0xC403F8, kHeadLightsTex2 = 0xC403FC;
constexpr int       kMaxCarNodes = 64;
constexpr uintptr_t kCallLights = 0x535FCD;
constexpr uintptr_t kFnLights = 0x6FC7A0;
constexpr uintptr_t kFnGet2dEffect = 0x4C4C70;
constexpr unsigned  kPoolPeak = 40 * 256;

// CPhysical::m_pAttachedTo is at +0xFC (read directly below).

struct Node { const uint8_t* item; Node* next; };
struct Box { float minX, minY, maxX, maxY; int sx0, sy0, sx1, sy1; float z, zDist; };

void (*g_log)(const char*) = nullptr;
uintptr_t g_sectors = kSectors;
bool      g_on = false;
uintptr_t g_static = 0;
int       g_count = 0;
uint32_t  g_sig[kMaxStatic] = {};
void*     g_bunch[kMaxStatic] = {};
DWORD     g_nextPoll = 0, g_nextReport = 0;
unsigned  g_built = 0, g_withObjects = 0, g_objects = 0, g_freed = 0, g_skipped = 0, g_minFree = 0xFFFFFFFFu;
uint8_t   g_skipNoted[kMaxStatic] = {};
bool      g_grow = false;
bool      g_cars = false;
const uint8_t* g_carShadow = nullptr;
LONGLONG  g_carFrame = 0, g_carTicks = 0, g_carMax = 0;
unsigned  g_carFrames = 0, g_carCasts = 0, g_carObjects = 0;
unsigned  g_capCalls = 0, g_capLights = 0;
int       g_capModel = 0;

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(line);
}

uint8_t* Shadow(int i) { return reinterpret_cast<uint8_t*>(g_static + i * kStaticSize); }
void* Bunch(int i) { return *reinterpret_cast<void**>(Shadow(i) + 0x04); }

template <typename T> T At(const uint8_t* p, int off) { return *reinterpret_cast<const T*>(p + off); }
template <typename T> T Lo(T a, T b) { return a < b ? a : b; }
template <typename T> T Hi(T a, T b) { return a < b ? b : a; }

Box BoxOf(int i) {
    const uint8_t* s = Shadow(i);
    const float x = At<float>(s, 0x0C), y = At<float>(s, 0x10);
    const float ex = std::fabs(At<float>(s, 0x20)) + std::fabs(At<float>(s, 0x18));
    const float ey = std::fabs(At<float>(s, 0x24)) + std::fabs(At<float>(s, 0x1C));
    Box b{ x - ex, y - ey, x + ex, y + ey, 0, 0, 0, 0, At<float>(s, 0x14), At<float>(s, 0x28) };
    auto sector = [](float c) { return static_cast<int>(std::floor(c * 0.02f + 60.0f)); };
    b.sx0 = Hi(sector(b.minX), 0);
    b.sy0 = Hi(sector(b.minY), 0);
    b.sx1 = Lo(sector(b.maxX), 119);
    b.sy1 = Lo(sector(b.maxY), 119);
    return b;
}

const uint8_t* ColOf(const uint8_t* e) {
    const uint8_t* const* table = *reinterpret_cast<const uint8_t* const* const*>(kModelPtrsOperand);
    const uint8_t* mi = table ? table[At<int16_t>(e, 0x22)] : nullptr;
    return mi ? At<const uint8_t*>(mi, 0x14) : nullptr;
}

bool HasTriangles(const uint8_t* col) {
    const uint8_t* data = col ? At<const uint8_t*>(col, 0x2C) : nullptr;
    return data && At<uint16_t>(data, 0x04) != 0;
}

bool Under(const uint8_t* e, const Box& b, const uint8_t* col) {
    if (!(At<uint8_t>(e, 0x1C) & 1) || (At<uint8_t>(e, 0x1E) & 1)) return false;
    const uint8_t area = At<uint8_t>(e, 0x2F);
    if (area != static_cast<uint8_t>(*reinterpret_cast<const int*>(kCurrArea)) && area != 13) return false;
    const uint8_t* m = At<const uint8_t*>(e, 0x14);
    const float* p = reinterpret_cast<const float*>(m ? m + 0x30 : e + 0x04);
    const float r = At<float>(col, 0x24) + std::sqrt(At<float>(col, 0x18) * At<float>(col, 0x18) + At<float>(col, 0x1C) * At<float>(col, 0x1C));
    if (p[0] + r < b.minX || p[0] - r > b.maxX || p[1] + r < b.minY || p[1] - r > b.maxY) return false;
    return At<float>(col, 0x14) + p[2] > b.z - b.zDist && At<float>(col, 0x08) + p[2] < b.z;
}

bool Ground(const uint8_t* e, const uint8_t* col) {
    if (!col || !HasTriangles(col) || At<const void*>(e, 0xFC)) return false;
    const float dx = At<float>(col, 0x0C) - At<float>(col, 0x00), dy = At<float>(col, 0x10) - At<float>(col, 0x04);
    return Lo(dx, dy) >= kMinThin && Hi(dx, dy) >= kMinLong;
}

const Node* ObjectsHead(int sx, int sy) {
    return *reinterpret_cast<const Node* const*>(kRepeat + ((sy & 15) * 16 + (sx & 15)) * 12 + 8);
}
const Node* BuildingsHead(int sx, int sy) {
    return *reinterpret_cast<const Node* const*>(g_sectors + (sy * 120 + sx) * 8);
}

uint32_t Fingerprint(int i) {
    const Box b = BoxOf(i);
    uint32_t h = 2166136261u;
    for (int sy = b.sy0; sy <= b.sy1; sy++)
        for (int sx = b.sx0; sx <= b.sx1; sx++) {
            for (const Node* n = BuildingsHead(sx, sy); n; n = n->next) {
                const uint8_t* col = n->item ? ColOf(n->item) : nullptr;
                if (col && HasTriangles(col) && Under(n->item, b, col)) h = (h ^ static_cast<uint32_t>(reinterpret_cast<uintptr_t>(n->item))) * 16777619u;
            }
            for (const Node* n = ObjectsHead(sx, sy); n; n = n->next) {
                const uint8_t* col = n->item ? ColOf(n->item) : nullptr;
                if (Ground(n->item, col) && Under(n->item, b, col)) h = (h ^ static_cast<uint32_t>(reinterpret_cast<uintptr_t>(n->item)) ^ 0x9E3779B9u) * 16777619u;
            }
        }
    return h;
}

unsigned FreeBunches();

using CastFn = void(__cdecl*)(Node**, float, float, float, float, float*, float, float, float, float, int, int, int, int,
                              float, float, void**, uint8_t*, int);

int CastOnObjects(int i) {
    const Box b = BoxOf(i);
    Node nodes[kMaxNodes];
    int n = 0;
    for (int sy = b.sy0; sy <= b.sy1 && n < kMaxNodes; sy++)
        for (int sx = b.sx0; sx <= b.sx1 && n < kMaxNodes; sx++)
            for (const Node* o = ObjectsHead(sx, sy); o && n < kMaxNodes; o = o->next) {
                const uint8_t* col = o->item ? ColOf(o->item) : nullptr;
                if (Ground(o->item, col) && Under(o->item, b, col)) nodes[n++] = { o->item, nullptr };
            }
    if (!n) return 0;
    if (!g_grow && FreeBunches() < kMinFreeBunches) {
        if (!g_skipNoted[i]) { g_skipNoted[i] = 1; g_skipped++; }
        return 0;
    }
    for (int k = 0; k + 1 < n; k++) nodes[k].next = &nodes[k + 1];
    Node* head = &nodes[0];
    uint8_t* s = Shadow(i);
    void* const before = Bunch(i);
    float posn[3] = { At<float>(s, 0x0C), At<float>(s, 0x10), At<float>(s, 0x14) };
    reinterpret_cast<CastFn>(kFnCastList)(&head, b.minX, b.minY, b.maxX, b.maxY, posn, At<float>(s, 0x18), At<float>(s, 0x1C),
                                          At<float>(s, 0x20), At<float>(s, 0x24), 0, 0, 0, 0, At<float>(s, 0x28), At<float>(s, 0x2C),
                                          reinterpret_cast<void**>(s + 0x04), s + 0x3D, 0);
    return Bunch(i) != before ? n : 0;
}

void __cdecl GeneratePolys(int index) {
    reinterpret_cast<void(__cdecl*)(int)>(kFnGenPolys)(index);
    const int i = static_cast<int16_t>(index);
    if (!g_on || i < 0 || i >= g_count) return;
    const int objects = CastOnObjects(i);
    g_bunch[i] = Bunch(i);
    if (!g_bunch[i]) return;
    g_sig[i] = Fingerprint(i);
    g_skipNoted[i] = 0;
    g_built++;
    if (objects) { g_withObjects++; g_objects += static_cast<unsigned>(objects); }
}

void CarCast(CastFn game, Node** list, float ax, float ay, float bx, float by, float* posn, float fx, float fy, float sx,
             float sy, int in, int r, int g, int b, float zd, float sc, void** bunch, uint8_t* dn, int type) {
    game(list, ax, ay, bx, by, posn, fx, fy, sx, sy, in, r, g, b, zd, sc, bunch, dn, type);
    const uint8_t* s = g_carShadow;
    g_carShadow = nullptr;
    if (!g_cars || !s || !posn) return;
    const void* tex = At<const void*>(s, 0x24);
    if (!tex || (tex != *reinterpret_cast<void* const*>(kHeadLightsTex) && tex != *reinterpret_cast<void* const*>(kHeadLightsTex2))) return;
    const uintptr_t at = reinterpret_cast<uintptr_t>(list);
    if (at < g_sectors || at >= g_sectors + 120 * 120 * 8 || (at - g_sectors) % 8) return;
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    const int k = static_cast<int>((at - g_sectors) / 8), cx = k % 120, cy = k / 120;
    const Box box{ Lo(ax, bx), Lo(ay, by), Hi(ax, bx), Hi(ay, by), cx, cy, cx, cy, posn[2], zd };
    Node nodes[kMaxCarNodes];
    int n = 0;
    for (const Node* o = ObjectsHead(cx, cy); o && n < kMaxCarNodes; o = o->next) {
        const uint8_t* col = o->item ? ColOf(o->item) : nullptr;
        if (Ground(o->item, col) && Under(o->item, box, col)) nodes[n++] = { o->item, nullptr };
    }
    if (n) {
        for (int i = 0; i + 1 < n; i++) nodes[i].next = &nodes[i + 1];
        Node* head = &nodes[0];
        game(&head, ax, ay, bx, by, posn, fx, fy, sx, sy, in, r, g, b, zd, sc, bunch, dn, type);
        g_carCasts++;
        g_carObjects += static_cast<unsigned>(n);
    }
    QueryPerformanceCounter(&t1);
    g_carFrame += t1.QuadPart - t0.QuadPart;
}

void __cdecl CastOwn(Node** l, float ax, float ay, float bx, float by, float* p, float fx, float fy, float sx, float sy,
                     int in, int r, int g, int b, float zd, float sc, void** pb, uint8_t* dn, int type) {
    CarCast(reinterpret_cast<CastFn>(kFnCastOwn), l, ax, ay, bx, by, p, fx, fy, sx, sy, in, r, g, b, zd, sc, pb, dn, type);
}
void __cdecl CastOther(Node** l, float ax, float ay, float bx, float by, float* p, float fx, float fy, float sx, float sy,
                       int in, int r, int g, int b, float zd, float sc, void** pb, uint8_t* dn, int type) {
    CarCast(reinterpret_cast<CastFn>(kFnCastList), l, ax, ay, bx, by, p, fx, fy, sx, sy, in, r, g, b, zd, sc, pb, dn, type);
}

__declspec(naked) void StubCastOwn() {
    __asm {
        mov g_carShadow, edi
        jmp CastOwn
    }
}
__declspec(naked) void StubCastOther() {
    __asm {
        mov g_carShadow, edi
        jmp CastOther
    }
}

void __fastcall ProcessLights(uint8_t* e, void*) {
    uint8_t* fxs[256];
    uint8_t was[256];
    int n = 0;
    const int model = At<int16_t>(e, 0x22);
    if (g_on) {
        const uint8_t* const* table = *reinterpret_cast<const uint8_t* const* const*>(kModelPtrsOperand);
        uint8_t* mi = table ? const_cast<uint8_t*>(table[model]) : nullptr;
        const bool custom = mi && (model < 0 || At<uint32_t>(mi, 0x04) == 0);
        const int count = custom ? At<uint8_t>(mi, 0x0D) : 0;
        for (int i = 0; i < count; i++) {
            uint8_t* fx = reinterpret_cast<uint8_t*(__thiscall*)(void*, int)>(kFnGet2dEffect)(mi, i);
            if (!fx || fx[0x0C] != 0 || At<float>(fx, 0x20) == 0.0f) continue;
            const unsigned top = Hi(Hi(fx[0x10], fx[0x11]), fx[0x12]);
            if (!top || top * fx[0x29] <= kPoolPeak) continue;
            fxs[n] = fx;
            was[n] = fx[0x29];
            fx[0x29] = static_cast<uint8_t>(kPoolPeak / top);
            n++;
        }
        if (n) { g_capCalls++; g_capLights += static_cast<unsigned>(n); g_capModel = model; }
    }
    reinterpret_cast<void(__thiscall*)(void*)>(kFnLights)(e);
    while (n--) fxs[n][0x29] = was[n];
}

void FreeAll() {
    for (int i = 0; i < g_count; i++) {
        if (Bunch(i)) reinterpret_cast<void(__thiscall*)(void*)>(kFnShadowFree)(Shadow(i));
        g_bunch[i] = nullptr;
    }
}

bool FindTable() {
    const uint8_t* lea = reinterpret_cast<const uint8_t*>(kLeaStatic);
    const uint8_t* mov = reinterpret_cast<const uint8_t*>(kMovStart);
    const uint8_t* cmp = reinterpret_cast<const uint8_t*>(kCmpEnd);
    if (lea[0] != 0x8D || lea[1] != 0x86 || mov[0] != 0xB9 || cmp[0] != 0x81 || cmp[1] != 0xF9) return false;
    const uintptr_t start = *reinterpret_cast<const uint32_t*>(mov + 1), end = *reinterpret_cast<const uint32_t*>(cmp + 2);
    if (*reinterpret_cast<const uint32_t*>(lea + 2) != start + 8 || end <= start || (end - start) % kStaticSize) return false;
    const uintptr_t count = (end - start) / kStaticSize;
    if (count > kMaxStatic) return false;
    g_static = start - 4;
    g_count = static_cast<int>(count);
    const uint8_t* sec = reinterpret_cast<const uint8_t*>(kLeaSectors);
    if (sec[0] == 0x8D && sec[1] == 0x04 && sec[2] == 0xC5) g_sectors = *reinterpret_cast<const uint32_t*>(sec + 3);
    return true;
}

bool PatchCall(uintptr_t site, uintptr_t ours, uintptr_t stock, bool on, bool& foreign) {
    if (foreign) return false;
    auto* p = reinterpret_cast<uint8_t*>(site);
    const uintptr_t target = p[0] == 0xE8 ? site + 5 + *reinterpret_cast<const int32_t*>(p + 1) : 0;
    if (target != ours && target != stock) {
        foreign = true;
        Logf("light pools: the call at %08X goes to %08X -- another mod's, left alone", static_cast<unsigned>(site), static_cast<unsigned>(target));
        return false;
    }
    if ((target == ours) == on) return true;
    const int32_t rel = static_cast<int32_t>((on ? ours : stock) - (site + 5));
    DWORD old = 0;
    if (!VirtualProtect(p + 1, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(p + 1, &rel, 4);
    VirtualProtect(p + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return true;
}

bool Patch(bool on) {
    static bool s_foreign = false, s_foreignLights = false;
    if (!on) PatchCall(kCallLights, reinterpret_cast<uintptr_t>(&ProcessLights), kFnLights, false, s_foreignLights);
    if (!PatchCall(kCallGenPolys, reinterpret_cast<uintptr_t>(&GeneratePolys), kFnGenPolys, on, s_foreign)) return false;
    if (on) PatchCall(kCallLights, reinterpret_cast<uintptr_t>(&ProcessLights), kFnLights, true, s_foreignLights);
    return true;
}

bool PatchCars(bool on) {
    static bool s_foreignOwn = false, s_foreignOther = false;
    const uintptr_t own = reinterpret_cast<uintptr_t>(&StubCastOwn), other = reinterpret_cast<uintptr_t>(&StubCastOther);
    const bool a = PatchCall(kCallCastOwn, own, kFnCastOwn, on, s_foreignOwn);
    const bool b = PatchCall(kCallCastOther, other, kFnCastList, on, s_foreignOther);
    if (on && !(a && b)) {
        PatchCall(kCallCastOwn, own, kFnCastOwn, false, s_foreignOwn);
        PatchCall(kCallCastOther, other, kFnCastList, false, s_foreignOther);
    }
    return a && b;
}

unsigned FreeBunches() {
    unsigned n = 0;
    for (const uint8_t* b = *reinterpret_cast<const uint8_t* const*>(kEmptyBunches); b && n < 50000; b = At<const uint8_t*>(b, 0x54)) n++;
    return n;
}

}

void Set(bool on, bool cars, void (*log)(const char* line)) {
    g_log = log;
    if (on != g_on) {
        static bool s_noTable = false;
        if (on && !g_count && !FindTable()) {
            if (!s_noTable) Logf("light pools: the static shadow table is not one this knows -- left off");
            s_noTable = true;
            return;
        }
        if (on && !Patch(true)) return;
        if (!on) Patch(false);
        g_on = on;
        FreeAll();
        if (on) Logf("light pools: on -- lamp pools also fall on large static objects (light_pools); %d static shadows at %08X, sectors at %08X", g_count, static_cast<unsigned>(g_static), static_cast<unsigned>(g_sectors));
        else Logf("light pools: stock");
    }
    const bool wantCars = g_on && cars;
    if (wantCars != g_cars && (PatchCars(wantCars) || !wantCars)) {
        g_cars = wantCars;
        Logf(wantCars ? "light pools: car headlight pools also fall on large static objects (car_light_pools)" : "light pools: car headlight pools stock");
    }
    if (!g_on) return;
    if (g_carFrame) {
        g_carFrames++;
        g_carTicks += g_carFrame;
        g_carMax = Hi(g_carMax, g_carFrame);
        g_carFrame = 0;
    }
    const DWORD now = GetTickCount();
    if (now - g_nextPoll < 0x80000000u) {
        g_nextPoll = now + kPollMs;
        for (int i = 0; i < g_count; i++) {
            void* b = Bunch(i);
            if (!b) { g_bunch[i] = nullptr; continue; }
            if (b != g_bunch[i]) { g_bunch[i] = b; g_sig[i] = Fingerprint(i); continue; }
            if (Fingerprint(i) == g_sig[i]) continue;
            reinterpret_cast<void(__thiscall*)(void*)>(kFnShadowFree)(Shadow(i));
            g_bunch[i] = nullptr;
            g_freed++;
        }
        g_grow = *reinterpret_cast<const uint8_t*>(kBunchTake) == 0xE9;
        if (!g_grow) {
            const unsigned free = FreeBunches();
            if (free < g_minFree) g_minFree = free;
        }
    }
    if (now - g_nextReport < 0x80000000u) {
        if (g_nextReport && g_built && g_grow)
            Logf("light pools: %u built, %u of them with polygons on objects (%u objects), %u rebuilt for new ground; the poly bunch pool grows on demand (limit adjuster)",
                 g_built, g_withObjects, g_objects, g_freed);
        else if (g_nextReport && g_built)
            Logf("light pools: %u built, %u of them with polygons on objects (%u objects), %u rebuilt for new ground, %u left without objects (few poly bunches), fewest free poly bunches %u",
                 g_built, g_withObjects, g_objects, g_freed, g_skipped, g_minFree);
        if (g_nextReport && g_carFrames) {
            LARGE_INTEGER f;
            QueryPerformanceFrequency(&f);
            const double us = 1e6 / static_cast<double>(f.QuadPart);
            Logf("light pools: car headlights %u frames, avg %.1f us, max %.1f us a frame, %u sector casts on %u objects",
                 g_carFrames, static_cast<double>(g_carTicks) * us / g_carFrames, static_cast<double>(g_carMax) * us, g_carCasts, g_carObjects);
        }
        if (g_nextReport && g_capCalls)
            Logf("light pools: %u custom lamp lights toned down to stock pool brightness in %u entity passes (last model %d)",
                 g_capLights, g_capCalls, g_capModel);
        g_nextReport = now + kReportMs;
        g_built = g_withObjects = g_objects = g_freed = g_skipped = 0;
        g_capCalls = g_capLights = 0;
        g_carFrames = g_carCasts = g_carObjects = 0;
        g_carTicks = g_carMax = 0;
        std::memset(g_skipNoted, 0, sizeof(g_skipNoted));
        g_minFree = 0xFFFFFFFFu;
    }
}

}
