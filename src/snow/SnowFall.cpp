#include "Snow.h"

#include <plugin.h>
#include "CCamera.h"
#include "CColPoint.h"
#include "CPlayerPed.h"
#include "CVehicle.h"
#include "CWorld.h"
#include "RenderWare.h"
#include "common.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "SnowParts.h"

namespace snow {
namespace {

constexpr int kGrid = 64, kReach = 24, kRaysPerFrame = 20, kBatch = 256;
constexpr float kCell = 1.5f, kAbove = 60.0f, kBelow = 40.0f, kNoGround = -1000.0f, kRayMs = 0.22f;
constexpr DWORD kCellKeepMs = 7000;

struct Cell { int ix = 0x7FFFFFFF, iy = 0x7FFFFFFF; float top = kNoGround; DWORD at = 0; };
struct Offset { int x, y, d; };
struct Seed { float x, y, z, k, kz, sway, phase, fx, fy, size; };
struct Layer { float box, height, size, sizeVar, fall, fallVar, alpha, reach; int count; bool swarm; double drift[3]; };
struct Drop { bool on; float x, y, size, life, span; };

Layer g_layer[] = {
    { 22.0f, 16.0f, 0.016f, 0.020f, 1.5f, 0.7f, 0.95f, 11.0f, 1500, false, { 0, 0, 0 } },
    { 54.0f, 34.0f, 0.030f, 0.034f, 1.8f, 0.8f, 0.85f, 27.0f, 1900, false, { 0, 0, 0 } },
    { 96.0f, 60.0f, 1.900f, 1.500f, 2.4f, 0.7f, 0.55f, 48.0f, 420,  true,  { 0, 0, 0 } },
};

Cell g_cell[kGrid * kGrid];
std::vector<Offset> g_order;
size_t g_next = 0;
RwRaster* g_flake = nullptr;
RwRaster* g_swarm = nullptr;
RwRaster* g_frost = nullptr;
RwIm3DVertex g_verts[kBatch * 4];
RwImVertexIndex g_index[kBatch * 6];
Drop  g_drops[18];
CVector g_camWas, g_camSpeed;
bool  g_camKnown = false;
float g_open = 1.0f, g_time = 0.0f, g_gust = 0.0f, g_ice = 0.0f, g_dt = 0.0f, g_ms = 0.0f, g_fade = 0.0f;
int   g_flakes = 0, g_rays = 0;
float g_rayDebt = 0.0f;
uint32_t g_rnd = 0x51F15EED;
std::vector<Seed> g_seed[3];
float g_sine[1024];
bool  g_tables = false;

float Rnd() {
    g_rnd = Hash(g_rnd + 0x9E3779B9u);
    return Unit(g_rnd);
}

int CellOf(float v) { return Floor(v * (1.0 / kCell)); }
Cell& At(int ix, int iy) { return g_cell[(ix & (kGrid - 1)) + (iy & (kGrid - 1)) * kGrid]; }

bool TopAt(float x, float y, float& top) {
    const int ix = CellOf(x), iy = CellOf(y);
    const Cell& c = At(ix, iy);
    if (c.ix != ix || c.iy != iy || !c.at) return false;
    top = c.top;
    return true;
}

float CastDown(float x, float y, float z) {
    CVector from(x, y, z + kAbove);
    CColPoint cp{};
    CEntity* ent = nullptr;
    if (!CWorld::ProcessVerticalLine(from, z - kBelow, cp, ent, true, false, false, true, false, true, nullptr)) return kNoGround;
    return cp.m_vecPoint.z;
}

void BuildOrder() {
    for (int y = -kReach; y <= kReach; y++)
        for (int x = -kReach; x <= kReach; x++)
            if (x * x + y * y <= kReach * kReach) g_order.push_back({ x, y, x * x + y * y });
    std::sort(g_order.begin(), g_order.end(), [](const Offset& a, const Offset& b) { return a.d < b.d; });
}

void ScanRoofs(const CVector& cam) {
    if (g_order.empty()) BuildOrder();
    const float budget = kRayMs * Quality();
    const DWORD now = GetTickCount() | 1u;
    const double t0 = Ms();
    const int most = g_rayDebt > budget ? 0 : static_cast<int>(kRaysPerFrame * Quality());
    const int cx = CellOf(cam.x), cy = CellOf(cam.y);
    int rays = 0;
    for (size_t i = 0; i < g_order.size() && rays < most; i++) {
        const Offset& o = g_order[i];
        Cell& c = At(cx + o.x, cy + o.y);
        if (c.ix == cx + o.x && c.iy == cy + o.y && c.at) continue;
        c.ix = cx + o.x;
        c.iy = cy + o.y;
        c.top = CastDown((c.ix + 0.5f) * kCell, (c.iy + 0.5f) * kCell, cam.z);
        c.at = now;
        rays++;
        if (Ms() - t0 > budget) break;
    }
    for (size_t k = 0; k < 64 && rays < most / 2 && Ms() - t0 < budget; k++) {
        const Offset& o = g_order[g_next];
        g_next = (g_next + 1) % g_order.size();
        Cell& c = At(cx + o.x, cy + o.y);
        if (c.ix != cx + o.x || c.iy != cy + o.y || now - c.at < kCellKeepMs) continue;
        c.top = CastDown((c.ix + 0.5f) * kCell, (c.iy + 0.5f) * kCell, cam.z);
        c.at = now;
        rays++;
    }
    g_rays = rays;
    g_rayDebt = std::min(4.0f, std::max(0.0f, g_rayDebt + (rays ? static_cast<float>(Ms() - t0) : 0.0f) - budget));
    int seen = 0, open = 0;
    for (int y = -2; y <= 2; y++)
        for (int x = -2; x <= 2; x++) {
            const Cell& c = At(cx + x, cy + y);
            if (c.ix != cx + x || c.iy != cy + y || !c.at) continue;
            seen++;
            if (c.top < cam.z + 0.6f) open++;
        }
    if (seen) g_open += (static_cast<float>(open) / seen - g_open) * 0.15f;
}

RwRaster* NewRaster(int w, int h) { return RwRasterCreate(w, h, 32, rwRASTERTYPETEXTURE | rwRASTERFORMAT8888); }

RwRaster* Upload(const std::vector<float>& a, int size) {
    RwRaster* r = NewRaster(size, size);
    if (!r) return nullptr;
    RwUInt8* px = RwRasterLock(r, 0, rwRASTERLOCKWRITE);
    if (!px) {
        RwRasterDestroy(r);
        return nullptr;
    }
    for (int y = 0; y < size; y++) {
        uint32_t* row = reinterpret_cast<uint32_t*>(px + y * r->stride);
        for (int x = 0; x < size; x++) row[x] = 0x00FFFFFFu | (static_cast<uint32_t>(Clamp01(a[y * size + x]) * 255.0f) << 24);
    }
    RwRasterUnlock(r);
    return r;
}

struct Box { int x0, y0, x1, y1; };

Box Around(float x0, float y0, float x1, float y1, int size) {
    return { std::max(0, Floor(x0 * size) - 1), std::max(0, Floor(y0 * size) - 1), std::min(size - 1, Floor(x1 * size) + 1), std::min(size - 1, Floor(y1 * size) + 1) };
}

float SoftDot(float x, float y, float cx, float cy, float radius) {
    const float d = std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy)) / radius;
    if (d >= 1.0f) return 0.0f;
    const float k = 1.0f - d;
    return k * k * (3.0f - 2.0f * k);
}

