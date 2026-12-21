// Ports of SilentPatch for SA byte patches (SilentPatchSA.cpp, GTA SA 1.0 US block). Addresses and expected bytes are copied
// from there. A patch is only written if the bytes it replaces are exactly what stock 1.0 US has, so another mod or a
// different exe leaves it alone.
#include "SilentFixes.h"
#include "GameSites.h"

#include <windows.h>
#include <array>
#include <cstdint>
#include <cstring>

namespace silentfixes {
namespace {

using gamesites::Logf;

struct Cfg {
    bool streamLists  = true;    // streamed entity linked lists 12000 -> 15000
    bool rhinoLights  = true;    // Rhino (model 432) gets working lights again
    bool skipSplash   = false;   // skip the intro splash screens
    bool desktopHz    = false;   // use the desktop refresh rate instead of a fixed 60 Hz
    bool rotorAlpha   = true;    // blurred heli rotors / plane propellers drawn with proper alpha
    bool skinPipeline = true;    // skinned objects (parachute) no longer get the building day/night pipeline
    bool cdStream     = true;    // CdStream data race (streaming thread vs game thread) fixed with a lock + wait object
    bool shadowAlpha  = true;    // static + stored shadows rendered with alpha test off
    bool dirFromSun   = false;   // directional light follows the timecycle sun vector (SilentPatch DirectionalFromSun)
} g_cfg;

bool Dword(uintptr_t at, uint32_t& v) { return SafeRead(reinterpret_cast<const void*>(at), v); }

// CStreaming entity linked lists. SilentPatch: only raised if they are still the stock 12000 (limit adjusters win).
void StreamLists(gamesites::LogFn log) {
    constexpr uintptr_t kA = 0x5B8E55, kB = 0x5B8EB0;
    uint32_t a = 0, b = 0;
    if (!Dword(kA, a) || !Dword(kB, b)) { Logf(log, "silentfixes: stream lists: cannot read 0x%X / 0x%X", (unsigned)kA, (unsigned)kB); return; }
    if (a != 12000 || b != 12000) { Logf(log, "silentfixes: stream lists: already changed (%u / %u) -- left alone", a, b); return; }
    const uint32_t v = 15000;
    uint8_t bytes[4];
    std::memcpy(bytes, &v, 4);
    if (gamesites::WriteCode(kA, bytes, 4) && gamesites::WriteCode(kB, bytes, 4)) Logf(log, "silentfixes: stream lists 12000 -> 15000");
    else Logf(log, "silentfixes: stream lists: write failed");
}

// III/VC leftover: `cmp ax, 0x1B0` (66 3D B0 01) in the light code compares the model id against Rhino... change the
// constant to -2 (never matches) as SilentPatch does. Both sites must still be the stock instruction.
void RhinoLights(gamesites::LogFn log) {
    constexpr uintptr_t kS1 = 0x6A2EAB, kS2 = 0x6ABC81;
    const uint8_t want[4] = { 0x66, 0x3D, 0xB0, 0x01 };
    if (!gamesites::HeadIs(kS1, want, 4) || !gamesites::HeadIs(kS2, want, 4)) { Logf(log, "silentfixes: rhino lights: bytes differ -- left alone"); return; }
    const uint8_t fe[2] = { 0xFE, 0xFF };   // int16 -2
    if (gamesites::WriteCode(kS1 + 2, fe, 2) && gamesites::WriteCode(kS2 + 2, fe, 2)) Logf(log, "silentfixes: rhino lights on");
    else Logf(log, "silentfixes: rhino lights: write failed");
}

// Intro splashes: 0x748AA8 is the start of the splash case in the game-state switch (push ebx / push edi / call ...).
// SilentPatch writes `jmp +0x3D` (EB 3D) there, which lands on 0x748AE7 (`mov [0xC8D4C0], edi`), past the two splash draws.
// Checked against a real 1.0 US exe: the case head and the landing bytes must both be stock.
void SkipSplash(gamesites::LogFn log) {
    constexpr uintptr_t kAt = 0x748AA8, kLand = 0x748AE7;
    const uint8_t head[3] = { 0x53, 0x57, 0xE8 }, land[2] = { 0x89, 0x3D };
    if (gamesites::HeadIs(kAt, std::array<uint8_t, 2>{ 0xEB, 0x3D }.data(), 2)) { Logf(log, "silentfixes: skip splash: already patched -- left alone"); return; }
    if (!gamesites::HeadIs(kAt, head, 3) || !gamesites::HeadIs(kLand, land, 2)) { Logf(log, "silentfixes: skip splash: bytes differ (not stock 1.0 US?) -- left alone"); return; }
    const uint8_t jmp[2] = { 0xEB, 0x3D };
    if (gamesites::WriteCode(kAt, jmp, 2)) Logf(log, "silentfixes: intro splashes skipped");
    else Logf(log, "silentfixes: skip splash: write failed");
}

// Refresh rate: the stock picker targets 60 Hz. SilentPatch replaces it with `xor eax, eax / retn` (0 = desktop rate).
// Framerate Vigilante changes the same code, so both stock signatures must match.
void DesktopHz(gamesites::LogFn log) {
    constexpr uintptr_t kFn = 0x7460A0, kCmp = 0x74612A;
    const uint8_t fnHead[3] = { 0x83, 0xEC, 0x10 }, cmp60[3] = { 0x83, 0xF8, 0x3C };
    if (!gamesites::HeadIs(kFn, fnHead, 3) || !gamesites::HeadIs(kCmp, cmp60, 3)) { Logf(log, "silentfixes: desktop refresh: code differs (another mod?) -- left alone"); return; }
    const uint8_t ret0[3] = { 0x31, 0xC0, 0xC3 };
    if (gamesites::WriteCode(kFn, ret0, 3)) Logf(log, "silentfixes: desktop refresh rate on (needs a game restart to change mode)");
    else Logf(log, "silentfixes: desktop refresh: write failed");
}


// ---------------------------------------------------------------------------------------------------------------------------
// RenderWare access. The game calls RwRenderStateSet / RwRenderStateGet through the engine table at [0xC97B24]: set at +0x20,
// get at +0x24 (cdecl). Checked on a real 1.0 US exe (`push 0 / push 0x1E / call [edx+0x20]`).
constexpr uintptr_t kRwEngine = 0xC97B24;
constexpr int kRsVertexAlphaEnable = 12, kRsAlphaTestFunctionRef = 30;

using RsSetFn = int(__cdecl*)(int state, void* value);
using RsGetFn = int(__cdecl*)(int state, void** value);
using AtomicCb = void*(__cdecl*)(void* atomic);
using AtomicSetCb = void*(__cdecl*)(void* atomic, void* data);

bool RsFns(RsSetFn& set, RsGetFn& get) {
    uintptr_t inst = 0;
    if (!SafeRead(reinterpret_cast<const void*>(kRwEngine), inst) || !inst) return false;
    return SafeRead(reinterpret_cast<const void*>(inst + 0x20), set) && SafeRead(reinterpret_cast<const void*>(inst + 0x24), get) && set && get;
}

// Saves the two render states, forces "alpha ref 0 + vertex alpha on", puts the old values back on scope exit.
struct AlphaScope {
    RsSetFn set = nullptr; RsGetFn get = nullptr; void* oldRef = nullptr; void* oldVa = nullptr; bool ok = false;
    AlphaScope() {
        ok = RsFns(set, get);
        if (!ok) return;
        get(kRsAlphaTestFunctionRef, &oldRef); get(kRsVertexAlphaEnable, &oldVa);
        set(kRsAlphaTestFunctionRef, nullptr); set(kRsVertexAlphaEnable, reinterpret_cast<void*>(1));
    }
    ~AlphaScope() { if (ok) { set(kRsAlphaTestFunctionRef, oldRef); set(kRsVertexAlphaEnable, oldVa); } }
};

constexpr uintptr_t kFnGetFrameNodeName = 0x72FB30;   // const char* (cdecl)(RwFrame*); a jmp stub in HOODLUM exes, still callable
constexpr uintptr_t kFnSetAtomicRenderCb = 0x7328A0;  // RpAtomicSetRenderCallBack(atomic, cb) -> atomic+0x48, 0 = default 0x7491C0
constexpr uintptr_t kFnAtomicDefaultRender = 0x7491C0;

const char* FrameName(void* atomic) {
    void* frame = nullptr;
    if (!SafeRead(reinterpret_cast<const char*>(atomic) + 4, frame) || !frame) return nullptr;
    return reinterpret_cast<const char*(__cdecl*)(void*)>(kFnGetFrameNodeName)(frame);
}
bool NameHas(void* atomic, const char* part) { const char* n = FrameName(atomic); return n && std::strstr(n, part); }
bool NameIs(void* atomic, const char* want) { const char* n = FrameName(atomic); return n && std::strcmp(n, want) == 0; }
void SetRenderCb(void* atomic, AtomicCb cb) { reinterpret_cast<void(__cdecl*)(void*, void*)>(kFnSetAtomicRenderCb)(atomic, reinterpret_cast<void*>(cb)); }

// ---- blurred rotors / propellers ------------------------------------------------------------------------------------------
AtomicCb g_orgImm = nullptr;    // callback pointer stored as an immediate at the "non-fallback" sites (0x732B30)
AtomicCb g_orgCall = nullptr;   // target of the call at the "fallback" sites (0x7491C0)
AtomicCb g_cbBigVeh = nullptr, g_cbRotor = nullptr, g_cbTail = nullptr;
AtomicSetCb g_orgSetBig = nullptr, g_orgSetHeli = nullptr;

void* __cdecl HeliRotorImm(void* a)  { AlphaScope s; return g_orgImm(a); }
void* __cdecl HeliRotorCall(void* a) { AlphaScope s; return g_orgCall(a); }
void* __cdecl PlanePropImm(void* a)  { if (NameHas(a, "_prop")) { AlphaScope s; return g_orgImm(a); } return g_orgImm(a); }
void* __cdecl PlanePropCall(void* a) { if (NameHas(a, "_prop")) { AlphaScope s; return g_orgCall(a); } return g_orgCall(a); }

// We do our setup after the game's, to override its decision.
void* __cdecl SetCbBigVehicle(void* atomic, void* data) {
    void* r = g_orgSetBig(atomic, data);
    if (NameHas(atomic, "_prop")) SetRenderCb(atomic, g_cbBigVeh);
    return r;
}
void* __cdecl SetCbHeli(void* atomic, void* data) {
    void* r = g_orgSetHeli(atomic, data);
    if (NameIs(atomic, "static_rotor")) SetRenderCb(atomic, g_cbRotor);
    else if (NameIs(atomic, "static_rotor2")) SetRenderCb(atomic, g_cbTail);
    return r;
}

bool ImmIs(uintptr_t at, uint32_t want) { uint32_t v = 0; return SafeRead(reinterpret_cast<const void*>(at), v) && v == want; }
bool PushImm(uintptr_t at, uint32_t& out) { uint8_t op = 0; return SafeRead(reinterpret_cast<const void*>(at), op) && op == 0x68 && SafeRead(reinterpret_cast<const void*>(at + 1), out); }
bool WriteU32(uintptr_t at, uint32_t v) { uint8_t b[4]; std::memcpy(b, &v, 4); return gamesites::WriteCode(at, b, 4); }
template <class T> uint32_t U32(T p) { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p)); }

