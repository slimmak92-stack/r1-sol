#pragma once

namespace chatlogs {

void Tick(bool sols, void (*log)(const char* line));

void Flush();

}