float FlakeAlpha(float u, float v) {
    const float x = u - 0.5f, y = v - 0.5f;
    const float r = std::sqrt(x * x + y * y) * 2.0f;
    if (r >= 1.0f) return 0.0f;
    const float arms = std::fabs(std::cos(std::atan2(y, x) * 3.0f));
    const float core = SoftDot(u, v, 0.5f, 0.5f, 0.34f);
    const float star = (1.0f - r) * std::pow(arms, 10.0f) * 0.75f;
    return Clamp01(core * 1.15f + star + (1.0f - r) * 0.12f);
}

void PaintFlake(std::vector<float>& out, int size) {
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) out[y * size + x] = FlakeAlpha((x + 0.5f) / size, (y + 0.5f) / size);
}

void PaintSwarm(std::vector<float>& out, int size) {
    for (uint32_t i = 0; i < 34; i++) {
        const uint32_t h = Hash(i * 977u + 5u);
        const float ang = Unit(h) * 6.2831853f, d = std::sqrt(Unit(Hash(h + 1u))) * 0.44f;
        const float cx = 0.5f + std::cos(ang) * d, cy = 0.5f + std::sin(ang) * d, radius = 0.010f + 0.016f * Unit(Hash(h + 2u)), bright = 0.45f + 0.55f * Unit(Hash(h + 3u));
        const Box b = Around(cx - radius, cy - radius, cx + radius, cy + radius, size);
        for (int y = b.y0; y <= b.y1; y++)
            for (int x = b.x0; x <= b.x1; x++) out[y * size + x] += SoftDot((x + 0.5f) / size, (y + 0.5f) / size, cx, cy, radius) * bright;
    }
}

