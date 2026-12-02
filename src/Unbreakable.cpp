// Ported from SOLS.asi Unbreakable.cpp. The object pool is walked through its raw layout (Health.cpp RawPool, ModelEvict.cpp kObjSize)
// instead of plugin-sdk's CPools, so no plugin-sdk is needed.
#include "Unbreakable.h"

#include <cstdint>
#include <cstring>

#include "GameSites.h"

namespace unbreakable {
namespace {

constexpr uintptr_t kFnSetObjectData = 0x5A2D00;    // CObjectData::SetObjectData(model, CObject*), cdecl
constexpr size_t    kColDamageEffect = 0x144;       // CObject::m_nColDamageEffect (SOLS.asi Unbreakable.cpp)
constexpr uintptr_t kObjPool         = 0xB7449C;    // CPools::ms_pObjectPool (SOLS.asi Health.cpp / ModelEvict.cpp)
constexpr size_t    kObjSize = 0x19C, kEntModel = 0x22;   // sizeof(CObject), CEntity::m_nModelIndex (ModelEvict.cpp)
constexpr int       kMaxModels = 64, kMaxPoolSize = 0x10000;   // bounds chosen here, not from the game
const uint8_t kHead[13] = { 0x53, 0x56, 0x8B, 0x74, 0x24, 0x0C, 0x8B, 0x04, 0xB5, 0xC8, 0xB0, 0xA9, 0x00 };

struct RawPool { uint8_t* objects; uint8_t* flags; int size; int firstFree; };   // CPool head, flag bit 7 = free slot

int  g_models[kMaxModels] = {};
int  g_count = 0;
SafetyHookInline g_hook{};

bool Listed(int model) {
    for (int i = 0; i < g_count; i++) if (g_models[i] == model) return true;
    return false;
}

void __cdecl HookSetObjectData(int model, void* obj) {
    g_hook.original<void(__cdecl*)(int, void*)>()(model, obj);
    if (obj && Listed(model)) reinterpret_cast<uint8_t*>(obj)[kColDamageEffect] = 0;
}

int FixLiveObjects() {
    int fixed = 0;
    __try {
        const RawPool* pool = *reinterpret_cast<RawPool* const*>(kObjPool);
        if (!pool || !pool->objects || !pool->flags || pool->size <= 0 || pool->size > kMaxPoolSize) return 0;
        for (int i = 0; i < pool->size; i++) {
            if (pool->flags[i] & 0x80) continue;
            uint8_t* obj = pool->objects + static_cast<size_t>(i) * kObjSize;
            if (Listed(*reinterpret_cast<const int16_t*>(obj + kEntModel))) { obj[kColDamageEffect] = 0; fixed++; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return fixed;
}

}  // namespace

void Configure(const int* models, int count) {
    g_count = 0;
    for (int i = 0; models && i < count && g_count < kMaxModels; i++) g_models[g_count++] = models[i];
}

void Install(void (*log)(const char* line)) {
    static bool s_tried = false;
    if (s_tried) return;
    s_tried = true;
    if (!g_count) {
        gamesites::Logf(log, "unbreakable: chabar.ini [unbreakable] Models= is empty -- nothing to make unbreakable");
        return;
    }
    if (!gamesites::HeadIs(kFnSetObjectData, kHead, sizeof kHead)) {
        gamesites::Logf(log, "unbreakable: CObjectData::SetObjectData is not the 1.0 US code -- breakable walls stay breakable");
        return;
    }
    g_hook = safetyhook::create_inline(reinterpret_cast<void*>(kFnSetObjectData), reinterpret_cast<void*>(&HookSetObjectData));
    if (!g_hook) {
        gamesites::Logf(log, "unbreakable: SetObjectData hook FAILED");
        return;
    }
    const int fixed = FixLiveObjects();
    gamesites::Logf(log, "unbreakable: %d model id(s) can't break (%d object(s) already streamed in)", g_count, fixed);
}

}  // namespace unbreakable
