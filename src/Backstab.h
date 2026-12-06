#pragma once

namespace backstab {

// Blocks the local player's knife stealth kill (CPedIntelligence::TestForStealthKill answers "no").
// Signature-checked against GTA SA 1.0 US; one attempt per run.
void Install(void (*log)(const char* line));

}
