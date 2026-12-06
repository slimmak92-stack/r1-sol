#include "ClientFixes.h"

#include <windows.h>
#include <d3d9.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "SampChunkCore.h"
#include "spike_abi.h"

namespace clientfixes {
namespace {

constexpr uintptr_t kFnIsEntityOccluded = 0x71FAE0;
const uint8_t kOccludedHead[6] = { 0x81, 0xEC, 0xAC, 0x00, 0x00, 0x00 };
constexpr size_t kTypeAt = 0x36;
constexpr uint8_t kTypePed = 3;

constexpr uintptr_t kClassDialogShow = 0x5F95;
constexpr size_t kAfterShow = 8, kVisibleAt = 0x13;
const uint8_t kShowCode[14] = { 0x8D, 0x4C, 0x24, 0x0C, 0xC6, 0x40, 0x13, 0x01, 0x8B, 0x15, 0x1C, 0x7C, 0xC9, 0x00 };

SafetyHookInline g_occludedHook{};
SafetyHookMid    g_dialogHook{};

bool g_pedOcclusion = true, g_hideClassButtons = false;

bool __fastcall HookIsEntityOccluded(void* e, void*) {
    if ((reinterpret_cast<const uint8_t*>(e)[kTypeAt] & 7) == kTypePed) return false;
    return g_occludedHook.original<bool(__thiscall*)(void*)>()(e);
}

void OnClassDialogShown(safetyhook::Context& ctx) {
    if (ctx.eax) reinterpret_cast<uint8_t*>(ctx.eax)[kVisibleAt] = 0;
}

void (*g_log)(const char* line) = nullptr;

void Note(volatile LONG& count, const char* what) {
    const LONG n = InterlockedIncrement(&count);
    if (!g_log || (n > 3 && (n & (n - 1)) != 0)) return;
    char line[200];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "clientfixes: %s (%ld so far)", what, n);
    g_log(line);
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
        strcpy_s(p + n, MAX_PATH - n, "SOLS.testguards");
        if (DeleteFileA(p)) { s_until = now + 3000; if (g_log) g_log("TEST: road sign + footstep guards forced for 3 s"); }
    }
    return s_until && now < s_until;
}
#else
constexpr bool Forced() { return false; }
#endif

constexpr uintptr_t kRoadsignMade = 0x53388C;
constexpr uintptr_t kRoadsignExit = 0x53395A;
constexpr uintptr_t kRoadsignNext = 0x533B9C;
constexpr uintptr_t kFnRoadsignRender = 0x6FF350;
const uint8_t kRoadsignMadeCode[5] = { 0x8B, 0xD8, 0x8B, 0x7B, 0x04 };
const uint8_t kRoadsignExitCode[14] = { 0x8B, 0x7C, 0x24, 0x3C, 0x89, 0x5E, 0x2C, 0x8B, 0x5C, 0x24, 0x40, 0x83, 0xC4, 0x20 };
const uint8_t kRoadsignRenderHead[11] = { 0x8B, 0x4C, 0x24, 0x08, 0xD9, 0x01, 0x56, 0x8B, 0x74, 0x24, 0x08 };
SafetyHookMid    g_roadsignMade{};
SafetyHookInline g_roadsignRender{};
volatile LONG    g_roadsignSkips = 0;

__declspec(naked) void RoadsignLeftOut() {
    __asm {
        mov dword ptr [esi + 0x2C], 0
        mov edi, dword ptr [esp + 0x40]
        mov ebx, dword ptr [esp + 0x44]
        add esp, 0x24
        push 0x533B9C                ; kRoadsignNext
        ret
    }
}

void OnRoadsignMade(safetyhook::Context& ctx) {
    if (ctx.eax && !Forced()) return;
    ctx.eip = reinterpret_cast<uintptr_t>(&RoadsignLeftOut);
    Note(g_roadsignSkips, "a road sign could not be built -- left out (SA faults at 0x53388E)");
}

void* __cdecl HookRoadsignRender(void* atomic, const void* pos) {
    if (!atomic) return nullptr;
    return g_roadsignRender.original<void*(__cdecl*)(void*, const void*)>()(atomic, pos);
}

