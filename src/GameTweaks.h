#pragma once

namespace gametweaks {

// Gameplay changes ported from SOLS.asi; all off unless chabar.ini turns them on (chabar.ini [gametweaks]).
struct Options {
    bool  noCityDrag = false;         // cars keep their top speed on the streets GTA slows (CCullZones::DoExtraAirResistanceForPlayer returns at once)
    bool  swimCap = false;            // the local player's swim speed is capped (GTA speed units per step, 1.0 = 180 km/h as SOLS.asi logs it)
    float swimCapStep = 0.15f;        // SOLS.asi's value (its log calls it 7.5 m/s); uncalibrated on your build
    bool  cameraBigObjects = false;   // a fast car's camera collides with big still objects (>= 2.0 radius) like it does on foot
};

void Configure(const Options& o);
void Install(void (*log)(const char* line));

}
