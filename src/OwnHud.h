#pragma once
// Your own nametag, health bar and chat bubble (SA-MP never draws them for yourself).
//  * chat bubble: watches SAMP\chatlog.txt for lines where YOUR character says / shouts, draws the text over your head
//  * nametag: your name over your head (white, black shadow); the health bar itself is drawn by main.cpp
// All of it is 2D drawing from the EndScene hook, same as Crosshair / ScreenFx. Configured in chabar.ini [ownhud].
#include <d3d9.h>
#include <windows.h>

namespace ownhud {
void LoadConfig(const char* iniPath);
void SetLog(void (*log)(const char* line));
bool WantBar();      // [ownhud] HealthBar=1
bool WantLabels();   // [ownhud] Nametag=1 or ChatBubble=1
// Polls the chat log (throttled to every 250 ms). Call every frame from the game thread.
void Tick();
// nametag + bubble. cx = screen x of the head, nameY = screen y of the nametag line, s = size scale, alpha 0..255.
void DrawLabels(IDirect3DDevice9* dev, float cx, float nameY, float s, DWORD alpha);
}