constexpr uintptr_t kFnPlayFootSteps = 0x5E57F0, kFnClumpFirstAnim = 0x4D15E0;
const uint8_t kFootStepsHead[7] = { 0x6A, 0xFF, 0x68, 0x78, 0xD9, 0x83, 0x00 };
SafetyHookInline g_footSteps{};
volatile LONG    g_footStepSkips = 0;

void __fastcall HookPlayFootSteps(void* ped, void*) {
    void* clump = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(ped) + 0x18);
    if (!clump || !reinterpret_cast<void* (__cdecl*)(void*)>(kFnClumpFirstAnim)(clump) || Forced()) {
        Note(g_footStepSkips, "a ped with no animation made no footstep (SA faults at 0x5E5815)");
        return;
    }
    g_footSteps.original<void(__thiscall*)(void*)>()(ped);
}

constexpr uintptr_t kVehicleCount = 0x609C2, kVehicleCountNext = 0x609D8;
const uint8_t kVehicleCountCode[11] = { 0x0F, 0xBF, 0x41, 0x22, 0x8A, 0x8C, 0x04, 0xD0, 0xFE, 0xFF, 0xFF };
const uint8_t kVehicleCountNextCode[7] = { 0x47, 0x81, 0xFF, 0xD0, 0x07, 0x00, 0x00 };
SafetyHookMid g_vehicleCount{};
uintptr_t     g_vehicleCountNext = 0;
volatile LONG g_vehicleCountSkips = 0;

void OnVehicleCount(safetyhook::Context& ctx) {
    const int model = *reinterpret_cast<const int16_t*>(ctx.ecx + 0x22);
    if (model >= 400 && model < 612) return;
    ctx.eip = g_vehicleCountNext;
    Note(g_vehicleCountSkips, "samp's vehicle model count skipped a car on a private model slot");
}

constexpr uint32_t kUnsetLayout = 0xFFFFFFFFu;   // "not given": never a real offset or bit

// ---- guards added from the newer SOLS.asi ClientFixes.cpp (addresses, byte signatures and logic copied from it) -----------------------
using RwBool   = int32_t;
using RwUInt32 = uint32_t;

// RenderAtomicWithAlpha: SA copies a model's material colours into a fixed stack buffer; SOLS notes it overflows above 152 materials.
// Models up to kSafeMats go straight to SA's own code. Larger ones are drawn here. Only these three values are NOT in either zip
// (they come from plugin-sdk's RpGeometry / RpMaterial / RpGeometryFlag), so they are read from chabar.ini [clientfixes] and the hook
// stays uninstalled until all three are set. Offsets 0x20 / 0x24 and 0x18 are from your Dirt.cpp (RenderWare 3.6 layout, as used there).
constexpr uintptr_t kFnRenderAtomicWithAlpha = 0x732480, kFnAtomicDefaultRender = 0x7491C0;
const uint8_t kAlphaAtomicHead[15] = { 0x81, 0xEC, 0x98, 0x00, 0x00, 0x00, 0x53, 0x55, 0x8B, 0xAC, 0x24, 0xA4, 0x00, 0x00, 0x00 };
constexpr int kAlphaMats = 1024, kSafeMats = 152;
constexpr size_t kAtomicGeometry = 0x18, kGeoMaterials = 0x20, kGeoNumMaterials = 0x24;
SafetyHookInline g_alphaAtomic{};
volatile LONG    g_alphaWide = 0;
uint32_t g_geoFlagsAt = kUnsetLayout, g_matAlphaAt = kUnsetLayout, g_modulateBit = kUnsetLayout;

