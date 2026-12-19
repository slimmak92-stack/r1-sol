#include "Snow.h"

#include <plugin.h>
#include "RenderWare.h"
#include "CCamera.h"
#include "CColPoint.h"
#include "CWorld.h"

#include <windows.h>
#include <d3d9.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <unordered_map>
#include <vector>

#include "SnowParts.h"
#include "SnowRoofCore.h"
#include "TexCopy.h"

namespace snow {
namespace {

using namespace texcopy;

constexpr uintptr_t kFnAtomicRender = 0x7491C0, kFnTextureDestroy = 0x7F3820, kFnPlantRender = 0x5DBAE0;
constexpr int kSteps = 6, kMaxSwap = 48, kMaxMats = 160, kMaxTris = 4000, kCoat = 128, kCoatRows = 16, kSlots = 4096;
constexpr float kMinRadius = 1.5f, kShapeMs = 0.4f, kTextureMs = 1.2f;
constexpr size_t kMaxBytes = 24u * 1024u * 1024u;
constexpr uint64_t kSpare = 320ull * 1024 * 1024;
constexpr DWORD kIdleMs = 1500, kRetryMs = 2500;
constexpr DWORD kCopyKeepMs = 20000, kShapeKeepMs = 60000, kSweepMs = 3000;
using snowroof::kPts;
constexpr float kRoofMs = 0.25f, kRoofUp = 30.0f, kRoofGap = 2.0f, kRoofMove = 0.5f, kRoofNear = 60.0f;
static_assert(kMaxSwap <= 64, "one dry bit per swap");

enum Kind : uint8_t { K_NONE, K_GROUND, K_ROAD, K_DUST, K_LEAF };
const float kStrength[] = { 0.0f, 0.9f, 0.74f, 0.42f, 0.66f };
const float kSnow[3] = { 234.0f, 240.0f, 250.0f };

struct Copy {
    RwTexDictionary* dict = nullptr;
    RwTexture* tex = nullptr;
    RwTexture* orig = nullptr;
    Kind kind = K_NONE;
    int step = -1, first = 0;
    uint32_t serial = 0;
    DWORD used = 0, retryAt = 0;
    size_t bytes = 0;
    bool failed = false, queued = false, ready = false;
};

struct Swap { uint16_t mat; Kind kind; RwTexture* orig; Copy* copy; uint32_t gen; uint8_t pts; RwV3d at[kPts]; };

struct Shape {
    RpMaterial** mats = nullptr;
    RpTriangle* tris = nullptr;
    int matCount = 0, triCount = 0;
    DWORD used = 0;
    uint32_t built = 0;
    std::vector<Swap> swaps;
};

struct Roof { const Shape* shape = nullptr; uint32_t built = 0; RwV3d pos{}; uint64_t todo = 0, dry = 0, check = 0; DWORD used = 0; bool firm = false; };

struct Job { bool on; uint64_t key; uint32_t serial; unsigned level, row; int step; };
struct Slot { uint64_t key; Shape* shape; uint32_t gen; };

SafetyHookInline g_atomic{}, g_destroy{}, g_plants{};
std::unordered_map<uint64_t, Copy> g_copies;
std::unordered_map<uint64_t, Shape> g_shapes;
std::unordered_map<const RpAtomic*, Roof> g_roofs;
CVector  g_cam;
float    g_roofSpent = 0.0f;
bool     g_firstWait = false, g_firstWaited = false;
uint32_t g_built = 0;
int      g_dryCount = 0, g_dryShown = 0;
std::deque<uint64_t> g_queue;
Job      g_job{};
Slot     g_slots[kSlots]{};
uint32_t g_gen = 1;
size_t   g_bytes = 0;
int      g_step = 0, g_blind = 0, g_bad = 0, g_swapCount = 0, g_swapShown = 0, g_faults = 0;
float    g_shapeSpent = 0.0f, g_ms = 0.0f;
DWORD    g_sweepAt = 0;
bool     g_outside = false, g_shown = true;
size_t   g_cap = kMaxBytes;
DWORD    g_now = 0;
uint32_t g_shapeGen = 1, g_serial = 0, g_sample = 0;
float    g_swapMs = 0.0f, g_swapSum = 0.0f;

uint64_t CopyKey(const RwTexture* t, Kind k) { return (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(t)) << 3) | k; }
uint64_t ShapeKey(const RpGeometry* g, int axis) { return (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(g)) << 3) | static_cast<unsigned>(axis); }

float Lattice(int x, int y, int period, uint32_t seed) {
    x = ((x % period) + period) % period;
    y = ((y % period) + period) % period;
    return Unit(Hash(static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(y) * 19349663u ^ seed));
}

float Noise(float u, float v, int period, uint32_t seed) {
    const float x = u * period, y = v * period;
    const int ix = static_cast<int>(x), iy = static_cast<int>(y);
    float fx = x - ix, fy = y - iy;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    const float top = Mix(Lattice(ix, iy, period, seed), Lattice(ix + 1, iy, period, seed), fx);
    const float low = Mix(Lattice(ix, iy + 1, period, seed), Lattice(ix + 1, iy + 1, period, seed), fx);
    return Mix(top, low, fy);
}