struct Needle { float x, y, dx, dy, len; };
Needle g_needle[220];

void BuildNeedles() {
    for (uint32_t i = 0; i < 220; i++) {
        const uint32_t h = Hash(i * 2417u + 91u);
        const float along = Unit(h), side = Unit(Hash(h + 1u)), depth = Unit(Hash(h + 2u)) * 0.06f;
        Needle& n = g_needle[i];
        float nx, ny;
        if (side < 0.25f)      { n.x = along; n.y = depth;        nx = 0.0f;  ny = 1.0f; }
        else if (side < 0.5f)  { n.x = along; n.y = 1.0f - depth; nx = 0.0f;  ny = -1.0f; }
        else if (side < 0.75f) { n.x = depth; n.y = along;        nx = 1.0f;  ny = 0.0f; }
        else                   { n.x = 1.0f - depth; n.y = along; nx = -1.0f; ny = 0.0f; }
        const float turn = (Unit(Hash(h + 3u)) - 0.5f) * 1.9f, c = std::cos(turn), s = std::sin(turn);
        n.dx = nx * c - ny * s;
        n.dy = nx * s + ny * c;
        n.len = 0.05f + 0.17f * Unit(Hash(h + 4u)) * Unit(Hash(h + 5u));
    }
}

void PaintFrost(std::vector<float>& out, int size) {
    BuildNeedles();
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            const float u = (x + 0.5f) / size, v = (y + 0.5f) / size;
            const float edge = std::min(std::min(u, 1.0f - u), std::min(v, 1.0f - v));
            const float corner = 1.0f - Clamp01(std::sqrt((u - 0.5f) * (u - 0.5f) + (v - 0.5f) * (v - 0.5f)) * 1.42f);
            out[y * size + x] = Clamp01(1.0f - edge / 0.10f) * 0.5f + Clamp01(1.0f - corner / 0.34f) * 0.4f;
        }
    for (const Needle& n : g_needle) {
        const float ex = n.x + n.dx * n.len, ey = n.y + n.dy * n.len, pad = 0.0067f;
        const Box b = Around(std::min(n.x, ex) - pad, std::min(n.y, ey) - pad, std::max(n.x, ex) + pad, std::max(n.y, ey) + pad, size);
        for (int y = b.y0; y <= b.y1; y++)
            for (int x = b.x0; x <= b.x1; x++) {
                const float px = (x + 0.5f) / size - n.x, py = (y + 0.5f) / size - n.y;
                const float t = px * n.dx + py * n.dy;
                if (t < 0.0f || t > n.len) continue;
                const float off = std::fabs(px * n.dy - py * n.dx), wide = 0.0055f * (1.0f - t / n.len) + 0.0012f;
                if (off < wide) out[y * size + x] += (1.0f - off / wide) * (1.0f - t / n.len) * 0.5f;
            }
    }
}