void __cdecl HookRenderAtomicWithAlpha(void* atomic, int alpha) {
    uint8_t* geo = atomic ? *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(atomic) + kAtomicGeometry) : nullptr;
    uint8_t** mats = geo ? *reinterpret_cast<uint8_t***>(geo + kGeoMaterials) : nullptr;
    const int all = geo ? *reinterpret_cast<const int*>(geo + kGeoNumMaterials) : 0;
    if (!mats || all <= kSafeMats || all > 0x10000) {
        g_alphaAtomic.original<void(__cdecl*)(void*, int)>()(atomic, alpha);
        return;
    }
    Note(g_alphaWide, "a fading model with more than 152 materials drawn safely (SA's own overflows at 0x732480)");
    uint32_t& flags = *reinterpret_cast<uint32_t*>(geo + g_geoFlagsAt);
    const uint32_t savedFlags = flags;
    const int n = all < kAlphaMats ? all : kAlphaMats;
    uint8_t saved[kAlphaMats];
    flags = savedFlags | (1u << g_modulateBit);
    for (int k = 0; k < n; k++) {
        uint8_t& a = mats[k][g_matAlphaAt];
        saved[k] = a;
        if (a > alpha) a = static_cast<uint8_t>(alpha);
    }
    reinterpret_cast<void*(__cdecl*)(void*)>(kFnAtomicDefaultRender)(atomic);
    for (int k = 0; k < n; k++) mats[k][g_matAlphaAt] = saved[k];
    flags = savedFlags;
}

// samp's model file reader (samp.dll 0.3.DL): a chunk longer than the data left in its parent is cut to what is there.
constexpr uintptr_t kChunkRead = 0xBDA10, kChunkReadSet = 0xBDAD3;
const uint8_t kChunkReadHead[16] = { 0x53, 0x57, 0x8B, 0x7C, 0x24, 0x0C, 0x8B, 0x47, 0x08, 0x33, 0xDB, 0x3B, 0xC3, 0x74, 0x05, 0x38 };
const uint8_t kChunkReadSetCode[16] = { 0x8B, 0x0F, 0x8B, 0x57, 0x04, 0x03, 0xD1, 0x89, 0x46, 0x14, 0x89, 0x56, 0x0C, 0x89, 0x5E, 0x10 };
SafetyHookInline g_chunkRead{};
volatile LONG    g_chunkCuts = 0;

uint8_t* __fastcall HookChunkRead(void* self, void*, sampchunk::Stream* parent) {
    uint8_t* c = g_chunkRead.original<uint8_t*(__thiscall*)(void*, sampchunk::Stream*)>()(self, parent);
    if (c && parent && sampchunk::Cut(*parent, *reinterpret_cast<sampchunk::Stream*>(c + sampchunk::kChunkStream),
                                      *reinterpret_cast<uint32_t*>(c + sampchunk::kChunkSize)))
        Note(g_chunkCuts, "a downloaded model file shorter than its own header says is cut (samp's reader overflows at samp.dll+0xBC21D)");
    return c;
}

// samp's object text draw: its sprite is gone after a failed D3D Reset.
constexpr uintptr_t kObjectTexts = 0xA9AD0, kObjectTextsMaker = 0xA9B4B, kTextDraw = 0x70350, kTextDrawSprite = 0x704D4;
const uint8_t kObjectTextsHead[16] = { 0x83, 0xEC, 0x08, 0x53, 0x55, 0x56, 0x8B, 0xE9, 0x57, 0x8D, 0xBD, 0xDB, 0x02, 0x00, 0x00, 0x8D };
const uint8_t kObjectTextsMakerCode[2] = { 0x8B, 0x0D };
const uint8_t kTextDrawHead[16] = { 0x83, 0xEC, 0x50, 0x56, 0x8B, 0xF1, 0x8B, 0x06, 0x85, 0xC0, 0x0F, 0x84, 0x28, 0x02, 0x00, 0x00 };
const uint8_t kTextDrawSpriteCode[11] = { 0x8B, 0x46, 0x04, 0x8B, 0x08, 0x6A, 0x10, 0x50, 0xFF, 0x51, 0x20 };
SafetyHookInline g_objectTexts{};
uint8_t* const*  g_textMaker = nullptr;
volatile LONG    g_textWaits = 0;

void __fastcall HookObjectTexts(void* object, void*) {
    const uint8_t* maker = *g_textMaker;
    if (!maker || !*reinterpret_cast<void* const*>(maker + 4)) {
        Note(g_textWaits, "object text waits: samp's sprite is gone after a failed D3D Reset (samp crashes at samp.dll+0x704D7)");
        return;
    }
    g_objectTexts.original<void(__thiscall*)(void*)>()(object);
}

