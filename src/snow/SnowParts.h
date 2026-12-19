#pragma once

#include <cstdint>
#include <safetyhook.hpp>

namespace snow {

struct State { float fall, cover, sky, wind, frost; };
enum PerfSlot { P_SKY, P_BUILD, P_SHAPE, P_SWAP, P_ROOF, P_FLAKES, P_LENS, P_SLOTS };
enum PerfMaskBit : unsigned { M_SKY = 1, M_GROUND = 2, M_FALL = 4, M_LENS = 8, M_ALL = 15 };
struct FallStat { int flakes, cells, rays; float open, ms; };
struct GroundStat { int shapes, textures, waiting, blind, unreadable, swaps; float mb, cap, ms, swapMs; int dry, roofs; };

const State& Now();
bool Outside();
float Light();
float Quality();
float Air();
void Reply(const char* text);
double Ms();
int Floor(double v);
void Logf(const char* fmt, ...);
float Clamp01(float v);
float Mix(float a, float b, float t);
uint32_t Hash(uint32_t x);
float Unit(uint32_t h);

bool GroundInstall();
void GroundTick();
void GroundDrop();
void GroundHide();
void GroundUninstall();
GroundStat GroundStats();
int GroundWaiting();

void FallTick(float dt);
void FallRender();
void FallDrop();
float FallMs();
FallStat FallStats();

unsigned PerfMask();
bool PerfTesting();
bool PerfOn();
void PerfAdd(PerfSlot s, double ms);
void PerfFrameBegin();
void PerfFrameEnd();
void PerfGpuOpen();
void PerfGpuClose();
void PerfSet(int mode);

}