struct Coat { float k, shade; };
struct CoatRaw { float n, shade; };

CoatRaw g_coat[kCoat * kCoat];
int g_coatRows = 0;

bool CoatReady() {
    if (g_coatRows >= kCoat) return true;
    const int end = std::min(kCoat, g_coatRows + kCoatRows);
    for (int y = g_coatRows; y < end; y++)
        for (int x = 0; x < kCoat; x++) {
            const float u = (x + 0.5f) / kCoat, v = (y + 0.5f) / kCoat;
            g_coat[y * kCoat + x] = { 0.55f * Noise(u, v, 4, 11u) + 0.3f * Noise(u, v, 9, 23u) + 0.15f * Noise(u, v, 23, 37u), 0.955f + 0.07f * Noise(u, v, 13, 53u) };
        }
    g_coatRows = end;
    return g_coatRows >= kCoat;
}

Coat CoatAt(int x, int y, int w, int h, float strength, float amount) {
    const CoatRaw& raw = g_coat[((y * kCoat + kCoat / 2) / h) * kCoat + (x * kCoat + kCoat / 2) / w];
    return { strength * Clamp01((raw.n - (1.0f - amount) * 1.05f + 0.24f) / 0.26f), raw.shade };
}

void Cover(float& r, float& g, float& b, const Coat& c) {
    r = Mix(r, kSnow[0] * c.shade, c.k);
    g = Mix(g, kSnow[1] * c.shade, c.k);
    b = Mix(b, std::min(255.0f, kSnow[2] * c.shade), c.k);
}

uint16_t Cover565(uint16_t v, const Coat& c) {
    float r = static_cast<float>((v >> 11) & 31) * 255.0f / 31.0f;
    float g = static_cast<float>((v >> 5) & 63) * 255.0f / 63.0f;
    float b = static_cast<float>(v & 31) * 255.0f / 31.0f;
    Cover(r, g, b, c);
    return static_cast<uint16_t>((static_cast<int>(r * 31.0f / 255.0f + 0.5f) << 11) | (static_cast<int>(g * 63.0f / 255.0f + 0.5f) << 5) | static_cast<int>(b * 31.0f / 255.0f + 0.5f));
}

void CoverBlock(const uint8_t* src, uint8_t* dst, bool dxt1, const Coat& c) {
    RecolourBlock(src, dst, dxt1, [&](uint16_t v) { return Cover565(v, c); });
}

bool FillRows(const RwTexture* srcTex, unsigned srcLevel, RwTexture* dstTex, unsigned dstLevel, unsigned& row, bool& done, float strength, float amount) {
    IDirect3DTexture9* src = D3dOf(srcTex);
    IDirect3DTexture9* dst = D3dOf(dstTex);
    D3DSURFACE_DESC sd, dd;
    if (!src || !dst || FAILED(src->GetLevelDesc(srcLevel, &sd)) || FAILED(dst->GetLevelDesc(dstLevel, &dd)) || sd.Width != dd.Width || sd.Height != dd.Height) return false;
    const bool dxt = Dxt(sd.Format);
    const int bytes = dxt ? 0 : PlainBytes(sd.Format);
    if (!dxt && !bytes) return false;
    const unsigned unit = dxt ? 4u : 1u;
    const unsigned rows = std::max(1u, (sd.Height + unit - 1) / unit), cols = std::max(1u, (sd.Width + unit - 1) / unit);
    const unsigned end = std::min(rows, row + 16u);
    const bool whole = row == 0 && end == rows;
    const RECT part = { 0, static_cast<LONG>(row * unit), static_cast<LONG>(sd.Width), static_cast<LONG>(std::min(sd.Height, end * unit)) };
    D3DLOCKED_RECT b;
    Read a;
    if (!ReadLock(srcTex, srcLevel, a)) return false;
    const bool rwDst = !Lockable(dd);
    unsigned first = row;
    if (rwDst) {
        b.pBits = RwRasterLock(dstTex->raster, static_cast<RwUInt8>(dstLevel), whole ? rwRASTERLOCKWRITE | rwRASTERLOCKNOFETCH : rwRASTERLOCKREADWRITE);
        if (!b.pBits) {
            ReadUnlock(a);
            return false;
        }
        b.Pitch = dstTex->raster->stride;
        first = 0;
    } else {
        if (FAILED(dst->LockRect(dstLevel, &b, whole ? nullptr : &part, D3DLOCK_NOSYSLOCK))) {
            ReadUnlock(a);
            return false;
        }
    }
    const bool dxt1 = sd.Format == D3DFMT_DXT1;
    const int size = dxt1 ? 8 : 16, colour = dxt1 ? 0 : 8;
    for (unsigned y = row; y < end; y++) {
        const uint8_t* s = a.bits + y * a.pitch;
        uint8_t* d = static_cast<uint8_t*>(b.pBits) + (y - first) * b.Pitch;
        if (dxt) {
            for (unsigned x = 0; x < cols; x++, s += size, d += size) {
                if (colour) std::memcpy(d, s, 8);
                CoverBlock(s + colour, d + colour, dxt1, CoatAt(x, y, cols, rows, strength, amount));
            }
            continue;
        }
        uint32_t* out = reinterpret_cast<uint32_t*>(d);
        Coat c{};
        for (unsigned x = 0; x < cols; x++, s += bytes) {
            if ((x & 3) == 0) c = CoatAt(x, y, cols, rows, strength, amount);
            const uint32_t v = Read32(s, sd.Format);
            float r = static_cast<float>((v >> 16) & 255), g = static_cast<float>((v >> 8) & 255), bl = static_cast<float>(v & 255);
            Cover(r, g, bl, c);
            out[x] = (v & 0xFF000000u) | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(bl);
        }
    }
    if (rwDst) RwRasterUnlock(dstTex->raster);
    else dst->UnlockRect(dstLevel);
    ReadUnlock(a);
    row = end;
    done = end == rows;
    return true;
}

