#pragma once

namespace codsmpguard {

void Install(void (*log)(const char* line));

void OnLoaded(void* module);

}
