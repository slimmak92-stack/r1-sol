// Ported from SOLS.asi EmptyGun.cpp. SOLS gated it on a server flag (keep_empty_gun); here chabar.ini [modules] EmptyGun=1 is the switch.
// plugin-sdk's CPed/CWeapon are replaced by the Layout in EmptyGun.h, which has no default values (see there).
#include "EmptyGun.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "GameSites.h"

namespace emptygun {
namespace {

constexpr uintptr_t kSwitchCall = 0x60F2E0;       // the call to CPed::ProcessWeaponSwitch inside its caller (SOLS.asi EmptyGun.cpp)
constexpr int       kFirstSlot = 2, kLastSlot = 6;
const uint8_t kBefore[4] = { 0x55, 0x8B, 0xCE, 0xE8 };
const uint8_t kAfter[3]  = { 0x8B, 0xCE, 0xE8 };

using SwitchFn = void(__thiscall*)(void*, void*);
SwitchFn g_next = nullptr;
bool     g_hooked = false;
Layout   g_l{};

template <class T> T& At(void* base, uint32_t off) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(base) + off); }

uint8_t* WeaponAt(void* ped, int slot) {
    return static_cast<uint8_t*>(ped) + g_l.pedWeapons + static_cast<uint32_t>(slot) * g_l.weaponStride;
}

int ActiveSlot(void* ped) {
    return g_l.pedActiveSlotSize == 1 ? static_cast<int>(At<uint8_t>(ped, g_l.pedActiveSlot))
                                      : static_cast<int>(At<uint32_t>(ped, g_l.pedActiveSlot));
}

void __fastcall HookProcessWeaponSwitch(void* ped, void*, void* pad) {
    uint8_t* spoofed[kLastSlot - kFirstSlot + 1];
    int n = 0;
    const bool mine = ped && ped == gamesites::LocalPed();
    if (mine) {
        for (int s = kFirstSlot; s <= kLastSlot; s++) {
            uint8_t* w = WeaponAt(ped, s);
            if (At<uint32_t>(w, g_l.weaponType) == g_l.typeUnarmed || At<uint32_t>(w, g_l.weaponAmmoTotal) != 0) continue;
            At<uint32_t>(w, g_l.weaponAmmoTotal) = 1;
            spoofed[n++] = w;
        }
    }
    g_next(ped, pad);
    for (int i = 0; i < n; i++) {
        At<uint32_t>(spoofed[i], g_l.weaponAmmoTotal) = 0;
        At<uint32_t>(spoofed[i], g_l.weaponAmmoClip) = 0;
    }
    if (!mine) return;
    const int s = ActiveSlot(ped);
    if (s >= kFirstSlot && s <= kLastSlot) {
        uint8_t* a = WeaponAt(ped, s);
        if (At<uint32_t>(a, g_l.weaponState) == g_l.stateOutOfAmmo && At<uint32_t>(a, g_l.weaponAmmoTotal) > 0)
            At<uint32_t>(a, g_l.weaponState) = g_l.stateReady;
    }
}

void AddName(char* out, unsigned cap, const char* name) {
    const size_t len = std::strlen(out);
    _snprintf_s(out + len, cap - len, _TRUNCATE, "%s%s", len ? ", " : "", name);
}

}  // namespace

bool Check(const Layout& l, char* out, unsigned cap) {
    if (!out || !cap) return false;
    out[0] = '\0';
    const struct { uint32_t v; const char* name; } all[] = {
        { l.pedWeapons, "PedWeapons" }, { l.weaponStride, "WeaponStride" }, { l.pedActiveSlot, "PedActiveSlot" },
        { l.pedActiveSlotSize, "PedActiveSlotSize" }, { l.weaponType, "WeaponType" }, { l.weaponState, "WeaponState" },
        { l.weaponAmmoClip, "WeaponAmmoClip" }, { l.weaponAmmoTotal, "WeaponAmmoTotal" }, { l.typeUnarmed, "TypeUnarmed" },
        { l.stateReady, "StateReady" }, { l.stateOutOfAmmo, "StateOutOfAmmo" },
    };
    bool complete = true;
    for (const auto& f : all) if (f.v == kUnset) { complete = false; AddName(out, cap, f.name); }
    if (!complete) return false;
    // Plausibility only: catches a mistyped line, cannot prove the numbers are the right ones.
    const bool sane = l.pedWeapons < 0x1000 && l.pedActiveSlot < 0x1000 && l.weaponStride >= 0x10 && l.weaponStride <= 0x40
        && (l.pedActiveSlotSize == 1 || l.pedActiveSlotSize == 4)
        && l.weaponType + 4 <= l.weaponStride && l.weaponState + 4 <= l.weaponStride
        && l.weaponAmmoClip + 4 <= l.weaponStride && l.weaponAmmoTotal + 4 <= l.weaponStride
        && l.weaponType % 4 == 0 && l.weaponState % 4 == 0 && l.weaponAmmoClip % 4 == 0 && l.weaponAmmoTotal % 4 == 0;
    if (!sane) { _snprintf_s(out, cap, _TRUNCATE, "values out of range (offsets must be 4-aligned and inside the weapon stride)"); return false; }
    return true;
}

void Configure(const Layout& l) { g_l = l; }

void Install(void (*log)(const char* line)) {
    static bool s_tried = false;
    if (s_tried) return;
    s_tried = true;
    char why[256];
    if (!Check(g_l, why, sizeof why)) {
        gamesites::Logf(log, "emptygun: struct layout not usable in chabar.ini [emptygun]: %s -- empty guns drop as usual", why);
        return;
    }
    uint8_t code[12] = {};
    if (!SafeCopy(reinterpret_cast<const void*>(kSwitchCall - 3), code, sizeof code)
        || std::memcmp(code, kBefore, sizeof kBefore) != 0 || std::memcmp(code + 8, kAfter, sizeof kAfter) != 0) {
        gamesites::Logf(log, "emptygun: the weapon switch call is not the 1.0 US code -- empty guns drop as usual");
        return;
    }
    uintptr_t target = 0;
    if (!gamesites::ReadCallTarget(kSwitchCall, target)) {
        gamesites::Logf(log, "emptygun: no call at the weapon switch site -- empty guns drop as usual");
        return;
    }
    g_next = reinterpret_cast<SwitchFn>(target);
    g_hooked = gamesites::WriteCallTarget(kSwitchCall, reinterpret_cast<uintptr_t>(&HookProcessWeaponSwitch));
    gamesites::Logf(log, "emptygun: ProcessWeaponSwitch call hook %s", g_hooked ? "ok" : "FAILED");
}

}  // namespace emptygun
