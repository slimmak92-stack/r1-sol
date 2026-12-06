// Standalone port of SOLS.asi acoustics/Space.cpp (the ray-traced occlusion / echo / route / room estimator).
// plugin-sdk is gone: the game is reached through the raw GTA SA 1.0 US sites below. NOTHING here plays sound; it only produces
// per-source gains (SpaceDirect/SpaceTaps/SpaceRoutes) and a room estimate (SpaceRoom) for a mixer the caller owns.
// Call SpaceRun from the game thread only (CWorld::ProcessLineOfSight is not thread-safe).
#include "Space.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "spike_abi.h"

namespace acoustics {

float Vec::Len() const { return std::sqrt(Dot(*this)); }

Vec Vec::Unit() const {
    const float l = Len();
    return l > 1e-5f ? *this * (1.0f / l) : Vec{ 0.0f, 0.0f, 1.0f };
}

namespace {

enum Mat : uint8_t { M_CONCRETE, M_WOOD, M_METAL, M_GLASS, M_EARTH, M_LEAVES, M_FABRIC, M_CAR, M_FENCE, M_PLASTER, M_COUNT };
struct MatRow { const char* name; float loss[3], perMetre[3], absorb[3]; };
constexpr MatRow kMat[M_COUNT] = {
    { "concrete", { 13, 27, 44 }, { 12, 24, 36 }, { 0.03f, 0.05f, 0.09f } },
    { "wood",     {  7, 14, 24 }, {  6, 14, 22 }, { 0.16f, 0.12f, 0.12f } },
    { "metal",    {  9, 19, 31 }, { 10, 20, 30 }, { 0.06f, 0.06f, 0.08f } },
    { "glass",    {  6, 12, 20 }, {  8, 16, 24 }, { 0.18f, 0.07f, 0.05f } },
    { "earth",    { 18, 36, 56 }, { 14, 28, 40 }, { 0.20f, 0.45f, 0.65f } },
    { "leaves",   {  1,  2,  5 }, {  1,  2,  4 }, { 0.15f, 0.45f, 0.70f } },
    { "fabric",   {  2,  5, 10 }, {  4,  8, 14 }, { 0.15f, 0.45f, 0.65f } },
    { "car",      {  3,  8, 14 }, {  1,  2,  4 }, { 0.10f, 0.12f, 0.20f } },
    { "fence",    {  0,  1,  2 }, {  0,  1,  2 }, { 0.70f, 0.75f, 0.80f } },
    { "plaster",  {  5, 10, 18 }, {  2,  4,  7 }, { 0.03f, 0.05f, 0.09f } },
};

constexpr int kPlanes = 32, kListen = 32, kEmit = 24, kPool = 6, kTracked = kAllVoices;
constexpr float kListenRange = 45.0f, kEmitRange = 32.0f, kPi = 3.14159265f, kTick = 1.0f / 60.0f;
constexpr DWORD kPlaneKeepMs = 12000, kRecheckMs = 200;

struct Plane { bool used = false; Vec n; float d = 0.0f; Mat mat = M_CONCRETE; DWORD seen = 0; uint16_t gen = 0; };
struct Route { bool on = false; int n = 0; Vec p[2]; int fails = 0; float fade = 0.0f; uint16_t gen = 0; DWORD checked = 0; };

struct Track {
    bool used = false, known = false, primed = false;
    Pose pose;
    Vec stillAt;
    uint8_t bits = 0xFF;
    int occAt = 0, emitAt = 0, planeAt = 0;
    float vis = 1.0f, trans[3] = { 1.0f, 1.0f, 1.0f }, transTo[3] = { 1.0f, 1.0f, 1.0f };
    Mat mat = M_CONCRETE;
    bool plane[kPlanes] = {};
    float planeFade[kPlanes] = {};
    uint16_t planeGen[kPlanes] = {};
    int tap[kTapPaths] = { -1, -1, -1, -1, -1, -1, -1, -1 };
    Route route[kRoutePaths];
    Vec nearP[kPool], farP[kPool];
    int nearN = 0, farN = 0;
};

Plane g_plane[kPlanes];
Track g_track[kTracked];
Vec   g_ear, g_lastEar;
void* g_ignore = nullptr;
Tuning g_tune;
float g_hit[kListen];
Mat   g_hitMat[kListen];
int   g_listenAt = 0, g_listenSeen = 0, g_job = 0;
unsigned g_turn = 0, g_occTurn = 0;
int   g_rays = 0;
unsigned g_idle = 0;
bool  g_started = false;
DWORD g_movedAt = 0;
Vec   g_stillEar;
Room  g_room;
SpaceStat g_stat{};
float g_open = 1.0f;
uint32_t g_rnd = 0x9E3779B9;
LARGE_INTEGER g_last{};
float g_tickDue = kTick;

float Rnd() {
    g_rnd ^= g_rnd << 13;
    g_rnd ^= g_rnd >> 17;
    g_rnd ^= g_rnd << 5;
    return static_cast<float>(g_rnd) * (1.0f / 4294967296.0f);
}

Mat MatOf(uint8_t s) {
    switch (s) {
    case 42: case 43: case 44: case 70: case 72: case 73: case 158: case 172: case 173: case 174: case 59: return M_WOOD;
    case 45: case 46: case 47: case 175: return M_GLASS;
    case 50: case 51: case 54: case 56: case 58: case 162: case 164: case 167: case 168: case 171: case 170: return M_METAL;
    case 52: case 53: case 55: case 57: return M_FENCE;
    case 60: case 63: case 64: case 65: return M_CAR;
    case 23: case 40: case 41: return M_LEAVES;
    case 61: case 66: case 67: case 68: case 71: case 163: case 166: case 169: case 176: return M_FABRIC;
    default: break;
    }
    if ((s >= 111 && s <= 117) || s == 143 || s == 145) return M_LEAVES;
    if ((s >= 9 && s <= 22) || (s >= 24 && s <= 33) || (s >= 74 && s <= 88) || (s >= 109 && s <= 133) || (s >= 146 && s <= 160)) return M_EARTH;
    return M_CONCRETE;
}

// Sites. Provenance: kFnLos = SOLS Main.cpp kFnProcessLineOfSight / FairPlay.cpp kFnLosHit (cdecl, from&, to&, CColPoint&, CEntity*&, 8 bools);
// kCurrArea = SOLS LightPools.cpp kCurrArea (int); colPoint size 0x2C and the hit point in its first 12 bytes = FairPlay.cpp CamPoint;
// entity type byte at +0x36 (& 7), vehicle = 2 = Space.cpp (m_nType == 2) and ClientFixes.cpp kTypeAt.
constexpr uintptr_t kFnLos = 0x56BA00, kCurrArea = 0xB72914;
constexpr size_t kColPointSize = 0x2C, kEntTypeAt = 0x36;
constexpr uint8_t kTypeVehicle = 2;
constexpr uintptr_t kExeLow = 0x401000, kExeHigh = 0x820000;   // same bounds Dirt.cpp uses for gta_sa.exe 1.0 US code

LosLayout g_lay{};
bool g_ready = false;
volatile LONG g_losFaults = 0, g_badHits = 0;

bool Finite(float v) { return std::isfinite(v) && std::fabs(v) < 1.0e6f; }

bool Inside() {
    int area = 0;
    SafeRead(reinterpret_cast<const void*>(kCurrArea), area);
    return area != 0 || g_ear.z > 900.0f;
}

bool IsVehicle(const void* ent) {
    uint8_t b = 0;
    return ent && SafeRead(reinterpret_cast<const uint8_t*>(ent) + kEntTypeAt, b) && (b & 7) == kTypeVehicle;
}

struct Hit { Vec at, n; Mat mat = M_CONCRETE; void* ent = nullptr; };

using LosFn = bool(__cdecl*)(const float*, const float*, void*, void*&, bool, bool, bool, bool, bool, bool, bool, bool);

bool LineOfSight(const float (&from)[3], const float (&to)[3], uint8_t (&cp)[kColPointSize], void*& ent, void* ignore) {
    void** const slot = reinterpret_cast<void**>(g_lay.ignoreEntity);
    void* const was = *slot;
    *slot = ignore;
    bool any = false;
    __try {
        any = reinterpret_cast<LosFn>(kFnLos)(from, to, cp, ent, true, true, false, true, false, false, false, false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        any = false;
        InterlockedIncrement(&g_losFaults);
    }
    *slot = was;
    return any;
}

bool Cast(const Vec& a, const Vec& b, void* ignore, Hit& h) {
    if (!g_ready || !Finite(a.x) || !Finite(a.y) || !Finite(a.z) || !Finite(b.x) || !Finite(b.y) || !Finite(b.z)) return false;
    const float from[3] = { a.x, a.y, a.z }, to[3] = { b.x, b.y, b.z };
    alignas(4) uint8_t cp[kColPointSize] = {};
    void* ent = nullptr;
    const bool any = LineOfSight(from, to, cp, ent, ignore);
    g_rays++;
    if (!any) return false;
    float p[3], n[3];
    std::memcpy(p, cp, sizeof p);
    std::memcpy(n, cp + g_lay.normalAt, sizeof n);
    h.at = { p[0], p[1], p[2] };
    const bool sane = Finite(p[0]) && Finite(p[1]) && Finite(p[2]) && Finite(n[0]) && Finite(n[1]) && Finite(n[2]);
    if (!sane) {
        InterlockedIncrement(&g_badHits);
        h.at = b;                      // a blocked ray with no usable point: treat it as ending at the target
        h.n = { 0.0f, 0.0f, 0.0f };    // AddPlane rejects a normal that is not unit length
    } else {
        h.n = { n[0], n[1], n[2] };
        if (h.n.Dot(b - a) > 0.0f) h.n = h.n * -1.0f;
    }
    h.mat = MatOf(cp[g_lay.surfaceBAt]);
    h.ent = ent;
    return true;
}

bool ClearToSource(const Vec& a, const Track& t, const Vec& at) {
    Hit h;
    if (!Cast(a, at, g_ignore, h)) return true;
    return h.ent && h.ent == t.pose.self;
}

bool ClearBetween(const Vec& a, const Vec& b) {
    Hit h;
    return !Cast(a, b, g_ignore, h);
}

Vec Centre(const Track& t) { return t.pose.pos + Vec{ 0.0f, 0.0f, 0.5f }; }

Vec Sphere(int i, int n, float lo, float hi) {
    const float z = lo + (hi - lo) * (i + 0.5f) / n;
    const float r = std::sqrt(std::max(0.0f, 1.0f - z * z)), a = i * 2.39996323f;
    return { r * std::cos(a), r * std::sin(a), z };
}

void AddPlane(const Hit& h, DWORD now) {
    if (h.n.Len() < 0.9f || h.n.z > 0.6f || IsVehicle(h.ent) || h.mat == M_FENCE || h.mat == M_LEAVES) return;
    const float d = h.n.Dot(h.at);
    Plane* pick = nullptr;
    for (Plane& p : g_plane) {
        if (p.used && p.n.Dot(h.n) > 0.97f && std::fabs(p.d - d) < 0.6f) {
            p.seen = now;
            return;
        }
        if (p.used && now - p.seen > kPlaneKeepMs) p.used = false;
        if (!pick || (pick->used && (!p.used || now - p.seen > now - pick->seen))) pick = &p;
    }
    if (pick->used && now - pick->seen < 3000) return;
    const uint16_t gen = pick->gen;
    *pick = Plane{};
    pick->used = true;
    pick->n = h.n;
    pick->d = d;
    pick->mat = h.mat;
    pick->seen = now;
    pick->gen = static_cast<uint16_t>(gen + 1);
}

bool Mirror(const Plane& p, const Vec& src, Vec& image, Vec& at, float& total) {
    const float sd = p.n.Dot(src) - p.d, ld = p.n.Dot(g_ear) - p.d;
    if (sd < 0.3f || ld < 0.3f) return false;
    image = src - p.n * (2.0f * sd);
    at = g_ear + (image - g_ear) * (ld / (ld + sd));
    total = (image - g_ear).Len();
    return true;
}

void JobOcclusion(Track& t) {
    if (t.pose.inside) {
        t.bits = 0xFF;
        t.known = true;
        return;
    }
    static const Vec kAround[8] = { { 0, 0, 0.5f }, { 1.1f, 0, 0.4f }, { -1.1f, 0, 0.4f }, { 0, 1.1f, 0.4f },
                                    { 0, -1.1f, 0.4f }, { 0.7f, 0.7f, 1.3f }, { -0.7f, -0.7f, 1.3f }, { 0, 0, 1.6f } };
    const int i = t.occAt;
    t.occAt = (t.occAt + 1) & 7;
    const float w = t.pose.spread;
    const Vec at = t.pose.pos + Vec{ kAround[i].x * w, kAround[i].y * w, 0.5f + (kAround[i].z - 0.5f) * w };
    Hit h;
    const bool blocked = Cast(g_ear, at, g_ignore, h) && !(h.ent && h.ent == t.pose.self);
    if (blocked) t.bits &= static_cast<uint8_t>(~(1u << i));
    else t.bits |= static_cast<uint8_t>(1u << i);
    if (!t.known) t.bits = blocked ? 0 : 0xFF;
    if (blocked && (i == 0 || !t.known)) {
        float loss[3];
        Hit r;
        const Vec c = Centre(t);
        const bool back = Cast(c, g_ear, t.pose.self, r) && !(r.ent && r.ent == g_ignore);
        const float thick = back ? (r.at - h.at).Len() : 0.3f;
        const bool in = Inside();
        const Mat hm = in && h.mat == M_CONCRETE ? M_PLASTER : h.mat, rm = in && r.mat == M_CONCRETE ? M_PLASTER : r.mat;
        const float kh = hm == M_PLASTER ? g_tune.wall : 1.0f, kr = rm == M_PLASTER ? g_tune.wall : 1.0f;
        for (int b = 0; b < 3; b++) {
            loss[b] = kMat[hm].loss[b] * kh;
            if (thick > 3.0f && back) loss[b] += kMat[rm].loss[b] * kr * 0.7f;
            else loss[b] += kMat[hm].perMetre[b] * kh * std::min(thick, 2.0f);
            t.transTo[b] = std::pow(10.0f, -loss[b] * g_tune.transmit / 20.0f);
        }
        t.mat = hm;
    }
    if (!t.known) {
        t.vis = blocked ? 0.0f : 1.0f;
        std::copy(t.transTo, t.transTo + 3, t.trans);
        t.known = true;
    }
}

void JobListen(DWORD now) {
    const int i = g_listenAt;
    g_listenAt = (g_listenAt + 1) % kListen;
    g_listenSeen = std::min(kListen, g_listenSeen + 1);
    Hit h;
    const Vec dir = Sphere(i, kListen, -0.2f, 1.0f);
    if (Cast(g_ear, g_ear + dir * kListenRange, g_ignore, h)) {
        g_hit[i] = (h.at - g_ear).Len();
        g_hitMat[i] = h.mat;
        AddPlane(h, now);
    } else {
        g_hit[i] = -1.0f;
    }
}

void JobEmit(Track& t, DWORD now) {
    const Vec dir = Sphere(t.emitAt, kEmit, -0.1f, 0.9f);
    t.emitAt = (t.emitAt + 1) % kEmit;
    Hit h;
    const Vec c = Centre(t);
    if (Cast(c, c + dir * kEmitRange, t.pose.self, h)) AddPlane(h, now);
}

void JobPlane(Track& t) {
    const Vec src = Centre(t);
    for (int n = 0; n < kPlanes; n++) {
        const int i = t.planeAt;
        t.planeAt = (t.planeAt + 1) % kPlanes;
        const Plane& p = g_plane[i];
        if (!p.used) {
            t.plane[i] = false;
            continue;
        }
        if (t.planeGen[i] != p.gen) {
            t.planeGen[i] = p.gen;
            t.plane[i] = false;
            t.planeFade[i] = 0.0f;
        }
        Vec image, at;
        float total = 0.0f;
        if (!Mirror(p, src, image, at, total) || total > t.pose.radius * 2.0f + 10.0f) {
            t.plane[i] = false;
            continue;
        }
        Hit h;
        const Vec dir = (at - g_ear).Unit();
        bool ok = Cast(g_ear, at + dir * 0.7f, g_ignore, h) && (h.at - at).Len() < 1.2f && h.n.Dot(p.n) > 0.8f;
        if (ok) ok = ClearToSource(at + p.n * 0.3f, t, src);
        t.plane[i] = ok;
        return;
    }
}

float RouteLength(const Route& r, const Vec& src) {
    float len = (r.p[0] - g_ear).Len();
    if (r.n == 2) len += (r.p[1] - r.p[0]).Len();
    return len + (src - r.p[r.n - 1]).Len();
}

void Offer(Track& t, const Vec* p, int n) {
    const Vec src = Centre(t);
    Route r;
    r.on = true;
    r.n = n;
    for (int i = 0; i < n; i++) r.p[i] = p[i];
    r.checked = GetTickCount();
    const float len = RouteLength(r, src);
    if (len > t.pose.radius * 1.8f) return;
    const Vec dir = (p[0] - g_ear).Unit();
    Route* pick = nullptr;
    for (Route& e : t.route) {
        if (!e.on) continue;
        if ((e.p[0] - g_ear).Unit().Dot(dir) > 0.9f) {
            if (len < RouteLength(e, src) * 0.96f && e.n == n) {
                r.gen = e.gen;
                r.fade = e.fade;
                e = r;
            }
            return;
        }
    }
    for (Route& e : t.route) if (!e.on && e.fade < 0.01f) { pick = &e; break; }
    if (!pick) {
        for (Route& e : t.route) if (e.on && (!pick || RouteLength(e, src) > RouteLength(*pick, src))) pick = &e;
        if (!pick || len > RouteLength(*pick, src) * 0.85f) return;
    }
    r.gen = static_cast<uint16_t>(pick->gen + 1);
    *pick = r;
}

Vec Ring(const Vec& c, float lo, float hi) {
    const float a = Rnd() * 2.0f * kPi, r = lo + (hi - lo) * Rnd();
    return c + Vec{ r * std::cos(a), r * std::sin(a), Rnd() < 0.25f ? 1.0f + 3.0f * Rnd() : 0.5f * Rnd() };
}

void JobRoute(Track& t, DWORD now) {
    const Vec src = Centre(t);
    for (Route& r : t.route) {
        if (!r.on || now - r.checked < kRecheckMs) continue;
        r.checked = now;
        bool ok = ClearBetween(g_ear, r.p[0]);
        if (ok && r.n == 2) ok = ClearBetween(r.p[0], r.p[1]);
        if (ok) ok = ClearToSource(r.p[r.n - 1], t, src);
        r.fails = ok ? 0 : r.fails + 1;
        if (r.fails >= 2) r.on = false;
        return;
    }
    if (t.vis > 0.6f) return;
    const float reach = std::min(14.0f, 4.0f + (src - g_ear).Len() * 0.5f);
    const int kind = static_cast<int>(Rnd() * 4.0f);
    if (kind == 0) {
        const Vec p = Ring(g_ear, 1.5f, reach);
        if (!ClearBetween(g_ear, p)) return;
        if (ClearToSource(p, t, src)) Offer(t, &p, 1);
        else t.nearP[t.nearN++ % kPool] = p;
    } else if (kind == 1) {
        const Vec q = Ring(src, 2.0f, reach);
        if (!ClearToSource(q, t, src)) return;
        if (ClearBetween(g_ear, q)) Offer(t, &q, 1);
        else t.farP[t.farN++ % kPool] = q;
    } else if (kind == 2) {
        if (!t.nearN || !t.farN) return;
        const Vec pq[2] = { t.nearP[static_cast<int>(Rnd() * std::min(t.nearN, kPool)) % kPool],
                            t.farP[static_cast<int>(Rnd() * std::min(t.farN, kPool)) % kPool] };
        if (ClearBetween(pq[0], pq[1]) && ClearBetween(g_ear, pq[0]) && ClearToSource(pq[1], t, src)) Offer(t, pq, 2);
    } else {
        const Route& r = t.route[Rnd() < 0.5f ? 0 : 1];
        if (!r.on || r.n != 1) return;
        const Vec p = r.p[0] + Vec{ Rnd() * 3.0f - 1.5f, Rnd() * 3.0f - 1.5f, Rnd() - 0.5f };
        if (ClearBetween(g_ear, p) && ClearToSource(p, t, src)) Offer(t, &p, 1);
    }
}

void Estimate() {
    if (g_listenSeen < kListen / 2) return;
    int open = 0;
    float dist = 0.0f, absorb = 0.0f;
    for (int i = 0; i < g_listenSeen; i++) {
        if (g_hit[i] < 0.0f) {
            open++;
            dist += kListenRange;
            continue;
        }
        dist += g_hit[i];
        absorb += kMat[g_hitMat[i]].absorb[1];
    }
    const int hits = g_listenSeen - open;
    g_open = static_cast<float>(open) / g_listenSeen;
    const float mean = std::max(2.0f, dist / g_listenSeen);
    const float surface = hits ? absorb / hits : 1.0f;
    const bool furnished = Inside();
    const float a = std::clamp(g_open + (1.0f - g_open) * (surface + (furnished ? 0.24f : 0.06f)), 0.08f, 0.99f);
    g_room.t60 = std::clamp(0.0403f * mean / -std::log(1.0f - a) * 1.4f, 0.2f, furnished ? 1.4f : 2.8f);
    g_room.t60High = g_room.t60 * 0.5f;
    g_room.gain = hits ? std::clamp(2.0f / mean * std::sqrt((1.0f - a) / a) * (1.0f - g_open), 0.0f, furnished ? 0.25f : 0.45f) * g_tune.reverb : 0.0f;
    g_room.predelay = std::clamp(mean / 343.0f, 0.004f, 0.09f);
}

Track* Find(uint32_t key) {
    for (Track& t : g_track) if (t.used && t.pose.key == key) return &t;
    return nullptr;
}

void Sync(const Pose* poses, int count) {
    for (Track& t : g_track) {
        if (!t.used) continue;
        bool still = false;
        for (int i = 0; i < count; i++) still = still || poses[i].key == t.pose.key;
        if (!still) t = Track{};
    }
    for (int i = 0; i < count; i++) {
        Track* t = Find(poses[i].key);
        if (!t) {
            for (Track& f : g_track) if (!f.used) { t = &f; break; }
            if (!t) continue;
            *t = Track{};
            t->used = true;
        } else if ((t->pose.pos - poses[i].pos).Len() > 15.0f) {
            *t = Track{};
            t->used = true;
        }
        if ((t->stillAt - poses[i].pos).Len() > 0.3f) {
            t->stillAt = poses[i].pos;
            g_movedAt = GetTickCount();
        }
        t->pose = poses[i];
    }
}

template <typename Within>
void Prime(Track& t, Within within) {
    t.primed = true;
    for (int i = 0; i < (t.pose.inside ? 1 : 4); i++) JobOcclusion(t);
    int bits = 0;
    for (int i = 0; i < 8; i++) bits += (t.bits >> i) & 1;
    t.vis = bits / 8.0f;
    std::copy(t.transTo, t.transTo + 3, t.trans);
    if (g_tune.echo > 0.0f) for (int i = 0; i < 10 && within(); i++) JobPlane(t);
    for (int i = 0; i < kPlanes; i++) if (t.plane[i]) t.planeFade[i] = 1.0f;
}

void Smooth(float dt) {
    const float fast = 1.0f - std::exp(-dt / 0.08f), slow = 1.0f - std::exp(-dt / 0.15f);
    for (Track& t : g_track) {
        if (!t.used) continue;
        int bits = 0;
        for (int i = 0; i < 8; i++) bits += (t.bits >> i) & 1;
        t.vis += (bits / 8.0f - t.vis) * fast;
        for (int b = 0; b < 3; b++) t.trans[b] += (t.transTo[b] - t.trans[b]) * fast;
        for (int i = 0; i < kPlanes; i++) {
            const bool want = t.plane[i] && g_plane[i].used && t.planeGen[i] == g_plane[i].gen;
            t.planeFade[i] += ((want ? 1.0f : 0.0f) - t.planeFade[i]) * slow;
        }
        for (Route& r : t.route) r.fade += ((r.on && t.vis < 0.8f ? 1.0f : 0.0f) - r.fade) * slow;
    }
}

}

void SpaceReset() {
    for (Plane& p : g_plane) {
        const uint16_t gen = p.gen;
        p = Plane{};
        p.gen = gen;
    }
    for (Track& t : g_track) t = Track{};
    g_listenAt = g_listenSeen = 0;
    g_started = false;
    g_tickDue = kTick;
    g_room = Room{};
    g_open = 1.0f;
}

void SpaceRun(const Vec& ear, void* ignore, const Pose* poses, int count, const Tuning& tune, float maxMs) {
    if (!g_ready || !Finite(ear.x) || !Finite(ear.y) || !Finite(ear.z)) return;
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    const float dt = g_started ? std::clamp(static_cast<float>(t0.QuadPart - g_last.QuadPart) / f.QuadPart, 0.0f, 0.2f) : 0.016f;
    g_last = t0;
    if (g_started && (ear - g_lastEar).Len() > 15.0f) SpaceReset();
    g_tickDue = std::min(g_tickDue + dt, 2.0f * kTick);
    const bool tick = g_tickDue >= kTick;
    if (tick) g_tickDue -= kTick;
    g_started = true;
    g_ear = g_lastEar = ear;
    g_ignore = ignore;
    g_tune = tune;
    g_rays = 0;
    const DWORD now = GetTickCount();
    Sync(poses, count);
    if ((ear - g_stillEar).Len() > 0.3f) {
        g_stillEar = ear;
        g_movedAt = now;
    }
    const bool still = now - g_movedAt > 2000;
    if (still) maxMs *= 0.35f;
    const int jobRays = still ? tune.rays * 35 / 100 : tune.rays;

    Track* live[kTracked];
    int n = 0;
    for (Track& t : g_track) if (t.used) live[n++] = &t;
    auto left = [&](float share, int cap) {
        QueryPerformanceCounter(&t1);
        return g_rays < cap && static_cast<float>(t1.QuadPart - t0.QuadPart) * 1000.0f / f.QuadPart < maxMs * share;
    };
    auto within = [&] {
        QueryPerformanceCounter(&t1);
        return static_cast<float>(t1.QuadPart - t0.QuadPart) * 1000.0f / f.QuadPart < 0.5f;
    };
    for (int i = 0; i < n; i++) if (live[i]->pose.prime && !live[i]->primed && within()) Prime(*live[i], within);
    if (tick && count == 0 && tune.idle && (++g_idle & 1)) {
        JobListen(now);
        Estimate();
    }
    if (tick && count > 0) {
        for (int i = 0; i < n && left(0.5f, tune.rays); i++) JobOcclusion(*live[g_occTurn++ % n]);
        for (int guard = 0; guard < 64 && left(1.0f, jobRays); guard++) {
            const int job = g_job;
            g_job = (g_job + 1) % 6;
            if (job == 0 || job == 3) {
                JobListen(now);
                continue;
            }
            if (!n) continue;
            Track& t = *live[g_turn++ % n];
            if (job == 1) JobEmit(t, now);
            else if (job == 2 || job == 5) { if (tune.echo > 0.0f) JobPlane(t); }
            else if (tune.route > 0.0f && !t.pose.inside) JobRoute(t, now);
        }
        Estimate();
    }
    Smooth(dt);
    QueryPerformanceCounter(&t1);
    const float ms = static_cast<float>(t1.QuadPart - t0.QuadPart) * 1000.0f / f.QuadPart;
    g_stat.ms += (ms - g_stat.ms) * 0.05f;
    if (tick) g_stat.rays = g_rays;
}

Heard SpaceDirect(uint32_t key) {
    Heard h;
    Track* t = Find(key);
    if (!t || !t->known || t->pose.inside) return h;
    h.vis = t->vis;
    const float bend[3] = { std::sqrt(t->vis), std::pow(t->vis, 0.75f), t->vis };
    for (int b = 0; b < 3; b++) {
        const float g = bend[b] + (1.0f - bend[b]) * t->trans[b];
        h.g[b] = 1.0f + (g - 1.0f) * g_tune.occlusion;
    }
    return h;
}

void SpaceTaps(uint32_t key, Arrival (&out)[kTapPaths]) {
    for (Arrival& a : out) a = Arrival{};
    Track* t = Find(key);
    if (!t || g_tune.echo <= 0.0f) return;
    const Vec src = Centre(*t);
    float strength[kPlanes] = {};
    bool taken[kPlanes] = {};
    for (int i = 0; i < kPlanes; i++) {
        Vec image, at;
        float total = 0.0f;
        if (!g_plane[i].used || t->planeFade[i] < 0.01f || !Mirror(g_plane[i], src, image, at, total)) continue;
        strength[i] = t->planeFade[i] * (1.0f - kMat[g_plane[i].mat].absorb[1]) / (4.0f + total);
    }
    for (int& s : t->tap) {
        if (s >= 0 && strength[s] <= 0.0f) s = -1;
        if (s >= 0) taken[s] = true;
    }
    for (int& s : t->tap) {
        if (s >= 0) continue;
        int best = -1;
        for (int i = 0; i < kPlanes; i++) if (!taken[i] && strength[i] > 0.0f && (best < 0 || strength[i] > strength[best])) best = i;
        if (best < 0) break;
        s = best;
        taken[best] = true;
    }
    for (int k = 0; k < kTapPaths; k++) {
        const int i = t->tap[k];
        if (i < 0) continue;
        Vec image, at;
        float total = 0.0f;
        if (!Mirror(g_plane[i], src, image, at, total)) continue;
        Arrival& a = out[k];
        a.key = (static_cast<uint32_t>(g_plane[i].gen) << 8) | static_cast<uint32_t>(i + 1);
        a.from = image;
        a.length = total;
        for (int b = 0; b < 3; b++) a.g[b] = t->planeFade[i] * (1.0f - kMat[g_plane[i].mat].absorb[b]) * 0.5f * g_tune.echo;
    }
}

void SpaceRoutes(uint32_t key, Arrival (&out)[kRoutePaths]) {
    for (Arrival& a : out) a = Arrival{};
    Track* t = Find(key);
    if (!t || t->pose.inside || g_tune.route <= 0.0f) return;
    const Vec src = Centre(*t);
    for (int k = 0; k < kRoutePaths; k++) {
        const Route& r = t->route[k];
        if (r.n < 1 || r.fade < 0.01f) continue;
        Vec at = g_ear, dir = (r.p[0] - g_ear).Unit();
        float bend = 0.0f;
        for (int i = 0; i < r.n; i++) {
            const Vec nextAt = i + 1 < r.n ? r.p[i + 1] : src;
            const Vec nd = (nextAt - r.p[i]).Unit();
            bend += std::acos(std::clamp(dir.Dot(nd), -1.0f, 1.0f));
            dir = nd;
            at = r.p[i];
        }
        Arrival& a = out[k];
        a.key = (static_cast<uint32_t>(r.gen) << 8) | static_cast<uint32_t>(k + 1);
        a.from = r.p[0];
        a.length = RouteLength(r, src);
        const float perRad[3] = { 2.5f, 6.0f, 11.0f };
        const float w = r.fade * (1.0f - t->vis) * g_tune.route * 0.8f;
        for (int b = 0; b < 3; b++) a.g[b] = w * std::pow(10.0f, -perRad[b] * bend / 20.0f);
    }
}

Room SpaceRoom() { return g_room; }

SpaceStat SpaceStats() {
    SpaceStat s = g_stat;
    s.open = g_open;
    s.t60 = g_room.t60;
    s.planes = s.taps = s.routes = 0;
    s.vis = 1.0f;
    s.material = "none";
    for (const Plane& p : g_plane) s.planes += p.used;
    for (const Track& t : g_track) {
        if (!t.used) continue;
        for (int i : t.tap) s.taps += i >= 0;
        for (const Route& r : t.route) s.routes += r.on;
        if (t.vis < s.vis) {
            s.vis = t.vis;
            s.material = kMat[t.mat].name;
        }
    }
    return s;
}


void Configure(const LosLayout& l) { g_lay = l; }

bool Ready() { return g_ready; }

bool Init(void (*log)(const char* line), const uint8_t* losHead, size_t losHeadLen) {
    auto say = [&](const char* fmt, ...) {
        if (!log) return;
        char line[300];
        va_list ap;
        va_start(ap, fmt);
        _vsnprintf_s(line, sizeof line, _TRUNCATE, fmt, ap);
        va_end(ap);
        log(line);
    };
    g_ready = false;
    char missing[160] = "";
    auto add = [&](const char* n) { const size_t k = std::strlen(missing); _snprintf_s(missing + k, sizeof missing - k, _TRUNCATE, "%s%s", k ? ", " : "", n); };
    if (g_lay.ignoreEntity == kUnset) add("IgnoreEntityVA");
    if (g_lay.normalAt == kUnset) add("ColPointNormalAt");
    if (g_lay.surfaceBAt == kUnset) add("ColPointSurfaceBAt");
    if (missing[0]) { say("space: not started, [space] values not set: %s (see README)", missing); return false; }
    if (g_lay.normalAt + 12 > kColPointSize || g_lay.normalAt % 4 != 0 || g_lay.surfaceBAt >= kColPointSize || g_lay.normalAt < 12) {
        say("space: not started, ColPointNormalAt / ColPointSurfaceBAt do not fit a %u-byte CColPoint after its 12-byte point", static_cast<unsigned>(kColPointSize));
        return false;
    }
    // The ignore-entity pointer must be a 4-aligned, committed, writable data address inside gta_sa.exe's image.
    const HMODULE exe = GetModuleHandleA(nullptr);
    MEMORY_BASIC_INFORMATION mbi{};
    const bool inExe = exe && g_lay.ignoreEntity % 4 == 0 && g_lay.ignoreEntity >= reinterpret_cast<uintptr_t>(exe) + 0x1000
                       && g_lay.ignoreEntity + 4 <= reinterpret_cast<uintptr_t>(exe) + reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const uint8_t*>(exe) + reinterpret_cast<const IMAGE_DOS_HEADER*>(exe)->e_lfanew)->OptionalHeader.SizeOfImage;
    const DWORD rw = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if (!inExe || !VirtualQuery(reinterpret_cast<const void*>(g_lay.ignoreEntity), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT || !(mbi.Protect & rw)) {
        say("space: not started, IgnoreEntityVA 0x%X is not a writable address inside the game's image", static_cast<unsigned>(g_lay.ignoreEntity));
        return false;
    }
    if (kFnLos < kExeLow || kFnLos >= kExeHigh) { say("space: not started, ProcessLineOfSight site is outside the 1.0 US code range"); return false; }
    if (losHead && losHeadLen) {
        uint8_t now[16] = {};
        if (losHeadLen > sizeof now || !SafeCopy(reinterpret_cast<const void*>(kFnLos), now, losHeadLen) || std::memcmp(now, losHead, losHeadLen) != 0) {
            say("space: not started, the bytes at 0x%X do not match [space] LosHead -- not the 1.0 US CWorld::ProcessLineOfSight", static_cast<unsigned>(kFnLos));
            return false;
        }
        say("space: ProcessLineOfSight head bytes verified");
    } else {
        say("space: ProcessLineOfSight @ 0x%X is NOT byte-verified (no [space] LosHead given); its address is from the SOLS source", static_cast<unsigned>(kFnLos));
    }
    SpaceReset();
    g_ready = true;
    say("space: started (call SpaceRun from the game thread; this module produces gains only, it plays no sound)");
    return true;
}

SpaceFaults Faults() { return { static_cast<unsigned>(g_losFaults), static_cast<unsigned>(g_badHits) }; }

}
