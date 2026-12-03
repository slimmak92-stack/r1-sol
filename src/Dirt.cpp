// Standalone port of the dirt module: no plugin-sdk, no server protocol. GTA SA 1.0 US offsets.
#include "Dirt.h"

#include <windows.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <vector>

#include "spike_abi.h"
#include "gta_min.h"
#include "DirtMath.h"
#include "DirtGrunge.h"

namespace dirt {
namespace {

constexpr uintptr_t kFnMakeDirty = 0x6D2BF0, kLocalPed = 0xB7CD98, kFnRender = 0x6D0E60, kFnSetDirtTextures = 0x5D5DB0;
constexpr uintptr_t kDirtTextures = 0xC02BD0;      // RwTexture*[16]
constexpr uintptr_t kModelInfoPtrs = 0xA9B0C8;     // CModelInfo::ms_modelInfoPtrs
constexpr uintptr_t kFnRasterLock = 0x7FB2D0, kFnRasterUnlock = 0x7FAEC0;
constexpr int kGrimeLevels = 16, kMaxModels = 20000;
constexpr int kVehDriver = 0x460, kVehModelIndex = 0x22, kVehDirtLevel = 0x4B0;   // CEntity::m_nModelIndex, CVehicle::m_fDirtLevel
// CPhysical::m_vecMoveSpeed (3 floats, game units per time step). Source: sols-asi-main Main.cpp ("ent + 0x44"), offset only, not checked on this build.
constexpr int kEntMoveSpeed = 0x44;
constexpr int kLockWrite = 1, kLockRead = 2, kLockNoFetch = 4;
const uint8_t kMakeDirtyHead[10] = { 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x0C, 0x0F, 0xB6, 0x47, 0x23 };
const uint8_t kRenderHead[9] = { 0x56, 0x8B, 0xF1, 0xD9, 0x86, 0xB0, 0x04, 0x00, 0x00 };

struct RwRaster { RwRaster* parent; uint8_t* pixels; uint8_t* palette; int32_t width, height, depth, stride; };
struct RwTexture { RwRaster* raster; };

using RasterLock_t = uint8_t*(__cdecl*)(RwRaster*, int, int);
using RasterUnlock_t = RwRaster*(__cdecl*)(RwRaster*);
using SetDirtTextures_t = void(__cdecl*)(void*, int);

void (*g_log)(const char*) = nullptr;
SafetyHookInline g_render{}, g_makeDirty{};
float g_rate = 1.0f;
bool g_remoteCars = true;
bool g_grimeChecked = false;
bool g_drive = true;                 // [dirt] DriveBuildup
float g_metresPerLevel = 400.0f;     // [dirt] MetresPerLevel: UNCALIBRATED default, ~6 km of driving for a fully dirty car

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char line[320];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(line, sizeof line, _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(line);
}

uint8_t* Lock(RwRaster* r, int mode) { return reinterpret_cast<RasterLock_t>(kFnRasterLock)(r, 0, mode); }
void Unlock(RwRaster* r) { reinterpret_cast<RasterUnlock_t>(kFnRasterUnlock)(r); }

bool Blank(RwTexture* t) {
    RwRaster* r = t ? t->raster : nullptr;
    uint8_t* px = r ? Lock(r, kLockRead) : nullptr;
    if (!px) return false;
    const int pitch = r->stride ? r->stride : r->width * 4;
    bool blank = true;
    for (int y = 0; y < r->height && blank; y += 8)
        for (int x = 0; x < r->width; x += 8) {
            const uint8_t* q = px + y * pitch + x * 4;
            if (q[0] < 250 || q[1] < 250 || q[2] < 250) { blank = false; break; }
        }
    Unlock(r);
    return blank;
}

// Finds "vehiclegrunge256" (32-bit) inside models/generic/vehicle.txd.
bool ReadGrunge(std::vector<uint8_t>& px, int& w, int& h) {
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    while (n && path[n - 1] != '\\' && path[n - 1] != '/') --n;
    if (!n || n + 32 >= MAX_PATH) return false;
    strcpy_s(path + n, MAX_PATH - n, "models\\generic\\vehicle.txd");

    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    const DWORD size = GetFileSize(f, nullptr);
    std::vector<uint8_t> b(size == INVALID_FILE_SIZE ? 0 : size);
    DWORD got = 0;
    const bool read = !b.empty() && ReadFile(f, b.data(), size, &got, nullptr) && got == size;
    CloseHandle(f);
    if (!read) return false;

    auto u32 = [&](size_t o) { uint32_t v; std::memcpy(&v, &b[o], 4); return v; };
    for (size_t off = 12; off + 12 <= b.size();) {
        const uint32_t type = u32(off), chunk = u32(off + 4);
        const size_t body = off + 12, st = body + 12;
        if (type == 0x15 && st + 92 <= b.size() && _strnicmp(reinterpret_cast<const char*>(&b[st + 8]), "vehiclegrunge256", 32) == 0) {
            const uint32_t d3d = u32(st + 76), bytes = u32(st + 88);
            w = b[st + 80] | (b[st + 81] << 8);
            h = b[st + 82] | (b[st + 83] << 8);
            if (b[st + 84] != 32 || (d3d != 0x15 && d3d != 0x16) || bytes != static_cast<uint32_t>(w * h * 4) || st + 92 + bytes > b.size()) return false;
            px.assign(b.begin() + st + 92, b.begin() + st + 92 + bytes);
            return true;
        }
        off = (type == 0x16) ? body : body + chunk;   // 0x16 = texture dictionary: step inside it
    }
    return false;
}

void FixGrime() {
    RwTexture** tex = reinterpret_cast<RwTexture**>(kDirtTextures);
    if (!tex[kGrimeLevels - 1]) { g_grimeChecked = false; return; }   // textures not loaded yet, retry next frame
    if (!Blank(tex[kGrimeLevels - 1])) { Logf("dirt: grime textures already have grime -- left as they are"); return; }

    std::vector<uint8_t> src;
    int w = 0, h = 0;
    if (!ReadGrunge(src, w, h)) {
        // vehicle.txd missing/unreadable: build the pattern ourselves (the grime textures are 256x256)
        w = h = 256;
        src.assign(static_cast<size_t>(w) * h * 4, 255);
        GenerateGrunge(src.data(), w, h);
        Logf("dirt: grime textures are blank and vehicle.txd's grunge could not be read -- using the built-in dirt pattern");
    } else if (IsBlankGrunge(src.data(), w, h)) {
        // vehicle.txd carries vehiclegrunge256 as a solid white square: there is no dirt to copy
        GenerateGrunge(src.data(), w, h);
        Logf("dirt: vehicle.txd's vehiclegrunge256 is solid white (no dirt in it) -- using the built-in dirt pattern");
    }

    int done = 0;
    for (int i = 0; i < kGrimeLevels; ++i) {
        RwRaster* r = tex[i] ? tex[i]->raster : nullptr;
        if (!r || r->width != w || r->height != h) continue;
        uint8_t* px = Lock(r, kLockWrite | kLockNoFetch);
        if (!px) continue;
        const int pitch = r->stride ? r->stride : w * 4;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const uint8_t* s = &src[(y * w + x) * 4];
                uint8_t* d = px + y * pitch + x * 4;
                for (int c = 0; c < 3; ++c)
                    d[c] = static_cast<uint8_t>(s[c] * i / kGrimeLevels + (255 * kGrimeLevels - 255 * i) / kGrimeLevels);
                d[3] = s[3];
            }
        Unlock(r);
        ++done;
    }
    Logf("dirt: rebuilt %d of %d grime textures, level 15 has grime now: %s", done, kGrimeLevels,
         Blank(tex[kGrimeLevels - 1]) ? "NO" : "yes");
}

// ---- SilentPatch's vehicle-dirt fix, ported (SilentPatchSA ModelInfoSA.cpp: RemapDirt, FindEditableMaterialList,
// Shutdown_CarDirtFix). Without it the game keeps at most 32 "vehiclegrunge256" materials per model and a car's dirt
// level is not applied to all of them. GTA SA 1.0 US only, signature-checked; skipped when SilentPatch (or anything
// else) already hooked the same spots. Layout offsets come from SilentPatch's CVehicleModelInfo / RenderWare 3.6.
constexpr uintptr_t kFnRpMaterialSetTexture = 0x74DBC0;           // cdecl (RpMaterial*, RwTexture*)
constexpr uintptr_t kCallFindEditable = 0x4C9648;                 // call inside CVehicleModelInfo::SetClump
constexpr uintptr_t kAfterFindEditable = 0x4C964D;                // 4 bytes SilentPatch rewrites right after it
constexpr uintptr_t kModelInfoVmtPtr = 0x4C75FC;                  // operand holding CVehicleModelInfo's vtable address
constexpr int kVmtShutdownSlot = 7;
const uint8_t kAfterFindPatch[4] = { 0x8B, 0xCE, 0xEB, 0x0F };   // mov ecx, esi ; jmp +0F (SilentPatch's bytes)
constexpr int kMiVehStruct = 0x5C, kMiDirtStatic = 0x230, kMiDirtMore = 0x2A8, kMiDirtNum = 0x2AC, kMiColours = 0x2D2;
constexpr int kStaticDirt = 30, kMaxEditable = 512;
constexpr int kVsExtras = 0x2F4, kVsNumExtras = 0x30C;            // CVehicleStructure::m_apExtras[6], m_nNumExtras
constexpr int kClumpAtomicList = 8, kAtomicGeometry = 0x18, kAtomicInClump = 0x40;   // RpClump / RpAtomic
constexpr int kGeoMaterials = 0x20, kGeoNumMaterials = 0x24, kTexName = 0x10;        // RpGeometry matList / RwTexture::name
constexpr uintptr_t kExeLow = 0x401000, kExeHigh = 0x820000;

using RpMaterialSetTexture_t = void*(__cdecl*)(void*, void*);
using ShutdownFn = void(__fastcall*)(void*, void*);

struct EditableEntry { void* mi; void** more; };
EditableEntry g_editable[1024];
int g_editableCount = 0;
SRWLOCK g_editableLock = SRWLOCK_INIT;
SafetyHookInline g_setDirt{};
ShutdownFn g_origShutdown = nullptr;
bool g_remapFix = true;              // [dirt] RemapFix
bool g_remapInstalled = false;

EditableEntry* FindEntry(void* mi) {
    for (int i = 0; i < g_editableCount; ++i) if (g_editable[i].mi == mi) return &g_editable[i];
    return nullptr;
}

// Pointers only, no C++ objects: __try is allowed.
bool IsGrunge(void* material) {
    void* tex = *reinterpret_cast<void**>(material);                  // RpMaterial::texture
    if (!tex) return false;
    const char* name = reinterpret_cast<const char*>(tex) + kTexName;
    return _strnicmp(name, "vehiclegrunge256", 32) == 0;
}

void CollectAtomic(void* atomic, void** out, int& n) {
    if (!atomic) return;
    uint8_t* geo = *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(atomic) + kAtomicGeometry);
    if (!geo) return;
    void** mats = *reinterpret_cast<void***>(geo + kGeoMaterials);
    const int count = *reinterpret_cast<int*>(geo + kGeoNumMaterials);
    if (!mats || count < 0 || count > 1024) return;
    for (int i = 0; i < count && n < kMaxEditable; ++i)
        if (mats[i] && IsGrunge(mats[i])) out[n++] = mats[i];
}