template <class F> RwRaster* PaintRaster(int size, F paint) {
    std::vector<float> a(static_cast<size_t>(size) * size, 0.0f);
    paint(a, size);
    return Upload(a, size);
}

void Tables() {
    if (g_tables) return;
    g_tables = true;
    for (int i = 0; i < 1024; i++) g_sine[i] = std::sin(i * 6.2831853f / 1024.0f);
    for (int i = 0; i < kBatch; i++) {
        const RwImVertexIndex b = static_cast<RwImVertexIndex>(i * 4);
        const RwImVertexIndex six[6] = { b, static_cast<RwImVertexIndex>(b + 1), static_cast<RwImVertexIndex>(b + 2), b, static_cast<RwImVertexIndex>(b + 2), static_cast<RwImVertexIndex>(b + 3) };
        for (int k = 0; k < 6; k++) g_index[i * 6 + k] = six[k];
    }
    for (int n = 0; n < 3; n++) {
        const Layer& l = g_layer[n];
        g_seed[n].resize(l.count);
        for (int i = 0; i < l.count; i++) {
            const uint32_t h = Hash(7919u * (n + 1) + static_cast<uint32_t>(i) * 2654435761u);
            const float r3 = Unit(Hash(h + 3u)), r4 = Unit(Hash(h + 4u));
            Seed& s = g_seed[n][i];
            s.x = Unit(h) * l.box;
            s.y = Unit(Hash(h + 1u)) * l.box;
            s.z = Unit(Hash(h + 2u)) * l.height;
            s.k = 0.75f + 0.5f * r3;
            s.kz = 0.7f + 0.6f * r4;
            s.sway = (l.swarm ? 0.5f : 0.22f) * (0.4f + r3);
            s.phase = r4 * 6.2831853f;
            s.fx = 0.8f + r3;
            s.fy = 0.7f + r4;
            s.size = l.size + l.sizeVar * Unit(Hash(h + 5u));
        }
    }
}

bool Art() {
    Tables();
    if (!g_flake) g_flake = PaintRaster(32, PaintFlake);
    else if (!g_swarm) g_swarm = PaintRaster(128, PaintSwarm);
    else if (!g_frost) g_frost = PaintRaster(256, PaintFrost);
    return g_flake && g_swarm;
}

int g_quads = 0;

void Flush() {
    if (!g_quads) return;
    if (RwIm3DTransform(g_verts, g_quads * 4, nullptr, rwIM3D_VERTEXXYZ | rwIM3D_VERTEXUV | rwIM3D_VERTEXRGBA)) {
        RwIm3DRenderIndexedPrimitive(rwPRIMTYPETRILIST, g_index, g_quads * 6);
        RwIm3DEnd();
    }
    g_quads = 0;
}

void Quad(const CVector& p, const CVector& a, const CVector& b, const uint8_t* rgb, uint8_t alpha) {
    const float sx[4] = { -1, 1, 1, -1 }, sy[4] = { -1, -1, 1, 1 };
    RwIm3DVertex* v = &g_verts[g_quads * 4];
    for (int i = 0; i < 4; i++) {
        RwIm3DVertexSetPos(&v[i], p.x + a.x * sx[i] + b.x * sy[i], p.y + a.y * sx[i] + b.y * sy[i], p.z + a.z * sx[i] + b.z * sy[i]);
        RwIm3DVertexSetRGBA(&v[i], rgb[0], rgb[1], rgb[2], alpha);
        RwIm3DVertexSetU(&v[i], sx[i] * 0.5f + 0.5f);
        RwIm3DVertexSetV(&v[i], sy[i] * 0.5f + 0.5f);
    }
    if (++g_quads == kBatch) Flush();
}

