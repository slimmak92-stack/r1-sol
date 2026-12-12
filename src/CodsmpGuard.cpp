
#include "CodsmpGuard.h"

#include <windows.h>
#include <safetyhook.hpp>
#include <psapi.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace codsmpguard {
namespace {

using CreateFileAFn = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);

constexpr int     kMaxHooks = 4;
constexpr int     kMaxModules = 512;
CRITICAL_SECTION  g_lock;
SafetyHookInline  g_hooks[kMaxHooks];
CreateFileAFn     g_entry = nullptr;
bool              g_active = false;
int               g_hookCount = 0;
bool              g_saidNone = false;
HMODULE           g_scanned[kMaxModules];
int               g_scannedN = 0;
HMODULE           g_routed[kMaxModules];
int               g_routedN = 0;
SRWLOCK           g_installLock = SRWLOCK_INIT;

constexpr int     kLoopDepth = 16;
void            (*g_log)(const char* line) = nullptr;
char              g_hookName[kMaxHooks][40];
thread_local int     t_depth = 0;
thread_local uint8_t t_path[8];
volatile LONG     g_loopSaid = 0;

void SayLoop() {
    if (!g_log || InterlockedExchange(&g_loopSaid, 1) != 0) return;
    char line[256];
    int used = _snprintf_s(line, sizeof line, _TRUNCATE, "codsmp guard: CreateFileA hook LOOP, %d deep on one thread:", kLoopDepth);
    for (int i = 0; i < 8 && used > 0 && static_cast<size_t>(used) < sizeof line; i++) {
        const int w = _snprintf_s(line + used, sizeof line - used, _TRUNCATE, "%s%s", i ? " ->" : "", g_hookName[t_path[i]]);
        if (w < 0) break;
        used += w;
    }
    g_log(line);
}

HANDLE WINAPI Gate(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE templ) {
    EnterCriticalSection(&g_lock);
    HANDLE h = g_entry(name, access, share, sa, disposition, flags, templ);
    LeaveCriticalSection(&g_lock);
    return h;
}

template <int N>
HANDLE WINAPI Guarded(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE templ) {
    EnterCriticalSection(&g_lock);
    if (t_depth < 8) t_path[t_depth] = N;
    if (++t_depth == kLoopDepth) SayLoop();
    HANDLE h = g_hooks[N].original<CreateFileAFn>()(name, access, share, sa, disposition, flags, templ);
    --t_depth;
    LeaveCriticalSection(&g_lock);
    return h;
}
void* const kDetours[kMaxHooks] = { reinterpret_cast<void*>(&Guarded<0>), reinterpret_cast<void*>(&Guarded<1>),
                                    reinterpret_cast<void*>(&Guarded<2>), reinterpret_cast<void*>(&Guarded<3>) };

void Logf(void (*log)(const char*), const char* fmt, ...) {
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof line, _TRUNCATE, fmt, ap);
    va_end(ap);
    log(line);
}

bool Wrap(int k, uint8_t* target) {
    g_hooks[k] = safetyhook::create_inline(static_cast<void*>(target), kDetours[k]);
    return static_cast<bool>(g_hooks[k]);
}

const IMAGE_NT_HEADERS32* Nt(const uint8_t* base) {
    return reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
}

uint8_t* ImportSlot(const uint8_t* base) {
    const IMAGE_DATA_DIRECTORY& dir = Nt(base)->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return nullptr;
    for (const auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); d->Name; d++) {
        if (_stricmp(reinterpret_cast<const char*>(base + d->Name), "kernel32.dll") != 0) continue;
        if (!d->OriginalFirstThunk) continue;
        const auto* names = reinterpret_cast<const IMAGE_THUNK_DATA32*>(base + d->OriginalFirstThunk);
        for (DWORD k = 0; names[k].u1.AddressOfData; k++) {
            if (names[k].u1.Ordinal & IMAGE_ORDINAL_FLAG32) continue;
            const auto* byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names[k].u1.AddressOfData);
            if (strcmp(reinterpret_cast<const char*>(byName->Name), "CreateFileA") == 0)
                return const_cast<uint8_t*>(base) + d->FirstThunk + 4 * k;
        }
    }
    return nullptr;
}

const uint8_t* FindHook(const uint8_t* base) {
    const uint8_t* slot = ImportSlot(base);
    if (!slot) return nullptr;
    const auto* nt = Nt(base);
    const auto* sec = IMAGE_FIRST_SECTION(nt);
    const uint8_t* found = nullptr;
    for (WORD s = 0; s < nt->FileHeader.NumberOfSections; s++, sec++) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        const uint8_t* p = base + sec->VirtualAddress;
        const size_t n = sec->Misc.VirtualSize;
        for (size_t i = 0; i + 6 + 0x80 < n; i++) {
            if (p[i] != 0xFF || p[i + 1] != 0x15 || *reinterpret_cast<const uint32_t*>(p + i + 2) != reinterpret_cast<uintptr_t>(slot)) continue;
            bool rehook = false;
            for (size_t j = i + 6; j < i + 0x80 && !rehook; j++) rehook = p[j] == 0xC6 && p[j + 1] == 0x06 && p[j + 2] == 0xE9;
            if (!rehook) continue;
            for (size_t b = i; b > 0 && i - b < 0x400; b--)
                if (p[b - 1] == 0xCC && p[b] == 0x55 && p[b + 1] == 0x8B && p[b + 2] == 0xEC) {
                    if (found && found != p + b) return nullptr;
                    found = p + b;
                    break;
                }
        }
    }
    return found;
}