bool CollectEditable(uint8_t* mi, void** out, int& n) {
    __try {
        n = 0;
        uint8_t* clump = *reinterpret_cast<uint8_t**>(mi + 0x1C);     // CBaseModelInfo::pRwObject
        if (!clump) return true;
        uint8_t* head = clump + kClumpAtomicList;                     // list anchor, its .next is the first link
        int guard = 0;
        for (uint8_t* link = *reinterpret_cast<uint8_t**>(head); link && link != head && guard < 256; link = *reinterpret_cast<uint8_t**>(link), ++guard)
            CollectAtomic(link - kAtomicInClump, out, n);
        uint8_t* vs = *reinterpret_cast<uint8_t**>(mi + kMiVehStruct);
        if (vs) {
            const int extras = *(vs + kVsNumExtras);
            for (int i = 0; i < extras && i < 6; ++i) CollectAtomic(*reinterpret_cast<void**>(vs + kVsExtras + i * 4), out, n);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        n = 0;
        return false;
    }
}

// Replaces the stock material search: no 32-entry limit, remainder in a heap array.
void __fastcall HookFindEditable(void* mi, void*) {
    auto* m = static_cast<uint8_t*>(mi);
    void* found[kMaxEditable];
    int n = 0;
    const bool ok = CollectEditable(m, found, n);
    static int s_logged = 0;
    if (s_logged < 6) { ++s_logged; Logf("dirt: remap: model info %p has %d dirt materials%s", mi, n, ok ? "" : " (read faulted, left clean)"); }

    AcquireSRWLockExclusive(&g_editableLock);
    EditableEntry* e = FindEntry(mi);
    if (e && e->more) { std::free(e->more); e->more = nullptr; }
    void** more = nullptr;
    if (n > kStaticDirt) {
        more = static_cast<void**>(std::malloc(sizeof(void*) * (n - kStaticDirt)));
        if (!more) n = kStaticDirt;
    }
    if (!e && g_editableCount < static_cast<int>(sizeof g_editable / sizeof g_editable[0])) e = &g_editable[g_editableCount++];
    if (e) { e->mi = mi; e->more = more; }
    else if (more) { std::free(more); more = nullptr; n = n > kStaticDirt ? kStaticDirt : n; }   // registry full: this model stays stock
    ReleaseSRWLockExclusive(&g_editableLock);
    void** stat = reinterpret_cast<void**>(m + kMiDirtStatic);
    if (!e) {   // registry full: leave the model with no dirt materials (all null / zero is safe for the stock code too)
        for (int i = 0; i < kStaticDirt; ++i) stat[i] = nullptr;
        *reinterpret_cast<void***>(m + kMiDirtMore) = nullptr;
        *reinterpret_cast<size_t*>(m + kMiDirtNum) = 0;
        return;
    }

    for (int i = 0; i < n && i < kStaticDirt; ++i) stat[i] = found[i];
    for (int i = n; i < kStaticDirt; ++i) stat[i] = nullptr;
    if (more) std::memcpy(more, found + kStaticDirt, sizeof(void*) * (n - kStaticDirt));
    *reinterpret_cast<void***>(m + kMiDirtMore) = more;
    *reinterpret_cast<size_t*>(m + kMiDirtNum) = static_cast<size_t>(n);
    for (int i = 0; i < 4; ++i) *reinterpret_cast<int8_t*>(m + kMiColours + i) = -1;   // same colour reset SilentPatch does
}

// Frees our heap array when the model info shuts down, then runs the real Shutdown.
void __fastcall HookShutdown(void* mi, void*) {
    AcquireSRWLockExclusive(&g_editableLock);
    for (int i = 0; i < g_editableCount; ++i) {
        if (g_editable[i].mi != mi) continue;
        std::free(g_editable[i].more);
        g_editable[i] = g_editable[--g_editableCount];
        break;
    }
    ReleaseSRWLockExclusive(&g_editableLock);
    if (g_origShutdown) g_origShutdown(mi, nullptr);
}

bool ApplyDirt(uint8_t* m, int dirtId) {
    __try {
        void* tex = reinterpret_cast<void**>(kDirtTextures)[dirtId & 0xF];
        if (!tex) return true;
        auto setTex = reinterpret_cast<RpMaterialSetTexture_t>(kFnRpMaterialSetTexture);
        const size_t num = *reinterpret_cast<size_t*>(m + kMiDirtNum);
        if (num > static_cast<size_t>(kMaxEditable)) return false;
        void** stat = reinterpret_cast<void**>(m + kMiDirtStatic);
        size_t i = 0;
        for (const size_t j = num < static_cast<size_t>(kStaticDirt) ? num : static_cast<size_t>(kStaticDirt); i < j; ++i) setTex(stat[i], tex);
        void** more = *reinterpret_cast<void***>(m + kMiDirtMore);
        if (more) for (; i < num; ++i) setTex(more[i - kStaticDirt], tex);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// SilentPatch's RemapDirt: every dirt material of the model gets the grime texture for `dirtId`.
// Models we did not collect (loaded before the hook) go through the stock function.
void __cdecl HookSetDirtTextures(void* mi, int dirtId) {
    bool ours = false;
    AcquireSRWLockShared(&g_editableLock);
    ours = FindEntry(mi) != nullptr;
    ReleaseSRWLockShared(&g_editableLock);
    if (!ours) { g_setDirt.original<SetDirtTextures_t>()(mi, dirtId); return; }
    if (!ApplyDirt(static_cast<uint8_t*>(mi), dirtId)) {
        static bool s_said = false;
        if (!s_said) { s_said = true; Logf("dirt: remap: applying a dirt texture faulted -- check the offsets in Dirt.cpp"); }
    }
}

bool WriteCode(uintptr_t addr, const void* bytes, size_t n) {
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(addr), n, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(reinterpret_cast<void*>(addr), bytes, n);
    VirtualProtect(reinterpret_cast<void*>(addr), n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(addr), n);
    return true;
}

// Which module owns the code an E8/E9 at `addr` jumps to (to tell SilentPatch from another mod in the log).
void DescribeBranch(uintptr_t addr, char* out, size_t n) {
    out[0] = '\0';
    uint8_t op = 0; int32_t rel = 0;
    if (!SafeRead(reinterpret_cast<const void*>(addr), op) || (op != 0xE8 && op != 0xE9)
        || !SafeCopy(reinterpret_cast<const void*>(addr + 1), &rel, 4)) { strcpy_s(out, n, "(not a call/jmp)"); return; }
    const uintptr_t target = addr + 5 + static_cast<intptr_t>(rel);
    HMODULE hm = nullptr;
    char path[MAX_PATH] = {};
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(target), &hm) && hm && GetModuleFileNameA(hm, path, MAX_PATH)) {
        const char* b = std::strrchr(path, '\\');
        _snprintf_s(out, n, _TRUNCATE, "%p in %s", reinterpret_cast<void*>(target), b ? b + 1 : path);
    } else {
        _snprintf_s(out, n, _TRUNCATE, "%p (no module: allocated code, or inside gta_sa.exe)", reinterpret_cast<void*>(target));
    }
}

void InstallRemap() {
    static bool s_done = false;
    if (s_done) return;
    s_done = true;
    if (!g_remapFix) { Logf("dirt: remap fix off ([dirt] RemapFix=0)"); return; }

    uint8_t setDirtFirst = 0, callOp = 0;
    int32_t callRel = 0;
    uint8_t after[4] = {};
    if (!SafeRead(reinterpret_cast<const void*>(kFnSetDirtTextures), setDirtFirst)
        || !SafeRead(reinterpret_cast<const void*>(kCallFindEditable), callOp)
        || !SafeCopy(reinterpret_cast<const void*>(kCallFindEditable + 1), &callRel, 4)
        || !SafeCopy(reinterpret_cast<const void*>(kAfterFindEditable), after, 4)) {
        Logf("dirt: remap: could not read the game code -- skipped");
        return;
    }
    uint8_t sdBytes[5] = {}, ccBytes[5] = {};
    SafeCopy(reinterpret_cast<const void*>(kFnSetDirtTextures), sdBytes, 5);
    SafeCopy(reinterpret_cast<const void*>(kCallFindEditable), ccBytes, 5);
    char sdTo[320], ccTo[320];
    DescribeBranch(kFnSetDirtTextures, sdTo, sizeof sdTo);
    DescribeBranch(kCallFindEditable, ccTo, sizeof ccTo);
    if (setDirtFirst == 0xE9 || callOp != 0xE8) {
        Logf("dirt: remap: NOT installed. SetDirtTextures (0x5D5DB0) = %02X %02X %02X %02X %02X -> %s", sdBytes[0], sdBytes[1], sdBytes[2], sdBytes[3], sdBytes[4], sdTo);
        Logf("dirt: remap: NOT installed. SetClump call (0x4C9648) = %02X %02X %02X %02X %02X -> %s", ccBytes[0], ccBytes[1], ccBytes[2], ccBytes[3], ccBytes[4], ccTo);
        if (std::strstr(sdTo, "ilentPatch") || std::strstr(ccTo, "ilentPatch"))
            Logf("dirt: remap: SilentPatch IS loaded and already does this dirt fix. Delete SilentPatchSA.asi (game folder, scripts or plugins) to drop it");
        else if (setDirtFirst == 0xE9)
            Logf("dirt: remap: another mod already replaced SetDirtTextures; chabar leaves it alone");
        else
            Logf("dirt: remap: the SetClump call is not the 1.0 US code (first byte %02X, not E8) -- this exe differs, so the port is skipped", callOp);
        return;
    }
    const uintptr_t target = kCallFindEditable + 5 + static_cast<intptr_t>(callRel);
    if (target < kExeLow || target >= kExeHigh) {
        Logf("dirt: remap: the SetClump call goes outside gta_sa.exe (%p) -- already hooked, left alone", reinterpret_cast<void*>(target));
        return;
    }
    uintptr_t* vmt = nullptr;
    void* orig = nullptr;
    if (!SafeRead(reinterpret_cast<const void*>(kModelInfoVmtPtr), vmt) || !vmt
        || !SafeRead(vmt + kVmtShutdownSlot, orig) || !orig) {
        Logf("dirt: remap: CVehicleModelInfo vtable not found -- skipped");
        return;
    }
    Logf("dirt: remap: SetClump bytes before patch: call %p, after %02X %02X %02X %02X; vtable %p, Shutdown %p",
         reinterpret_cast<void*>(target), after[0], after[1], after[2], after[3], static_cast<void*>(vmt), orig);

    g_origShutdown = reinterpret_cast<ShutdownFn>(orig);
    const uintptr_t hookAddr = reinterpret_cast<uintptr_t>(&HookFindEditable);
    const int32_t rel = static_cast<int32_t>(hookAddr - (kCallFindEditable + 5));
    uint8_t call[5] = { 0xE8 };
    std::memcpy(call + 1, &rel, 4);
    const uintptr_t newShutdown = reinterpret_cast<uintptr_t>(&HookShutdown);

    g_setDirt = safetyhook::create_inline(reinterpret_cast<void*>(kFnSetDirtTextures), reinterpret_cast<void*>(&HookSetDirtTextures));
    if (!static_cast<bool>(g_setDirt)) { Logf("dirt: remap: SetDirtTextures hook FAILED -- skipped"); return; }
    if (!WriteCode(kCallFindEditable, call, 5) || !WriteCode(kAfterFindEditable, kAfterFindPatch, 4)
        || !WriteCode(reinterpret_cast<uintptr_t>(vmt + kVmtShutdownSlot), &newShutdown, 4)) {
        Logf("dirt: remap: writing the SetClump / Shutdown patches FAILED");
        return;
    }
    g_remapInstalled = true;
    Logf("dirt: remap fix installed (SilentPatch's SetDirtTextures, material search and Shutdown, ported)");
}

// Stock CVehicle::MakeDirty (ground contact -> dirt, wet road -> cleaner). Runs the same on every server:
// no server data is needed, each client simply dirties the cars it simulates.
void __fastcall HookMakeDirty(void* veh, void*, void* colPoint) {
    auto* v = static_cast<uint8_t*>(veh);
    float before = 0.0f;
    const bool ok = SafeRead(v + kVehDirtLevel, before);
    g_makeDirty.unsafe_thiscall<void>(veh, colPoint);
    if (!ok) return;

    float after = 0.0f;
    if (!SafeRead(v + kVehDirtLevel, after)) return;
    static bool s_first = false, s_up = false;
    if (!s_first) { s_first = true; Logf("dirt: MakeDirty first call, level %.2f -> %.2f", before, after); }
    if (!s_up && after > before) { s_up = true; Logf("dirt: a car got dirtier (%.2f -> %.2f)", before, after); }
    if (!g_remoteCars) {
        void *driver = nullptr, *me = nullptr;
        SafeRead(v + kVehDriver, driver);
        SafeRead(reinterpret_cast<const void*>(kLocalPed), me);
        if (driver != me) { *reinterpret_cast<float*>(v + kVehDirtLevel) = before; return; }
    }
    if (after > before && g_rate != 1.0f) {
        float scaled = before + (after - before) * g_rate;
        scaled = scaled < 0.0f ? 0.0f : (scaled > 15.0f ? 15.0f : scaled);
        *reinterpret_cast<float*>(v + kVehDirtLevel) = scaled;
    }
}

// Driving buildup: a car with a driver gets dirtier by the distance it covers, whatever surface it is on.
// Runs from the Render hook, which every visible car passes once a frame; the per-car timestamp keeps a second
// Render call in the same millisecond from counting twice.
struct DriveSlot { uintptr_t veh; uint32_t lastMs; };
DriveSlot g_slots[32];

DriveSlot& SlotFor(uintptr_t veh) {
    DriveSlot* oldest = &g_slots[0];
    for (auto& s : g_slots) {
        if (s.veh == veh) return s;
        if (s.lastMs < oldest->lastMs) oldest = &s;
    }
    *oldest = DriveSlot{ veh, 0 };
    return *oldest;
}

void Accumulate(uint8_t* v) {
    const uint32_t now = CTimer::m_snTimeInMilliseconds;
    DriveSlot& slot = SlotFor(reinterpret_cast<uintptr_t>(v));
    if (slot.lastMs == now) return;
    slot.lastMs = now;

    void* driver = nullptr;
    if (!SafeRead(v + kVehDriver, driver) || !driver) return;           // parked / empty: no dirt
    if (!g_remoteCars) {
        void* me = nullptr;
        if (!SafeRead(reinterpret_cast<const void*>(kLocalPed), me) || driver != me) return;
    }
    float speed[3] = {};
    float level = 0.0f;
    if (!SafeCopy(v + kEntMoveSpeed, speed, sizeof speed) || !SafeRead(v + kVehDirtLevel, level)) return;
    const float gain = DriveGain(FrameMetres(speed[0], speed[1], speed[2], CTimer::ms_fTimeStep), g_metresPerLevel, g_rate);
    if (gain <= 0.0f) return;
    const float after = ClampLevel(level + gain);
    if (after == level) return;
    *reinterpret_cast<float*>(v + kVehDirtLevel) = after;

    static int s_logged = 0;
    if (s_logged < 8 && static_cast<int>(after) != static_cast<int>(level)) {
        ++s_logged;
        Logf("dirt: driving buildup, a car went from level %.2f to %.2f", level, after);
    }
}

void __fastcall HookRender(void* veh, void*) {
    if (!g_grimeChecked) { g_grimeChecked = true; FixGrime(); }
    if (g_drive) Accumulate(static_cast<uint8_t*>(veh));

    uint16_t model = 0; float dirt = 0.0f;
    const auto* v = static_cast<const uint8_t*>(veh);
    static int s_logged = 0;
    if (s_logged < 3 && SafeRead(v + kVehModelIndex, model) && SafeRead(v + kVehDirtLevel, dirt)) {
        ++s_logged;
        Logf("dirt: Render hook running, model %u dirt level %.2f", (unsigned)model, dirt);
    }
    // Per-car dirt level through SetDirtTextures once it is hooked (SilentPatch's, or our own port: it starts with a jmp); stock Render does its own.
    uint8_t first = 0;
    if (SafeRead(reinterpret_cast<const void*>(kFnSetDirtTextures), first) && first == 0xE9
        && SafeRead(v + kVehModelIndex, model) && SafeRead(v + kVehDirtLevel, dirt) && model < kMaxModels) {
        void* mi = nullptr;
        if (SafeRead(reinterpret_cast<const void*>(kModelInfoPtrs + model * 4), mi) && mi)
            reinterpret_cast<SetDirtTextures_t>(kFnSetDirtTextures)(mi, static_cast<int>(dirt) & 0xF);
    }
    g_render.unsafe_thiscall<void>(veh);
}

}  // namespace

