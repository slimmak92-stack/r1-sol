#pragma once

namespace watchdog {

void Poll(long fires, void (*log)(const char* line));

const char* Fields();

unsigned long AwayAt();

}
