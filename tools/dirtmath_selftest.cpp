// g++ -std=c++20 -I../src dirtmath_selftest.cpp -o dirtmath_selftest && ./dirtmath_selftest
#include <cstdio>
#include <cmath>
#include <limits>
#include "DirtMath.h"

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_fail; } } while (0)
static bool Near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

int main() {
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    CHECK(Near(dirt::ClampLevel(7.5f), 7.5f));
    CHECK(Near(dirt::ClampLevel(16.0f), 15.0f));   // 16 & 0xF would be a clean car
    CHECK(Near(dirt::ClampLevel(-3.0f), 0.0f));
    CHECK(Near(dirt::ClampLevel(nan), 0.0f));
    CHECK(Near(dirt::ClampLevel(inf), 0.0f));

    CHECK(Near(dirt::FrameMetres(0, 0, 0, 1.0f), 0.0f));
    CHECK(Near(dirt::FrameMetres(0.3f, 0.4f, 0.0f, 1.0f), 0.5f));
    CHECK(Near(dirt::FrameMetres(0.3f, 0.4f, 0.0f, 2.0f), 1.0f));
    CHECK(Near(dirt::FrameMetres(nan, 0, 0, 1.0f), 0.0f));
    CHECK(Near(dirt::FrameMetres(0.3f, 0, 0, nan), 0.0f));
    CHECK(Near(dirt::FrameMetres(0.3f, 0, 0, 0.0f), 0.0f));
    CHECK(Near(dirt::FrameMetres(0.3f, 0, 0, 11.0f), 0.0f));   // absurd time step
    CHECK(Near(dirt::FrameMetres(11.0f, 0, 0, 1.0f), 0.0f));   // absurd speed (teleport / bad read)

    CHECK(Near(dirt::DriveGain(400.0f, 400.0f, 1.0f), 1.0f));
    CHECK(Near(dirt::DriveGain(200.0f, 400.0f, 2.0f), 1.0f));
    CHECK(Near(dirt::DriveGain(100.0f, 0.0f, 1.0f), 0.0f));     // buildup off
    CHECK(Near(dirt::DriveGain(-5.0f, 400.0f, 1.0f), 0.0f));
    CHECK(Near(dirt::DriveGain(nan, 400.0f, 1.0f), 0.0f));
    CHECK(Near(dirt::DriveGain(100.0f, 400.0f, 0.0f), 0.0f));

    std::printf(g_fail ? "%d check(s) failed\n" : "all dirt math checks passed\n", g_fail);
    return g_fail ? 1 : 0;
}
