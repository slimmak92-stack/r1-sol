
#include "LeanBoost.h"

#include <windows.h>
#include <cstdint>
#include <cstring>

#include "spike_abi.h"

namespace leanboost {
namespace {

constexpr uintptr_t kCallSite = 0x6B9CE6;
constexpr uintptr_t kGetAssociation = 0x4D68B0;

bool g_patched = false;

void* __cdecl BoostAnimLookup(void* clump, int animId) {
    (void)clump; (void)animId;   // installed only when chabar.ini [modules] LeanBoost=1: no lean-boost animation is ever found
    return nullptr;
}

bool PointCallAt(uintptr_t target) {
    const int32_t rel = static_cast<int32_t>(target - (kCallSite + 5));
    bool inside = false, written = false;
    spike::execute_while_frozen(
        [&] {
            if (inside) return;
            DWORD old = 0;
            if (!VirtualProtect(reinterpret_cast<void*>(kCallSite + 1), 4, PAGE_EXECUTE_READWRITE, &old)) return;
            std::memcpy(reinterpret_cast<void*>(kCallSite + 1), &rel, 4);
            VirtualProtect(reinterpret_cast<void*>(kCallSite + 1), 4, old, &old);
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(kCallSite), 5);
            written = true;
        },
        [&](spike::ThreadId, spike::ThreadHandle, spike::ThreadContext ctx) {
            const auto ip = static_cast<uintptr_t>(static_cast<CONTEXT*>(ctx)->Eip);
            inside |= ip > kCallSite && ip < kCallSite + 5;
        });
    return written;
}

}

void Install(void (*log)(const char* line)) {
    if (g_patched) return;
    uint8_t code[5] = {};
    int32_t rel = 0;
    if (SafeCopy(reinterpret_cast<const void*>(kCallSite), code, sizeof code)) std::memcpy(&rel, code + 1, 4);
    if (code[0] != 0xE8 || kCallSite + 5 + rel != kGetAssociation) {
        if (log) log("leanboost: CBike::ProcessControl's lean boost lookup is not the 1.0 US call -- left to the game");
        return;
    }
    g_patched = PointCallAt(reinterpret_cast<uintptr_t>(&BoostAnimLookup));
    if (log) log(g_patched ? "leanboost: no speed from leaning forward on a motorbike" : "leanboost: lean boost patch FAILED");
}

void Uninstall() {
    if (g_patched && PointCallAt(kGetAssociation)) g_patched = false;
}

}