void RotorAlpha(gamesites::LogFn log) {
    // immediate-pointer sites: `mov [esp+x], 0x732B30` (C7 44 24 xx imm32); call sites: call 0x7491C0
    constexpr uintptr_t kImm[]  = { 0x7341D9, 0x734127, 0x73445E };
    constexpr uintptr_t kCall[] = { 0x73421D, 0x73414D, 0x73448C };
    constexpr uintptr_t kPlaneImm = 0x73445E, kPlaneCall = 0x73448C;
    uint32_t imm = 0;
    if (!SafeRead(reinterpret_cast<const void*>(kImm[0]), imm) || imm == 0) { Logf(log, "silentfixes: rotor alpha: cannot read 0x%X", (unsigned)kImm[0]); return; }
    for (uintptr_t a : kImm) {
        uint8_t pre[4] = {};
        if (!ImmIs(a, imm) || !SafeCopy(reinterpret_cast<const void*>(a - 4), pre, 4) || pre[0] != 0xC7 || pre[1] != 0x44 || pre[2] != 0x24) { Logf(log, "silentfixes: rotor alpha: site 0x%X differs -- left alone", (unsigned)a); return; }
    }
    for (uintptr_t a : kCall) {
        uintptr_t t = 0;
        if (!gamesites::ReadCallTarget(a, t) || t != kFnAtomicDefaultRender) { Logf(log, "silentfixes: rotor alpha: call 0x%X is not a call to 0x%X -- left alone", (unsigned)a, (unsigned)kFnAtomicDefaultRender); return; }
    }
    uint32_t cbBig = 0, setBig = 0, cbRotor = 0, cbTail = 0, setHeli = 0;
    if (!PushImm(0x4C797A, cbBig) || !PushImm(0x4C7B76, setBig) || !PushImm(0x4C7898, cbRotor) || !PushImm(0x4C78B1, cbTail) || !PushImm(0x4C7B53, setHeli)) {
        Logf(log, "silentfixes: rotor alpha: vehicle callback setup code differs -- left alone"); return;
    }
    uint8_t first = 0;
    if (!SafeRead(reinterpret_cast<const void*>(kFnGetFrameNodeName), first) || (first != 0xE9 && first != 0x55 && first != 0xA1)) { Logf(log, "silentfixes: rotor alpha: 0x%X does not look like GetFrameNodeName -- left alone", (unsigned)kFnGetFrameNodeName); return; }

    g_orgImm = reinterpret_cast<AtomicCb>(static_cast<uintptr_t>(imm));
    g_orgCall = reinterpret_cast<AtomicCb>(kFnAtomicDefaultRender);
    g_cbBigVeh = reinterpret_cast<AtomicCb>(static_cast<uintptr_t>(cbBig));
    g_cbRotor = reinterpret_cast<AtomicCb>(static_cast<uintptr_t>(cbRotor));
    g_cbTail = reinterpret_cast<AtomicCb>(static_cast<uintptr_t>(cbTail));
    g_orgSetBig = reinterpret_cast<AtomicSetCb>(static_cast<uintptr_t>(setBig));
    g_orgSetHeli = reinterpret_cast<AtomicSetCb>(static_cast<uintptr_t>(setHeli));

    bool ok = true;
    for (uintptr_t a : kImm) ok &= WriteU32(a, U32(a == kPlaneImm ? static_cast<AtomicCb>(&PlanePropImm) : static_cast<AtomicCb>(&HeliRotorImm)));
    for (uintptr_t a : kCall) ok &= gamesites::WriteCallTarget(a, reinterpret_cast<uintptr_t>(a == kPlaneCall ? static_cast<AtomicCb>(&PlanePropCall) : static_cast<AtomicCb>(&HeliRotorCall)));
    ok &= WriteU32(0x4C7B76 + 1, U32(reinterpret_cast<void*>(&SetCbBigVehicle)));
    ok &= WriteU32(0x4C7B53 + 1, U32(reinterpret_cast<void*>(&SetCbHeli)));
    Logf(log, ok ? "silentfixes: rotor / propeller alpha on" : "silentfixes: rotor alpha: a write failed (partly applied)");
}

