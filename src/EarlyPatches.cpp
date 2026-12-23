#include "EarlyPatches.h"

#include <windows.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "spike_abi.h"
#include "gta_min.h"

namespace earlypatches {
namespace {

void (*g_sink)(const char* line) = nullptr;

void Logf(const char* fmt, ...) {
    if (!g_sink) return;
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_sink(line);
}

constexpr uintptr_t kColCacheAllocBytes = 0x416261;
constexpr uintptr_t kColCacheLoopBytes  = 0x41629C;
constexpr uintptr_t kColCacheLinks      = 0x96595C;
constexpr uint32_t  kColCacheModels     = 400;

void GrowColPlaneCache() {
    uint32_t alloc = 0, loop = 0, links = 1;
    if (!SafeRead(reinterpret_cast<const void*>(kColCacheAllocBytes), alloc) || !SafeRead(reinterpret_cast<const void*>(kColCacheLoopBytes), loop)
        || !SafeRead(reinterpret_cast<const void*>(kColCacheLinks), links) || alloc != 0x258 || loop != 0x258 || links != 0) {
        Logf("col cache: not the 1.0 US CCollision::Init or already built (%08X %08X links %08X) -- left at 50", alloc, loop, links);
        return;
    }
    const uint32_t bytes = kColCacheModels * 12;
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(kColCacheAllocBytes), kColCacheLoopBytes + 4 - kColCacheAllocBytes, PAGE_EXECUTE_READWRITE, &old)) {
        Logf("col cache: VirtualProtect failed (%lu) -- left at 50", GetLastError());
        return;
    }
    std::memcpy(reinterpret_cast<void*>(kColCacheAllocBytes), &bytes, 4);
    std::memcpy(reinterpret_cast<void*>(kColCacheLoopBytes), &bytes, 4);
    VirtualProtect(reinterpret_cast<void*>(kColCacheAllocBytes), kColCacheLoopBytes + 4 - kColCacheAllocBytes, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(kColCacheAllocBytes), kColCacheLoopBytes + 4 - kColCacheAllocBytes);
    Logf("col cache: collision planes kept for %u col models (SA: 50)", kColCacheModels);
}

constexpr uintptr_t kColTriRefs[6] = { 0x418BFE, 0x418C67, 0x418E77, 0x419493, 0x4194DF, 0x419875 };
constexpr uintptr_t kColTriCaps[2] = { 0x418C04, 0x418C6E };
constexpr uint32_t  kColTriStock    = 0x9666E0;
constexpr uint32_t  kColTriStockCap = 0x257;
constexpr uint32_t  kColTriCap      = 8191;
int g_colTris[16384];

bool PutU32(uintptr_t at, uint32_t v) {
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(at), 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(reinterpret_cast<void*>(at), &v, 4);
    VirtualProtect(reinterpret_cast<void*>(at), 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), 4);
    return true;
}

void GrowColTriangles() {
    for (const uintptr_t at : kColTriRefs) {
        uint32_t v = 0;
        if (!SafeRead(reinterpret_cast<const void*>(at), v) || v != kColTriStock) {
            Logf("col triangles: %08X holds %08X, not the 1.0 US code -- left at 600", static_cast<unsigned>(at), v);
            return;
        }
    }
    for (const uintptr_t at : kColTriCaps) {
        uint32_t v = 0;
        if (!SafeRead(reinterpret_cast<const void*>(at), v) || v != kColTriStockCap) {
            Logf("col triangles: the cap at %08X is %u, not 599 -- left alone", static_cast<unsigned>(at), v);
            return;
        }
    }
    const uint32_t mine = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(g_colTris));
    bool ok = true;
    for (const uintptr_t at : kColTriRefs) ok = ok && PutU32(at, mine);
    if (!ok) {
        for (const uintptr_t at : kColTriRefs) PutU32(at, kColTriStock);
        Logf("col triangles: VirtualProtect failed (%lu) -- left at 600", GetLastError());
        return;
    }
    for (const uintptr_t at : kColTriCaps) PutU32(at, kColTriCap);
    Logf("col triangles: %u per model and check (SA: 599)", kColTriCap);
}

