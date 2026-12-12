#pragma once
// Vice City style bullet traces (smoke trails) for GTA SA 1.0 US, no plugin-sdk.
// Replaces the game's own CBulletTraces::AddTrace (0x726AF0) and CBulletTraces::Render (0x723C10) with versions
// that draw a soft textured smoke trail through RenderWare immediate mode. Configured in chabar.ini [bullettraces].
#include <cstdint>

namespace bullettraces {
void LoadConfig(const char* iniPath);
// Hooks the two game functions. Call once after the game is up (same place as the other Install() calls).
void Install(void (*log)(const char* line));
}
