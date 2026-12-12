// CRT scanlines + film grain, ported from ManhuntHUD (FX.cpp) without plugin-sdk.
//  - CRT: thin black bars every 4.5 px (at 1080p) that scroll slowly; alpha 12 at 100% strength.
//  - Grain: ManhuntHUD's own 64x64 "noise" texture (white, alpha-only, embedded below), tiled at 204.8 px,
//    random offset and random flip every frame, drawn white with GrainStrength (0-255) alpha.
#include "ScreenFx.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace screenfx {
namespace {

constexpr int kNoiseSize = 64;
// Alpha channel of ManhuntHUD's mhud.txd "noise" texture (RGB is plain white), row-major 64x64.
const uint8_t kNoiseAlpha[kNoiseSize * kNoiseSize] = {
    0,0,42,0,42,0,0,0,0,15,33,83,0,0,0,0,51,0,0,0,108,0,0,0,0,0,15,0,33,15,0,0,
    0,51,92,0,0,15,0,0,92,0,0,24,0,0,0,0,0,0,59,0,15,92,0,0,59,0,83,33,0,0,0,0,
    0,42,51,15,67,0,0,0,0,0,15,0,0,42,0,0,59,0,76,0,0,67,67,0,0,15,0,0,0,15,0,0,
    0,0,76,0,83,67,0,0,0,51,0,76,0,42,0,0,0,15,0,0,0,0,0,83,76,0,67,0,15,42,33,0,
    15,0,0,0,0,67,24,0,76,0,42,51,0,0,0,0,0,15,0,33,0,0,0,0,92,15,0,51,59,51,0,0,
    0,0,67,0,33,0,0,42,0,0,0,59,83,15,0,0,33,0,0,24,0,0,76,0,0,33,0,0,33,0,0,0,
    15,59,0,76,92,0,0,0,0,59,0,33,59,15,0,0,51,59,0,0,0,67,33,0,15,67,0,0,83,0,24,0,
    0,24,51,0,0,59,0,0,0,92,51,24,0,0,0,0,0,42,0,0,0,0,0,15,0,0,0,83,92,0,42,0,
    42,0,15,67,83,0,0,59,83,0,24,0,108,0,0,15,24,0,0,0,0,0,0,0,15,0,0,0,0,0,15,83,
    15,0,0,51,59,0,15,0,67,0,67,0,92,24,59,0,0,0,15,0,15,42,24,0,0,24,42,0,0,0,33,122,
    42,0,0,0,15,0,0,15,0,83,83,0,15,51,92,92,0,108,0,0,59,0,0,0,0,0,59,24,0,59,108,42,
    99,51,0,0,0,83,0,0,15,33,0,0,15,0,67,0,15,0,0,0,59,42,24,0,76,67,0,67,0,0,42,42,
    0,42,67,0,92,15,0,42,0,0,0,0,0,0,15,24,0,0,0,0,15,51,0,51,0,0,0,0,0,0,67,15,
    0,0,108,92,24,15,0,0,99,0,0,0,0,0,0,0,0,24,33,59,42,0,15,0,0,15,0,76,0,0,0,0,
    33,0,0,0,0,33,0,0,67,76,51,0,0,0,83,67,0,42,0,15,15,42,0,83,0,0,0,24,0,0,24,15,
    0,15,92,33,0,0,0,42,0,0,0,0,0,15,0,51,0,0,0,0,24,0,15,15,92,0,0,42,0,108,0,0,
    0,67,42,83,0,0,0,76,0,0,0,0,92,0,0,0,0,99,0,0,0,42,0,15,42,51,92,0,0,24,33,0,
    0,15,24,0,15,0,0,67,15,51,0,92,0,0,0,0,0,76,0,0,0,92,24,0,0,0,0,0,24,99,0,0,
    51,15,0,0,0,0,0,0,0,0,0,0,83,0,0,76,67,0,42,42,24,0,0,0,42,24,15,83,0,0,15,0,
    0,0,42,0,24,0,0,0,0,92,24,83,0,0,0,0,0,0,0,0,0,24,0,51,0,0,0,15,0,0,15,0,
    0,0,0,0,24,42,0,0,0,0,0,24,0,0,0,0,0,0,0,76,0,0,0,0,0,76,42,0,0,0,15,0,
    67,0,0,0,59,0,0,0,0,0,0,83,0,0,116,0,0,0,0,24,0,15,0,15,0,51,0,0,0,0,0,0,
    59,0,83,0,67,83,0,15,0,0,0,0,0,0,33,67,0,42,0,0,0,42,42,0,0,51,0,0,0,92,33,0,
    0,0,51,0,0,42,76,76,51,42,24,0,0,33,59,0,0,0,59,33,83,0,15,0,0,15,0,0,0,15,0,51,
    0,0,15,15,0,0,0,0,0,0,59,0,51,24,76,15,0,67,0,59,24,0,0,0,51,0,15,0,76,76,24,33,
    0,42,0,67,0,0,0,0,51,0,0,0,0,99,0,83,0,0,0,0,0,67,0,0,0,0,67,0,0,0,15,24,
    0,0,15,33,15,0,83,0,0,67,0,24,42,0,51,24,0,0,15,0,24,0,83,0,0,0,0,42,0,0,33,0,
    0,15,0,51,0,0,0,0,83,0,0,0,0,0,24,59,83,24,15,24,0,0,0,0,0,0,15,0,0,0,0,0,
    116,0,0,0,33,33,99,0,0,42,0,0,42,0,15,0,42,0,0,0,67,42,15,42,0,0,51,67,42,24,0,0,
    0,0,15,83,0,59,0,0,0,0,0,0,0,76,0,59,0,0,0,15,83,108,0,0,0,0,0,0,51,0,0,59,
    0,0,33,33,0,0,0,0,0,0,0,0,0,0,0,0,0,15,42,0,0,0,0,0,0,0,0,0,15,0,59,0,
    0,76,0,0,0,0,0,0,15,0,0,0,42,0,0,15,0,24,0,0,51,42,0,0,0,0,59,0,0,0,0,0,
    0,0,0,15,15,0,51,0,0,0,0,0,42,0,0,51,0,0,0,24,0,0,0,42,24,33,59,0,15,42,0,0,
    92,0,0,33,0,0,0,24,0,99,51,0,42,0,59,42,0,0,0,67,0,0,24,0,33,0,42,0,0,42,0,15,
    0,0,42,24,0,0,92,0,24,0,42,15,83,0,0,0,76,0,51,76,51,24,0,0,59,51,0,0,0,15,42,0,
    33,116,0,67,0,15,0,51,92,0,0,67,0,0,0,24,0,51,0,0,24,0,0,0,42,0,0,0,0,0,0,0,
    0,24,0,0,0,15,0,24,42,0,0,0,99,0,51,42,0,0,24,0,15,0,59,15,24,0,0,0,24,0,0,99,
    0,76,0,24,0,0,0,99,15,0,92,92,0,0,0,15,0,0,0,0,15,0,76,24,24,0,24,67,0,33,0,59,
    42,15,59,24,51,92,0,0,42,15,0,0,0,0,0,67,33,92,0,59,0,42,67,67,0,76,0,0,0,51,0,0,
    0,83,0,0,0,0,76,42,0,0,0,0,15,0,0,15,33,0,0,15,0,42,0,83,0,0,0,59,0,0,33,0,
    0,0,0,0,0,0,24,0,0,0,76,24,0,0,0,0,24,59,24,0,0,24,0,0,0,0,0,0,83,83,0,92,
    0,0,15,0,67,0,116,67,0,76,0,0,15,0,0,0,76,0,0,0,0,0,0,0,67,33,15,99,0,0,0,15,
    0,0,0,0,0,0,0,24,0,0,0,33,0,83,0,24,0,0,0,0,0,15,51,51,0,0,59,0,0,0,0,0,
    0,15,0,0,42,0,0,0,0,0,0,0,42,33,0,76,0,0,0,0,0,0,42,0,0,67,0,0,0,59,0,0,
    0,42,0,67,0,15,76,0,0,0,0,0,0,0,0,15,0,0,0,42,15,15,0,92,0,0,0,0,0,0,0,0,
    83,116,0,0,51,0,33,42,0,15,0,24,24,83,0,24,0,15,0,0,24,33,76,15,0,51,0,67,0,15,0,0,
    15,0,0,0,0,0,0,24,51,76,0,15,0,0,33,0,0,0,0,42,0,0,24,0,0,0,0,67,0,0,42,0,
    0,129,108,0,51,15,33,15,0,0,0,24,67,83,42,76,42,76,0,0,0,0,67,0,0,83,0,0,0,51,15,15,
    0,0,83,83,0,0,15,0,0,42,59,0,0,76,0,0,0,0,0,0,83,0,0,0,59,0,15,0,0,0,42,0,
    76,76,0,15,0,67,0,42,0,42,15,51,0,42,0,51,67,0,0,33,0,33,0,42,0,67,0,15,24,51,0,0,
    0,0,0,83,0,24,24,0,0,0,0,0,0,0,15,42,0,0,0,0,83,15,15,0,0,59,0,15,99,33,0,0,
    0,0,0,42,0,76,67,76,33,0,51,0,33,24,24,0,59,0,42,0,33,24,15,99,15,0,0,24,59,99,51,0,
    92,0,0,51,92,0,0,59,0,15,0,0,0,0,0,0,0,0,0,33,0,83,0,15,42,0,0,0,0,51,51,0,
    15,15,0,0,67,51,24,0,0,51,0,0,33,0,15,0,99,15,15,0,0,83,0,0,51,0,0,0,42,15,83,33,
    0,51,0,83,0,0,0,0,0,0,0,0,67,15,0,0,92,59,67,51,33,42,59,51,0,0,42,0,0,0,0,15,
    0,24,0,0,0,24,51,0,42,83,0,33,0,0,0,42,0,0,0,0,59,0,0,24,92,92,0,0,0,0,0,42,
    0,0,76,0,42,0,0,0,0,0,0,92,0,0,0,0,33,0,15,15,0,0,0,24,42,0,0,0,0,67,33,15,
    83,0,0,0,0,99,0,0,59,0,24,0,0,99,51,59,0,42,0,51,76,0,83,0,51,116,76,24,59,42,0,0,
    92,0,0,0,0,0,0,0,0,0,0,0,83,0,42,33,0,0,0,0,15,0,0,83,15,0,33,0,33,0,42,0,
    24,0,67,0,0,0,59,0,0,0,15,0,0,0,83,33,0,0,0,42,0,51,51,0,0,83,0,33,0,0,0,0,
    0,0,0,0,0,0,24,0,0,83,15,0,0,0,51,33,83,42,0,0,0,0,0,0,0,33,0,0,0,83,0,0,
    0,15,0,0,0,0,51,33,0,15,99,76,0,0,15,0,0,0,15,42,0,33,33,0,15,0,76,67,0,83,15,42,
    76,0,0,0,0,15,83,0,0,0,0,0,0,0,51,0,0,0,0,0,59,24,0,0,0,0,0,42,0,0,83,42,
    0,0,0,0,0,0,0,0,0,92,51,15,0,0,0,42,42,0,0,0,76,0,0,0,15,15,76,24,76,0,76,0,
    0,0,0,42,0,76,0,0,0,24,24,0,0,42,59,59,0,0,0,0,0,24,0,33,42,0,0,0,0,0,0,0,
    0,0,0,0,15,0,0,0,15,83,0,0,24,0,92,33,0,0,0,0,0,0,0,33,15,0,76,0,0,0,0,0,
    0,51,42,0,59,0,0,0,15,42,0,0,0,0,0,0,15,0,33,108,76,0,42,0,0,42,15,0,0,0,0,51,
    33,0,0,24,67,0,0,0,0,0,0,24,0,0,51,0,0,0,0,24,99,99,24,0,0,15,24,0,0,24,15,0,
    0,0,15,76,15,33,99,33,0,0,0,0,0,0,51,24,0,0,0,24,0,0,0,67,0,15,15,0,24,24,0,0,
    0,15,92,24,0,24,0,0,76,0,0,0,0,0,24,0,0,0,0,51,0,59,83,15,15,0,0,24,0,0,0,51,
    0,83,0,33,0,0,0,0,59,0,0,0,0,0,0,0,0,0,0,0,0,0,59,92,0,83,0,0,0,83,33,24,
    99,67,0,0,24,0,0,15,15,83,92,0,0,0,0,0,0,0,0,0,42,0,0,0,92,15,0,42,24,15,0,0,
    15,42,33,0,15,0,15,24,0,0,0,15,0,67,0,76,0,0,0,0,0,0,0,0,0,0,0,42,24,0,15,0,
    51,0,0,0,0,0,0,0,24,0,0,15,0,108,0,0,24,0,0,0,0,51,42,0,0,0,0,24,59,0,0,59,
    99,67,0,0,0,76,0,0,0,0,0,0,0,0,76,0,0,15,83,0,0,42,15,0,51,0,0,0,0,15,67,51,
    33,0,0,108,15,83,15,51,0,15,0,0,0,0,0,99,0,59,42,76,42,0,0,42,0,0,0,59,15,0,0,0,
    0,51,0,15,0,0,24,24,0,0,15,33,0,59,0,51,33,42,0,15,15,0,42,0,0,0,0,76,67,42,0,0,
    0,0,122,0,0,0,0,51,0,15,0,51,0,15,67,67,42,0,76,0,0,0,83,0,0,67,0,0,51,0,0,0,
    15,0,15,51,0,0,0,92,0,59,83,0,0,67,33,24,51,83,0,15,83,15,0,0,0,15,0,0,33,0,108,67,
    0,0,51,0,0,116,0,0,0,0,0,0,15,0,67,33,33,42,0,0,0,0,0,0,24,0,0,0,0,42,0,33,
    24,15,0,0,59,0,83,59,15,0,0,0,76,15,42,24,0,15,0,0,0,0,0,59,0,0,83,0,42,15,59,0,
    15,0,0,0,0,83,24,51,51,0,42,0,42,0,42,51,24,0,15,0,0,0,42,0,0,0,15,0,24,0,15,42,
    0,0,0,0,0,0,0,15,0,42,0,0,0,0,0,51,15,0,0,33,0,0,0,0,0,0,0,0,42,0,67,51,
    42,0,0,59,99,0,15,0,0,0,0,0,51,15,0,0,51,67,0,0,0,0,33,0,0,0,0,0,15,42,0,0,
    0,0,42,0,0,59,0,15,0,0,0,42,24,0,0,0,0,0,24,0,15,67,0,99,0,0,0,0,0,15,51,59,
    51,0,0,0,0,0,0,24,0,0,0,0,33,0,0,24,0,0,24,99,0,0,0,92,15,67,0,0,0,15,0,42,
    0,0,0,0,76,0,0,0,0,0,0,0,0,51,42,0,67,15,0,0,59,0,15,0,42,0,15,0,15,0,33,42,
    0,0,24,0,0,33,15,0,0,0,0,0,15,0,59,0,51,24,83,0,0,51,0,24,59,67,0,0,0,0,76,0,
    83,33,0,42,67,0,33,83,0,0,15,24,42,0,76,0,0,59,42,99,24,15,24,24,0,0,0,0,42,0,67,15,
    15,15,76,0,83,0,67,0,0,0,0,0,24,0,0,15,0,15,0,42,15,0,42,0,0,0,0,0,0,0,42,42,
    0,42,92,0,0,0,0,0,0,0,33,0,0,0,0,0,0,59,0,0,0,15,0,24,51,0,15,24,33,83,0,0,
    15,83,33,0,15,24,0,76,0,15,0,0,59,0,33,59,0,0,67,0,0,0,0,0,0,51,0,0,15,0,24,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,24,0,99,0,0,0,0,15,0,59,0,0,0,0,0,0,15,
    24,0,0,0,15,51,59,51,0,51,0,33,0,0,59,0,0,0,83,76,0,51,0,15,0,24,67,15,42,83,0,15,
    0,51,0,0,24,0,0,0,0,0,33,0,0,0,0,83,92,0,15,33,67,0,83,0,0,0,0,0,0,0,0,0,
    0,0,99,59,15,0,0,33,59,0,0,67,0,0,15,0,59,24,0,15,83,0,83,0,67,0,0,76,59,0,0,0,
    0,15,67,0,0,0,83,0,67,67,0,0,0,0,67,76,42,67,67,83,0,0,42,67,0,0,0,0,0,59,0,0,
    42,0,33,0,15,0,0,24,33,24,0,0,0,0,0,15,51,0,0,15,0,33,0,0,0,67,0,51,0,0,0,0,
    0,0,83,42,0,59,42,0,0,0,33,67,0,0,0,0,0,15,15,33,0,24,0,0,67,0,0,0,15,0,0,15,
    0,0,0,0,0,59,0,51,0,83,0,42,51,51,33,0,0,0,51,0,24,0,59,33,0,0,76,0,0,0,0,33,
    15,0,83,0,59,0,0,0,0,0,0,51,0,51,0,42,0,15,0,0,0,24,33,0,99,42,15,0,15,83,0,15,
    0,0,42,15,59,15,0,0,24,0,51,15,83,0,42,0,33,67,42,15,0,0,0,0,0,0,15,0,24,0,0,24,
    67,0,0,67,42,59,0,15,15,0,0,0,24,76,0,59,0,0,0,33,0,0,0,76,0,99,0,76,0,0,33,83,
    0,24,0,42,0,0,0,0,0,0,15,59,0,0,42,0,0,0,76,42,0,0,0,0,0,0,15,0,0,33,0,0,
    15,0,33,0,0,24,0,33,59,0,15,0,0,76,33,0,59,33,0,42,67,0,42,0,33,0,0,42,0,83,0,24,
    0,0,15,0,0,0,15,0,0,0,0,24,59,15,42,92,0,51,0,15,0,33,33,0,0,0,0,0,0,33,0,0,
    0,0,0,0,0,0,24,0,0,0,33,0,0,0,42,0,0,0,33,0,0,0,33,24,0,0,116,0,0,15,0,0,
    67,0,0,51,59,0,0,67,99,67,15,67,0,0,24,0,33,0,51,0,0,0,51,0,0,0,24,24,0,0,51,0,
    0,15,0,0,0,0,0,42,24,0,0,0,15,92,0,0,0,0,42,15,33,0,0,15,24,0,59,0,0,15,0,67,
    0,0,0,15,0,0,42,0,0,0,33,0,24,0,0,15,0,33,33,0,51,24,0,0,15,51,83,15,0,0,0,0,
    0,0,42,0,42,0,59,0,0,42,15,0,0,15,67,0,0,59,0,33,42,59,0,42,0,24,0,15,33,0,15,67,
    0,24,0,0,92,0,0,0,0,0,59,0,0,0,0,42,24,0,67,76,0,0,0,0,0,0,0,0,0,0,15,0,
    0,0,0,0,0,0,83,0,59,0,42,0,0,0,0,76,0,24,0,0,0,0,0,33,15,0,0,59,0,0,59,51,
    0,0,0,0,0,24,0,0,0,51,0,33,59,0,0,15,24,0,0,0,15,0,0,0,0,0,0,76,0,42,0,0,
    59,0,0,0,15,0,0,0,0,0,33,83,0,0,59,0,59,0,24,83,0,0,0,0,0,0,33,24,0,0,0,0,
    24,0,0,92,67,0,0,92,0,15,0,59,0,0,0,0,92,0,83,0,42,42,0,15,0,51,0,0,0,0,0,0,
    0,0,0,0,0,33,51,59,33,0,92,67,51,0,92,0,0,59,0,0,51,15,24,51,33,0,15,0,0,0,0,0,
    15,0,0,0,0,0,33,59,0,0,92,0,0,0,0,0,0,33,15,33,83,24,0,76,0,0,0,15,0,24,51,0,
    0,33,0,0,15,0,83,0,0,0,15,15,0,0,24,59,0,51,33,0,0,0,15,0,0,0,0,0,67,0,59,0,
    0,76,0,99,0,76,0,15,0,76,0,0,15,24,42,83,0,15,24,0,33,0,15,92,33,0,0,42,0,51,0,0,
    76,42,92,0,0,24,0,42,0,0,83,0,0,0,42,0,0,0,24,0,59,0,0,42,0,0,0,59,0,67,0,0,
    67,0,0,0,42,24,0,0,0,0,15,76,0,0,0,92,42,0,83,42,0,42,0,0,0,15,0,67,116,0,51,76,
    15,42,0,0,0,76,83,15,0,0,67,0,15,83,59,0,0,0,0,0,0,24,99,0,33,0,42,0,0,0,67,0,
    0,51,83,0,59,24,15,0,0,0,0,0,0,0,108,15,33,76,0,0,33,0,92,67,42,83,0,0,0,0,0,0,
    0,0,51,15,76,0,92,0,0,83,0,0,0,15,0,15,33,116,0,92,0,0,59,0,0,59,0,0,0,15,15,0,
    92,42,76,83,0,83,92,42,51,51,15,0,0,92,0,15,0,42,0,33,0,0,0,0,15,51,0,15,0,0,0,51,
    0,67,0,0,0,0,0,0,0,76,0,59,83,42,0,0,67,0,0,83,0,0,0,33,15,0,0,99,0,59,0,0,
    15,24,0,59,0,0,15,0,0,0,0,51,24,0,0,0,15,0,33,0,15,0,0,0,0,59,0,15,0,24,0,0,
};

constexpr float kCrtSpacing = 4.5f, kCrtThickness = 2.9f, kCrtScroll = 0.09f;   // at 1080p, same as ManhuntHUD
constexpr float kGrainTile = 256.0f * 0.8f;
constexpr DWORD kFvfFlat = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
constexpr DWORD kFvfTex  = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

struct VFlat { float x, y, z, rhw; DWORD c; };
struct VTex  { float x, y, z, rhw; DWORD c; float u, v; };

bool g_crt = true, g_grain = true;
int g_crtStrength = 100, g_grainStrength = 25;
IDirect3DTexture9* g_noise = nullptr;
IDirect3DDevice9* g_noiseDev = nullptr;
bool g_noiseFailed = false;
std::vector<VFlat> g_lines;

bool MakeNoise(IDirect3DDevice9* dev) {
    if (g_noise && g_noiseDev == dev) return true;
    if (g_noise) { g_noise->Release(); g_noise = nullptr; }
    g_noiseDev = dev;
    IDirect3DTexture9* t = nullptr;
    if (FAILED(dev->CreateTexture(kNoiseSize, kNoiseSize, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, nullptr)) || !t) return false;
    D3DLOCKED_RECT lr{};
    if (FAILED(t->LockRect(0, &lr, nullptr, 0))) { t->Release(); return false; }
    for (int y = 0; y < kNoiseSize; ++y) {
        DWORD* row = reinterpret_cast<DWORD*>(static_cast<uint8_t*>(lr.pBits) + y * lr.Pitch);
        for (int x = 0; x < kNoiseSize; ++x) row[x] = (static_cast<DWORD>(kNoiseAlpha[y * kNoiseSize + x]) << 24) | 0x00FFFFFFu;
    }
    t->UnlockRect(0);
    g_noise = t;
    return true;
}

// Saves the few states the overlay touches and puts them back afterwards.
struct Guard {
    IDirect3DDevice9* d;
    static constexpr D3DRENDERSTATETYPE kRS[11] = {
        D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_ZENABLE, D3DRS_ZWRITEENABLE,
        D3DRS_CULLMODE, D3DRS_LIGHTING, D3DRS_FOGENABLE, D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE,
        D3DRS_SCISSORTESTENABLE};
    static constexpr D3DTEXTURESTAGESTATETYPE kTSS[6] = {
        D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2, D3DTSS_COLORARG2};
    DWORD rs[11]{}, tss[6]{}, minF = 0, magF = 0, fvf = 0, colorOp1 = 0, texIdx = 0, texXf = 0, addrU = 0, addrV = 0;
    IDirect3DBaseTexture9* tex = nullptr;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;