// ---- skinned objects must not get the building pipeline --------------------------------------------------------------------
AtomicCb g_orgBuildingSetup = nullptr;
void* __cdecl BuildingSetupSkinned(void* atomic) {
    void* pipe = nullptr; uint32_t id = 0;
    if (SafeRead(reinterpret_cast<const char*>(atomic) + 0x6C, pipe) && pipe && SafeRead(reinterpret_cast<const char*>(pipe) + 0x2C, id) && id == 0x116) return atomic;   // rwID_SKINPLUGIN
    return g_orgBuildingSetup(atomic);
}
void SkinPipeline(gamesites::LogFn log) {
    constexpr uintptr_t kSite = 0x5D7F1E, kFn = 0x5D71C0;
    uintptr_t t = 0;
    if (!gamesites::ReadCallTarget(kSite, t) || t != kFn) { Logf(log, "silentfixes: skin pipeline: 0x%X is not a call to 0x%X -- left alone", (unsigned)kSite, (unsigned)kFn); return; }
    g_orgBuildingSetup = reinterpret_cast<AtomicCb>(t);
    if (gamesites::WriteCallTarget(kSite, reinterpret_cast<uintptr_t>(&BuildingSetupSkinned))) Logf(log, "silentfixes: skinned objects skip the building pipeline");
    else Logf(log, "silentfixes: skin pipeline: write failed");
}

