#pragma once
// Ported from SOLS.asi (AddonFix.h + Main.cpp EnsureAddonSyncFix): a crash in samp.dll 0.3.DL when another mod hooks samp's empty-car check.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace addonfix {

constexpr uint32_t kSampDlStamp = 0x5A6A3130;
constexpr uint32_t kHook = 0x6D8E, kBad = 0x6D92, kGood = 0x6D96;
constexpr uint8_t  kBefore[6] = { 0x0F, 0x8E, 0x62, 0xFF, 0xFF, 0xFF };
constexpr uint8_t  kStock[10] = { 0x0F, 0xB7, 0x55, 0x00, 0x39, 0x54, 0x24, 0x18, 0x75, 0x36 };

inline int ReturnSlots(const uint8_t* h, size_t n, uint32_t* out, int cap) {
    static const uint8_t kTail[] = { 0x39, 0x54, 0x24, 0x18, 0xFF, 0x25 };
    int k = 0;
    for (size_t i = 4; i + sizeof kTail + 4 <= n && k < cap; i++) {
        if (h[i - 4] != 0x0F || h[i - 3] != 0xB7 || h[i - 2] != 0x55 || std::memcmp(h + i, kTail, sizeof kTail) != 0) continue;
        std::memcpy(&out[k++], h + i + sizeof kTail, 4);
    }
    return k;
}

// Looks at samp.dll's empty-car check (samp.dll 0.3.DL R1 only, matched by its PE timestamp and code bytes). If another mod hooked it and jumps back
// to the wrong place, the stored return address is corrected. Returns true once there is nothing more to watch for (fixed, already right, foreign, or
// a different samp.dll); false while the check is still unhooked, so call it again later (about every 2 s).
bool Poll(uintptr_t sampBase, void (*log)(const char* line));

}
