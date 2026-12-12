#pragma once

namespace fpsfixes {

extern char g_skip[128];
extern bool g_disableSiren;

bool Install(void (*sink)(const char* line));

}
