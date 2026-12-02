#pragma once

#include <cstdint>

namespace clientfixes {

// pedOcclusion: map occluders never hide a ped. hideClassButtons: hide samp's spawn selection buttons (SOLS has no class selection).
void Configure(bool pedOcclusion, bool hideClassButtons);

void Install(uintptr_t samp, void (*log)(const char* line));

void Uninstall();

}