// ---- directional light follows the sun -------------------------------------------------------------------------------------
struct Vec3f { float x, y, z; };
Vec3f g_curSun{ 0, 0, 1 };
const Vec3f* g_sunVecs = nullptr; const int* g_sunIdx = nullptr; const Vec3f* g_stockDir = nullptr;
void(__cdecl* g_orgSetLights)(void*) = nullptr;
void __cdecl SetLightsSun(void* world) {
    int idx = 0;
    if (g_sunIdx && SafeRead(g_sunIdx, idx) && idx >= 0 && idx < 32 && SafeRead(&g_sunVecs[idx], g_curSun)) {}
    else if (g_stockDir) SafeRead(g_stockDir, g_curSun);
    g_orgSetLights(world);
}
void DirectionalFromSun(gamesites::LogFn log) {
    const uint8_t lea[3] = { 0x8D, 0x0C, 0x85 }, movEax[1] = { 0xA1 }, fstp[2] = { 0xD9, 0x1D }, movEcx[2] = { 0x8B, 0x0D }, movEdx[2] = { 0x8B, 0x15 };
    uintptr_t t = 0;
    if (!gamesites::HeadIs(0x6FC5B7, lea, 3) || !gamesites::HeadIs(0x6FC632, movEax, 1) || !gamesites::HeadIs(0x5BC040, fstp, 2) ||
        !gamesites::HeadIs(0x735618, movEcx, 2) || !gamesites::HeadIs(0x73561E, movEdx, 2) || !gamesites::HeadIs(0x735624, movEax, 1) || !gamesites::ReadCallTarget(0x53E997, t)) {
        Logf(log, "silentfixes: directional light: code differs -- left alone"); return;
    }
    uint32_t pv = 0, pi = 0, pd = 0;
    if (!SafeRead(reinterpret_cast<const void*>(0x6FC5B7 + 3), pv) || !SafeRead(reinterpret_cast<const void*>(0x6FC632 + 1), pi) || !SafeRead(reinterpret_cast<const void*>(0x5BC040 + 2), pd) || !pv || !pi || !pd) { Logf(log, "silentfixes: directional light: cannot read operands"); return; }
    g_sunVecs = reinterpret_cast<const Vec3f*>(static_cast<uintptr_t>(pv)); g_sunIdx = reinterpret_cast<const int*>(static_cast<uintptr_t>(pi)); g_stockDir = reinterpret_cast<const Vec3f*>(static_cast<uintptr_t>(pd));
    g_orgSetLights = reinterpret_cast<void(__cdecl*)(void*)>(t);
    bool ok = gamesites::WriteCallTarget(0x53E997, reinterpret_cast<uintptr_t>(&SetLightsSun));
    ok &= WriteU32(0x735618 + 2, U32(&g_curSun.x)); ok &= WriteU32(0x73561E + 2, U32(&g_curSun.y)); ok &= WriteU32(0x735624 + 1, U32(&g_curSun.z));
    Logf(log, ok ? "silentfixes: directional light follows the sun" : "silentfixes: directional light: a write failed");
}