// RwD3D9DynamicVertexBufferCreate: a list entry whose buffer was lost in a failed create or Reset is made again instead of dereferenced.
constexpr uintptr_t kFnDynVbCreate = 0x7F5A00;
const uint8_t kDynVbCreateHead[16] = { 0xA1, 0x8C, 0x7B, 0xC9, 0x00, 0x53, 0x8B, 0x5C, 0x24, 0x08, 0x56, 0x33, 0xF6, 0x57, 0x85, 0xC0 };
constexpr uintptr_t kDynVbList = 0xC97B8C, kDynVbFreeList = 0xC97B90, kRwEngine = 0xC97B24, kD3dDevice = 0xC97C28, kD3dCaps = 0xC9BF1C;
constexpr size_t   kRwFreeListAlloc = 0x144;
constexpr RwUInt32 kDynVbAllocHint = 0x40411, kCapsHwTnL = 0x10000;
struct DynVb { RwUInt32 size; RwUInt32 used; IDirect3DVertexBuffer9* vb; void** owner; DynVb* next; };
SafetyHookInline g_dynVbCreate{};
volatile LONG    g_dynVbRemade = 0, g_dynVbFailed = 0;

RwBool __cdecl HookDynVbCreate(RwUInt32 size, void** buffer) {
    DynVb*& list = *reinterpret_cast<DynVb**>(kDynVbList);
    DynVb* e = nullptr;
    for (DynVb* d = list; d; d = d->next) {
        if (d->used) continue;
        if (d->size == size) {
            if (d->vb) { d->used = 1; *buffer = d->vb; d->owner = buffer; return TRUE; }
            e = d;
            break;
        }
        if (!e || e->size < d->size) e = d;
    }
    if (e) {
        if (e->vb) e->vb->Release();
        else Note(g_dynVbRemade, "a dynamic vertex buffer lost in a failed create or device Reset is made again (SA crashes at 0x7F5A3A)");
        e->vb = nullptr;
    } else {
        const uint8_t* engine = *reinterpret_cast<uint8_t* const*>(kRwEngine);
        void* mem = reinterpret_cast<void*(__cdecl*)(void*, RwUInt32)>(*reinterpret_cast<void* const*>(engine + kRwFreeListAlloc))(
            *reinterpret_cast<void**>(kDynVbFreeList), kDynVbAllocHint);
        if (!mem) return FALSE;
        e = static_cast<DynVb*>(mem);
        *e = DynVb{ 0, 0, nullptr, nullptr, list };
        list = e;
    }
    IDirect3DDevice9* dev = *reinterpret_cast<IDirect3DDevice9**>(kD3dDevice);
    const D3DPOOL pool = (*reinterpret_cast<const RwUInt32*>(kD3dCaps) & kCapsHwTnL) ? D3DPOOL_DEFAULT : D3DPOOL_SYSTEMMEM;
    if (FAILED(dev->CreateVertexBuffer(size, D3DUSAGE_WRITEONLY | D3DUSAGE_DYNAMIC, 0, pool,
                                       reinterpret_cast<IDirect3DVertexBuffer9**>(buffer), nullptr))) {
        e->size = size; e->used = 0; e->vb = nullptr; e->owner = nullptr;
        Note(g_dynVbFailed, "a dynamic vertex buffer could not be made -- that draw is skipped");
        return FALSE;
    }
    e->size = size; e->used = 1; e->owner = buffer; e->vb = static_cast<IDirect3DVertexBuffer9*>(*buffer);
    return TRUE;
}

bool Expect(uintptr_t at, const uint8_t* code, size_t n) {
    uint8_t now[16] = {};
    return n <= sizeof now && SafeCopy(reinterpret_cast<const void*>(at), now, n) && std::memcmp(now, code, n) == 0;
}

