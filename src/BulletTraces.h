#pragma once
// Vice City style bullet traces for GTA SA 1.0 US, a raw-address port of VC-IIIBulletTraces 1.0 (TheArtemMaps) -- no plugin-sdk.
// Replaces CBulletTraces::AddTrace (0x726AF0 weapon overload, 0x723750 size overload) and draws the VC smoke prism after
// CMovingThings::Render (the call at 0x726AD0), through the game's D3D9 device. Configured in chabar.ini [bullettraces].
#include <cstdint>

namespace bullettraces {
void LoadConfig(const char* iniPath);
// Hooks the two AddTrace functions and the render call site. Call once after the game is up (same place as the other Install() calls).
void Install(void (*log)(const char* line));
}