// ---- shadows drawn with alpha test on (static + stored shadows) ---------------------------------------------------------------
// Both calls sit in the render list at 0x53E0C3 / 0x53E0C8. The alpha test function (state 0x1D) is set to ALWAYS (8) around
// them, like `push 8 / push 0x1D / call [engine+0x20]` elsewhere in the exe.
constexpr int kRsAlphaTestFunction = 0x1D;
void(__cdecl* g_orgStatic)() = nullptr; void(__cdecl* g_orgStored)() = nullptr;
void ShadowCall(void(__cdecl* fn)()) {
    RsSetFn set = nullptr; RsGetFn get = nullptr; void* old = nullptr;
    const bool ok = RsFns(set, get);
    if (ok) { get(kRsAlphaTestFunction, &old); set(kRsAlphaTestFunction, reinterpret_cast<void*>(8)); }
    fn();
    if (ok) set(kRsAlphaTestFunction, old);
}
void __cdecl StaticShadowsFixed() { ShadowCall(g_orgStatic); }
void __cdecl StoredShadowsFixed() { ShadowCall(g_orgStored); }
void ShadowAlpha(gamesites::LogFn log) {
    uintptr_t ts = 0, td = 0;
    if (!gamesites::ReadCallTarget(0x53E0C3, ts) || !gamesites::ReadCallTarget(0x53E0C8, td) || td != 0x70A960 || ts != 0x708300) { Logf(log, "silentfixes: shadow alpha: calls differ (SSE / other mod?) -- left alone"); return; }
    g_orgStatic = reinterpret_cast<void(__cdecl*)()>(ts); g_orgStored = reinterpret_cast<void(__cdecl*)()>(td);
    const bool ok = gamesites::WriteCallTarget(0x53E0C3, reinterpret_cast<uintptr_t>(&StaticShadowsFixed)) & gamesites::WriteCallTarget(0x53E0C8, reinterpret_cast<uintptr_t>(&StoredShadowsFixed));
    Logf(log, ok ? "silentfixes: static / stored shadows without alpha test" : "silentfixes: shadow alpha: a write failed");
}