bool Describe(Copy& c, std::vector<uint8_t>& file) {
    IDirect3DTexture9* src = D3dOf(c.orig);
    if (!src || src->GetType() != D3DRTYPE_TEXTURE) return false;
    D3DSURFACE_DESC top;
    const unsigned levels = src->GetLevelCount();
    if (FAILED(src->GetLevelDesc(0, &top)) || (!Dxt(top.Format) && !PlainBytes(top.Format))) return false;
    if (top.Usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) return false;
    const bool dxt = Dxt(top.Format);
    const unsigned most = dxt && Quality() > 0.55f ? 512u : 256u;
    unsigned first = levels > 1 && top.Width >= 256 && top.Height >= 256 ? 1u : 0u;
    if (first && levels > 2 && top.Width >= 1024 && top.Height >= 1024) first = 2;
    while (first + 1 < levels && (std::min(top.Width, top.Height) >> first) >= 64 && (std::max(top.Width, top.Height) >> first) > most) first++;
    c.first = static_cast<int>(first);
    D3DSURFACE_DESC base;
    if (FAILED(src->GetLevelDesc(first, &base))) return false;
    const unsigned count = levels - first;
    const uint8_t type = c.orig->raster->cFormat & 0x0F;
    const bool alpha = type == 1 || type == 3 || type == 5;
    uint32_t format = dxt ? static_cast<uint32_t>(type ? type : 2) << 8 : 0x0500u;
    if (count > 1) format |= 0x8000u;
    uint32_t sizes[16] = {};
    if (count > 16) return false;
    c.bytes = 0;
    for (unsigned i = 0; i < count; i++) {
        D3DSURFACE_DESC d;
        if (FAILED(src->GetLevelDesc(first + i, &d))) return false;
        sizes[i] = dxt ? std::max(1u, (d.Width + 3) / 4) * std::max(1u, (d.Height + 3) / 4) * (top.Format == D3DFMT_DXT1 ? 8u : 16u) : d.Width * d.Height * 4u;
        c.bytes += sizes[i];
    }
    file.reserve(c.bytes + 512);
    const uint8_t depth = dxt ? static_cast<uint8_t>(c.orig->raster->depth ? c.orig->raster->depth : 16) : 32;
    const TxdMarks m = TxdBegin(file, "solssnow", c.orig->filterAddressing, format, dxt ? static_cast<uint32_t>(top.Format) : static_cast<uint32_t>(D3DFMT_A8R8G8B8),
                                base.Width, base.Height, depth, count, static_cast<uint8_t>((dxt ? 8 : 0) | (alpha || !dxt ? 1 : 0)));
    for (unsigned i = 0; i < count; i++) {
        Put32(file, sizes[i]);
        file.insert(file.end(), sizes[i], 0xFF);
    }
    TxdEnd(file, m);
    return true;
}

void Release(Copy& c) {
    if (c.dict) RwTexDictionaryDestroy(c.dict);
    g_bytes -= std::min(g_bytes, c.bytes);
    c.dict = nullptr;
    c.tex = nullptr;
    c.ready = false;
    c.bytes = 0;
    g_gen++;
}

bool Room(size_t bytes) {
    while (g_bytes + bytes > g_cap) {
        auto oldest = g_copies.end();
        for (auto it = g_copies.begin(); it != g_copies.end(); ++it)
            if (it->second.tex && g_now - it->second.used > kIdleMs && (oldest == g_copies.end() || static_cast<int>(it->second.used - oldest->second.used) < 0)) oldest = it;
        if (oldest == g_copies.end()) return false;
        Release(oldest->second);
    }
    return true;
}

enum Made { M_OK, M_LATER, M_NEVER };

