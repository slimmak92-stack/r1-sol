#pragma once
// Texture helpers for SnowGround.cpp (own implementation; replaces the old ../TexCopy.h).
// Reads/writes the D3D9 surfaces behind RenderWare textures (GTA SA 1.0 US layout: RwRaster -> RwD3D9Raster).
#include <plugin.h>
#include "RenderWare.h"

#include <windows.h>
#include <d3d9.h>
#include <cstdint>
#include <cstring>

namespace texcopy {

inline bool SafeCopy(const void* src, void* dst, size_t n) {
    __try { std::memcpy(dst, src, n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// The D3D9 texture pointer sits in the RenderWare d3d9 raster extension, a fixed distance behind the RwRaster header.
// That distance is not guessed: the first call probes the candidates and keeps the one whose pointer is a live
// IDirect3DTexture9 (vtable inside d3d9.dll, same width/height as the raster). Until one is found, D3dOf returns null
// and the ground-snow copies simply do not happen (falling snow and sky still work).
inline bool LooksLikeTexture(const RwRaster* r, void* p) {
    if (!p) return false;
    void* vt = nullptr;
    if (!SafeCopy(p, &vt, sizeof vt) || !vt) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    static HMODULE d3d = GetModuleHandleA("d3d9.dll");
    if (!d3d || !VirtualQuery(vt, &mbi, sizeof mbi) || mbi.AllocationBase != d3d) return false;
    __try {
        D3DSURFACE_DESC d{};
        return SUCCEEDED(static_cast<IDirect3DTexture9*>(p)->GetLevelDesc(0, &d)) && d.Width == static_cast<UINT>(r->width) && d.Height == static_cast<UINT>(r->height);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline IDirect3DTexture9* D3dOf(const RwTexture* t) {
    static int s_offset = -1;           // -1 = not found yet
    static int s_tries = 0;
    if (!t || !t->raster) return nullptr;
    const RwRaster* r = t->raster->parent ? t->raster->parent : t->raster;
    auto at = [&](int off) {
        void* p = nullptr;
        return SafeCopy(reinterpret_cast<const uint8_t*>(r) + off, &p, sizeof p) ? p : nullptr;
    };
    if (s_offset >= 0) {
        void* p = at(s_offset);
        return LooksLikeTexture(r, p) ? static_cast<IDirect3DTexture9*>(p) : nullptr;
    }
    if (s_tries > 2000) return nullptr;  // give up quietly rather than probe forever
    ++s_tries;
    for (int off = 0x30; off <= 0x90; off += 4) {
        void* p = at(off);
        if (LooksLikeTexture(r, p)) { s_offset = off; return static_cast<IDirect3DTexture9*>(p); }
    }
    return nullptr;
}

inline bool Dxt(D3DFORMAT f) { return f == D3DFMT_DXT1 || f == D3DFMT_DXT3 || f == D3DFMT_DXT5; }

inline int PlainBytes(D3DFORMAT f) {
    return (f == D3DFMT_A8R8G8B8 || f == D3DFMT_X8R8G8B8) ? 4 : 0;   // only 32-bit plain formats are recoloured
}

inline uint32_t Read32(const uint8_t* p, D3DFORMAT) {
    uint32_t v;
    std::memcpy(&v, p, sizeof v);
    return v;
}

// DEFAULT-pool textures cannot be locked from the CPU: those go through RwRasterLock instead.
inline bool Lockable(const D3DSURFACE_DESC& d) { return d.Pool != D3DPOOL_DEFAULT; }

// A read-only view of one mip level (system-memory copy or locked managed texture).
struct Read {
    const uint8_t* bits = nullptr;
    int pitch = 0;
    IDirect3DTexture9* tex = nullptr;
    unsigned level = 0;
    bool viaRw = false;
    RwRaster* raster = nullptr;
};

inline bool ReadLock(const RwTexture* t, unsigned level, Read& out) {
    out = Read{};
    IDirect3DTexture9* d = D3dOf(t);
    if (!d || level >= d->GetLevelCount()) return false;
    D3DSURFACE_DESC desc;
    if (FAILED(d->GetLevelDesc(level, &desc))) return false;
    if (Lockable(desc)) {
        D3DLOCKED_RECT lr;
        if (FAILED(d->LockRect(level, &lr, nullptr, D3DLOCK_READONLY | D3DLOCK_NOSYSLOCK))) return false;
        out.bits = static_cast<const uint8_t*>(lr.pBits);
        out.pitch = lr.Pitch;
        out.tex = d;
        out.level = level;
        return out.bits != nullptr;
    }
    RwRaster* r = t->raster;
    void* bits = RwRasterLock(r, static_cast<RwUInt8>(level), rwRASTERLOCKREAD);
    if (!bits) return false;
    out.bits = static_cast<const uint8_t*>(bits);
    out.pitch = r->stride;
    out.viaRw = true;
    out.raster = r;
    return true;
}

inline void ReadUnlock(Read& r) {
    if (!r.bits) return;
    if (r.viaRw) RwRasterUnlock(r.raster);
    else if (r.tex) r.tex->UnlockRect(r.level);
    r = Read{};
}

// Recolours one DXT colour block (8 bytes: two RGB565 endpoints + 16 two-bit indices) with `f` applied to both endpoints.
// Keeps the DXT1 4-colour / 3-colour mode intact by swapping endpoints (and remapping the indices) when the order flips.
template <class F>
inline void RecolourBlock(const uint8_t* src, uint8_t* dst, bool dxt1, F&& f) {
    uint16_t c0 = static_cast<uint16_t>(src[0] | (src[1] << 8)), c1 = static_cast<uint16_t>(src[2] | (src[3] << 8));
    uint32_t idx = static_cast<uint32_t>(src[4] | (src[5] << 8) | (src[6] << 16) | (static_cast<uint32_t>(src[7]) << 24));
    const bool fourColour = !dxt1 || c0 > c1;
    uint16_t n0 = f(c0), n1 = f(c1);
    if (fourColour) {
        if (n0 == n1) { if (n1) n1--; else n0++; }             // equal endpoints would read as 3-colour mode on DXT1
        if (dxt1 && n0 <= n1) {                                // order flipped: swap and remap 0<->1, 2<->3
            const uint16_t t = n0; n0 = n1; n1 = t;
            uint32_t r = 0;
            for (int i = 0; i < 16; i++) {
                const uint32_t v = (idx >> (i * 2)) & 3u;
                r |= (v ^ 1u) << (i * 2);
            }
            idx = r;
        }
    } else if (n0 > n1) {                                      // 3-colour mode needs c0 <= c1: swap 0<->1, keep 2 and 3
        const uint16_t t = n0; n0 = n1; n1 = t;
        uint32_t r = 0;
        for (int i = 0; i < 16; i++) {
            uint32_t v = (idx >> (i * 2)) & 3u;
            if (v < 2) v ^= 1u;
            r |= v << (i * 2);
        }
        idx = r;
    }
    dst[0] = static_cast<uint8_t>(n0); dst[1] = static_cast<uint8_t>(n0 >> 8);
    dst[2] = static_cast<uint8_t>(n1); dst[3] = static_cast<uint8_t>(n1 >> 8);
    dst[4] = static_cast<uint8_t>(idx); dst[5] = static_cast<uint8_t>(idx >> 8);
    dst[6] = static_cast<uint8_t>(idx >> 16); dst[7] = static_cast<uint8_t>(idx >> 24);
}

}  // namespace texcopy