float Wrap(double v, float size) {
    const double m = v - Floor(v / size) * static_cast<double>(size);
    return static_cast<float>(m) - size * 0.5f;
}

float Sine(float a) { return g_sine[static_cast<int>(a * 162.97466f) & 1023]; }
float Cosine(float a) { return g_sine[(static_cast<int>(a * 162.97466f) + 256) & 1023]; }

void Wind(float& x, float& y) {
    const float turn = 0.6f + 0.35f * std::sin(Air() * 0.07f);
    const float speed = Now().wind * (9.0f + 3.5f * g_gust) + 0.25f;
    x = std::cos(turn) * speed;
    y = std::sin(turn) * speed;
}

struct View { CVector cam, right, up, at; float tanX, tanY; };

void DrawLayer(const Layer& l, const std::vector<Seed>& seeds, const View& v, float share) {
    const int n = std::min(static_cast<int>(seeds.size()), static_cast<int>(l.count * share));
    const CVector& cam = v.cam;
    const CVector& at = v.at;
    const CVector mid(cam.x + at.x * l.box * 0.28f, cam.y + at.y * l.box * 0.28f, cam.z + at.z * l.height * 0.15f + l.height * 0.08f);
    float wx, wy;
    Wind(wx, wy);
    const uint8_t lit = static_cast<uint8_t>(Light() * 255.0f);
    const uint8_t rgb[3] = { static_cast<uint8_t>(lit * 0.97f), static_cast<uint8_t>(lit * 0.985f), lit };
    const bool covered = g_open < 0.35f;
    const float margin = l.swarm ? 4.2f : 0.9f, reach2 = l.reach * l.reach;
    const float sink = l.fall + l.fallVar * 0.5f + Now().wind * 1.6f;
    for (int i = 0; i < n; i++) {
        const Seed& s = seeds[i];
        CVector p(mid.x + Wrap(s.x + l.drift[0] * s.k - mid.x, l.box), mid.y + Wrap(s.y + l.drift[1] * s.k - mid.y, l.box), mid.z + Wrap(s.z + l.drift[2] * s.kz - mid.z, l.height));
        CVector d = p - cam;
        const float depth = d.x * at.x + d.y * at.y + d.z * at.z;
        if (depth < 0.1f) continue;
        if (d.x * d.x + d.y * d.y + d.z * d.z > reach2) continue;
        if (std::fabs(d.x * v.right.x + d.y * v.right.y + d.z * v.right.z) > depth * v.tanX + margin) continue;
        if (std::fabs(d.x * v.up.x + d.y * v.up.y + d.z * v.up.z) > depth * v.tanY + margin) continue;
        const float ox = Sine(g_time * s.fx + s.phase) * s.sway, oy = Cosine(g_time * s.fy + s.phase) * s.sway;
        p.x += ox;
        p.y += oy;
        d.x += ox;
        d.y += oy;
        const float dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        if (dist < 0.35f || dist > l.reach) continue;
        float top;
        if (TopAt(p.x, p.y, top)) {
            if (p.z < top) continue;
        } else if (covered || dist < 4.0f) {
            continue;
        }
        const float nearBand = l.swarm ? 7.0f : 0.5f;
        float fade = Clamp01((dist - nearBand) / (l.swarm ? 8.0f : 1.2f)) * Clamp01((l.reach - dist) / (l.reach * 0.3f));
        if (l.swarm) fade *= Clamp01((p.z - (TopAt(p.x, p.y, top) ? top : p.z - 4.0f)) / 2.0f);
        const uint8_t alpha = static_cast<uint8_t>(l.alpha * fade * g_fade * 255.0f);
        if (alpha < 3) continue;
        const float size = s.size;
        CVector a = v.right * size, b = v.up * size;
        if (l.swarm) {
            const float c = Cosine(s.phase + g_time * 0.15f) * size, w = Sine(s.phase + g_time * 0.15f) * size;
            a = v.right * c + v.up * w;
            b = v.up * c - v.right * w;
        } else {
            const CVector rel(wx * s.k - g_camSpeed.x, wy * s.k - g_camSpeed.y, -sink * s.kz - g_camSpeed.z);
            const float along = (rel.x * d.x + rel.y * d.y + rel.z * d.z) / dist;
            const CVector side(rel.x - d.x / dist * along, rel.y - d.y / dist * along, rel.z - d.z / dist * along);
            const float speed = std::sqrt(side.x * side.x + side.y * side.y + side.z * side.z);
            const float streak = std::min(speed * 0.009f, 0.5f);
            if (streak > size) {
                const CVector dir = side * (1.0f / speed);
                const CVector cross((dir.y * d.z - dir.z * d.y) / dist, (dir.z * d.x - dir.x * d.z) / dist, (dir.x * d.y - dir.y * d.x) / dist);
                a = dir * streak;
                b = cross * (size * 0.8f);
            }
        }
        Quad(p, a, b, rgb, alpha);
        g_flakes++;
    }
    Flush();
}

