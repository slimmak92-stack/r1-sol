// Ported from SOLS.asi Backstab.cpp. SOLS gated it on the server being trusted; here chabar.ini [modules] Backstab=1 is the switch.
#include "Backstab.h"

#include <cstdint>
#include <cstring>

#include "GameSites.h"

namespace backstab {
namespace {

constexpr uintptr_t kFnTestForStealthKill = 0x601E00;   // CPedIntelligence::TestForStealthKill, thiscall
const uint8_t kHead[9] = { 0x83, 0xEC, 0x18, 0x53, 0x56, 0x8B, 0x74, 0x24, 0x24 };

SafetyHookInline g_hook{};

// CPedIntelligence::m_pPed is its first member, so *intel is the ped that is asking.
bool __fastcall HookTestForStealthKill(void* intel, void*, void* target, bool full) {
    if (intel && *reinterpret_cast<void* const*>(intel) == gamesites::LocalPed()) return false;
    return g_hook.original<bool(__thiscall*)(void*, void*, bool)>()(intel, target, full);
}

}  // namespace

void Install(void (*log)(const char* line)) {
    static bool s_tried = false;
    if (s_tried) return;
    s_tried = true;
    if (!gamesites::HeadIs(kFnTestForStealthKill, kHead, sizeof kHead)) {
        gamesites::Logf(log, "backstab: CPedIntelligence::TestForStealthKill is not the 1.0 US code -- knife stealth kills stay on");
        return;
    }
    g_hook = safetyhook::create_inline(reinterpret_cast<void*>(kFnTestForStealthKill), reinterpret_cast<void*>(&HookTestForStealthKill));
    gamesites::Logf(log, static_cast<bool>(g_hook) ? "backstab: knife stealth kills blocked" : "backstab: TestForStealthKill hook FAILED");
}

}  // namespace backstab
