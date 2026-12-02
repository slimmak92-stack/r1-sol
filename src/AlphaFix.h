#pragma once

namespace alphafix {

void Install(void (*log)(const char* line));

void Uninstall();
}