Made Make(Copy& c) {
    std::vector<uint8_t> file;
    if (!Describe(c, file)) {
        c.bytes = 0;
        return M_NEVER;
    }
    const size_t bytes = c.bytes;
    c.bytes = 0;
    if (!Room(bytes)) return M_LATER;
    c.dict = ReadDict(file.data(), file.size());
    if (!c.dict) return M_NEVER;
    c.tex = RwTexDictionaryFindNamedTexture(c.dict, "solssnow");
    c.bytes = bytes;
    g_bytes += bytes;
    if (!c.tex) {
        Release(c);
        return M_NEVER;
    }
    c.tex->filterAddressing = c.orig->filterAddressing;
    c.ready = false;
    return M_OK;
}

bool Has(const char* name, const char* const* words, size_t n) {
    char low[33] = {};
    for (int i = 0; i < 32 && name[i]; i++) low[i] = static_cast<char>(name[i] >= 'A' && name[i] <= 'Z' ? name[i] + 32 : name[i]);
    for (size_t i = 0; i < n; i++) if (std::strstr(low, words[i])) return true;
    return false;
}

const char* const kRoadWords[] = { "road", "street", "asph", "hiway", "freew", "highway", "tar_", "tarmac", "junction", "crossw", "lane", "carpark", "parking", "runway", "pave", "sidew", "bridge" };
const char* const kLeafWords[] = { "leaf", "leav", "tree", "bush", "pine", "palm", "veg", "branch", "ivy", "hedge", "foliage", "agave", "cactus", "fern", "shrub", "plant", "grass" };
const char* const kSkipWords[] = { "water", "neon", "glass", "lava", "sky" };

template <size_t N> bool Named(const RwTexture* t, const char* const (&words)[N]) { return Has(t->name, words, N); }

bool Green(const RwTexture* t) {
    IDirect3DTexture9* d = D3dOf(t);
    if (!d || d->GetType() != D3DRTYPE_TEXTURE) return false;
    const unsigned level = d->GetLevelCount() > 3 ? d->GetLevelCount() - 3 : 0;
    D3DSURFACE_DESC sd;
    Read r;
    if (FAILED(d->GetLevelDesc(level, &sd)) || !Dxt(sd.Format) || !ReadLock(t, level, r)) return false;
    const int size = sd.Format == D3DFMT_DXT1 ? 8 : 16, colour = size - 8;
    float sum[3] = {};
    int n = 0;
    for (unsigned y = 0; y < (sd.Height + 3) / 4 && n < 512; y++)
        for (unsigned x = 0; x < (sd.Width + 3) / 4; x++) {
            const uint8_t* p = r.bits + y * r.pitch + x * size + colour;
            for (int k = 0; k < 2; k++) {
                const uint16_t v = static_cast<uint16_t>(p[k * 2] | (p[k * 2 + 1] << 8));
                sum[0] += ((v >> 11) & 31) / 31.0f;
                sum[1] += ((v >> 5) & 63) / 63.0f;
                sum[2] += (v & 31) / 31.0f;
                n++;
            }
        }
    ReadUnlock(r);
    return n && sum[1] > sum[0] * 1.04f && sum[1] > sum[2] * 1.18f;
}

bool Cutout(const RwTexture* t) {
    const uint8_t type = t->raster ? t->raster->cFormat & 0x0F : 0;
    return type == 1 || type == 3 || type == 5;
}

Kind KindFor(const RwTexture* t, float score) {
    if (Named(t, kSkipWords)) return K_NONE;
    if (Cutout(t) && (Named(t, kLeafWords) || Green(t))) return K_LEAF;
    if (score >= 0.55f) return Named(t, kRoadWords) ? K_ROAD : K_GROUND;
    if (score >= 0.2f) return K_DUST;
    return K_NONE;
}

struct Area { float all[kMaxMats], up[kMaxMats], flat[kMaxMats]; snowroof::Picks pick[kMaxMats]; };

const uint8_t* MeshMats(const RpGeometry* g) {
    const RpMeshHeader* mh = g->mesh;
    const RpTriangle* tris = g->triangles;
    if (!mh || mh->numMeshes < 2) return nullptr;
    for (int f = 1; f < g->numTriangles; f++)
        if (tris[f].matIndex != tris[0].matIndex) return nullptr;
    auto key = [](unsigned a, unsigned b, unsigned c) {
        if (a > b) std::swap(a, b); if (b > c) std::swap(b, c); if (a > b) std::swap(a, b);
        return (uint64_t(a) << 32) | (uint64_t(b) << 16) | c;
    };
    static std::unordered_map<uint64_t, uint8_t> byTri;
    static std::vector<uint8_t> out;
    byTri.clear();
    const bool strip = (mh->flags & rpMESHHEADERTRISTRIP) != 0;
    const RpMesh* me = reinterpret_cast<const RpMesh*>(reinterpret_cast<const uint8_t*>(mh + 1) + mh->firstMeshOffset);
    for (int k = 0; k < mh->numMeshes; k++, me++) {
        int mat = -1;
        for (int j = 0; j < g->matList.numMaterials; j++)
            if (g->matList.materials[j] == me->material) { mat = j; break; }
        if (mat < 0 || !me->indices) continue;
        for (RwUInt32 i = 2; i < me->numIndices; i += strip ? 1 : 3) {
            const unsigned a = me->indices[i - 2], b = me->indices[i - 1], c = me->indices[i];
            if (a != b && b != c && a != c) byTri.emplace(key(a, b, c), static_cast<uint8_t>(mat));
        }
    }
    out.assign(g->numTriangles, static_cast<uint8_t>(tris[0].matIndex));
    for (int f = 0; f < g->numTriangles; f++) {
        const auto it = byTri.find(key(tris[f].vertIndex[0], tris[f].vertIndex[1], tris[f].vertIndex[2]));
        if (it != byTri.end()) out[f] = it->second;
    }
    return out.data();
}