void InstallCrashGuards(uintptr_t samp) {
    if (Expect(kRoadsignMade, kRoadsignMadeCode, sizeof kRoadsignMadeCode) && Expect(kRoadsignExit, kRoadsignExitCode, sizeof kRoadsignExitCode)
        && Expect(kFnRoadsignRender, kRoadsignRenderHead, sizeof kRoadsignRenderHead)) {
        g_roadsignMade = safetyhook::create_mid(reinterpret_cast<void*>(kRoadsignMade), &OnRoadsignMade);
        g_roadsignRender = safetyhook::create_inline(reinterpret_cast<void*>(kFnRoadsignRender), reinterpret_cast<void*>(&HookRoadsignRender));
        if (g_log) g_log(g_roadsignMade && g_roadsignRender ? "clientfixes: a road sign that can't be built is left out" : "clientfixes: road sign guard FAILED");
    } else if (g_log) g_log("clientfixes: the road sign code is not the 1.0 US code -- left alone");
    if (Expect(kFnPlayFootSteps, kFootStepsHead, sizeof kFootStepsHead)) {
        g_footSteps = safetyhook::create_inline(reinterpret_cast<void*>(kFnPlayFootSteps), reinterpret_cast<void*>(&HookPlayFootSteps));
        if (g_log) g_log(g_footSteps ? "clientfixes: a ped with no animation makes no footstep" : "clientfixes: footstep guard FAILED");
    } else if (g_log) g_log("clientfixes: CPed::PlayFootSteps is not the 1.0 US code -- left alone");
    if (samp && Expect(samp + kVehicleCount, kVehicleCountCode, sizeof kVehicleCountCode)
        && Expect(samp + kVehicleCountNext, kVehicleCountNextCode, sizeof kVehicleCountNextCode)) {
        g_vehicleCountNext = samp + kVehicleCountNext;
        g_vehicleCount = safetyhook::create_mid(reinterpret_cast<void*>(samp + kVehicleCount), &OnVehicleCount);
        if (g_log) g_log(g_vehicleCount ? "clientfixes: samp's vehicle model count skips private model slots" : "clientfixes: vehicle count guard FAILED");
    } else if (g_log) g_log("clientfixes: samp's vehicle model count is not the known code -- left alone");
    {
        const bool layoutOk = g_geoFlagsAt != kUnsetLayout && g_matAlphaAt != kUnsetLayout && g_modulateBit != kUnsetLayout
                              && g_geoFlagsAt % 4 == 0 && g_geoFlagsAt < 0x100 && g_matAlphaAt < 0x40 && g_modulateBit < 32;
        if (!layoutOk) { if (g_log) g_log("clientfixes: fading model guard not installed: chabar.ini [clientfixes] AlphaGeoFlagsAt / AlphaMatAlphaAt / AlphaModulateBit are not all set (see README)"); }
        else if (Expect(kFnRenderAtomicWithAlpha, kAlphaAtomicHead, sizeof kAlphaAtomicHead)) {
            g_alphaAtomic = safetyhook::create_inline(reinterpret_cast<void*>(kFnRenderAtomicWithAlpha), reinterpret_cast<void*>(&HookRenderAtomicWithAlpha));
            if (g_log) g_log(g_alphaAtomic ? "clientfixes: a fading model with more than 152 materials is drawn safely" : "clientfixes: fading material guard FAILED");
        } else if (g_log) g_log("clientfixes: CVisibilityPlugins::RenderAtomicWithAlpha is not the 1.0 US code -- left alone");
    }
    if (samp && Expect(samp + kChunkRead, kChunkReadHead, sizeof kChunkReadHead) && Expect(samp + kChunkReadSet, kChunkReadSetCode, sizeof kChunkReadSetCode)) {
        g_chunkRead = safetyhook::create_inline(reinterpret_cast<void*>(samp + kChunkRead), reinterpret_cast<void*>(&HookChunkRead));
        if (g_log) g_log(g_chunkRead ? "clientfixes: samp's model file reader stops at the end of a downloaded file cut short" : "clientfixes: model file chunk guard FAILED");
    } else if (g_log) g_log("clientfixes: samp's model file reader is not the known code -- left alone");
    uint8_t* const* textMaker = nullptr;
    if (samp && Expect(samp + kObjectTexts, kObjectTextsHead, sizeof kObjectTextsHead)
        && Expect(samp + kObjectTextsMaker, kObjectTextsMakerCode, sizeof kObjectTextsMakerCode)
        && Expect(samp + kTextDraw, kTextDrawHead, sizeof kTextDrawHead) && Expect(samp + kTextDrawSprite, kTextDrawSpriteCode, sizeof kTextDrawSpriteCode)
        && SafeRead(reinterpret_cast<const void*>(samp + kObjectTextsMaker + 2), textMaker) && textMaker) {
        uint8_t* probe = nullptr;
        if (!SafeRead(textMaker, probe)) {
            if (g_log) g_log("clientfixes: samp's object text sprite holder is unreadable -- left alone");
        } else {
            g_textMaker = textMaker;
            g_objectTexts = safetyhook::create_inline(reinterpret_cast<void*>(samp + kObjectTexts), reinterpret_cast<void*>(&HookObjectTexts));
            if (g_log) g_log(g_objectTexts ? "clientfixes: object text waits for samp's sprite after a failed D3D Reset" : "clientfixes: object text guard FAILED");
        }
    } else if (g_log) g_log("clientfixes: samp's object text code is not the known code -- left alone");
    if (Expect(kFnDynVbCreate, kDynVbCreateHead, sizeof kDynVbCreateHead)) {
        g_dynVbCreate = safetyhook::create_inline(reinterpret_cast<void*>(kFnDynVbCreate), reinterpret_cast<void*>(&HookDynVbCreate));
        if (g_log) g_log(g_dynVbCreate ? "clientfixes: a dynamic vertex buffer lost in a failed create or device Reset is made again" : "clientfixes: dynamic vertex buffer guard FAILED");
    } else if (g_log) g_log("clientfixes: RwD3D9DynamicVertexBufferCreate is not the 1.0 US code -- left alone");
}

}

