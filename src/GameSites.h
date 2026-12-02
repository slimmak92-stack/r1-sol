#pragma once
// Shared by the modules ported from SOLS.asi (Backstab, DriverFire, Unbreakable, EmptyGun, StockGuards, GameTweaks).
// Every address below is GTA SA 1.0 US and was copied from the SOLS.asi source named in its comment.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "spike_abi.h"

namespace gamesites {

using LogFn = void (*)(const char* line);

inline void Logf(LogFn log, const char* fmt, ...) {
    if (!log) return;
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof line, _TRUNCATE, fmt, ap);
    va_end(ap);
    log(line);
}

constexpr uintptr_t kLocalPed  = 0xB7CD98;   // CWorld::Players[0].m_pPed (Backstab.cpp, DriverFire.cpp, EmptyGun.cpp)
constexpr uintptr_t kPlayerPed = 0xB6F5F0;   // player ped global read by the swim cap (Main.cpp SwimResistanceCapped)

inline void* LocalPed() { return *reinterpret_cast<void* const*>(kLocalPed); }

// true if the bytes at `at` equal `want` (unreadable memory counts as "no").
inline bool HeadIs(uintptr_t at, const uint8_t* want, size_t n) {
    uint8_t got[32] = {};
    return n <= sizeof got && SafeCopy(reinterpret_cast<const void*>(at), got, n) && std::memcmp(got, want, n) == 0;
}

// `site` must hold an E8 rel32 call; gives its target.
inline bool ReadCallTarget(uintptr_t site, uintptr_t& target) {
    uint8_t b[5] = {};
    if (!SafeCopy(reinterpret_cast<const void*>(site), b, sizeof b) || b[0] != 0xE8) return false;
    int32_t rel = 0;
    std::memcpy(&rel, b + 1, sizeof rel);
    target = static_cast<uintptr_t>(static_cast<intptr_t>(site) + 5 + rel);
    return true;
}

inline bool WriteCallTarget(uintptr_t site, uintptr_t target) {
    const int32_t rel = static_cast<int32_t>(static_cast<intptr_t>(target) - static_cast<intptr_t>(site) - 5);
    void* at = reinterpret_cast<void*>(site + 1);
    DWORD old = 0, tmp = 0;
    if (!VirtualProtect(at, sizeof rel, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(at, &rel, sizeof rel);
    VirtualProtect(at, sizeof rel, old, &tmp);
    FlushInstructionCache(GetCurrentProcess(), at, sizeof rel);
    return true;
}

// Overwrites n bytes of code (n <= 16) after checking nothing but the caller's own signature test.
inline bool WriteCode(uintptr_t at, const uint8_t* bytes, size_t n) {
    void* p = reinterpret_cast<void*>(at);
    DWORD old = 0, tmp = 0;
    if (n == 0 || n > 16 || !VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(p, bytes, n);
    VirtualProtect(p, n, old, &tmp);
    FlushInstructionCache(GetCurrentProcess(), p, n);
    return true;
}

// The game's live CModelInfo pointer array. SA-MP and limit adjusters move it, so the operand of the instruction
// that loads it is read first (SOLS.asi Main.cpp LiveModelInfoPtrs); the stock array is the fallback (core/Addresses.h kStockModelPtrs).
constexpr uintptr_t kModelPtrsOperand = 0x408897;
constexpr uintptr_t kStockModelPtrs   = 0xA9B0C8;

inline void** ModelInfoTable() {
    void** p = nullptr;
    if (!SafeRead(reinterpret_cast<const void*>(kModelPtrsOperand), p) || !p) return reinterpret_cast<void**>(kStockModelPtrs);
    return p;
}

}  // namespace gamesites