bool Measure(const RpGeometry* g, const RwV3d& up, Area& area) {
    const RpTriangle* tris = g->triangles;
    const RpMorphTarget* morph = g->morphTarget;
    const RwV3d* verts = morph ? morph->verts : nullptr;
    const int mats = g->matList.numMaterials;
    if (!tris || !verts || mats <= 0 || mats > kMaxMats || g->numTriangles <= 0) return false;
    const uint8_t* meshMat = MeshMats(g);
    for (int i = 0; i < mats; i++) area.all[i] = area.up[i] = area.flat[i] = 0.0f;
    const int step = g->numTriangles > kMaxTris ? g->numTriangles / kMaxTris + 1 : 1;
    for (int pass = 0; pass < 2; pass++) {
        if (pass)
            for (int i = 0; i < mats; i++) snowroof::Begin(area.pick[i], area.flat[i], Hash(static_cast<uint32_t>(i) + 1u));
        for (int i = 0; i < g->numTriangles; i += step) {
            const RpTriangle& t = tris[i];
            const int mat = meshMat ? meshMat[i] : t.matIndex;
            if (mat >= mats || t.vertIndex[0] >= g->numVertices || t.vertIndex[1] >= g->numVertices || t.vertIndex[2] >= g->numVertices) continue;
            const RwV3d& a = verts[t.vertIndex[0]];
            const RwV3d& b = verts[t.vertIndex[1]];
            const RwV3d& c = verts[t.vertIndex[2]];
            const float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z, vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
            const float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
            const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (len < 1e-6f) continue;
            const float facing = Clamp01(((nx * up.x + ny * up.y + nz * up.z) / len - 0.35f) / 0.35f);
            if (!pass) {
                area.all[mat] += len;
                area.up[mat] += len * facing;
                if (facing >= 1.0f) area.flat[mat] += len;
            } else if (facing >= 1.0f) {
                const uint32_t hs = Hash(static_cast<uint32_t>(i) * 0x9E3779B9u ^ (static_cast<uint32_t>(mat) + 1u) * 0x85EBCA6Bu);
                snowroof::Offer(area.pick[mat], len, hs, Hash(hs), { a.x, a.y, a.z }, { b.x, b.y, b.z }, { c.x, c.y, c.z });
            }
        }
    }
    return true;
}