// ---- CdStream data race ----------------------------------------------------------------------------------------------------
// The streaming thread zeroes `sectorsToRead` and the game thread waits on it without a lock; SilentPatch puts both under one
// critical section and waits on a condition variable (semaphore fallback on XP). Layout of one 0x30-byte stream record:
// +4 sectorsToRead, +0xD locked, +0xE inUse, +0x10 status, +0x14 sync object (semaphore handle / CONDITION_VARIABLE).
namespace cd {
struct Stream { uint32_t sectorOffset, sectorsToRead; void* buf; uint8_t fieldC, locked, inUse, fieldF; uint32_t status; void* sync; void* hFile; OVERLAPPED ov; };
static_assert(sizeof(void*) != 4 || sizeof(Stream) == 0x30, "CdStream record must be 0x30 bytes");

CRITICAL_SECTION g_cs;
struct Lock { Lock() { EnterCriticalSection(&g_cs); } ~Lock() { LeaveCriticalSection(&g_cs); } void Unlock() { LeaveCriticalSection(&g_cs); } void Relock() { EnterCriticalSection(&g_cs); } };

using InitFn = void*(__stdcall*)();
using SyncFn = DWORD(__stdcall*)(Stream*);
using VoidStreamFn = void(__stdcall*)(Stream*);
InitFn g_init = nullptr; SyncFn g_sync = nullptr; VoidStreamFn g_thread = nullptr, g_shutdown = nullptr;
// the patched game code calls through the address of these variables
InitFn* const pInit = &g_init; SyncFn* const pSync = &g_sync; VoidStreamFn* const pThread = &g_thread;

// semaphore flavour (no condition variables)
void* __stdcall SemaInit() { return CreateSemaphoreA(nullptr, 0, 2, nullptr); }
void __stdcall SemaShutdown(Stream* s) { CloseHandle(s->sync); }
DWORD __stdcall SemaSync(Stream* s) {
    Lock l;
    if (s->sectorsToRead != 0) { s->locked = 1; l.Unlock(); WaitForSingleObject(s->sync, INFINITE); l.Relock(); }
    s->inUse = 0;
    return s->status;
}
void __stdcall SemaThread(Stream* s) { Lock l; s->sectorsToRead = 0; if (s->locked != 0) ReleaseSemaphore(s->sync, 1, nullptr); s->inUse = 0; }

// condition variable flavour
using CvInitFn = void(WINAPI*)(void*); using CvSleepFn = BOOL(WINAPI*)(void*, CRITICAL_SECTION*, DWORD); using CvWakeFn = void(WINAPI*)(void*);
CvInitFn pCvInit = nullptr; CvSleepFn pCvSleep = nullptr; CvWakeFn pCvWake = nullptr;
bool CvLoad() {
    HMODULE k = GetModuleHandleA("kernel32.dll");
    if (!k) return false;
    pCvInit = reinterpret_cast<CvInitFn>(GetProcAddress(k, "InitializeConditionVariable"));
    pCvSleep = reinterpret_cast<CvSleepFn>(GetProcAddress(k, "SleepConditionVariableCS"));
    pCvWake = reinterpret_cast<CvWakeFn>(GetProcAddress(k, "WakeConditionVariable"));
    return pCvInit && pCvSleep && pCvWake;
}
void* __stdcall CvInit() { void* cv = nullptr; pCvInit(&cv); return cv; }
void __stdcall CvShutdown(Stream*) {}
DWORD __stdcall CvSync(Stream* s) {
    Lock l;
    while (s->sectorsToRead != 0) pCvSleep(&s->sync, &g_cs, INFINITE);
    s->inUse = 0;
    return s->status;
}
void __stdcall CvThread(Stream* s) { Lock l; s->sectorsToRead = 0; pCvWake(&s->sync); s->inUse = 0; }

void __stdcall ShutdownStub(Stream* streams, uint32_t idx) { g_shutdown(&streams[idx]); }

bool PatchBytes(uintptr_t at, const uint8_t* b, size_t n) { return gamesites::WriteCode(at, b, n); }
}  // namespace cd