const uint8_t* SafeFindHook(const uint8_t* base) {
    __try { return FindHook(base); } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

int Route(const uint8_t* base) {
    __try {
        uint8_t* slot = ImportSlot(base);
        if (!slot) return 0;
        auto* cell = reinterpret_cast<void* volatile*>(slot);
        if (*cell == reinterpret_cast<void*>(&Gate)) return 0;
        if (*cell != reinterpret_cast<void*>(g_entry)) return 0;
        DWORD old = 0;
        if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old)) return -1;
        InterlockedExchangePointer(reinterpret_cast<void* volatile*>(cell), reinterpret_cast<void*>(&Gate));
        VirtualProtect(slot, 4, old, &old);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}

bool Routed(HMODULE m) {
    for (int i = 0; i < g_routedN; i++) if (g_routed[i] == m) return true;
    return false;
}

bool Scanned(HMODULE m) {
    for (int i = 0; i < g_scannedN; i++) if (g_scanned[i] == m) return true;
    return false;
}

const wchar_t* FileOf(HMODULE m, wchar_t* path) {
    if (!GetModuleFileNameW(m, path, MAX_PATH)) return L"?";
    const wchar_t* f = wcsrchr(path, L'\\');
    return f ? f + 1 : path;
}

}

void ScanOne(HMODULE mod, void (*log)(const char* line)) {
    if (Scanned(mod) || g_scannedN >= kMaxModules) return;
    g_scanned[g_scannedN++] = mod;
    if (g_hookCount >= kMaxHooks) return;
    wchar_t path[MAX_PATH], sysdir[MAX_PATH] = {};
    if (!GetModuleFileNameW(mod, path, MAX_PATH)) return;
    const UINT sysLen = GetSystemWindowsDirectoryW(sysdir, MAX_PATH);
    if (sysLen && _wcsnicmp(path, sysdir, sysLen) == 0) return;
    const auto* base = reinterpret_cast<const uint8_t*>(mod);
    const uint8_t* hook = SafeFindHook(base);
    if (!hook) return;
    if (!g_active) { InitializeCriticalSection(&g_lock); g_active = true; }
    const unsigned rva = static_cast<unsigned>(hook - base);
    _snprintf_s(g_hookName[g_hookCount], sizeof g_hookName[0], _TRUNCATE, "%ls", FileOf(mod, path));
    if (Wrap(g_hookCount, const_cast<uint8_t*>(hook))) {
        Logf(log, "codsmp guard: %s's CreateFileA hook (+0x%X) found, taken one thread at a time", g_hookName[g_hookCount], rva);
        g_hookCount++;
    } else {
        Logf(log, "codsmp guard: %s's CreateFileA hook (+0x%X) found, could not be wrapped", g_hookName[g_hookCount], rva);
    }
}

void InstallLocked(void (*log)(const char* line)) {
    HMODULE mods[kMaxModules];
    DWORD need = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need)) return;
    const int n = static_cast<int>(need / sizeof(HMODULE)) < kMaxModules ? static_cast<int>(need / sizeof(HMODULE)) : kMaxModules;

    if (!g_entry) g_entry = reinterpret_cast<CreateFileAFn>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CreateFileA"));
    if (!g_entry) return;
    g_log = log;

    for (int m = 0; m < n; m++) ScanOne(mods[m], log);
    if (!g_active) {
        if (!g_saidNone) { g_saidNone = true; log("codsmp guard: no unhook-call-rehook CreateFileA hook in this game (yet) -- nothing to do"); }
        return;
    }

    char names[200] = {};
    int routed = 0, failed = 0;
    for (int m = 0; m < n && g_routedN < kMaxModules; m++) {
        if (Routed(mods[m])) continue;
        g_routed[g_routedN++] = mods[m];
        const int r = Route(reinterpret_cast<const uint8_t*>(mods[m]));
        if (r < 0) { failed++; continue; }
        if (r == 0) continue;
        routed++;
        wchar_t path[MAX_PATH];
        char one[64];
        _snprintf_s(one, sizeof one, _TRUNCATE, "%s%ls", names[0] ? ", " : "", FileOf(mods[m], path));
        strncat_s(names, sizeof names, one, _TRUNCATE);
    }
    if (routed || failed) Logf(log, "codsmp guard: CreateFileA of %d module(s) through one gate (%s)%s", routed, names, failed ? ", some could not be" : "");
}

void Install(void (*log)(const char* line)) {
    AcquireSRWLockExclusive(&g_installLock);
    InstallLocked(log);
    ReleaseSRWLockExclusive(&g_installLock);
}

void OnLoaded(void* module) {
    if (!g_log || !module || !TryAcquireSRWLockExclusive(&g_installLock)) return;
    ScanOne(static_cast<HMODULE>(module), g_log);
    ReleaseSRWLockExclusive(&g_installLock);
}

}
