#pragma once

namespace stockguards {

// Which guards to install (chabar.ini [stockguards]); each one is signature-checked against GTA SA 1.0 US.
struct Options {
    bool tasks        = true;   // all 128 scripted-task records busy: let one go instead of writing record -1
    bool pedCollision = true;   // ped model with a data-less collision model: skip the test instead of faulting in CPed::ProcessEntityCollision
    bool hitColModels = true;   // ped hit-collision model with missing spheres: drop it so SA builds a new one
    bool fxTexture    = true;   // effect emitter without a texture (modded effects.fxp / effectsPC.txd): not drawn
    bool animNodes    = true;   // ped with no animation nodes in the velocity frame update: keep its root frame
};

void Configure(const Options& o);
void Install(void (*log)(const char* line));

}
