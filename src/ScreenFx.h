#pragma once
#include <d3d9.h>

namespace screenfx {
// CRT scanlines + film grain overlay, ported from ManhuntHUD's FX.cpp (plugin-sdk free).
// Call once per frame from the D3D EndScene hook; draws over the finished frame.
void Configure(bool crt, int crtStrength, bool grain, int grainStrength);
void Draw(IDirect3DDevice9* dev);
void Release();
}
