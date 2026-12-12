#pragma once
// Tiny stand-in for the few plugin-sdk things FpsFixes needs (GTA SA 1.0 US addresses),
// so no plugin-sdk / plugin.lib is required to build.
#include <cstdint>

struct CPed;

struct CVehicle {
    uint8_t  _pad[0x460];
    CPed*    m_pDriver;   // CVehicle::m_pDriver @ +0x460
};

namespace CTimer {
inline float&    ms_fTimeStep             = *reinterpret_cast<float*>(0xB7CB5C);
inline uint32_t& m_snTimeInMilliseconds   = *reinterpret_cast<uint32_t*>(0xB7CB84);
}

struct CPad {
    int16_t NewState[24];   // CControllerState (current frame); [18] = ShockButtonL (horn)
    uint8_t _rest[0x134 - 48];
    static CPad* GetPad(int i) { return reinterpret_cast<CPad*>(0xB73458 + i * 0x134); }
    bool GetHorn() const { return NewState[18] != 0; }
};

// RenderWare bits used by EarlyPatches (GTA SA 1.0 US)
struct RwTexDictionary;
inline RwTexDictionary* RwTexDictionaryCreate() {
    return reinterpret_cast<RwTexDictionary*(__cdecl*)()>(0x7F3600)();
}
