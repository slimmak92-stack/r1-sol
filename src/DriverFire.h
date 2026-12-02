#pragma once

namespace driverfire {

// The local player, as the driver, no longer fires the vehicle's drive-by gun shots (the fire button itself is kept).
// Signature-checked against GTA SA 1.0 US; one attempt per run.
void Install(void (*log)(const char* line));

}
