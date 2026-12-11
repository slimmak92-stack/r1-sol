#pragma once
// Reload ring - own implementation. Draws a progress ring around the crosshair while the local
// player reloads a magazine weapon, with an optional completion flash.
// Everything is drawn from the D3D EndScene hook; the look is configured in chabar.ini [reloadring].
#include <d3d9.h>

namespace reloadring {

// Call once per frame from the EndScene hook.
void Draw(IDirect3DDevice9* dev);

// chabar.ini [reloadring] (all keys optional, see README):
//   Radius, Thickness, Outline (px at 1080p), Opacity (0-100),
//   FillColor, FillColorEnd, TrackColor, FlashColor (RRGGBB hex), CenterDot, Flash, Smooth
void LoadConfig(const char* iniPath);

void SetTest(bool on);                          // [debug] TestDraw=1: ring always on, looping
void SetLog(void (*log)(const char* line));
}
