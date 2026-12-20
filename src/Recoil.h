#pragma once

namespace recoil {

void LoadConfig(const char* ini);                 // chabar.ini [recoil]
bool Install(void (*log)(const char* line));      // chains onto the per-frame render call at 0x726AD0

}
