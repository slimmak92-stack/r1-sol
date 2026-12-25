#pragma once
#include <windows.h>
// Built from dmitriyewich/tagOnPlayer (src/tag). Settings: tagOnPlayer.ini next to chabar.asi.
namespace tagonplayer {
void Start(HMODULE self);   // call after MH_Initialize and the DrawHealthBar hook
void Shutdown();            // call before MH_Uninitialize
}