bool SafeMeasure(const RpGeometry* g, const RwV3d& up, Area& area) {
    __try { return Measure(g, up, area); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

Area g_area;

void Build(Shape& s, const RpGeometry* g, const RwV3d& up) {
    s.mats = g->matList.materials;
    s.tris = g->triangles;
    s.matCount = g->matList.numMaterials;
    s.triCount = g->numTriangles;
    s.built = ++g_built;
    s.swaps.clear();
    if (!SafeMeasure(g, up, g_area)) {
        g_blind++;
        return;
    }
    for (int i = 0; i < s.matCount && s.swaps.size() < kMaxSwap; i++) {
        const RpMaterial* m = s.mats[i];
        if (!m || !m->texture || !m->texture->raster || g_area.all[i] <= 0.0f) continue;
        const Kind k = KindFor(m->texture, g_area.up[i] / g_area.all[i]);
        if (k == K_NONE) continue;
        Swap w{ static_cast<uint16_t>(i), k, m->texture, nullptr, 0, 0, {} };
        const snowroof::Picks& p = g_area.pick[i];
        for (; w.pts < p.n; w.pts++) {
            const snowroof::P3& q = p.at[snowroof::Nth(w.pts, p.n)];
            w.at[w.pts] = { q.x, q.y, q.z };
        }
        s.swaps.push_back(w);
    }
}

int Axis(RpAtomic* a, RwV3d& up) {
    RwFrame* f = RpAtomicGetFrame(a);
    const RwMatrix* m = f ? RwFrameGetLTM(f) : nullptr;
    up = { 0.0f, 0.0f, 1.0f };
    if (!m) return 0;
    const RwV3d local = { m->right.z, m->up.z, m->at.z };
    if (local.z > 0.85f) return 0;
    up = local;
    const float ax = std::fabs(local.x), ay = std::fabs(local.y), az = std::fabs(local.z);
    if (az >= ax && az >= ay) return local.z > 0.0f ? 1 : 2;
    if (ax >= ay) return local.x > 0.0f ? 3 : 4;
    return local.y > 0.0f ? 5 : 6;
}

bool Same(const Shape& s, const RpGeometry* g) {
    return s.mats == g->matList.materials && s.tris == g->triangles && s.matCount == g->matList.numMaterials && s.triCount == g->numTriangles;
}

Shape* ShapeOf(RpAtomic* a, DWORD now) {
    const RpGeometry* g = a->geometry;
    if (!g || a->boundingSphere.radius < kMinRadius) return nullptr;
    RwV3d up;
    const uint64_t key = ShapeKey(g, Axis(a, up));
    Slot& slot = g_slots[Hash(static_cast<uint32_t>(key ^ (key >> 32))) & (kSlots - 1)];
    if (slot.gen == g_shapeGen && slot.key == key && Same(*slot.shape, g)) {
        slot.shape->used = now;
        return slot.shape;
    }
    auto it = g_shapes.find(key);
    if (it == g_shapes.end() || !Same(it->second, g)) {
        if (g_shapeSpent > kShapeMs * Quality()) return nullptr;
        const double t0 = Ms();
        if (it == g_shapes.end()) it = g_shapes.try_emplace(key).first;
        Build(it->second, g, up);
        g_shapeSpent += static_cast<float>(Ms() - t0);
    }
    it->second.used = now;
    slot = { key, &it->second, g_shapeGen };
    return &it->second;
}

void Enqueue(Copy& c) {
    if (c.queued || c.failed || static_cast<int>(g_now - c.retryAt) < 0) return;
    c.queued = true;
    g_queue.push_back(CopyKey(c.orig, c.kind));
}

RwTexture* CopyFor(Swap& s, DWORD now) {
    if (s.gen != g_gen || !s.copy) {
        Copy& c = g_copies[CopyKey(s.orig, s.kind)];
        if (!c.orig) {
            c.orig = s.orig;
            c.kind = s.kind;
            c.serial = ++g_serial;
            c.retryAt = now;
        }
        s.copy = &c;
        s.gen = g_gen;
    }
    Copy& c = *s.copy;
    c.used = now;
    if (!c.tex || c.step != g_step) Enqueue(c);
    return c.ready ? c.tex : nullptr;
}

struct Held { RpMaterial* mat; RwTexture* orig; };

CVector Place(const RwMatrix* m, const RwV3d& p) {
    return CVector(m->right.x * p.x + m->up.x * p.y + m->at.x * p.z + m->pos.x,
                   m->right.y * p.x + m->up.y * p.y + m->at.y * p.z + m->pos.y,
                   m->right.z * p.x + m->up.z * p.y + m->at.z * p.z + m->pos.z);
}

bool Covered(const RwMatrix* m, const RwV3d& p, const RpAtomic* self) {
    const CVector w = Place(m, p);
    float top = w.z + kRoofUp;
    for (int i = 0; i < 3 && top > w.z + kRoofGap; i++) {
        CColPoint cp{};
        CEntity* ent = nullptr;
        if (!CWorld::ProcessVerticalLine(CVector(w.x, w.y, top), w.z + kRoofGap, cp, ent, true, false, false, true, false, true, nullptr)) return false;
        if (!self || !ent || ent->m_pRwObject != reinterpret_cast<const RwObject*>(self)) return true;
        top = cp.m_vecPoint.z - 0.05f;
    }
    return false;
}

uint64_t DryMask(RpAtomic* a, const Shape& s, DWORD now) {
    RwFrame* f = RpAtomicGetFrame(a);
    const RwMatrix* m = f ? RwFrameGetLTM(f) : nullptr;
    if (!m) return 0;
    const uint64_t all = (1ull << s.swaps.size()) - 1;
    const CVector mid = Place(m, a->boundingSphere.center);
    const float reach = kRoofNear + a->boundingSphere.radius;
    const bool inReach = (mid - g_cam).MagnitudeSqr() < reach * reach;
    Roof& r = g_roofs[a];
    const float dx = m->pos.x - r.pos.x, dy = m->pos.y - r.pos.y, dz = m->pos.z - r.pos.z;
    if (r.shape != &s || r.built != s.built || dx * dx + dy * dy + dz * dz > kRoofMove * kRoofMove) {
        r.shape = &s;
        r.built = s.built;
        r.pos = m->pos;
        r.todo = r.dry = all;
        r.check = 0;
        r.firm = inReach;
    } else if (inReach && !r.firm) {
        r.todo |= all & ~r.dry;
        r.firm = true;
    }
    r.used = now;
    const uint64_t ask = r.todo | (g_firstWaited ? 0 : r.check);
    if (!ask || g_roofSpent > kRoofMs * Quality()) {
        g_firstWait |= r.todo != 0;
        return r.dry;
    }
    const double t0 = Ms();
    for (size_t i = 0; i < s.swaps.size(); i++) {
        const uint64_t bit = 1ull << i;
        if (!(ask & bit)) continue;
        const bool first = (r.todo & bit) != 0;
        const Swap& w = s.swaps[i];
        int hits = 0, misses = 0;
        bool quick = false;
        snowroof::Vote v = snowroof::Tally(0, 0, w.pts);
        for (int p = 0; p < w.pts && v == snowroof::V_ASK && !quick; p++) {
            (Covered(m, w.at[p], w.kind == K_LEAF ? a : nullptr) ? hits : misses)++;
            v = snowroof::Tally(hits, misses, w.pts);
            quick = first && v == snowroof::V_ASK && snowroof::Quick(hits, misses, w.pts);
        }
        if (quick || v == snowroof::V_DRY) r.dry |= bit;
        else r.dry &= ~bit;
        if (quick) r.check |= bit;
        else r.check &= ~bit;
        r.todo &= ~bit;
        if (g_roofSpent + static_cast<float>(Ms() - t0) > kRoofMs * Quality()) break;
    }
    g_roofSpent += static_cast<float>(Ms() - t0);
    g_firstWait |= r.todo != 0;
    return r.dry;
}

void PutOn(RpAtomic* a, Held* held, int& n) {
    const DWORD now = g_now;
    Shape* s = ShapeOf(a, now);
    if (!s || s->swaps.empty()) return;
    const uint64_t dry = DryMask(a, *s, now);
    for (size_t i = 0; i < s->swaps.size(); i++) {
        if (dry >> i & 1) {
            g_dryCount++;
            continue;
        }
        Swap& w = s->swaps[i];
        RpMaterial* m = w.mat < s->matCount ? s->mats[w.mat] : nullptr;
        if (!m || m->texture != w.orig) continue;
        RwTexture* t = CopyFor(w, now);
        if (!t) continue;
        held[n].mat = m;
        held[n].orig = w.orig;
        m->texture = t;
        if (++n == kMaxSwap) break;
    }
}

int SafePutOn(RpAtomic* a, Held* held) {
    int n = 0;
    __try { PutOn(a, held, n); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        if (++g_faults == 5) Logf("snow: ground swaps faulted five times -- ground snow off until the next load");
    }
    return n;
}

RpAtomic* __cdecl HookAtomic(RpAtomic* a) {
    if (!g_step || !g_outside || !g_shown || g_faults >= 5 || !a || a->clump) return g_atomic.unsafe_ccall<RpAtomic*>(a);
    Held held[kMaxSwap];
    const bool timed = (++g_sample & 31u) == 0;
    const double t0 = timed ? Ms() : 0.0;
    const float spent = g_shapeSpent + g_roofSpent;
    const int n = SafePutOn(a, held);
    if (timed) g_swapSum += (static_cast<float>(Ms() - t0) - (g_shapeSpent + g_roofSpent - spent)) * 32.0f;
    RpAtomic* r = g_atomic.unsafe_ccall<RpAtomic*>(a);
    for (int i = n - 1; i >= 0; i--) held[i].mat->texture = held[i].orig;
    g_swapCount += n;
    return r;
}

void Forget(RwTexture* t) {
    for (int k = K_GROUND; k <= K_LEAF; k++) {
        auto it = g_copies.find(CopyKey(t, static_cast<Kind>(k)));
        if (it == g_copies.end()) continue;
        Copy c = it->second;
        g_copies.erase(it);
        g_gen++;
        Release(c);
    }
}

RwBool __cdecl HookDestroy(RwTexture* t) {
    if (t && t->refCount <= 1 && !g_copies.empty()) Forget(t);
    return g_destroy.unsafe_ccall<RwBool>(t);
}

void __cdecl HookPlants() {
    if (g_step >= kSteps / 2 && g_outside && g_shown) return;
    g_plants.unsafe_ccall<void>();
}

Copy* JobCopy() {
    auto it = g_copies.find(g_job.key);
    return it != g_copies.end() && it->second.serial == g_job.serial && it->second.tex ? &it->second : nullptr;
}

void Give(Copy& c, bool ok) {
    g_job.on = false;
    c.step = g_job.step;
    if (c.ready) return;
    if (ok) {
        c.ready = true;
        return;
    }
    Release(c);
    c.failed = true;
    g_bad++;
}

void Work() {
    Copy* c = JobCopy();
    if (!c) {
        g_job.on = false;
        return;
    }
    IDirect3DTexture9* src = D3dOf(c->orig);
    IDirect3DTexture9* dst = D3dOf(c->tex);
    if (!src || !dst) return Give(*c, false);
    bool done = false;
    if (!FillRows(c->orig, g_job.level + c->first, c->tex, g_job.level, g_job.row, done, kStrength[c->kind], static_cast<float>(g_job.step) / kSteps)) return Give(*c, g_job.level > 0);
    if (!done) return;
    g_job.row = 0;
    if (++g_job.level >= std::min(static_cast<unsigned>(src->GetLevelCount() - c->first), static_cast<unsigned>(dst->GetLevelCount()))) Give(*c, true);
}

void Next() {
    const uint64_t key = g_queue.front();
    g_queue.pop_front();
    auto it = g_copies.find(key);
    if (it == g_copies.end()) return;
    Copy& c = it->second;
    c.queued = false;
    if (c.failed || (c.ready && c.step == g_step)) return;
    if (!c.tex) {
        const Made made = Make(c);
        if (made == M_LATER) c.retryAt = g_now + kRetryMs;
        if (made == M_NEVER) {
            c.failed = true;
            g_bad++;
        }
        if (made != M_OK) return;
    }
    g_job = { true, key, c.serial, 0, 0, g_step };
}

void Serve() {
    const double t0 = Ms();
    const float budget = kTextureMs * (0.35f + 0.65f * Quality());
    if (CoatReady())
        while ((g_job.on || !g_queue.empty()) && Ms() - t0 < budget) {
            if (g_job.on) Work();
            else Next();
        }
    const float spent = static_cast<float>(Ms() - t0);
    PerfAdd(P_BUILD, spent);
    g_ms += (spent - g_ms) * 0.1f;
}

void SizeCap() {
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    if (!GlobalMemoryStatusEx(&m)) return;
    const uint64_t spare = m.ullAvailVirtual > kSpare ? (m.ullAvailVirtual - kSpare) / 8 : 0;
    g_cap = static_cast<size_t>(std::min<uint64_t>(spare, kMaxBytes));
    if (Quality() < 0.55f) g_cap = std::min(g_cap, kMaxBytes / 2);
    if (g_bytes > g_cap) Room(0);
}

void Sweep(DWORD now) {
    for (auto it = g_copies.begin(); it != g_copies.end();) {
        if (now - it->second.used < kCopyKeepMs) {
            ++it;
            continue;
        }
        Copy c = it->second;
        it = g_copies.erase(it);
        g_gen++;
        Release(c);
    }
    bool gone = false;
    for (auto it = g_shapes.begin(); it != g_shapes.end();) {
        if (now - it->second.used < kShapeKeepMs) {
            ++it;
            continue;
        }
        it = g_shapes.erase(it);
        gone = true;
    }
    if (gone) g_shapeGen++;
    for (auto it = g_roofs.begin(); it != g_roofs.end();) {
        if (now - it->second.used < kShapeKeepMs) ++it;
        else it = g_roofs.erase(it);
    }
    SizeCap();
}

bool Hook(SafetyHookInline& h, uintptr_t at, void* fn) {
    if (!static_cast<bool>(h)) h = safetyhook::create_inline(reinterpret_cast<void*>(at), fn);
    return static_cast<bool>(h);
}

}

bool GroundInstall() {
    const bool destroy = Hook(g_destroy, kFnTextureDestroy, reinterpret_cast<void*>(&HookDestroy));
    const bool plants = Hook(g_plants, kFnPlantRender, reinterpret_cast<void*>(&HookPlants));
    const bool atomic = destroy && Hook(g_atomic, kFnAtomicRender, reinterpret_cast<void*>(&HookAtomic));
    return destroy && plants && atomic;
}

void GroundTick() {
    g_outside = Outside();
    g_shown = (PerfMask() & M_GROUND) != 0;
    PerfAdd(P_SHAPE, g_shapeSpent);
    PerfAdd(P_SWAP, g_swapSum);
    PerfAdd(P_ROOF, g_roofSpent);
    g_step = static_cast<int>(Now().cover * kSteps + 0.5f);
    g_shapeSpent = 0.0f;
    g_roofSpent = 0.0f;
    g_firstWaited = g_firstWait;
    g_firstWait = false;
    g_dryShown = g_dryCount;
    g_dryCount = 0;
    g_cam = TheCamera.GetPosition();
    g_swapShown = g_swapCount;
    g_swapCount = 0;
    g_swapMs += (g_swapSum - g_swapMs) * 0.05f;
    g_swapSum = 0.0f;
    const DWORD now = GetTickCount();
    g_now = now;
    if (g_step && g_outside) Serve();
    if (now - g_sweepAt > kSweepMs) {
        g_sweepAt = now;
        Sweep(now);
    }
}

void GroundDrop() {
    g_step = 0;
    g_queue.clear();
    std::unordered_map<uint64_t, Copy> copies;
    copies.swap(g_copies);
    g_shapes.clear();
    g_roofs.clear();
    g_job = {};
    g_shapeGen++;
    g_gen++;
    for (auto& e : copies) Release(e.second);
    g_bytes = 0;
    g_blind = g_bad = 0;
}

void GroundHide() {
    g_step = 0;
    g_outside = false;
}

void GroundUninstall() {
    g_atomic.reset();
    g_plants.reset();
    g_destroy.reset();
}

int GroundWaiting() { return static_cast<int>(g_queue.size()) + (g_job.on ? 1 : 0); }

GroundStat GroundStats() {
    GroundStat s{};
    s.shapes = static_cast<int>(g_shapes.size());
    s.textures = static_cast<int>(g_copies.size());
    s.waiting = static_cast<int>(g_queue.size());
    s.blind = g_blind;
    s.unreadable = g_bad;
    s.swaps = g_swapShown;
    s.mb = static_cast<float>(g_bytes) / 1048576.0f;
    s.cap = static_cast<float>(g_cap) / 1048576.0f;
    s.ms = g_ms;
    s.swapMs = g_swapMs;
    s.dry = g_dryShown;
    s.roofs = static_cast<int>(g_roofs.size());
    return s;
}

}
