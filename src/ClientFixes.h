#pragma once

#include <cstdint>

namespace clientfixes {

// pedOcclusion: map occluders never hide a ped. hideClassButtons: hide samp's spawn selection buttons (SOLS has no class selection).
void Configure(bool pedOcclusion, bool hideClassButtons);

// Layout values for the >152-material fade guard that are not in the SOLS or chabar sources: offset of RpGeometry::flags, offset of the alpha byte
// inside RpMaterial, and the bit number of rpGEOMETRYMODULATEMATERIALCOLOR in those flags. 0xFFFFFFFF = unset; the guard is not installed until all three are set.
void ConfigureFadeLayout(uint32_t geometryFlagsAt, uint32_t materialAlphaAt, uint32_t modulateColorBit);

void Install(uintptr_t samp, void (*log)(const char* line));

void Uninstall();

}