void CdStreamFix(gamesites::LogFn log) {
    using namespace cd;
    // 1) streams must not exist yet (the sync objects are created by the original init code we change)
    uint32_t streams = 0;
    if (!SafeRead(reinterpret_cast<const void*>(0x8E3FFC), streams) || streams != 0) { Logf(log, "silentfixes: cdstream: streaming already started (or unreadable) -- left alone"); return; }
    // 2) CdStreamSync lives behind a jmp in HOODLUM exes: follow it like SilentPatch's GetFunctionAddrIfRerouted
    uintptr_t fn = 0x406460;
    uint8_t op = 0;
    if (SafeRead(reinterpret_cast<const void*>(fn), op) && op == 0xE9) { uintptr_t t = 0; int32_t rel = 0; if (SafeRead(reinterpret_cast<const void*>(fn + 1), rel)) { t = fn + 5 + rel; fn = t; } else fn = 0; }
    const uint8_t waitOrg[11] = { 0x8B, 0x46, 0x04, 0x85, 0xC0, 0x74, 0x10, 0xC6, 0x46, 0x0D, 0x01 };
    const uint8_t thrOrg[8] = { 0x89, 0x5E, 0x04, 0x38, 0x5E, 0x0D, 0x74, 0x0D };
    const uint8_t initOrg[10] = { 0x6A, 0x00, 0x6A, 0x02, 0x6A, 0x00, 0x6A, 0x00, 0xFF, 0xD3 };
    const uint8_t jeOrg[2] = { 0x74, 0x6D }, shutOrg[7] = { 0x8B, 0x4C, 0x07, 0x14, 0x51, 0xFF, 0xD3 };
    if (!fn || !gamesites::HeadIs(fn + 0x1D, waitOrg, sizeof waitOrg) || !gamesites::HeadIs(0x406669, thrOrg, sizeof thrOrg) ||
        !gamesites::HeadIs(0x406910, initOrg, sizeof initOrg) || !gamesites::HeadIs(0x406926, jeOrg, 2) || !gamesites::HeadIs(0x4063B5, shutOrg, sizeof shutOrg)) {
        Logf(log, "silentfixes: cdstream: code differs (limit adjuster / FLA?) -- left alone"); return;
    }
    // 3) pick the sync flavour, then patch
    InitializeCriticalSection(&g_cs);
    if (CvLoad()) { g_init = CvInit; g_sync = CvSync; g_thread = CvThread; g_shutdown = CvShutdown; }
    else { g_init = SemaInit; g_sync = SemaSync; g_thread = SemaThread; g_shutdown = SemaShutdown; }
    bool ok = true;
    auto ptrBytes = [](uint8_t* out, const void* p) { uint32_t v = U32(p); std::memcpy(out, &v, 4); };
    { uint8_t b[9] = { 0x56, 0xFF, 0x15, 0, 0, 0, 0, 0x5E, 0xC3 }; ptrBytes(b + 3, pSync); ok &= PatchBytes(fn + 0x1D, b, sizeof b); }   // push esi / call [sync] / pop esi / ret
    { uint8_t b[9] = { 0x56, 0xFF, 0x15, 0, 0, 0, 0, 0xEB, 0x0F }; ptrBytes(b + 3, pThread); ok &= PatchBytes(0x406669, b, sizeof b); } // push esi / call [thread] / jmp loop
    { uint8_t b[6] = { 0xFF, 0x15, 0, 0, 0, 0 }; ptrBytes(b + 2, pInit); ok &= PatchBytes(0x406910, b, sizeof b); }                      // call [init]
    { const uint8_t nop4[4] = { 0x90, 0x90, 0x90, 0x90 }, nop2[2] = { 0x90, 0x90 }; ok &= PatchBytes(0x406916, nop4, 4); ok &= PatchBytes(0x406926, nop2, 2); }
    { uint8_t b[7] = { 0x56, 0x50, 0xE8, 0, 0, 0, 0 }; const int32_t rel = static_cast<int32_t>(reinterpret_cast<intptr_t>(&ShutdownStub) - 0x4063B5 - 2 - 5); std::memcpy(b + 3, &rel, 4); ok &= PatchBytes(0x4063B5, b, sizeof b); }
    Logf(log, ok ? "silentfixes: cdstream race fixed (%s)" : "silentfixes: cdstream: a write failed (%s)", pCvInit ? "condition variable" : "semaphore");
}

}  // namespace