constexpr uintptr_t kRwInstAllocPush = 0x5B8E54;
constexpr uintptr_t kRwInstLoopMov   = 0x5B8EAF;
constexpr uintptr_t kRwInstLinks     = 0x965520;
constexpr uint32_t  kRwInstEntities  = 16000;

void GrowRwObjectList() {
    uint8_t opA = 0, opB = 0;
    uint32_t a = 0, b = 0, links = 1;
    if (!SafeRead(reinterpret_cast<const void*>(kRwInstAllocPush), opA) || !SafeRead(reinterpret_cast<const void*>(kRwInstAllocPush + 1), a)
        || !SafeRead(reinterpret_cast<const void*>(kRwInstLoopMov), opB) || !SafeRead(reinterpret_cast<const void*>(kRwInstLoopMov + 1), b)
        || !SafeRead(reinterpret_cast<const void*>(kRwInstLinks), links) || opA != 0x68 || opB != 0xB9 || a != b || a % 12 || links != 0) {
        Logf("rw objects: not the 1.0 US CStreaming::Init2 or already built (%02X %08X %02X %08X links %08X) -- left alone", opA, a, opB, b, links);
        return;
    }
    const uint32_t bytes = kRwInstEntities * 12;
    if (a >= bytes) {
        Logf("rw objects: %u entities (raised by another mod already)", a / 12);
        return;
    }
    const uintptr_t sites[2] = { kRwInstAllocPush + 1, kRwInstLoopMov + 1 };
    for (uintptr_t at : sites) {
        DWORD old = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(at), 4, PAGE_EXECUTE_READWRITE, &old)) {
            Logf("rw objects: VirtualProtect failed (%lu) -- left at %u", GetLastError(), a / 12);
            return;
        }
        std::memcpy(reinterpret_cast<void*>(at), &bytes, 4);
        VirtualProtect(reinterpret_cast<void*>(at), 4, old, &old);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), 4);
    }
    Logf("rw objects: %u -> %u entities may hold an RW object (SA evicts the oldest when full)", a / 12, kRwInstEntities);
}

constexpr uintptr_t kFnPoolsInitialise     = 0x550F10;
constexpr uintptr_t kPoolPtrNodeSinglePush = 0x550F45;
constexpr uintptr_t kPoolBuildingPush      = 0x55105E;
constexpr uintptr_t kBuildingPoolPtr       = 0xB74498;
constexpr uint32_t  kMapBuildings          = 80000;
constexpr uint32_t  kMapPtrNodes           = 400000;
SafetyHookInline& PoolsInitHook() {
    static SafetyHookInline h;
    return h;
}

void RaiseMapPools() {
    struct Site { uintptr_t at; uint32_t want; const char* what; };
    const Site sites[] = { { kPoolBuildingPush, kMapBuildings, "buildings" }, { kPoolPtrNodeSinglePush, kMapPtrNodes, "sector nodes" } };
    for (const Site& s : sites) {
        uint8_t op = 0;
        uint32_t imm = 0;
        if (!SafeRead(reinterpret_cast<const void*>(s.at), op) || !SafeRead(reinterpret_cast<const void*>(s.at + 1), imm) || op != 0x68) {
            Logf("pools: %s -- not a push here (a limit adjuster replaced it?): left alone", s.what);
            continue;
        }
        if (imm >= s.want) {
            Logf("pools: %s %u (raised by another mod already)", s.what, imm);
            continue;
        }
        DWORD old = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(s.at + 1), 4, PAGE_EXECUTE_READWRITE, &old)) continue;
        std::memcpy(reinterpret_cast<void*>(s.at + 1), &s.want, 4);
        VirtualProtect(reinterpret_cast<void*>(s.at + 1), 4, old, &old);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(s.at + 1), 4);
        Logf("pools: %s %u -> %u (room for the map package)", s.what, imm, s.want);
    }
}