    explicit Guard(IDirect3DDevice9* dev) : d(dev) {
        for (int i = 0; i < 11; ++i) d->GetRenderState(kRS[i], &rs[i]);
        for (int i = 0; i < 6; ++i) d->GetTextureStageState(0, kTSS[i], &tss[i]);
        d->GetTextureStageState(1, D3DTSS_COLOROP, &colorOp1);
        d->GetSamplerState(0, D3DSAMP_MINFILTER, &minF);
        d->GetSamplerState(0, D3DSAMP_MAGFILTER, &magF);
        d->GetTextureStageState(0, D3DTSS_TEXCOORDINDEX, &texIdx);
        d->GetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, &texXf);
        d->GetSamplerState(0, D3DSAMP_ADDRESSU, &addrU);
        d->GetSamplerState(0, D3DSAMP_ADDRESSV, &addrV);
        d->GetTexture(0, &tex); d->GetFVF(&fvf); d->GetVertexShader(&vs); d->GetPixelShader(&ps);
        d->SetVertexShader(nullptr); d->SetPixelShader(nullptr);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        d->SetRenderState(D3DRS_ZENABLE, FALSE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        d->SetRenderState(D3DRS_LIGHTING, FALSE);
        d->SetRenderState(D3DRS_FOGENABLE, FALSE);
        d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        // the grain quads use texcoord set 0 as is: no leftover texcoord index / transform / address mode from the game's last draw
        d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    }
    ~Guard() {
        for (int i = 0; i < 11; ++i) d->SetRenderState(kRS[i], rs[i]);
        for (int i = 0; i < 6; ++i) d->SetTextureStageState(0, kTSS[i], tss[i]);
        d->SetTextureStageState(1, D3DTSS_COLOROP, colorOp1);
        d->SetSamplerState(0, D3DSAMP_MINFILTER, minF);
        d->SetSamplerState(0, D3DSAMP_MAGFILTER, magF);
        d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, texIdx);
        d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, texXf);
        d->SetSamplerState(0, D3DSAMP_ADDRESSU, addrU);
        d->SetSamplerState(0, D3DSAMP_ADDRESSV, addrV);
        d->SetTexture(0, tex); if (tex) tex->Release();
        d->SetFVF(fvf);
        d->SetVertexShader(vs); if (vs) vs->Release();
        d->SetPixelShader(ps); if (ps) ps->Release();
    }
};