void Drift(float dt) {
    float wx, wy;
    Wind(wx, wy);
    for (Layer& l : g_layer) {
        l.drift[0] += wx * dt;
        l.drift[1] += wy * dt;
        l.drift[2] -= (l.fall + l.fallVar * 0.5f + Now().wind * 1.6f) * dt;
    }
}

void SetState(RwRenderState s, uintptr_t v) { RwRenderStateSet(s, reinterpret_cast<void*>(v)); }

void Plate(float x0, float y0, float x1, float y1, RwRaster* art, uint8_t light, uint8_t alpha) {
    const float z = RwIm2DGetNearScreenZ(), rhw = 1.0f / RwCameraGetNearClipPlane(TheCamera.m_pRwCamera);
    RwIm2DVertex v[4];
    const float x[4] = { x0, x1, x0, x1 }, y[4] = { y0, y0, y1, y1 }, u[4] = { 0, 1, 0, 1 }, w[4] = { 0, 0, 1, 1 };
    for (int i = 0; i < 4; i++) {
        RwIm2DVertexSetScreenX(&v[i], x[i]);
        RwIm2DVertexSetScreenY(&v[i], y[i]);
        RwIm2DVertexSetScreenZ(&v[i], z);
        RwIm2DVertexSetRecipCameraZ(&v[i], rhw);
        RwIm2DVertexSetU(&v[i], u[i], rhw);
        RwIm2DVertexSetV(&v[i], w[i], rhw);
        RwIm2DVertexSetIntRGBA(&v[i], light, light, 255, alpha);
    }
    SetState(rwRENDERSTATETEXTURERASTER, reinterpret_cast<uintptr_t>(art));
    RwIm2DRenderPrimitive(rwPRIMTYPETRISTRIP, v, 4);
}

void TickIce(float dt) {
    CPlayerPed* me = FindPlayerPed(0);
    float want = 0.0f;
    const bool riding = me && me->bInVehicle && me->m_pVehicle;
    if (riding && Outside()) {
        const CVector& s = me->m_pVehicle->m_vecMoveSpeed;
        const float kmh = std::sqrt(s.x * s.x + s.y * s.y + s.z * s.z) * 180.0f;
        want = Clamp01((kmh - 15.0f) / 150.0f);
    } else if (Outside()) {
        want = 0.4f * g_open;
    }
    want *= Now().frost * Clamp01(0.25f + Now().fall);
    const float rate = want > g_ice ? (riding ? 0.10f : 0.03f) : 0.18f;
    g_ice += std::clamp(want - g_ice, -rate * dt, rate * dt);
    const CVector at = TheCamera.GetForward();
    const float hits = Now().fall * Now().frost * g_open * (riding ? 0.8f * Clamp01(std::sqrt(g_camSpeed.x * g_camSpeed.x + g_camSpeed.y * g_camSpeed.y) / 20.0f) : 0.25f + 2.2f * Clamp01(at.z * 1.6f));
    if (Outside() && Rnd() < hits * 5.0f * dt)
        for (Drop& d : g_drops)
            if (!d.on) {
                d = { true, Rnd(), Rnd(), 0.006f + 0.016f * Rnd() * Rnd(), 0.0f, 0.7f + 1.1f * Rnd() };
                break;
            }
    for (Drop& d : g_drops) {
        if (!d.on) continue;
        d.life += dt;
        d.y += dt * 0.012f;
        if (d.life > d.span) d.on = false;
    }
}

