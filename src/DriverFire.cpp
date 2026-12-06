// Ported from SOLS.asi DriverFire.cpp. Gated by chabar.ini [modules] DriverFire=1 instead of the SOLS server check.
#include "DriverFire.h"

#include <cstdint>
#include <cstring>

#include "GameSites.h"
#include "gta_min.h"

namespace driverfire {
namespace {

constexpr uintptr_t kFnDoDriveByShootings = 0x741FD0;   // CVehicle::DoDriveByShootings, thiscall
const uint8_t kHead[7] = { 0x83, 0xEC, 0x24, 0x56, 0x57, 0x8B, 0xF9 };

SafetyHookInline g_hook{};

void __fastcall HookDoDriveByShootings(CVehicle* veh, void*) {
    if (veh && veh->m_pDriver && veh->m_pDriver == gamesites::LocalPed()) return;   // m_pDriver @ +0x460 (gta_min.h)
    g_hook.original<void(__thiscall*)(CVehicle*)>()(veh);
}

}  // namespace

void Install(void (*log)(const char* line)) {
    static bool s_tried = false;
    if (s_tried) return;
    s_tried = true;
    if (!gamesites::HeadIs(kFnDoDriveByShootings, kHead, sizeof kHead)) {
        gamesites::Logf(log, "driverfire: CVehicle::DoDriveByShootings is not the 1.0 US code -- a driver's shots stay on");
        return;
    }
    g_hook = safetyhook::create_inline(reinterpret_cast<void*>(kFnDoDriveByShootings), reinterpret_cast<void*>(&HookDoDriveByShootings));
    gamesites::Logf(log, static_cast<bool>(g_hook) ? "driverfire: a driver's own gun shots blocked, the fire button kept" : "driverfire: DoDriveByShootings hook FAILED");
}

}  // namespace driverfire