void DrawCrt(IDirect3DDevice9* dev, float w, float h) {
    const DWORD alpha = static_cast<DWORD>((12 * g_crtStrength) / 100);
    if (alpha == 0) return;
    const float res = std::max(0.25f, h / 1080.0f);
    const float spacing = std::max(2.0f, kCrtSpacing * res);
    const float thick = std::max(1.0f, kCrtThickness * res);
    const float offset = std::fmod(static_cast<float>(GetTickCount()) * kCrtScroll * res, spacing);
    const DWORD c = alpha << 24;   // black
    g_lines.clear();
    for (float y = offset; y < h; y += spacing) {
        const float y2 = y + thick;
        g_lines.push_back({0, y, 0, 1, c}); g_lines.push_back({w, y, 0, 1, c}); g_lines.push_back({0, y2, 0, 1, c});
        g_lines.push_back({w, y, 0, 1, c}); g_lines.push_back({w, y2, 0, 1, c}); g_lines.push_back({0, y2, 0, 1, c});
    }
    if (g_lines.empty()) return;
    dev->SetTexture(0, nullptr);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    dev->SetFVF(kFvfFlat);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(g_lines.size() / 3), g_lines.data(), sizeof(VFlat));
}

void DrawGrain(IDirect3DDevice9* dev, float w, float h) {
    if (g_noiseFailed) return;
    if (!MakeNoise(dev)) { g_noiseFailed = true; return; }
    const float tile = kGrainTile;
    const float xo = static_cast<float>(rand() % static_cast<int>(tile)) - tile;
    const float yo = static_cast<float>(rand() % static_cast<int>(tile)) - tile;
    float u1 = 0, u2 = 1, v1 = 0, v2 = 1;
    const int r = rand() % 4;
    if (r == 1) std::swap(u1, u2);
    if (r == 2) std::swap(v1, v2);
    if (r == 3) { std::swap(u1, u2); std::swap(v1, v2); }
    const DWORD c = (static_cast<DWORD>(g_grainStrength) << 24) | 0x00FFFFFFu;

    dev->SetTexture(0, g_noise);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);   // plain white from the vertex colour
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);     // texture alpha * strength
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    dev->SetFVF(kFvfTex);
    for (float x = xo; x < w; x += tile) {
        for (float y = yo; y < h; y += tile) {
            const float x2 = x + tile, y2 = y + tile;
            VTex q[6] = {
                {x,  y,  0, 1, c, u1, v1}, {x2, y,  0, 1, c, u2, v1}, {x,  y2, 0, 1, c, u1, v2},
                {x2, y,  0, 1, c, u2, v1}, {x2, y2, 0, 1, c, u2, v2}, {x,  y2, 0, 1, c, u1, v2},
            };
            dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, q, sizeof(VTex));
        }
    }
}

}  // namespace

void Configure(bool crt, int crtStrength, bool grain, int grainStrength) {
    g_crt = crt; g_grain = grain;
    g_crtStrength = std::max(0, std::min(100, crtStrength));
    g_grainStrength = std::max(0, std::min(255, grainStrength));
}

void Draw(IDirect3DDevice9* dev) {
    const bool crt = g_crt && g_crtStrength > 0, grain = g_grain && g_grainStrength > 0;
    if (!dev || (!crt && !grain)) return;
    D3DVIEWPORT9 vp{};
    if (FAILED(dev->GetViewport(&vp)) || vp.Width < 64 || vp.Height < 64) return;
    const float w = static_cast<float>(vp.Width), h = static_cast<float>(vp.Height);
    Guard guard(dev);
    if (crt) DrawCrt(dev, w, h);
    if (grain) DrawGrain(dev, w, h);
}

void Release() {
    if (g_noise) { g_noise->Release(); g_noise = nullptr; }
    g_noiseDev = nullptr;
}

}  // namespace screenfx