void DrawLens() {
    const float w = static_cast<float>(RsGlobal.maximumWidth), h = static_cast<float>(RsGlobal.maximumHeight);
    const uint8_t light = static_cast<uint8_t>(Clamp01(Light() + 0.1f) * 250.0f);
    SetState(rwRENDERSTATEZTESTENABLE, FALSE);
    SetState(rwRENDERSTATEFOGENABLE, FALSE);
    for (const Drop& d : g_drops) {
        if (!d.on) continue;
        const float s = d.size * h * (1.0f + 0.25f * d.life / d.span), a = 1.0f - d.life / d.span;
        Plate(d.x * w - s, d.y * h - s, d.x * w + s, d.y * h + s, g_flake, light, static_cast<uint8_t>(a * 150.0f));
    }
    if (g_ice > 0.01f && g_frost) Plate(0.0f, 0.0f, w, h, g_frost, light, static_cast<uint8_t>(Clamp01(g_ice) * 205.0f));
    SetState(rwRENDERSTATEZTESTENABLE, TRUE);
}

void Forget(RwRaster*& r) {
    if (r) RwRasterDestroy(r);
    r = nullptr;
}

}

void FallTick(float dt) {
    g_dt = dt > 0.1f ? 0.1f : dt;
    g_time += g_dt;
    if (g_time > 7200.0f) g_time -= 7200.0f;
    g_gust += (0.5f + 0.5f * std::sin(Air() * 0.43f) * std::sin(Air() * 0.17f + 1.3f) - g_gust) * Clamp01(g_dt * 1.5f);
    const float want = Outside() ? Clamp01(Now().fall * 4.0f) : 0.0f;
    g_fade += std::clamp(want - g_fade, -g_dt * 2.0f, g_dt * 2.0f);
    const CVector cam = TheCamera.GetPosition();
    if (g_camKnown && g_dt > 0.001f) {
        const CVector v = (cam - g_camWas) * (1.0f / g_dt);
        if (v.x * v.x + v.y * v.y + v.z * v.z < 10000.0f) g_camSpeed += (v - g_camSpeed) * 0.35f;
        else g_camSpeed = CVector(0.0f, 0.0f, 0.0f);
    }
    if (g_dt > 0.001f || !g_camKnown) {
        g_camWas = cam;
        g_camKnown = true;
    }
    Drift(g_dt);
    if (Outside() && (PerfMask() & M_FALL) && (Now().fall > 0.0f || Now().frost > 0.0f)) {
        const double t0 = PerfOn() ? Ms() : 0.0;
        ScanRoofs(cam);
        if (PerfOn()) PerfAdd(P_ROOF, Ms() - t0);
    }
    TickIce(g_dt);
}

