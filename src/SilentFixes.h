#pragma once

// Fixes ported from SilentPatch for SA (CookiePLMonster, MIT licence). Only the plain byte patches with fixed
// GTA SA 1.0 US addresses are here; each one checks the original bytes first and logs a "silentfixes:" line.
namespace silentfixes {

void LoadConfig(const char* ini);                  // chabar.ini [silentfixes]
void InstallEarly(void (*log)(const char* line));  // before the streaming lists are built (run with EarlyPatches)
void Install(void (*log)(const char* line));       // the rest, from the init thread once the game is up

}