void Configure(bool pedOcclusion, bool hideClassButtons) {
    g_pedOcclusion = pedOcclusion;
    g_hideClassButtons = hideClassButtons;
}

void ConfigureFadeLayout(uint32_t geometryFlagsAt, uint32_t materialAlphaAt, uint32_t modulateColorBit) {
    g_geoFlagsAt = geometryFlagsAt;
    g_matAlphaAt = materialAlphaAt;
    g_modulateBit = modulateColorBit;
}

void Install(uintptr_t samp, void (*log)(const char* line)) {
    static bool s_tried = false;
    if (s_tried) return;
    s_tried = true;
    g_log = log;
    InstallCrashGuards(samp);
    uint8_t head[sizeof kOccludedHead] = {}, show[sizeof kShowCode] = {};
    if (!g_pedOcclusion) {
        if (log) log("clientfixes: ped occlusion fix off (chabar.ini [clientfixes] PedOcclusion=0)");
    } else if (!SafeCopy(reinterpret_cast<const void*>(kFnIsEntityOccluded), head, sizeof head) || std::memcmp(head, kOccludedHead, sizeof head) != 0) {
        if (log) log("clientfixes: CEntity::IsEntityOccluded is not the 1.0 US code -- peds can still be hidden by map occluders");
    } else {
        g_occludedHook = safetyhook::create_inline(reinterpret_cast<void*>(kFnIsEntityOccluded), reinterpret_cast<void*>(&HookIsEntityOccluded));
        if (log) log(static_cast<bool>(g_occludedHook) ? "clientfixes: map occluders never hide a ped" : "clientfixes: IsEntityOccluded hook FAILED");
    }
    if (!g_hideClassButtons) {
        if (log) log("clientfixes: samp's spawn selection buttons stay (chabar.ini [clientfixes] HideClassButtons=0)");
        return;
    }
    if (!samp || !SafeCopy(reinterpret_cast<const void*>(samp + kClassDialogShow), show, sizeof show) || std::memcmp(show, kShowCode, sizeof show) != 0) {
        if (log) log("clientfixes: samp's class selection is not the known code -- its buttons stay");
        return;
    }
    g_dialogHook = safetyhook::create_mid(reinterpret_cast<void*>(samp + kClassDialogShow + kAfterShow), &OnClassDialogShown);
    if (log) log(static_cast<bool>(g_dialogHook) ? "clientfixes: the spawn selection buttons stay hidden" : "clientfixes: class selection hook FAILED");
}

void Uninstall() {
    g_dynVbCreate.reset();
    g_objectTexts.reset();
    g_chunkRead.reset();
    g_alphaAtomic.reset();
    g_vehicleCount.reset();
    g_footSteps.reset();
    g_roadsignRender.reset();
    g_roadsignMade.reset();
    g_dialogHook.reset();
    g_occludedHook.reset();
}

}