void FallRender() {
    if (Now().fall <= 0.0f && Now().frost <= 0.0f && g_ice <= 0.01f) {
        g_flakes = 0;
        return;
    }
    const unsigned mask = PerfMask();
    const bool flakes = g_fade > 0.01f && Now().fall > 0.01f && (mask & M_FALL);
    bool lens = g_ice > 0.01f;
    for (const Drop& d : g_drops) lens = lens || d.on;
    lens = lens && (mask & M_LENS);
    g_flakes = 0;
    if (!TheCamera.m_pRwCamera || !Art() || (!flakes && !lens)) return;
    const RwFrame* f = RwCameraGetFrame(TheCamera.m_pRwCamera);
    const RwMatrix* m = f ? RwFrameGetLTM(const_cast<RwFrame*>(f)) : nullptr;
    if (!m) return;
    const double t0 = Ms();
    void* alphaFn = nullptr;
    void* alphaRef = nullptr;
    void* fog = nullptr;
    void* cull = nullptr;
    RwRenderStateGet(rwRENDERSTATEALPHATESTFUNCTION, &alphaFn);
    RwRenderStateGet(rwRENDERSTATEALPHATESTFUNCTIONREF, &alphaRef);
    RwRenderStateGet(rwRENDERSTATEFOGENABLE, &fog);
    RwRenderStateGet(rwRENDERSTATECULLMODE, &cull);
    SetState(rwRENDERSTATEZWRITEENABLE, FALSE);
    SetState(rwRENDERSTATEZTESTENABLE, TRUE);
    SetState(rwRENDERSTATEVERTEXALPHAENABLE, TRUE);
    SetState(rwRENDERSTATESRCBLEND, rwBLENDSRCALPHA);
    SetState(rwRENDERSTATEDESTBLEND, rwBLENDINVSRCALPHA);
    SetState(rwRENDERSTATECULLMODE, rwCULLMODECULLNONE);
    SetState(rwRENDERSTATETEXTUREFILTER, rwFILTERLINEAR);
    SetState(rwRENDERSTATEALPHATESTFUNCTION, rwALPHATESTFUNCTIONGREATER);
    SetState(rwRENDERSTATEALPHATESTFUNCTIONREF, 1);
    if (flakes) {
        const RwV2d* window = RwCameraGetViewWindow(TheCamera.m_pRwCamera);
        const View v = { CVector(m->pos.x, m->pos.y, m->pos.z), CVector(m->right.x, m->right.y, m->right.z), CVector(m->up.x, m->up.y, m->up.z), CVector(m->at.x, m->at.y, m->at.z), window->x, window->y };
        const float share = Clamp01(0.12f + 0.88f * Now().fall);
        for (int i = 2; i >= 0; i--) {
            SetState(rwRENDERSTATETEXTURERASTER, reinterpret_cast<uintptr_t>(g_layer[i].swarm ? g_swarm : g_flake));
            DrawLayer(g_layer[i], g_seed[i], v, (i == 2 ? share * share : share) * Quality());
        }
    }
    const double t1 = PerfOn() ? Ms() : 0.0;
    if (lens) DrawLens();
    if (PerfOn()) {
        const double t2 = Ms();
        PerfAdd(P_FLAKES, t1 - t0);
        PerfAdd(P_LENS, t2 - t1);
    }
    SetState(rwRENDERSTATETEXTURERASTER, 0);
    SetState(rwRENDERSTATEZWRITEENABLE, TRUE);
    SetState(rwRENDERSTATEVERTEXALPHAENABLE, FALSE);
    RwRenderStateSet(rwRENDERSTATECULLMODE, cull);
    RwRenderStateSet(rwRENDERSTATEFOGENABLE, fog);
    RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTION, alphaFn);
    RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTIONREF, alphaRef);
    g_ms += (static_cast<float>(Ms() - t0) - g_ms) * 0.1f;
}

void FallDrop() {
    Forget(g_flake);
    Forget(g_swarm);
    Forget(g_frost);
    g_ms = 0.0f;
    for (Drop& d : g_drops) d.on = false;
    for (Cell& c : g_cell) c.at = 0;
    g_ice = g_fade = 0.0f;
    g_open = 1.0f;
    g_camKnown = false;
    g_flakes = 0;
}

float FallMs() { return g_ms; }

FallStat FallStats() {
    FallStat s{};
    s.flakes = g_flakes;
    for (const Cell& c : g_cell) if (c.at) s.cells++;
    s.rays = g_rays;
    s.open = g_open;
    s.ms = g_ms;
    return s;
}

}
