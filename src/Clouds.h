#pragma once
// Volumetric clouds (+ optional physical sky) for GTA SA 1.0 US through the game's D3D9 device.
// A port of CloudWorks (see shaders/Clouds.hlsl): the clouds are ray marched at reduced resolution into a render target
// and then composited over the sky pixels only (depth test against the cleared z buffer), at the same render point
// BulletTraces uses (the call at 0x726AD0, chained so both modules work together). Configured in chabar.ini [clouds].
#include <cstdint>

namespace clouds {
void LoadConfig(const char* iniPath);
// Starts compiling the shader in the background, hooks IDirect3DDevice9::Reset (the render target must be released before
// a reset) and chains the render call. Call BEFORE bullettraces::Install so the trails are drawn over the clouds.
void Install(void (*log)(const char* line));
}