__declspec(noinline) void RaiseMapPoolsSafe() {
    __try { RaiseMapPools(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

#ifdef SPIKE_TEST_CRASHGUARDS
void TestInitCrash() {
    char p[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, p, MAX_PATH);
    while (n && p[n - 1] != '\\') n--;
    strcpy_s(p + n, MAX_PATH - n, "SOLS.testinitcrash");
    if (!DeleteFileA(p)) return;
    Logf("TEST: a crash in CPools::Initialise, now");
    volatile int* volatile nowhere = nullptr;
    *nowhere = 1;
}
#else
void TestInitCrash() {}
#endif

void __cdecl HookPoolsInitialise() {
    RaiseMapPoolsSafe();
    TestInitCrash();
    PoolsInitHook().ccall<void>();
}

constexpr uintptr_t kPoolsInitCall = 0x5BF85B;

uintptr_t g_poolsInitNext = kFnPoolsInitialise;

void __cdecl CallPoolsInitialise() {
    RaiseMapPoolsSafe();
    TestInitCrash();
    reinterpret_cast<void(__cdecl*)()>(g_poolsInitNext)();
}

bool Executable(uintptr_t a) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<const void*>(a), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return false;
    return (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

bool RedirectPoolsCall() {
    const uint8_t* at = reinterpret_cast<const uint8_t*>(kPoolsInitCall);
    if (at[0] != 0xE8) return false;
    const uintptr_t next = kPoolsInitCall + 5 + *reinterpret_cast<const int32_t*>(at + 1);
    if (next == reinterpret_cast<uintptr_t>(&CallPoolsInitialise)) return true;
    if (!Executable(next)) return false;
    g_poolsInitNext = next;
    if (next != kFnPoolsInitialise) Logf("pools: CPools::Initialise's call goes to %p (another mod) -- chained", reinterpret_cast<void*>(next));
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&CallPoolsInitialise) - (kPoolsInitCall + 5));
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(kPoolsInitCall + 1), 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(reinterpret_cast<void*>(kPoolsInitCall + 1), &rel, 4);
    VirtualProtect(reinterpret_cast<void*>(kPoolsInitCall + 1), 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(kPoolsInitCall + 1), 4);
    return true;
}

void GrowMapPools() {
    void* built = nullptr;
    if (!SafeRead(reinterpret_cast<const void*>(kBuildingPoolPtr), built) || built) {
        Logf("pools: the game's pools already exist -- left as they are");
        return;
    }
    static const uint8_t kExpect[7] = { 0x6A, 0xFF, 0x68, 0x0B, 0xCC, 0x83, 0x00 };
    if (std::memcmp(reinterpret_cast<const void*>(kFnPoolsInitialise), kExpect, sizeof kExpect) != 0) {
        if (RedirectPoolsCall()) {
            Logf("pools: CPools::Initialise @ %p is hooked by another mod (a limit adjuster?) -- sizes raised from its caller instead", (void*)kFnPoolsInitialise);
            return;
        }
        Logf("pools: CPools::Initialise @ %p is not the 1.0 US code and its caller is not a call (%02X) -- left alone", (void*)kFnPoolsInitialise,
             *reinterpret_cast<const uint8_t*>(kPoolsInitCall));
        return;
    }
    PoolsInitHook() = safetyhook::create_inline(reinterpret_cast<void*>(kFnPoolsInitialise), reinterpret_cast<void*>(&HookPoolsInitialise));
    Logf("pools: hook CPools::Initialise @ %p -> %s", (void*)kFnPoolsInitialise, static_cast<bool>(PoolsInitHook()) ? "ok" : "FAILED");
}

constexpr uintptr_t kSelDevReadSavedVm = 0x7462A1;
constexpr uintptr_t kSelDevDefaultW    = 0x746362;
constexpr uintptr_t kSelDevDefaultH    = 0x746367;
constexpr uintptr_t kDisplayVideoMode  = 0xBA6820;
constexpr uintptr_t kFnRwNumVideoModes = 0x7F2CC0;

SafetyHookMid& SavedVmHook() { static SafetyHookMid h; return h; }

void OnReadSavedVm(safetyhook::Context&) {
    int& saved = *reinterpret_cast<int*>(kDisplayVideoMode);
    const int n = reinterpret_cast<int(__cdecl*)()>(kFnRwNumVideoModes)();
    if (saved < 0 || saved >= n) {
        Logf("video mode: the saved mode %d is not on this display (%d modes) -- using the default", saved, n);
        saved = 0;
    }
}

void FixVideoModeChoice() {
    static const uint8_t kSaved[6] = { 0x8B, 0x0D, 0x20, 0x68, 0xBA, 0x00 };
    if (std::memcmp(reinterpret_cast<const void*>(kSelDevReadSavedVm), kSaved, sizeof kSaved) == 0) {
        SavedVmHook() = safetyhook::create_mid(reinterpret_cast<void*>(kSelDevReadSavedVm), &OnReadSavedVm);
        Logf("video mode: saved-mode check %s", static_cast<bool>(SavedVmHook()) ? "ok" : "FAILED");
    } else {
        Logf("video mode: psSelectDevice's saved-mode read is not the 1.0 US code -- left alone");
    }
    uint8_t opW = 0, opH = 0;
    uint32_t w = 0, h = 0;
    DEVMODEW dm{};
    dm.dmSize = sizeof dm;
    if (!SafeRead(reinterpret_cast<const void*>(kSelDevDefaultW), opW) || !SafeRead(reinterpret_cast<const void*>(kSelDevDefaultW + 1), w)
        || !SafeRead(reinterpret_cast<const void*>(kSelDevDefaultH), opH) || !SafeRead(reinterpret_cast<const void*>(kSelDevDefaultH + 1), h)
        || opW != 0xBD || opH != 0xBB) {
        Logf("video mode: the default search is not the 1.0 US code -- left alone");
        return;
    }
    if (w != 800 || h != 600) {
        Logf("video mode: default %ux%u (set by another mod) -- left alone", w, h);
        return;
    }
    if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) || dm.dmPelsWidth < 640 || dm.dmPelsHeight < 480) {
        Logf("video mode: no desktop resolution -- default left at 800x600");
        return;
    }
    bool listed = false;
    DEVMODEW m{};
    m.dmSize = sizeof m;
    for (DWORD i = 0; !listed && EnumDisplaySettingsW(nullptr, i, &m); i++)
        listed = m.dmPelsWidth == dm.dmPelsWidth && m.dmPelsHeight == dm.dmPelsHeight && m.dmBitsPerPel == 32;
    if (!listed) {
        Logf("video mode: the desktop's %lux%lu is not a 32-bit display mode -- default left at 800x600", dm.dmPelsWidth, dm.dmPelsHeight);
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(kSelDevDefaultW), kSelDevDefaultH + 5 - kSelDevDefaultW, PAGE_EXECUTE_READWRITE, &old)) return;
    const uint32_t dw = dm.dmPelsWidth, dh = dm.dmPelsHeight;
    std::memcpy(reinterpret_cast<void*>(kSelDevDefaultW + 1), &dw, 4);
    std::memcpy(reinterpret_cast<void*>(kSelDevDefaultH + 1), &dh, 4);
    VirtualProtect(reinterpret_cast<void*>(kSelDevDefaultW), kSelDevDefaultH + 5 - kSelDevDefaultW, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(kSelDevDefaultW), kSelDevDefaultH + 5 - kSelDevDefaultW);
    Logf("video mode: default %ux%u (the desktop's) instead of 800x600", dw, dh);
}

