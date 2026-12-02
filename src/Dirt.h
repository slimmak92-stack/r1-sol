#pragma once

namespace dirt {

// Standalone client-side vehicle dirt fix (GTA SA 1.0 US):
//  - rebuilds the blank grime textures from models/generic/vehicle.txd
//  - MakeDirty: stock dirt for every car on every server, with an optional rate scale
//  - makes every car render its own dirt level (only with SilentPatch's SetDirtTextures; grime rebuild works without)
// rate: how fast cars get dirty (1 = stock). remoteCars: 0 = cars driven by other players don't get dirty on this client.
void Configure(float rate, bool remoteCars);
// Driving buildup: a car with a driver gets dirtier by the distance it covers. metresPerLevel is uncalibrated (default 400).
void ConfigureDrive(bool on, float metresPerLevel);
// true = finished; false = SilentPatch not there yet, call again (every ~100 ms, up to 50 times).
bool Install(void (*log)(const char* line));

}
