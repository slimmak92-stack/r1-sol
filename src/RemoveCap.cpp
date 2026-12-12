#include "RemoveCap.h"

#include <windows.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace rbcap {
namespace {

constexpr uintptr_t kList = 0x188DF8, kCount = 0x18DC18;
constexpr uintptr_t kIsRemoved = 0x9CAE0, kAdd = 0x9D210, kSweep = 0x9CC10;
constexpr uintptr_t kRpcCallQword = 0x1D0D0, kRpcCall = 0x1D0D3;

const uint8_t kIsRemovedHead[16] = { 0xA1, 0x00, 0x00, 0x00, 0x00, 0x53, 0x55, 0x56, 0x57, 0x33, 0xFF, 0x85, 0xC0, 0x74, 0x4D, 0x8B };
const uint8_t kAddHead[16]       = { 0x8B, 0x44, 0x24, 0x14, 0x8B, 0x4C, 0x24, 0x10, 0x8B, 0x54, 0x24, 0x0C, 0x56, 0x8B, 0x74, 0x24 };
const uint8_t kRpcCallLead[4]    = { 0x51, 0x52, 0x50, 0xE8 };

typedef void (__cdecl* AddFn)(int model, float x, float y, float z, float r);

Entry g_list[kCap];
int   g_n = 0;
volatile LONG g_resetWanted = 0;
bool  g_dropSaid = false;
int   g_cap = kSampCap;
const char* g_how = "none";
uintptr_t g_samp = 0;
void (*g_log)(const char*) = nullptr;
AddFn g_rpcNext = nullptr;
unsigned g_held = 0, g_refused = 0;

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(line);
}

void TakeReset() {
    if (InterlockedExchange(&g_resetWanted, 0)) { g_n = 0; g_dropSaid = false; }
}

int __cdecl IsRemoved(int model, float x, float y, float z) {
    TakeReset();
    for (int i = 0; i < g_n; i++) {
        const Entry& e = g_list[i];
        if (e.model != -1 && e.model != model) continue;
        const float dx = x - e.x, dy = y - e.y, dz = z - e.z;
        if (e.r >= 0.0f && dx * dx + dy * dy + dz * dz <= e.r * e.r) return 1;
    }
    return 0;
}

void __cdecl Add(int model, float x, float y, float z, float r) {
    TakeReset();
    reinterpret_cast<void(__cdecl*)(int, float, float, float, float)>(g_samp + kSweep)(model, x, y, z, r);
    const Entry e{ model, x, y, z, r };
    for (int i = 0; i < g_n; i++)
        if (std::memcmp(&g_list[i], &e, sizeof e) == 0) return;
    if (g_n >= kCap) {
        if (!g_dropSaid) { g_dropSaid = true; Logf("rbcap: list full (%d) -- model %d at %.1f,%.1f,%.1f and later ones not kept", kCap, model, x, y, z); }
        return;
    }
    g_list[g_n++] = e;
}

void __cdecl GuardAdd(int model, float x, float y, float z, float r) {
    const Entry e{ model, x, y, z, r };
    const SampList what = SampListDecide(reinterpret_cast<const Entry*>(g_samp + kList),
                                         *reinterpret_cast<const volatile int*>(g_samp + kCount), e);
    if (what == SampList::Held) {
        if (!g_held++) Logf("rbcap: guard: samp holds this removal already (a relog or a second copy) -- repeats are skipped");
        return;
    }
    if (what != SampList::Add) {
        if (!g_refused++)
            Logf("rbcap: guard: samp's list is %s (%d) -- model %d at %.1f,%.1f,%.1f and later new ones not added",
                 what == SampList::Full ? "full" : "already overflowed", *reinterpret_cast<const volatile int*>(g_samp + kCount), model, x, y, z);
        return;
    }
    g_rpcNext(model, x, y, z, r);
}

bool InModule(uintptr_t at, HMODULE m) {
    if (!m) return false;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(m);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const uint8_t*>(m) + dos->e_lfanew);
    const uintptr_t b = reinterpret_cast<uintptr_t>(m);
    return at >= b && at < b + nt->OptionalHeader.SizeOfImage;
}

uintptr_t JmpTarget(uintptr_t at) {
    const auto* p = reinterpret_cast<const uint8_t*>(at);
    if (p[0] != 0xE9) return 0;
    int32_t rel;
    std::memcpy(&rel, p + 1, 4);
    return at + 5 + rel;
}

