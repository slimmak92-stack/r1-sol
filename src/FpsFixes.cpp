// Port of FramerateVigilante's San Andreas fixes (Junior_Djjr, MIT,
// github.com/GTAmodding/FramerateVigilante).
#include "FpsFixes.h"

#include "gta_min.h"
#include "spike_abi.h"

#include <windows.h>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace fpsfixes {

char g_skip[128] = "";      // comma list of site groups NOT to patch (from chabar.ini)
bool g_disableSiren = false;

namespace {

void (*g_sink)(const char*) = nullptr;

void Logf(const char* fmt, ...) {
    if (!g_sink) return;
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_sink(line);
}


__declspec(align(16)) uint8_t g_xmm[32];
float g_v;
const float k06 = 30.0f / 50.0f;
const float kStep30 = 50.0f / 30.0f;
const float kMinStep = 0.01f;
const float kOne = 1.0f, kHalf = 0.5f, kThird = 1.0f / 3.0f, kQuarter = 0.25f;
float g_lnDoorBoat, g_lnDoorFirela, g_lnDoorBonnet, g_lnDoorOther, g_lnSwimPitch, g_lnTurn;

#define TIMESTEP 0xB7CB5C

__declspec(naked) void PowStep30() {
    __asm {
        movss   xmm1, dword ptr ds:[TIMESTEP]
        mulss   xmm1, dword ptr [k06]
        mulss   xmm0, xmm1
        movss   xmm1, xmm0
        mulss   xmm1, dword ptr [kQuarter]
        addss   xmm1, dword ptr [kOne]
        mulss   xmm1, xmm0
        mulss   xmm1, dword ptr [kThird]
        addss   xmm1, dword ptr [kOne]
        mulss   xmm1, xmm0
        mulss   xmm1, dword ptr [kHalf]
        addss   xmm1, dword ptr [kOne]
        mulss   xmm1, xmm0
        addss   xmm1, dword ptr [kOne]
        movss   dword ptr [g_v], xmm1
        ret
    }
}

#define POW_STUB(name, op, lnk)                                             \
    __declspec(naked) void name() {                                         \
        __asm movups xmmword ptr [g_xmm], xmm0                              \
        __asm movups xmmword ptr [g_xmm + 16], xmm1                         \
        __asm movss xmm0, dword ptr [lnk]                                   \
        __asm call PowStep30                                                \
        __asm movups xmm1, xmmword ptr [g_xmm + 16]                         \
        __asm movups xmm0, xmmword ptr [g_xmm]                              \
        __asm op dword ptr [g_v]                                            \
        __asm ret                                                           \
    }

#define STEP_STUB(name, op, kaddr)                                          \
    __declspec(naked) void name() {                                         \
        __asm movups xmmword ptr [g_xmm], xmm0                              \
        __asm movss xmm0, dword ptr ds:[kaddr]                              \
        __asm mulss xmm0, dword ptr ds:[TIMESTEP]                           \
        __asm mulss xmm0, dword ptr [k06]                                   \
        __asm movss dword ptr [g_v], xmm0                                   \
        __asm movups xmm0, xmmword ptr [g_xmm]                              \
        __asm op dword ptr [g_v]                                            \
        __asm ret                                                           \
    }


#define SWIM_STUB(name, op, kaddr)                                          \
    __declspec(naked) void name() {                                         \
        __asm movups xmmword ptr [g_xmm], xmm0                              \
        __asm movss xmm0, dword ptr ds:[TIMESTEP]                           \
        __asm maxss xmm0, dword ptr [kMinStep]                              \
        __asm mulss xmm0, dword ptr [k06]                                   \
        __asm mulss xmm0, dword ptr ds:[kaddr]                              \
        __asm movss dword ptr [g_v], xmm0                                   \
        __asm movups xmm0, xmmword ptr [g_xmm]                              \
        __asm op dword ptr [g_v]                                            \
        __asm ret                                                           \
    }

__declspec(naked) void DoorSwingAdd() {
    __asm {
        movups  xmmword ptr [g_xmm], xmm0
        movss   xmm0, dword ptr ds:[TIMESTEP]
        mulss   xmm0, dword ptr [k06]
        movss   dword ptr [g_v], xmm0
        movups  xmm0, xmmword ptr [g_xmm]
        fld     dword ptr [esi + 0x14]
        fmul    dword ptr [g_v]
        mov     ecx, ebx
        ret
    }
}
POW_STUB(DoorDampBoat, fld, g_lnDoorBoat)
POW_STUB(DoorDampFirela, fld, g_lnDoorFirela)
POW_STUB(DoorDampBonnet, fld, g_lnDoorBonnet)
POW_STUB(DoorDampOther, fld, g_lnDoorOther)


SWIM_STUB(SwimDiveZ, fmul, 0x858EF4)
SWIM_STUB(SwimComeToSurface, fadd, 0x8708CC)

__declspec(naked) void SwimTargetToSpeed() {
    __asm {
        movups  xmmword ptr [g_xmm], xmm0
        movups  xmmword ptr [g_xmm + 16], xmm1
        movss   xmm1, dword ptr ds:[TIMESTEP]
        maxss   xmm1, dword ptr [kMinStep]
        mulss   xmm1, dword ptr [k06]
        movss   xmm0, dword ptr [kOne]
        divss   xmm0, xmm1
        movss   xmm1, dword ptr [esp + 0x20]
        mulss   xmm1, xmm0
        movss   dword ptr [esp + 0x20], xmm1
        movss   xmm1, dword ptr [esp + 0x24]
        mulss   xmm1, xmm0
        movss   dword ptr [esp + 0x24], xmm1
        movss   dword ptr [g_v], xmm0
        movups  xmm1, xmmword ptr [g_xmm + 16]
        movups  xmm0, xmmword ptr [g_xmm]
        fmul    dword ptr [g_v]
        fld     st(1)
        fmul    dword ptr [eax]
        fld     st(2)
        ret
    }
}
POW_STUB(SwimPitchDamp, fmul, g_lnSwimPitch)

const float kSurfaceStep = kStep30;

uint32_t g_emitRng = 0x9E3779B9u;
bool EmitThisFrame() {
    const float chance = CTimer::ms_fTimeStep * k06;
    if (chance >= 1.0f) return true;
    g_emitRng ^= g_emitRng << 13;
    g_emitRng ^= g_emitRng >> 17;
    g_emitRng ^= g_emitRng << 5;
    return (g_emitRng >> 8) * (1.0f / 16777216.0f) < chance;
}
constexpr uintptr_t kAddParticle = 0x4AA440;
constexpr uintptr_t kCreateFxSystem = 0x4A9BE0;
void __fastcall AddParticleGated(void* prt, int, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6, uint32_t a7, uint32_t a8) {
    if (!EmitThisFrame()) return;
    reinterpret_cast<void(__thiscall*)(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t)>(kAddParticle)(prt, a1, a2, a3, a4, a5, a6, a7, a8);
}
constexpr uintptr_t kVectorAdd = 0x411A00;   // CVector::operator+= style add used at 0x68121A (this=speed, arg=carrier)
struct Vec3f { float x, y, z; };
void* __fastcall ClimbSettle(Vec3f* speed, int, const Vec3f* carrier) {
    const float v = std::sqrt(speed->x * speed->x + speed->y * speed->y + speed->z * speed->z);
    if (v > 0.2f) { const float k = 0.2f / v; speed->x *= k; speed->y *= k; speed->z *= k; }
    return reinterpret_cast<void*(__thiscall*)(Vec3f*, const Vec3f*)>(kVectorAdd)(speed, carrier);
}

void* __fastcall CreateFxSystemGated(void* mgr, int, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
    if (!EmitThisFrame()) return nullptr;
    return reinterpret_cast<void*(__thiscall*)(void*, uint32_t, uint32_t, uint32_t, uint32_t)>(kCreateFxSystem)(mgr, a1, a2, a3, a4);
}

__declspec(naked) void BuoyancyCutoff() {
    __asm {
        movups  xmmword ptr [g_xmm], xmm0
        movups  xmmword ptr [g_xmm + 16], xmm1
        movss   xmm0, dword ptr ds:[0x858B90]
        movss   xmm1, dword ptr ds:[TIMESTEP]
        maxss   xmm1, dword ptr [kMinStep]
        mulss   xmm1, dword ptr [k06]
        divss   xmm0, xmm1
        movss   dword ptr [g_v], xmm0
        movups  xmm1, xmmword ptr [g_xmm + 16]
        movups  xmm0, xmmword ptr [g_xmm]
        fmul    dword ptr [g_v]
        ret
    }
}


#define RAILS_STUB(name, off)                                               \
    __declspec(naked) void name() {                                         \
        __asm fmul dword ptr ds:[TIMESTEP]                                  \
        __asm fadd dword ptr [esi + off]                                    \
        __asm ret                                                           \
    }
RAILS_STUB(RailsWheel0, 0x828)
RAILS_STUB(RailsWheel1, 0x82C)
RAILS_STUB(RailsWheel2, 0x830)
RAILS_STUB(RailsWheel3, 0x834)

__declspec(naked) void BurnoutImpulse() {
    __asm {
        movups  xmmword ptr [g_xmm], xmm0
        movss   xmm0, dword ptr ds:[TIMESTEP]
        mulss   xmm0, dword ptr [k06]
        movss   dword ptr [g_v], xmm0
        movups  xmm0, xmmword ptr [g_xmm]
        fmul    dword ptr [ebp - 0x130]
        fmul    dword ptr [g_v]
        ret
    }
}

STEP_STUB(WheelFriction, fld, 0xC2B9CC)

POW_STUB(TurnDamp, fmul, g_lnTurn)

STEP_STUB(HeliRotorUp, fadd, 0x858CDC)
STEP_STUB(HeliRotorUpSpecial, fadd, 0x859CD8)

__declspec(naked) void PedPushForce() {
    __asm {
        movups  xmmword ptr [g_xmm], xmm0
        movups  xmmword ptr [g_xmm + 16], xmm1
        movss   xmm0, dword ptr ds:[TIMESTEP]
        mulss   xmm0, dword ptr [k06]
        movss   xmm1, dword ptr [esp + 0x24]
        mulss   xmm1, xmm0
        movss   dword ptr [esp + 0x24], xmm1
        movss   xmm1, dword ptr [esp + 0x28]
        mulss   xmm1, xmm0
        movss   dword ptr [esp + 0x28], xmm1
        movss   xmm1, dword ptr [esp + 0x2C]
        mulss   xmm1, xmm0
        movss   dword ptr [esp + 0x2C], xmm1
        movups  xmm1, xmmword ptr [g_xmm + 16]
        movups  xmm0, xmmword ptr [g_xmm]
        mov     edx, dword ptr [esp + 0x24]
        mov     eax, dword ptr [esp + 0x28]
        ret
    }
}

constexpr uintptr_t kFnSirenAndHorn = 0x6E0950;
constexpr uintptr_t kFnUsesSiren    = 0x6D8470;
constexpr uintptr_t kLocalPed       = 0xB7CD98;
constexpr size_t    kVehSiren = 0x42D, kVehHorn = 0x514;
constexpr uint8_t   kSirenBit = 0x80;
constexpr unsigned  kTapMs = 150, kStaleMs = 500;
const uint8_t       kSirenHead[5] = { 0x56, 0x57, 0x8B, 0xF1, 0xE8 };

using UsesSirenFn = bool(__thiscall*)(CVehicle*);
UsesSirenFn      g_usesSiren = reinterpret_cast<UsesSirenFn>(kFnUsesSiren);
SafetyHookInline g_sirenHook{};
CVehicle* g_sirenCar = nullptr;
bool g_hornWasDown = false;
unsigned  g_hornDownAt = 0, g_sirenSeenAt = 0;

void __fastcall HookSirenAndHorn(CVehicle* car, void*, bool controls) {
    CPed* me = *reinterpret_cast<CPed**>(kLocalPed);
    if (!me || car->m_pDriver != me || !g_usesSiren(car)) {
        g_sirenHook.unsafe_thiscall<void>(car, controls);
        return;
    }
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    if (car != g_sirenCar || now - g_sirenSeenAt > kStaleMs) { g_sirenCar = car; g_hornWasDown = false; }
    g_sirenSeenAt = now;
    const bool down = CPad::GetPad(0)->GetHorn();
    if (down && !g_hornWasDown) g_hornDownAt = now;
    const bool tap = !down && g_hornWasDown && now - g_hornDownAt < kTapMs;
    g_hornWasDown = down;
    auto* v = reinterpret_cast<uint8_t*>(car);
    if (tap) v[kVehSiren] ^= kSirenBit;
    *reinterpret_cast<int32_t*>(v + kVehHorn) = !tap && down && now - g_hornDownAt >= kTapMs ? 1 : 0;
}

bool ReadCode(uintptr_t at, void* out, size_t n) {
    __try { std::memcpy(out, reinterpret_cast<const void*>(at), n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void InstallSiren() {
    if (g_sirenHook) return;
    if (g_disableSiren) { Logf("fps fixes: siren hook disabled by chabar.ini"); return; }
    uint8_t head[sizeof kSirenHead + 4] = {};
    if (!ReadCode(kFnSirenAndHorn, head, sizeof head) || std::memcmp(head, kSirenHead, sizeof kSirenHead) != 0) {
        Logf("fps fixes: CVehicle::ProcessSirenAndHorn is not the 1.0 US code -- siren left to the game");
        return;
    }
    int32_t rel = 0;
    std::memcpy(&rel, head + sizeof kSirenHead, sizeof rel);
    const uintptr_t uses = kFnSirenAndHorn + sizeof head + rel;
    MEMORY_BASIC_INFORMATION mbi = {};
    if (!VirtualQuery(reinterpret_cast<const void*>(uses), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT
        || !(mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) {
        Logf("fps fixes: ProcessSirenAndHorn's UsesSiren call goes to %08X, not code -- siren left to the game", static_cast<unsigned>(uses));
        return;
    }
    g_usesSiren = reinterpret_cast<UsesSirenFn>(uses);
    const bool other = *reinterpret_cast<const uint8_t*>(0x6E0963) != 0xE9
                    || 0x6E0968 + *reinterpret_cast<const int32_t*>(0x6E0964) != 0x403940;
    g_sirenHook = safetyhook::create_inline(reinterpret_cast<void*>(kFnSirenAndHorn), reinterpret_cast<void*>(&HookSirenAndHorn));
    Logf("fps fixes: siren hook %s%s%s", static_cast<bool>(g_sirenHook) ? "ok" : "FAILED",
         uses != kFnUsesSiren ? " (its UsesSiren call is redirected, as SA-MP does -- kept)" : "",
         other ? " (another mod patched the siren code: ours decides for the car you drive)" : "");
}


enum class Kind { Call, Jmp, Operand, CallTarget, Check };

struct Site {
    const char* group;
    uintptr_t at;
    uint8_t len;
    uint8_t orig[8];
    Kind kind;
    const void* to;
    uintptr_t oldTarget;
    int link;
    bool done;
    bool mine;
};

#define F(fn) reinterpret_cast<const void*>(&fn)
Site g_sites[] = {
    { "doors", 0x6F4422, 5, { 0xD9, 0x46, 0x14, 0x8B, 0xCB }, Kind::Call, F(DoorSwingAdd) },
    { "doors", 0x6F4391, 6, { 0xD9, 0x05, 0x10, 0x23, 0x87, 0x00 }, Kind::Call, F(DoorDampBoat) },
    { "doors", 0x6F43A1, 6, { 0xD9, 0x05, 0x14, 0x23, 0x87, 0x00 }, Kind::Call, F(DoorDampFirela) },
    { "doors", 0x6F43CA, 6, { 0xD9, 0x05, 0x18, 0x23, 0x87, 0x00 }, Kind::Call, F(DoorDampBonnet) },
    { "doors", 0x6F43D2, 6, { 0xD9, 0x05, 0x0C, 0x23, 0x87, 0x00 }, Kind::Call, F(DoorDampOther) },
    { "swimming", 0x68A42B, 6, { 0xD8, 0x0D, 0xF4, 0x8E, 0x85, 0x00 }, Kind::Call, F(SwimDiveZ), 0, 1 },
    { "swimming", 0x68A4CA, 6, { 0xD8, 0x05, 0xCC, 0x08, 0x87, 0x00 }, Kind::Call, F(SwimComeToSurface), 0, 1 },
    { "swimming", 0x68A50E, 6, { 0xD9, 0xC1, 0xD8, 0x08, 0xD9, 0xC2 }, Kind::Call, F(SwimTargetToSpeed), 0, 1 },
    { "swimming", 0x68A6BD, 6, { 0xD8, 0x0D, 0xF0, 0x8E, 0x85, 0x00 }, Kind::Call, F(SwimPitchDamp) },
    { "swimming", 0x68A735, 6, { 0xD8, 0x0D, 0xF0, 0x8E, 0x85, 0x00 }, Kind::Call, F(SwimPitchDamp) },
    { "swimming", 0x68A7C0, 6, { 0xD8, 0x0D, 0xF0, 0x8E, 0x85, 0x00 }, Kind::Call, F(SwimPitchDamp) },
    { "swimming", 0x68A7E6, 6, { 0xD9, 0x05, 0x5C, 0xCB, 0xB7, 0x00 }, Kind::Operand, &kSurfaceStep },
    { "swim splashes", 0x68ADE2, 5, { 0xE8 }, Kind::CallTarget, F(AddParticleGated), kAddParticle },
    { "swim splashes", 0x68AD31, 5, { 0xE8 }, Kind::CallTarget, F(AddParticleGated), kAddParticle },
    { "swim splashes", 0x68AEBA, 5, { 0xE8 }, Kind::CallTarget, F(CreateFxSystemGated), kCreateFxSystem },
    { "swim splashes", 0x68AF15, 5, { 0xE8 }, Kind::CallTarget, F(CreateFxSystemGated), kCreateFxSystem },
    { "swim splashes", 0x68AF66, 5, { 0xE8 }, Kind::CallTarget, F(CreateFxSystemGated), kCreateFxSystem },
    { "swim splashes", 0x68AFB3, 5, { 0xE8 }, Kind::CallTarget, F(CreateFxSystemGated), kCreateFxSystem },
    { "buoyancy", 0x6C27C2, 6, { 0xD8, 0x0D, 0x90, 0x8B, 0x85, 0x00 }, Kind::Call, F(BuoyancyCutoff), 0, 2 },
    { "buoyancy", 0x6C27AE, 6, { 0xD8, 0x0D, 0x5C, 0xCB, 0xB7, 0x00 }, Kind::Check, nullptr, 0, 2 },
    { "rail wheels", 0x6B523F, 6, { 0xD8, 0x86, 0x28, 0x08, 0x00, 0x00 }, Kind::Call, F(RailsWheel0) },
    { "rail wheels", 0x6B524F, 6, { 0xD8, 0x86, 0x2C, 0x08, 0x00, 0x00 }, Kind::Call, F(RailsWheel1) },
    { "rail wheels", 0x6B525D, 6, { 0xD8, 0x86, 0x30, 0x08, 0x00, 0x00 }, Kind::Call, F(RailsWheel2) },
    { "rail wheels", 0x6B5269, 6, { 0xD8, 0x86, 0x34, 0x08, 0x00, 0x00 }, Kind::Call, F(RailsWheel3) },
    { "burnout", 0x6A5003, 6, { 0xD8, 0x8D, 0xD0, 0xFE, 0xFF, 0xFF }, Kind::Call, F(BurnoutImpulse) },
    { "coasting", 0x6D6E69, 6, { 0xD9, 0x05, 0xCC, 0xB9, 0xC2, 0x00 }, Kind::Call, F(WheelFriction) },
    { "coasting", 0x6D6EA8, 6, { 0xD9, 0x05, 0xCC, 0xB9, 0xC2, 0x00 }, Kind::Call, F(WheelFriction) },
    { "coasting", 0x6D767F, 6, { 0xD9, 0x05, 0xCC, 0xB9, 0xC2, 0x00 }, Kind::Call, F(WheelFriction) },
    { "coasting", 0x6D76AB, 6, { 0xD9, 0x05, 0xCC, 0xB9, 0xC2, 0x00 }, Kind::Call, F(WheelFriction) },
    { "coasting", 0x6D76CD, 6, { 0xD9, 0x05, 0xCC, 0xB9, 0xC2, 0x00 }, Kind::Call, F(WheelFriction) },
    { "turn damping", 0x544D2C, 6, { 0xD8, 0x0D, 0xD0, 0x2C, 0x86, 0x00 }, Kind::Call, F(TurnDamp) },
    { "turn damping", 0x544D38, 6, { 0xD8, 0x0D, 0xD0, 0x2C, 0x86, 0x00 }, Kind::Call, F(TurnDamp) },
    { "turn damping", 0x544D44, 6, { 0xD8, 0x0D, 0xD0, 0x2C, 0x86, 0x00 }, Kind::Call, F(TurnDamp) },
    { "heli rotor", 0x6C4F29, 6, { 0xD8, 0x05, 0xDC, 0x8C, 0x85, 0x00 }, Kind::Call, F(HeliRotorUp) },
    { "heli rotor", 0x6C4F37, 6, { 0xD8, 0x05, 0xD8, 0x9C, 0x85, 0x00 }, Kind::Call, F(HeliRotorUpSpecial) },
    { "climb settle", 0x68121A, 5, { 0xE8 }, Kind::CallTarget, F(ClimbSettle), kVectorAdd },
    { "ped push", 0x549652, 8, { 0x8B, 0x54, 0x24, 0x20, 0x8B, 0x44, 0x24, 0x24 }, Kind::Call, F(PedPushForce) },
};
#undef F

bool Matches(const Site& s) {
    __try {
        const auto* p = reinterpret_cast<const uint8_t*>(s.at);
        if (s.kind == Kind::CallTarget)
            return p[0] == 0xE8 && s.at + 5 + *reinterpret_cast<const int32_t*>(p + 1) == s.oldTarget;
        return std::memcmp(p, s.orig, s.len) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void Write(const Site& s) {
    uint8_t code[8];
    std::memset(code, 0x90, sizeof(code));
    switch (s.kind) {
    case Kind::Call:
    case Kind::Jmp:
        code[0] = s.kind == Kind::Call ? 0xE8 : 0xE9;
        *reinterpret_cast<int32_t*>(code + 1) = static_cast<int32_t>(reinterpret_cast<uintptr_t>(s.to) - (s.at + 5));
        break;
    case Kind::CallTarget:
        code[0] = 0xE8;
        *reinterpret_cast<int32_t*>(code + 1) = static_cast<int32_t>(reinterpret_cast<uintptr_t>(s.to) - (s.at + 5));
        break;
    case Kind::Operand:
        std::memcpy(code, s.orig, 2);
        *reinterpret_cast<uint32_t*>(code + 2) = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(s.to));
        break;
    }
    DWORD old = 0;
    VirtualProtect(reinterpret_cast<void*>(s.at), s.len, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy(reinterpret_cast<void*>(s.at), code, s.len);
    VirtualProtect(reinterpret_cast<void*>(s.at), s.len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(s.at), s.len);
}

bool LnOf(uintptr_t addr, float& out) {
    const float k = *reinterpret_cast<const float*>(addr);
    if (!(k > 0.0f && k < 1.0f)) return false;
    out = std::log(k);
    return true;
}

bool g_constantsRead = false;
bool g_constantsOk = false;

}

bool Install(void (*sink)(const char* line)) {
    g_sink = sink;
    if (!g_constantsRead) {
        g_constantsRead = true;
        g_constantsOk = LnOf(0x872310, g_lnDoorBoat) && LnOf(0x872314, g_lnDoorFirela) && LnOf(0x872318, g_lnDoorBonnet)
            && LnOf(0x87230C, g_lnDoorOther) && LnOf(0x858EF0, g_lnSwimPitch) && LnOf(0x862CD0, g_lnTurn);
        if (!g_constantsOk) Logf("fps fixes: SA's damping constants are not the 1.0 US ones -- none installed");
    }
    if (!g_constantsOk) return true;

    std::vector<uintptr_t> ips;
    ips.reserve(512);
    bool pending = false;
    spike::execute_while_frozen(
        [&] {
            for (auto& s : g_sites) {
                if (s.done) continue;
                if (g_skip[0] && std::strstr(g_skip, s.group)) { s.done = true; s.mine = false; continue; }
                bool inside = false;
                for (const auto ip : ips) inside |= ip > s.at && ip < s.at + s.len;
                if (inside) { pending = true; continue; }
                bool linkOk = true;
                if (s.link) for (const auto& o : g_sites) linkOk &= o.link != s.link || (o.done ? o.mine : Matches(o));
                s.mine = linkOk && Matches(s);
                if (s.mine && s.kind != Kind::Check) Write(s);
                s.done = true;
            }
        },
        [&](spike::ThreadId, spike::ThreadHandle, spike::ThreadContext ctx) {
            if (ips.size() < ips.capacity()) ips.push_back(static_cast<uintptr_t>(static_cast<CONTEXT*>(ctx)->Eip));
            else pending = true;
        });
    if (pending) return false;

    const char* groups[] = { "doors", "swimming", "swim splashes", "buoyancy", "rail wheels", "burnout",
                             "coasting", "turn damping", "heli rotor", "ped push", "climb settle" };
    char line[400];
    int n = _snprintf_s(line, sizeof(line), _TRUNCATE, "fps fixes:");
    for (const char* g : groups) {
        int ours = 0, all = 0;
        for (const auto& s : g_sites) {
            if (std::strcmp(s.group, g) != 0 || s.kind == Kind::Check) continue;
            ++all;
            ours += s.mine;
        }
        n += _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " %s %d/%d,", g, ours, all);
    }
    if (n > 0 && line[n - 1] == ',') line[n - 1] = '\0';
    Logf("%s", line);
    InstallSiren();
    return true;
}

}
