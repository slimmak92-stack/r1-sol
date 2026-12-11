#pragma once
// Custom crosshair. Drawn from the D3D EndScene hook, on the 3rd-person aim point while aiming
// (or at screen centre with Mode=1). Configured in chabar.ini [crosshair].
#include <d3d9.h>

namespace crosshair {
void Draw(IDirect3DDevice9* dev);
void LoadConfig(const char* iniPath);
// Hides the stock aim crosshair ([crosshair] HideStock=1). Signature-checked; call once after the game is up.
void Install(void (*log)(const char* line));
void SetTest(bool on);   // [debug] TestDraw=1: always drawn at screen centre, animated spread
}
