#pragma once

// Fixes ported from SilentPatch for SA (CookiePLMonster, MIT licence). Only the plain byte patches with fixed
// GTA SA 1.0 US addresses are here; each one checks the original bytes first and logs a "silentfixes:" line.
namespace silentfixes {

void LoadConfig(const char* ini);                  // chabar.ini [silentfixes]
void InstallEarly(void (*log)(const char* line));  // all fixes; run right after EarlyPatches, before the game has started
void Install(void (*log)(const char* line));       // no-op, kept for the API

}
