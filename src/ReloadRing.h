#pragma once
#include <d3d9.h>

namespace reloadring {
// Call once per frame from the D3D EndScene hook. Draws a progress ring around the crosshair
// while the local player reloads a magazine weapon.
void Draw(IDirect3DDevice9* dev);
void SetTest(bool on);
void SetLog(void (*log)(const char* line));
}
