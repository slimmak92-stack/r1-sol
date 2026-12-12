// Ported from SOLS.asi Main.cpp (AddonSyncFix / EnsureAddonSyncFix). The constants and ReturnSlots() are in AddonFix.h, copied from SOLS.asi.
#include "AddonFix.h"

#include <cstdint>
#include <cstring>

#include "GameSites.h"

namespace addonfix {
namespace {

enum class AddonSync { NotHooked, Fixed, AlreadyRight, Foreign, NotThisSamp };

AddonSync Examine(uintptr_t samp, uintptr_t& handler) {
    handler = 0;
    __try {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(samp);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(samp + dos->e_lfanew);
        const uint8_t* p = reinterpret_cast<const uint8_t*>(samp);
        if (nt->FileHeader.TimeDateStamp != kSampDlStamp || std::memcmp(p + kHook - sizeof kBefore, kBefore, sizeof kBefore) != 0
            || std::memcmp(p + kGood, kStock + 8, 2) != 0) return AddonSync::NotThisSamp;
        if (std::memcmp(p + kHook, kStock, 8) == 0) return AddonSync::NotHooked;
        if (p[kHook] != 0xE9) return AddonSync::Foreign;
        handler = samp + kHook + 5 + *reinterpret_cast<const int32_t*>(p + kHook + 1);
        uint32_t slots[4];
        const int k = ReturnSlots(reinterpret_cast<const uint8_t*>(handler), 0x60, slots, 4);
        int fixed = 0, right = 0;
        for (int i = 0; i < k; i++) {
            volatile LONG* slot = reinterpret_cast<volatile LONG*>(static_cast<uintptr_t>(slots[i]));
            const uintptr_t v = static_cast<uint32_t>(*slot);
            if (v == samp + kGood) { right++; continue; }
            if (v != samp + kBad) continue;
            DWORD old = 0;
            if (!VirtualProtect(const_cast<LONG*>(slot), 4, PAGE_EXECUTE_READWRITE, &old)) continue;
            if (static_cast<uint32_t>(InterlockedCompareExchange(slot, static_cast<LONG>(samp + kGood), static_cast<LONG>(samp + kBad))) == samp + kBad) fixed++;
            VirtualProtect(const_cast<LONG*>(slot), 4, old, &old);
        }
        return fixed ? AddonSync::Fixed : right ? AddonSync::AlreadyRight : AddonSync::Foreign;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return handler ? AddonSync::Foreign : AddonSync::NotThisSamp;
    }
}

bool g_done = false;

}  // namespace

bool Poll(uintptr_t sampBase, void (*log)(const char* line)) {
    if (g_done) return true;
    if (!sampBase) return false;
    uintptr_t handler = 0;
    const AddonSync r = Examine(sampBase, handler);
    if (r == AddonSync::NotHooked) return false;
    g_done = true;
    if (r == AddonSync::NotThisSamp || r == AddonSync::AlreadyRight) return true;
    char owner[MAX_PATH] = "another mod";
    HMODULE m = nullptr;
    if (handler && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                      reinterpret_cast<LPCSTR>(handler), &m) && m) {
        char path[MAX_PATH];
        if (GetModuleFileNameA(m, path, MAX_PATH)) { const char* b = std::strrchr(path, '\\'); strncpy_s(owner, b ? b + 1 : path, _TRUNCATE); }
    }
    if (r == AddonSync::Fixed)
        gamesites::Logf(log, "addon: %s hooks samp's empty-car check (+0x6D8E) and went back to +0x6D92, inside its own jump (a crash when someone leaves a car near you) -- sent back to +0x6D96", owner);
    else
        gamesites::Logf(log, "addon: samp's empty-car check (+0x6D8E) is hooked by %s, not the way this fix knows -- left alone", owner);
    return true;
}

}  // namespace addonfix
