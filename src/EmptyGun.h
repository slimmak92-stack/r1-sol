#pragma once
#include <cstdint>

namespace emptygun {

constexpr uint32_t kUnset = 0xFFFFFFFFu;   // "not given" -- never a real offset or value

// GTA SA 1.0 US struct layout for CPed / CWeapon. NONE of these numbers are in the SOLS.asi source (it compiled against plugin-sdk's headers),
// so they are read from chabar.ini [emptygun] and the module stays off until every one is set. Source them from plugin-sdk's CPed.h /
// CWeapon.h / eWeaponType / eWeaponState, or confirm them in ReClass on your game.
struct Layout {
    uint32_t pedWeapons        = kUnset;   // CPed::m_aWeapons[0], offset in CPed
    uint32_t weaponStride      = kUnset;   // sizeof(CWeapon)
    uint32_t pedActiveSlot     = kUnset;   // CPed::m_nSelectedWepSlot, offset in CPed
    uint32_t pedActiveSlotSize = kUnset;   // its width in bytes: 1 or 4
    uint32_t weaponType        = kUnset;   // CWeapon::m_eWeaponType offset (read as 32-bit)
    uint32_t weaponState       = kUnset;   // CWeapon::m_nState offset (32-bit)
    uint32_t weaponAmmoClip    = kUnset;   // CWeapon::m_nAmmoInClip offset (32-bit)
    uint32_t weaponAmmoTotal   = kUnset;   // CWeapon::m_nAmmoTotal offset (32-bit)
    uint32_t typeUnarmed       = kUnset;   // eWeaponType value of "no weapon"
    uint32_t stateReady        = kUnset;   // eWeaponState value of READY
    uint32_t stateOutOfAmmo    = kUnset;   // eWeaponState value of OUT_OF_AMMO
};

// Names of the fields still unset, comma separated, into out; true when the layout is complete and plausible.
bool Check(const Layout& l, char* out, unsigned cap);

void Configure(const Layout& l);

// Keeps the local player's empty guns (slots 2..6) selectable: the weapon switch sees 1 round while it runs, then the ammo is put back.
void Install(void (*log)(const char* line));

}