constexpr uintptr_t kTextLoadLang = 0x6A01C8;
constexpr uintptr_t kMenuLanguage = 0xBA67CC;
constexpr uintptr_t kFileMgrDir   = 0xB71A60;
const char* const kGxtNames[5] = { "AMERICAN.GXT", "FRENCH.GXT", "GERMAN.GXT", "ITALIAN.GXT", "SPANISH.GXT" };

SafetyHookMid& TextLoadHook() { static SafetyHookMid h; return h; }

bool GxtThere(const char* dir, const char* name, char* path, size_t cap) {
    const size_t n = std::strlen(dir);
    _snprintf_s(path, cap, _TRUNCATE, "%s%s%s", dir, n && (dir[n - 1] == '\\' || dir[n - 1] == '/') ? "" : "\\", name);
    const DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

void OnTextLoad(safetyhook::Context&) {
    signed char& lang = *reinterpret_cast<signed char*>(kMenuLanguage);
    char dir[260] = {};
    std::memcpy(dir, reinterpret_cast<const void*>(kFileMgrDir), sizeof dir - 1);
    char path[MAX_PATH];
    if (lang >= 0 && lang <= 4 && GxtThere(dir, kGxtNames[lang], path, sizeof path)) return;
    const int was = lang;
    if (GxtThere(dir, kGxtNames[0], path, sizeof path)) {
        lang = 0;
        Logf("text: language %d has no GXT in '%s' -- American instead", was, dir);
        return;
    }
    char cwd[MAX_PATH] = {};
    GetCurrentDirectoryA(MAX_PATH, cwd);
    Logf("text: no %s in '%s' (language %d, working folder '%s', error %lu) -- the game can't start", kGxtNames[0], dir, was, cwd, GetLastError());
    char msg[700];
    _snprintf_s(msg, sizeof msg, _TRUNCATE,
        "GTA San Andreas can't find its text file:\n%s\n\nThe game folder is missing files or the game was started from the wrong folder (working folder: %s).\n\nReinstall GTA or start it from its own folder.",
        path, cwd);
    MessageBoxA(nullptr, msg, "SOLS", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    TerminateProcess(GetCurrentProcess(), 1);
}

void GuardTextLoad() {
    static const uint8_t kLangRead[7] = { 0x0F, 0xBE, 0x05, 0xCC, 0x67, 0xBA, 0x00 };
    if (std::memcmp(reinterpret_cast<const void*>(kTextLoadLang), kLangRead, sizeof kLangRead) != 0) {
        Logf("text: CText::Load's language read is not the 1.0 US code -- left alone");
        return;
    }
    TextLoadHook() = safetyhook::create_mid(reinterpret_cast<void*>(kTextLoadLang), &OnTextLoad);
    Logf("text: GXT check %s", static_cast<bool>(TextLoadHook()) ? "ok" : "FAILED");
}

constexpr uintptr_t kClothesTxdFind = 0x5A610A;

SafetyHookMid& ClothesTxdHook() { static SafetyHookMid h; return h; }

void OnClothesTxd(safetyhook::Context& c) {
    if (c.esi) return;
    static RwTexDictionary* s_empty = nullptr;
    if (!s_empty) s_empty = RwTexDictionaryCreate();
    static int s_told = 0;
    if (s_told++ < 3) Logf("clothes: txd slot %u has no textures loaded (a broken player.img?) -- drawn without them", static_cast<unsigned>(*reinterpret_cast<const uint32_t*>(c.esp + 0x18)));
    c.esi = reinterpret_cast<uintptr_t>(s_empty);
}

void GuardClothesTxd() {
    static const uint8_t kAt[10] = { 0xA1, 0x5C, 0x0A, 0x8D, 0x00, 0x50, 0x56, 0xE8, 0xDA, 0xD8 };
    if (std::memcmp(reinterpret_cast<const void*>(kClothesTxdFind), kAt, sizeof kAt) != 0) {
        Logf("clothes: the texture lookup is not the 1.0 US code -- left alone");
        return;
    }
    ClothesTxdHook() = safetyhook::create_mid(reinterpret_cast<void*>(kClothesTxdFind), &OnClothesTxd);
    Logf("clothes: missing-txd check %s", static_cast<bool>(ClothesTxdHook()) ? "ok" : "FAILED");
}

#ifdef SPIKE_TEST_CRASHGUARDS
bool Forced() {
    static DWORD s_check = 0, s_until = 0;
    const DWORD now = GetTickCount();
    if (now - s_check > 1000) {
        s_check = now;
        char p[MAX_PATH];
        DWORD n = GetModuleFileNameA(nullptr, p, MAX_PATH);
        while (n && p[n - 1] != '\\') n--;
        strcpy_s(p + n, MAX_PATH - n, "SOLS.testlists");
        if (DeleteFileA(p)) { s_until = now + 3000; Logf("TEST: a null pushed onto each render list for 3 s"); }
    }
    return s_until && now < s_until;
}
#else
constexpr bool Forced() { return false; }
#endif

struct RenderList { uintptr_t at, listOperand, countOperand, stock; int cap; const char* name; };
const RenderList kRenderLists[] = {
    { 0x553910, 0x553923, 0x55392D, 0xB748F8, 1000, "LOD" },
    { 0x553936, 0x553944, 0x55394E, 0xB75898, 1000, "visible" },
    { 0x553957, 0x553965, 0x55396F, 0xB74830, 50, "super-LOD" },
    { 0x553978, 0x553986, 0x553990, 0xB745D8, 150, "invisible" },
};
constexpr int kRenderListCount = sizeof kRenderLists / sizeof kRenderLists[0];

SafetyHookMid& RenderListHook(int i) { static SafetyHookMid h[kRenderListCount]; return h[i]; }

void CompactRenderList(const RenderList& r) {
    static const uint8_t kLoad[3] = { 0x8B, 0x0C, 0xB5 };
    if (std::memcmp(reinterpret_cast<const void*>(r.listOperand - 3), kLoad, sizeof kLoad) != 0
        || *reinterpret_cast<const uint8_t*>(r.countOperand - 1) != 0xA1) return;
    auto** list = *reinterpret_cast<void** const*>(r.listOperand);
    int& count = **reinterpret_cast<int* const*>(r.countOperand);
    const bool stock = reinterpret_cast<uintptr_t>(list) == r.stock;
    if (Forced() && stock && count >= 0 && count < r.cap) list[count++] = nullptr;
    const int was = count;
    const int n = was < 0 ? 0 : stock && was > r.cap ? r.cap : was;
    int w = 0;
    for (int i = 0; i < n; i++) if (list[i]) list[w++] = list[i];
    if (w == was) return;
    count = w;
    static int s_told = 0;
    if (s_told++ < 5) Logf("renderer: %s list held %d entries, %d of them null -- dropped before PreRender", r.name, was, n - w);
}

template <int I> void OnRenderList(safetyhook::Context&) { CompactRenderList(kRenderLists[I]); }
void (*const kOnRenderList[kRenderListCount])(safetyhook::Context&) = { &OnRenderList<0>, &OnRenderList<1>, &OnRenderList<2>, &OnRenderList<3> };

void GuardRenderLists() {
    for (int i = 0; i < kRenderListCount; i++) {
        const RenderList& r = kRenderLists[i];
        const uint8_t* at = reinterpret_cast<const uint8_t*>(r.at);
        if (at[0] != 0xA1 || *reinterpret_cast<const uint32_t*>(at + 1) != *reinterpret_cast<const uint32_t*>(r.countOperand)) {
            Logf("renderer: PreRender's %s loop is not the 1.0 US code -- left alone", r.name);
            continue;
        }
        RenderListHook(i) = safetyhook::create_mid(reinterpret_cast<void*>(r.at), kOnRenderList[i]);
        Logf("renderer: %s list check %s", r.name, static_cast<bool>(RenderListHook(i)) ? "ok" : "FAILED");
    }
}

constexpr uintptr_t kMovieStateRead = 0x7480D6, kMovieNone = 0x74817E, kMediaControl = 0xC920D8;

SafetyHookMid& MovieHook() { static SafetyHookMid h; return h; }

void OnMovieState(safetyhook::Context& ctx) {
    if (*reinterpret_cast<void* const*>(kMediaControl)) return;
    ctx.eip = kMovieNone;
    static int s_told = 0;
    if (s_told++ < 1) Logf("window: no intro movie player (an intro skipper?) -- its state is not read");
}

void GuardMovieState() {
    static const uint8_t kAt[7] = { 0xA1, 0xD8, 0x20, 0xC9, 0x00, 0x8B, 0x08 };
    static const uint8_t kSecond[7] = { 0xA1, 0xD8, 0x20, 0xC9, 0x00, 0x85, 0xC0 };
    if (std::memcmp(reinterpret_cast<const void*>(kMovieStateRead), kAt, sizeof kAt) != 0
        || std::memcmp(reinterpret_cast<const void*>(0x7480F7), kSecond, sizeof kSecond) != 0) {
        Logf("window: the movie state check is not the 1.0 US code -- left alone");
        return;
    }
    MovieHook() = safetyhook::create_mid(reinterpret_cast<void*>(kMovieStateRead), &OnMovieState);
    Logf("window: intro movie check %s", static_cast<bool>(MovieHook()) ? "ok" : "FAILED");
}

constexpr uintptr_t kMainWndProc = 0x747EB0, kWndProcMsgCmp = 0x747EBE;

SafetyHookMid& WndProcHook() { static SafetyHookMid h; return h; }

void OnWndProc(safetyhook::Context& ctx) {
    const UINT msg = static_cast<UINT>(ctx.esi);
    const WPARAM wp = *reinterpret_cast<const WPARAM*>(ctx.esp + 0x54);
    const char* what = nullptr;
    switch (msg) {
    case WM_CLOSE:           what = "WM_CLOSE (the window was asked to close: Alt+F4, its X, the taskbar or Task Manager)"; break;
    case WM_SYSCOMMAND:      if ((wp & 0xFFF0) == SC_CLOSE) what = "SC_CLOSE (Alt+F4 or the window menu)"; break;
    case WM_QUERYENDSESSION: what = "Windows asks to end the session (shut down, restart or sign out)"; break;
    case WM_ENDSESSION:      if (wp) what = "Windows is ending the session (shut down, restart or sign out)"; break;
    case WM_DESTROY:         what = "WM_DESTROY (the game window is going away)"; break;
    default: return;
    }
    if (!what) return;
    static LONG s_told = 0;
    if (InterlockedIncrement(&s_told) > 8) return;
    const HWND w = *reinterpret_cast<const HWND*>(ctx.esp + 0x4C);
    Logf("exit: %s -- the game %s%s", what, GetForegroundWindow() == w ? "in front" : "not in front", IsIconic(w) ? ", minimised" : "");
}

void NoteCloseRequests() {
    static const uint8_t kBody[15] = { 0x8B, 0x6C, 0x24, 0x54, 0x56, 0x8B, 0x74, 0x24, 0x50, 0x81, 0xFE, 0x13, 0x01, 0x00, 0x00 };
    static const uint8_t kEntry[5] = { 0x83, 0xEC, 0x3C, 0x53, 0x55 };
    if (std::memcmp(reinterpret_cast<const void*>(kMainWndProc + 5), kBody, sizeof kBody) != 0) {
        Logf("window: the window procedure is not the 1.0 US code (another mod changed it) -- close requests not logged");
        return;
    }
    if (std::memcmp(reinterpret_cast<const void*>(kMainWndProc), kEntry, sizeof kEntry) != 0)
        Logf("window: another mod hooks the window procedure's entry (an overlay?) -- ours goes further in");
    WndProcHook() = safetyhook::create_mid(reinterpret_cast<void*>(kWndProcMsgCmp), &OnWndProc);
    Logf("window: close requests logged %s", static_cast<bool>(WndProcHook()) ? "ok" : "FAILED");
}

void UnprotectGameCode() {
    auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    int done = 0;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        const DWORD c = sec[i].Characteristics;
        if (!(c & IMAGE_SCN_MEM_EXECUTE) || (c & IMAGE_SCN_MEM_WRITE)) continue;
        DWORD old = 0;
        if (VirtualProtect(base + sec[i].VirtualAddress, sec[i].Misc.VirtualSize, PAGE_EXECUTE_READWRITE, &old)) done++;
    }
    Logf("code: %d read-only code section(s) of the game made writable (as the old ASI loader did)", done);
}

}

void Run(void (*log)(const char* line)) {
    g_sink = log;
    GrowColPlaneCache();
    // GrowColTriangles();  // OFF: conflicts with ModernCore MathSse2, which writes hit triangles to the stock list 0x9666E0 (ped falls through ground)
    GrowMapPools();
    GrowRwObjectList();
    FixVideoModeChoice();
    GuardTextLoad();
    GuardClothesTxd();
    GuardRenderLists();
    GuardMovieState();
    NoteCloseRequests();
    UnprotectGameCode();
}

}
