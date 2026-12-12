#pragma once

namespace dirt {

// Standalone client-side vehicle dirt fix (GTA SA 1.0 US):
//  - rebuilds the blank grime textures from models/generic/vehicle.txd
//  - MakeDirty: stock dirt for every car on every server, with an optional rate scale
//  - SilentPatch's vehicle-dirt fix ported (SetDirtTextures remap, unlimited dirt materials, Shutdown cleanup): no SilentPatch needed
//  - makes every car render its own dirt level through that remap (grime rebuild works without it)
// rate: how fast cars get dirty (1 = stock). remoteCars: 0 = cars driven by other players don't get dirty on this client.
void Configure(float rate, bool remoteCars);
// Driving buildup: a car with a driver gets dirtier by the distance it covers. metresPerLevel is uncalibrated (default 400).
void ConfigureDrive(bool on, float metresPerLevel);
// [dirt] RemapFix: install the ported SilentPatch dirt fix (default on; skipped when SilentPatch already did it).
void ConfigureRemap(bool on);
// true = finished (always, now that no SilentPatch is needed).
bool Install(void (*log)(const char* line));

}
