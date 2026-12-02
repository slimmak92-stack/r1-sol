#pragma once

namespace unbreakable {

// Map objects of the listed model ids can't be broken (CObject::m_nColDamageEffect is set to 0 as the object is made).
// The list comes from chabar.ini [unbreakable] Models=; SOLS.asi's own list was one model, 17968, which is specific to the SOLS map.
// An empty list installs nothing. Objects already streamed in are fixed too.
void Configure(const int* models, int count);
void Install(void (*log)(const char* line));

}
