#include "ClientFixes.h"

#include <windows.h>
#include <cstdio>
#include <cstring>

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
}

}

void Configure(bool pedOcclusion, bool hideClassButtons) {
    g_pedOcclusion = pedOcclusion;
    g_hideClassButtons = hideClassButtons;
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
    g_vehicleCount.reset();
    g_footSteps.reset();
    g_roadsignRender.reset();
    g_roadsignMade.reset();
    g_dialogHook.reset();
    g_occludedHook.reset();
}

}