void LoadConfig(const char* ini) {
    g_cfg.streamLists = GetPrivateProfileIntA("silentfixes", "StreamLists", 1, ini) != 0;
    g_cfg.rhinoLights = GetPrivateProfileIntA("silentfixes", "RhinoLights", 1, ini) != 0;
    g_cfg.skipSplash  = GetPrivateProfileIntA("silentfixes", "SkipSplash", 0, ini) != 0;
    g_cfg.desktopHz   = GetPrivateProfileIntA("silentfixes", "DesktopRefreshRate", 0, ini) != 0;
    g_cfg.rotorAlpha  = GetPrivateProfileIntA("silentfixes", "RotorAlpha", 1, ini) != 0;
    g_cfg.skinPipeline = GetPrivateProfileIntA("silentfixes", "SkinPipeline", 1, ini) != 0;
    g_cfg.cdStream    = GetPrivateProfileIntA("silentfixes", "CdStreamFix", 1, ini) != 0;
    g_cfg.shadowAlpha = GetPrivateProfileIntA("silentfixes", "ShadowAlpha", 1, ini) != 0;
    g_cfg.dirFromSun  = GetPrivateProfileIntA("silentfixes", "DirectionalFromSun", 0, ini) != 0;
}

// Everything here is a plain game-code patch that does not need samp.dll or the D3D device, and some of it only works
// before the game has started (splashes, video mode, stream lists, CdStream sync objects). So it all runs from the
// init thread right after EarlyPatches, not from the late stage that waits for samp.dll and the device.
void InstallEarly(void (*log)(const char* line)) {
    if (g_cfg.streamLists) StreamLists(log);
    if (g_cfg.cdStream) CdStreamFix(log);   // must run before the game creates its streams
    if (g_cfg.skipSplash) SkipSplash(log);
    if (g_cfg.desktopHz) DesktopHz(log);
    if (g_cfg.rhinoLights) RhinoLights(log);
    if (g_cfg.rotorAlpha) RotorAlpha(log);
    if (g_cfg.skinPipeline) SkinPipeline(log);
    if (g_cfg.shadowAlpha) ShadowAlpha(log);
    if (g_cfg.dirFromSun) DirectionalFromSun(log);
}

void Install(void (*)(const char*)) {}   // kept for the API; nothing needs the late stage

}  // namespace silentfixes
