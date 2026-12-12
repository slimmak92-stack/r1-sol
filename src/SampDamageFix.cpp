
#include "SampDamageFix.h"

#include <windows.h>
#include <cstdint>
#include <cstring>

#include "spike_abi.h"

namespace sampdamagefix {
namespace {

constexpr uintptr_t kFnComputeDamageResponse = 0x4B5AC0;
constexpr uintptr_t kSlot = 0x4B5ABC;
const uint8_t kJmpSlot[6] = { 0xFF, 0x25, 0xBC, 0x5A, 0x4B, 0x00 };
constexpr int kDepth = 8;

uintptr_t g_next = 0;
uintptr_t g_ebx[kDepth], g_ret[kDepth];
int g_depth = 0;

__declspec(naked) void KeepEbx() {
    __asm {
        mov edx, g_depth
        cmp edx, 8                   ; kDepth
        jae passthrough
        mov dword ptr [g_ebx + edx * 4], ebx
        pop eax
        mov dword ptr [g_ret + edx * 4], eax
        inc g_depth
        call dword ptr [g_next]
        dec g_depth
        mov edx, g_depth
        mov ebx, dword ptr [g_ebx + edx * 4]
        push dword ptr [g_ret + edx * 4]
        ret
    passthrough:
        jmp dword ptr [g_next]
    }
}

}

void Install(void (*log)(const char* line)) {
    static bool s_tried = false;
    if (s_tried) return;
    s_tried = true;
    uint8_t head[sizeof kJmpSlot] = {};
    uintptr_t next = 0;
    if (!SafeCopy(reinterpret_cast<const void*>(kFnComputeDamageResponse), head, sizeof head) || std::memcmp(head, kJmpSlot, sizeof head) != 0
        || !SafeCopy(reinterpret_cast<const void*>(kSlot), &next, sizeof next) || !next) {
        if (log) log("sampdamagefix: ComputeDamageResponse isn't samp's jump -- left as it is");
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(kSlot), sizeof next, PAGE_EXECUTE_READWRITE, &old)) {
        if (log) log("sampdamagefix: VirtualProtect failed -- left as it is");
        return;
    }
    g_next = next;
    *reinterpret_cast<volatile uintptr_t*>(kSlot) = reinterpret_cast<uintptr_t>(&KeepEbx);
    VirtualProtect(reinterpret_cast<void*>(kSlot), sizeof next, old, &old);
    if (log) log("sampdamagefix: samp's ComputeDamageResponse hook now keeps EBX");
}

}
