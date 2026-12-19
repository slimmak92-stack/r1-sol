#pragma once

namespace lowgfx {

// chabar.ini [lowgfx]; every address is optional and checked before it is touched.
void LoadConfig(const char* ini);
bool Install(void (*log)(const char* line));

}
