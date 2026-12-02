// Stock-game crash guards ported from SOLS.asi Main.cpp (EnsureTaskSlotHook, EnsurePedColHook, EnsureHitColHooks, EnsureFxRenderHook,
// EnsureAnimNodesHook). SOLS retried each from its frame loop; here each is tried once from the init thread, after the game is up.
#include "StockGuards.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "GameSites.h"

namespace stockguards {
namespace {

using gamesites::Logf;

gamesites::LogFn g_log = nullptr;
Options g_opt{};

// ---- scripted task records ------------------------------------------------------------------------------------------------
constexpr uintptr_t kFnScriptedTaskVacantSlot = 0x608540;   // CPedScriptedTaskRecord::GetVacantSlot(), cdecl -> int, -1 when full
constexpr uintptr_t kFnScriptedTaskFlush      = 0x608350;   // CPedScriptedTaskRecordData::Flush(), thiscall
constexpr uintptr_t kScriptedTasks            = 0xC0B1E8;   // CPedScriptedTaskRecordData[128]
constexpr int       kScriptedTaskCount = 128, kScriptedTaskSize = 20;
SafetyHookInline g_taskSlotHook{};
volatile LONG g_taskSlotEvictions = 0;

__declspec(noinline) void FlushTaskRecord(int v) {
    __try {
        reinterpret_cast<void(__thiscall*)(void*)>(kFnScriptedTaskFlush)(reinterpret_cast<void*>(kScriptedTasks + static_cast<uintptr_t>(v) * kScriptedTaskSize));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // { opcode, event, task, ped, status }: opcode -1, status 3 = FLUSHED
        int* r = reinterpret_cast<int*>(kScriptedTasks + static_cast<uintptr_t>(v) * kScriptedTaskSize);
        r[0] = -1; r[1] = 0; r[2] = 0; r[3] = 0; r[4] = 3;
    }
}

int __cdecl HookScriptedTaskVacantSlot() {
    const int slot = g_taskSlotHook.original<int(__cdecl*)()>()();
    if (slot >= 0 && slot < kScriptedTaskCount) return slot;
    static int s_next = 0;
    const int v = s_next;
    s_next = (s_next + 1) % kScriptedTaskCount;
    FlushTaskRecord(v);
    const LONG n = InterlockedIncrement(&g_taskSlotEvictions);
    if (n <= 3 || (n & (n - 1)) == 0)
        Logf(g_log, "tasks: all %d scripted-task records in use -- record %d let go (%ld so far; SA would have written record -1 and crashed)",
             kScriptedTaskCount, v, static_cast<long>(n));
    return v;
}

void InstallTaskSlot() {
    static const uint8_t kExpect[5] = { 0x83, 0xCA, 0xFF, 0x33, 0xC0 };   // or edx,-1 / xor eax,eax
    if (!gamesites::HeadIs(kFnScriptedTaskVacantSlot, kExpect, sizeof kExpect)) {
        Logf(g_log, "tasks: CPedScriptedTaskRecord::GetVacantSlot @ %p is not the 1.0 US code -- left alone", reinterpret_cast<void*>(kFnScriptedTaskVacantSlot));
        return;
    }
    g_taskSlotHook = safetyhook::create_inline(reinterpret_cast<void*>(kFnScriptedTaskVacantSlot), reinterpret_cast<void*>(&HookScriptedTaskVacantSlot));
    Logf(g_log, "tasks: hook CPedScriptedTaskRecord::GetVacantSlot @ %p -> %s", reinterpret_cast<void*>(kFnScriptedTaskVacantSlot), static_cast<bool>(g_taskSlotHook) ? "ok" : "FAILED");
}

// ---- ped collision model ----------------------------------------------------------------------------------------------------
constexpr uintptr_t kFnPedEntityCollision = 0x5E2530;
constexpr uintptr_t kPedColModel1         = 0x968DF0;   // CTempColModels::ms_colModelPed1: every ped model's col
constexpr uintptr_t kPedDuckColData       = 0x968E4C;   // CTempColModels::ms_colModelPed2 (0x968E20, ducking) + 0x2C
SafetyHookInline g_pedColHook{};
volatile LONG g_pedColSkips = 0;

int __fastcall HookPedEntityCollision(uint8_t* ped, void*, uint8_t* ent, void* colPoints) {
    int16_t model = -1;
    void *mi = nullptr, *cm = nullptr, *own = nullptr, *duck = nullptr;
    bool duckPath = false;
    __try {
        model = *reinterpret_cast<int16_t*>(ped + 0x22);
        mi = model >= 0 ? gamesites::ModelInfoTable()[model] : nullptr;
        cm = mi ? *reinterpret_cast<void**>(static_cast<uint8_t*>(mi) + 0x14) : nullptr;
        own = cm ? *reinterpret_cast<void**>(static_cast<uint8_t*>(cm) + 0x2C) : nullptr;
        duck = *reinterpret_cast<void**>(kPedDuckColData);
        // the function's own test for the duck col: bit 15 of +0x474 and bit 0 of +0x1C
        duckPath = (*reinterpret_cast<uint32_t*>(ped + 0x474) & 0x8000) && (ped[0x1C] & 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    auto readable = [](void* data) -> bool {   // what 0x5E26EE reads: [data + 0x10]
        __try { if (data) { volatile void* probe = *reinterpret_cast<void* volatile*>(static_cast<uint8_t*>(data) + 0x10); (void)probe; return true; } }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
        return false;
    };
    // model 0 has been seen with a data-less heap col model in place of the shared ms_colModelPed1
    if (!duckPath && mi && !readable(own) && readable(*reinterpret_cast<void**>(kPedColModel1 + 0x2C))) {
        __try {
            static_cast<uint8_t*>(mi)[0x12] &= ~0x80;                       // bDoWeOwnTheColModel
            *reinterpret_cast<void**>(static_cast<uint8_t*>(mi) + 0x14) = reinterpret_cast<void*>(kPedColModel1);
            Logf(g_log, "peds: model %d had col model %p with data %p (ped %p, %s) -- given SA's ped col model back",
                 static_cast<int>(model), cm, own, static_cast<void*>(ped), ped == gamesites::LocalPed() ? "local player" : "other ped");
            own = *reinterpret_cast<void**>(kPedColModel1 + 0x2C);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (readable(duckPath ? duck : own)) return g_pedColHook.original<int(__thiscall*)(void*, void*, void*)>()(ped, ent, colPoints);
    const LONG n = InterlockedIncrement(&g_pedColSkips);
    if (n <= 5 || (n & (n - 1)) == 0) {
        int16_t em = -1;
        uint8_t et = 0;
        __try { em = *reinterpret_cast<int16_t*>(ent + 0x22); et = ent[0x36] & 7; } __except (EXCEPTION_EXECUTE_HANDLER) {}
        Logf(g_log, "peds: ped %p (%s) model %d: no col data (%s; info %p col %p data %p, duck data %p) against entity %p model %d type %u -- skipped (%ld so far; SA faults at 0x5E26EE)",
             static_cast<void*>(ped), ped == gamesites::LocalPed() ? "local player" : "other ped", static_cast<int>(model),
             duckPath ? "ducking" : "own model", mi, cm, own, duck, static_cast<void*>(ent), static_cast<int>(em), static_cast<unsigned>(et), static_cast<long>(n));
    }
    return 0;
}

void InstallPedCollision() {
    static const uint8_t kExpect[7] = { 0x6A, 0xFF, 0x68, 0x46, 0xD9, 0x83, 0x00 };   // push -1 / push 0x83D946
    if (!gamesites::HeadIs(kFnPedEntityCollision, kExpect, sizeof kExpect)) {
        Logf(g_log, "peds: CPed::ProcessEntityCollision @ %p is not the 1.0 US code -- left alone", reinterpret_cast<void*>(kFnPedEntityCollision));
        return;
    }
    g_pedColHook = safetyhook::create_inline(reinterpret_cast<void*>(kFnPedEntityCollision), reinterpret_cast<void*>(&HookPedEntityCollision));
    Logf(g_log, "peds: hook CPed::ProcessEntityCollision @ %p -> %s", reinterpret_cast<void*>(kFnPedEntityCollision), static_cast<bool>(g_pedColHook) ? "ok" : "FAILED");
}

// ---- ped hit-collision model --------------------------------------------------------------------------------------------------
constexpr uintptr_t kFnAnimPedCol      = 0x4C6F70;   // CPedModelInfo::AnimatePedColModelSkinned
constexpr uintptr_t kFnAnimPedColWorld = 0x4C7170;   // CPedModelInfo::AnimatePedColModelSkinnedWorld
constexpr size_t    kPedMiHitCol   = 0x34;
constexpr int       kPedHitSpheres = 12;
SafetyHookInline g_hitColHook{}, g_hitColWorldHook{};
volatile LONG g_hitColResets = 0;

bool HitColBroken(const uint8_t* mi, void** cmOut, void** dataOut) {
    *cmOut = *dataOut = nullptr;
    __try {
        const uint8_t* cm = *reinterpret_cast<uint8_t* const*>(mi + kPedMiHitCol);
        *cmOut = const_cast<uint8_t*>(cm);
        if (!cm) return false;
        const uint8_t* data = *reinterpret_cast<uint8_t* const*>(cm + 0x2C);
        *dataOut = const_cast<uint8_t*>(data);
        if (!data) return true;
        const uint16_t spheres = *reinterpret_cast<const uint16_t*>(data);
        const uint8_t* arr = *reinterpret_cast<uint8_t* const*>(data + 8);
        if (!arr || spheres < kPedHitSpheres) return true;
        volatile uint8_t probe = arr[kPedHitSpheres * 0x14 - 1];
        (void)probe;
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return true;
    }
}

void DropBrokenHitCol(uint8_t* mi, const char* who) {
    void *cm = nullptr, *data = nullptr;
    if (!HitColBroken(mi, &cm, &data)) return;
    *reinterpret_cast<void**>(mi + kPedMiHitCol) = nullptr;
    const LONG n = InterlockedIncrement(&g_hitColResets);
    if (n <= 3 || (n & (n - 1)) == 0)
        Logf(g_log, "peds: model info %p had hit col model %p with data %p (%s) -- let go of, SA builds a new one (%ld so far; SA faults at 0x4C7049)",
             static_cast<void*>(mi), cm, data, who, static_cast<long>(n));
}

void* __fastcall HookAnimPedCol(uint8_t* mi, void*, void* clump) {
    DropBrokenHitCol(mi, "posing");
    return g_hitColHook.original<void*(__thiscall*)(void*, void*)>()(mi, clump);
}

void* __fastcall HookAnimPedColWorld(uint8_t* mi, void*, void* clump) {
    DropBrokenHitCol(mi, "posing in the world");
    return g_hitColWorldHook.original<void*(__thiscall*)(void*, void*)>()(mi, clump);
}

void InstallHitCol() {
    static const uint8_t kPose[9]   = { 0x83, 0xEC, 0x34, 0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x34 };
    static const uint8_t kWorld[11] = { 0x83, 0xEC, 0x28, 0x53, 0x55, 0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x34 };
    if (!gamesites::HeadIs(kFnAnimPedCol, kPose, sizeof kPose))
        Logf(g_log, "peds: CPedModelInfo::AnimatePedColModelSkinned @ %p is not the 1.0 US code -- left alone", reinterpret_cast<void*>(kFnAnimPedCol));
    else {
        g_hitColHook = safetyhook::create_inline(reinterpret_cast<void*>(kFnAnimPedCol), reinterpret_cast<void*>(&HookAnimPedCol));
        Logf(g_log, "peds: hook CPedModelInfo::AnimatePedColModelSkinned @ %p -> %s", reinterpret_cast<void*>(kFnAnimPedCol), static_cast<bool>(g_hitColHook) ? "ok" : "FAILED");
    }
    if (!gamesites::HeadIs(kFnAnimPedColWorld, kWorld, sizeof kWorld))
        Logf(g_log, "peds: CPedModelInfo::AnimatePedColModelSkinnedWorld @ %p is not the 1.0 US code -- left alone", reinterpret_cast<void*>(kFnAnimPedColWorld));
    else {
        g_hitColWorldHook = safetyhook::create_inline(reinterpret_cast<void*>(kFnAnimPedColWorld), reinterpret_cast<void*>(&HookAnimPedColWorld));
        Logf(g_log, "peds: hook CPedModelInfo::AnimatePedColModelSkinnedWorld @ %p -> %s", reinterpret_cast<void*>(kFnAnimPedColWorld), static_cast<bool>(g_hitColWorldHook) ? "ok" : "FAILED");
    }
}

// ---- effect emitter without a texture -----------------------------------------------------------------------------------------
constexpr uintptr_t kFnFxEmitterRender = 0x4A2C40;   // FxEmitterBP_c::Render
SafetyHookInline g_fxRenderHook{};
volatile LONG g_fxNoTexSkips = 0;

void __fastcall HookFxEmitterRender(uint8_t* bp, void*, void* camera, uint32_t txdHash, float brightness, uint32_t heatHaze) {
    if (*reinterpret_cast<void**>(bp + 0x0C)) {
        g_fxRenderHook.original<void(__thiscall*)(void*, void*, uint32_t, float, uint32_t)>()(bp, camera, txdHash, brightness, heatHaze);
        return;
    }
    const LONG n = InterlockedIncrement(&g_fxNoTexSkips);
    if (n <= 3 || (n & (n - 1)) == 0)
        Logf(g_log, "fx: emitter %p has no texture (a modded effects.fxp / effectsPC.txd) -- not drawn (%ld so far; SA faults at 0x4A2CF3)", static_cast<void*>(bp), static_cast<long>(n));
}

void InstallFxRender() {
    static const uint8_t kExpect[6] = { 0x81, 0xEC, 0xE8, 0x01, 0x00, 0x00 };
    if (!gamesites::HeadIs(kFnFxEmitterRender, kExpect, sizeof kExpect)) {
        Logf(g_log, "fx: FxEmitterBP_c::Render @ %p is not the 1.0 US code -- left alone", reinterpret_cast<void*>(kFnFxEmitterRender));
        return;
    }
    g_fxRenderHook = safetyhook::create_inline(reinterpret_cast<void*>(kFnFxEmitterRender), reinterpret_cast<void*>(&HookFxEmitterRender));
    Logf(g_log, "fx: hook FxEmitterBP_c::Render @ %p -> %s", reinterpret_cast<void*>(kFnFxEmitterRender), static_cast<bool>(g_fxRenderHook) ? "ok" : "FAILED");
}

// ---- ped without animation nodes ------------------------------------------------------------------------------------------------
constexpr uintptr_t kFnVelocityFrameUpdate  = 0x4D1680;   // FrameUpdateCallBackSkinnedWithVelocityExtraction
constexpr uintptr_t kVelocityFrameUpdateRet = 0x4D1A4A;   // its epilogue
constexpr uintptr_t kCurAnimClumpData       = 0xB4EA0C;
SafetyHookMid g_animNodesMid{};
volatile LONG g_animNodesSkips = 0;

bool NoAnimNodes(uintptr_t data) {
    __try { return !data || *reinterpret_cast<const void* const*>(data + 4) == nullptr; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void DescribeClumpAnims(char* out, size_t cap) {
    out[0] = '\0';
    int k = 0;
    __try {
        const uint8_t* bd = *reinterpret_cast<const uint8_t* const*>(kCurAnimClumpData);
        const uint8_t* link = bd ? *reinterpret_cast<const uint8_t* const*>(bd) : nullptr;
        for (; link && k < 4; link = *reinterpret_cast<const uint8_t* const*>(link), k++) {
            const uint8_t* a = link - 4;
            const uint8_t* h = *reinterpret_cast<const uint8_t* const*>(a + 0x14);
            const size_t len = std::strlen(out);
            _snprintf_s(out + len, cap - len, _TRUNCATE, "%sgroup %d anim %d blend %.2f/%+.2f seqs %u block %d flags 0x%04X",
                k ? "; " : "", *reinterpret_cast<const int16_t*>(a + 0x0E), *reinterpret_cast<const int16_t*>(a + 0x2C),
                *reinterpret_cast<const float*>(a + 0x18), *reinterpret_cast<const float*>(a + 0x1C),
                h ? *reinterpret_cast<const uint16_t*>(h + 8) : 0u, h ? *reinterpret_cast<const int32_t*>(h + 0x0C) : -1,
                *reinterpret_cast<const uint16_t*>(a + 0x2E));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        const size_t len = std::strlen(out);
        _snprintf_s(out + len, cap - len, _TRUNCATE, "%sunreadable", len ? "; " : "");
    }
    if (!out[0]) strncpy_s(out, cap, "no associations", _TRUNCATE);
}

void OnVelocityFrameUpdate(safetyhook::Context& ctx) {
    if (!NoAnimNodes(ctx.eax)) return;
    ctx.eip = kVelocityFrameUpdateRet;
    const LONG n = InterlockedIncrement(&g_animNodesSkips);
    if (n <= 3 || (n & (n - 1)) == 0) {
        char what[420];
        DescribeClumpAnims(what, sizeof what);
        Logf(g_log, "anims: a ped had no animation to update (%s) -- its root frame kept for this frame (%ld so far; SA faults at 0x4D1750)", what, static_cast<long>(n));
    }
}

void InstallAnimNodes() {
    static const uint8_t kExpect[5] = { 0x83, 0xEC, 0x68, 0x55, 0x56 };
    static const uint8_t kRet[7]    = { 0x5F, 0x5E, 0x5D, 0x83, 0xC4, 0x68, 0xC3 };
    if (!gamesites::HeadIs(kFnVelocityFrameUpdate, kExpect, sizeof kExpect) || !gamesites::HeadIs(kVelocityFrameUpdateRet - 6, kRet, sizeof kRet)) {
        Logf(g_log, "anims: FrameUpdateCallBackSkinnedWithVelocityExtraction @ %p is not the 1.0 US code -- left alone", reinterpret_cast<void*>(kFnVelocityFrameUpdate));
        return;
    }
    g_animNodesMid = safetyhook::create_mid(reinterpret_cast<void*>(kFnVelocityFrameUpdate), &OnVelocityFrameUpdate);
    Logf(g_log, "anims: hook FrameUpdateCallBackSkinnedWithVelocityExtraction @ %p -> %s", reinterpret_cast<void*>(kFnVelocityFrameUpdate), static_cast<bool>(g_animNodesMid) ? "ok" : "FAILED");
}

}  // namespace

void Configure(const Options& o) { g_opt = o; }

void Install(void (*log)(const char* line)) {
    static bool s_tried = false;
    if (s_tried) return;
    s_tried = true;
    g_log = log;
    if (g_opt.tasks)        InstallTaskSlot();
    if (g_opt.pedCollision) InstallPedCollision();
    if (g_opt.hitColModels) InstallHitCol();
    if (g_opt.fxTexture)    InstallFxRender();
    if (g_opt.animNodes)    InstallAnimNodes();
}

}  // namespace stockguards