bool Swap8(uintptr_t at, const uint8_t* now, const uint8_t* want) {
    if (at & 7) return false;
    DWORD old;
    if (!VirtualProtect(reinterpret_cast<void*>(at), 8, PAGE_EXECUTE_READWRITE, &old)) return false;
    LONG64 o, w;
    std::memcpy(&o, now, 8);
    std::memcpy(&w, want, 8);
    const bool ok = InterlockedCompareExchange64(reinterpret_cast<volatile LONG64*>(at), w, o) == o;
    VirtualProtect(reinterpret_cast<void*>(at), 8, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), 8);
    return ok;
}

bool Hook(uintptr_t at, void* to) {
    uint8_t now[8];
    std::memcpy(now, reinterpret_cast<const void*>(at), 8);
    uint8_t want[8];
    std::memcpy(want, now, 8);
    want[0] = 0xE9;
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(to) - (at + 5));
    std::memcpy(want + 1, &rel, 4);
    return Swap8(at, now, want);
}

bool GuardRpcCall() {
    const uintptr_t q = g_samp + kRpcCallQword;
    uint8_t now[8];
    std::memcpy(now, reinterpret_cast<const void*>(q), 8);
    if (std::memcmp(now, kRpcCallLead, 4) != 0) return false;
    int32_t rel;
    std::memcpy(&rel, now + 4, 4);
    g_rpcNext = reinterpret_cast<AddFn>(g_samp + kRpcCall + 5 + rel);
    uint8_t want[8];
    std::memcpy(want, now, 8);
    const int32_t guard = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&GuardAdd) - (g_samp + kRpcCall + 5));
    std::memcpy(want + 4, &guard, 4);
    return Swap8(q, now, want);
}

}

void Install(uintptr_t sampBase, void (*log)(const char* line)) {
    static bool s_done = false;
    if (s_done) return;
    s_done = true;
    g_log = log;
    g_samp = sampBase;
    {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(sampBase);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(sampBase + dos->e_lfanew);
        const uintptr_t image = nt->OptionalHeader.SizeOfImage;
        const uintptr_t last = kCount + 4;   // samp's 1000-entry list ends exactly at its count (kList + 1000 * 20 == kCount)
        if (!(kIsRemoved + 16 < image && kAdd + 16 < image && kRpcCall + 9 < image && last < image && kSweep < image)) {
            Logf("rbcap: samp.dll image (0x%X bytes) is too small for the 0.3.DL offsets -- not installed", static_cast<unsigned>(image));
            return;
        }
    }
    const uintptr_t isr = sampBase + kIsRemoved, add = sampBase + kAdd;

    HMODULE omp = GetModuleHandleW(L"omp-client.dll");
    if (InModule(JmpTarget(isr), omp) && InModule(JmpTarget(add), omp)) {
        g_cap = 65535; g_how = "omp";
        Logf("rbcap: omp-client.dll has samp's RemoveBuilding list -- left to it");
        return;
    }
    uint8_t head[16];
    std::memcpy(head, reinterpret_cast<const void*>(isr), 16);
    uint32_t countAt;
    std::memcpy(&countAt, head + 1, 4);
    std::memset(head + 1, 0, 4);
    if (countAt != sampBase + kCount || std::memcmp(head, kIsRemovedHead, 16) != 0
        || std::memcmp(reinterpret_cast<const void*>(add), kAddHead, 16) != 0) {
        if (GuardRpcCall()) {
            g_how = "guard";
            Logf("rbcap: samp's RemoveBuilding code is not the stock 0.3.DL (another mod?) -- samp's own %d-entry list stays, "
                 "samp's removal handler guarded (no repeats, nothing past %d)", kSampCap, kSampCap);
        } else {
            Logf("rbcap: samp's RemoveBuilding code is not the stock 0.3.DL (another mod?), nor samp's removal handler -- left at %d", kSampCap);
        }
        return;
    }

    const int had = *reinterpret_cast<const int*>(sampBase + kCount);
    const auto* old = reinterpret_cast<const Entry*>(sampBase + kList);
    for (int i = 0; i < had && i < kSampCap; i++) g_list[g_n++] = old[i];

    if (!Hook(add, reinterpret_cast<void*>(&Add))) { Logf("rbcap: could not patch Add -- left at %d", kSampCap); return; }
    if (!Hook(isr, reinterpret_cast<void*>(&IsRemoved))) {
        Logf("rbcap: could not patch IsRemoved -- Add patched, new removals miss late IPL loads");
    }
    g_cap = kCap; g_how = "list";
    Logf("rbcap: samp's RemoveBuilding list replaced: %d entries (was %d, %d carried over)", kCap, kSampCap, g_n);
}

void Reset() {
    InterlockedExchange(&g_resetWanted, 1);
}

int Cap() { return g_cap; }
const char* How() { return g_how; }

}
