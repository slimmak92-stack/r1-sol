#pragma once
// Snow for chabar.asi. Driven locally (chabar.ini [snow] + optional hotkey); no server packets, no server trust gate.
#include <cstddef>
#include <cstdint>

#include "SnowParts.h"

namespace snow {

void Init(void (*log)(const char*));
void SetEnabled(bool on);
bool Enabled();
void Apply(const State& want, float seconds, int mode);   // values 0..1, mode 0 on / 1 low / 2 off
void Off();
void Stats();
void Perf(int mode);

void Render();
void FrameBegin();
void FrameEnd();
void Shutdown();
void Uninstall();

// Host glue (SnowHost.cpp)
void Configure(const char* ini, void (*log)(const char*));   // reads chabar.ini [snow]
bool Start();                                                 // hooks the render point, applies the ini look

}