void ConfigureRemap(bool on) { g_remapFix = on; }

void ConfigureDrive(bool on, float metresPerLevel) {
    g_drive = on;
    g_metresPerLevel = metresPerLevel;
}

void Configure(float rate, bool remoteCars) {
    g_rate = rate < 0.0f ? 0.0f : (rate > 10.0f ? 10.0f : rate);
    g_remoteCars = remoteCars;
}

// Returns true when finished (hooked, or definitively skipped). Returns false while SilentPatch has not
// patched SetDirtTextures yet, so the caller can retry for a few seconds instead of giving up at once.
bool Install(void (*log)(const char* line)) {
    static bool s_mdDone = false, s_rDone = false;
    static int s_tries = 0;
    ++s_tries;
    g_log = log;

    if (!s_mdDone) {
        s_mdDone = true;
        uint8_t mh[sizeof kMakeDirtyHead] = {};
        if (SafeCopy(reinterpret_cast<const void*>(kFnMakeDirty), mh, sizeof mh) && std::memcmp(mh, kMakeDirtyHead, sizeof mh) == 0) {
            g_makeDirty = safetyhook::create_inline(reinterpret_cast<void*>(kFnMakeDirty), reinterpret_cast<void*>(&HookMakeDirty));
            Logf("dirt: MakeDirty hook %s (rate %.2f, remote cars %d)", static_cast<bool>(g_makeDirty) ? "ok" : "FAILED", g_rate, (int)g_remoteCars);
        } else {
            Logf("dirt: CVehicle::MakeDirty is not the 1.0 US code -- dirt stays stock");
        }
    }
    if (s_rDone) return true;
    InstallRemap();

    uint8_t head[sizeof kRenderHead] = {};
    if (!SafeCopy(reinterpret_cast<const void*>(kFnRender), head, sizeof head) || std::memcmp(head, kRenderHead, sizeof head) != 0) {
        Logf("dirt: CVehicle::Render is not the 1.0 US code -- skipped");
        s_rDone = true;
        return true;
    }
    g_render = safetyhook::create_inline(reinterpret_cast<void*>(kFnRender), reinterpret_cast<void*>(&HookRender));
    Logf("dirt: Render hook %s (after %d tries), driving buildup %s (%.0f m per level, rate %.2f)", static_cast<bool>(g_render) ? "ok" : "FAILED", s_tries,
         g_drive ? "on" : "off", g_metresPerLevel, g_rate);
    s_rDone = true;
    return true;
}

}  // namespace dirt
