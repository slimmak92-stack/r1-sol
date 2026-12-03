// g++ -std=c++20 -I../src dirtgrunge_selftest.cpp -o dirtgrunge_selftest && ./dirtgrunge_selftest [out.raw]
// With an argument it also writes the 256x256 B,G,R,A pattern (for patching a vehicle.txd offline).
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "DirtGrunge.h"

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_fail; } } while (0)

int main(int argc, char** argv) {
    const int w = 256, h = 256;
    std::vector<uint8_t> white(w * h * 4, 255), g(w * h * 4, 0);
    CHECK(dirt::IsBlankGrunge(white.data(), w, h));
    dirt::GenerateGrunge(g.data(), w, h);
    CHECK(!dirt::IsBlankGrunge(g.data(), w, h));
    int lo = 255, hi = 0; long sum = 0;
    for (int i = 0; i < w * h; ++i) { const int r = g[i * 4 + 2]; lo = r < lo ? r : lo; hi = r > hi ? r : hi; sum += r; }
    std::printf("red channel min %d max %d mean %ld\n", lo, hi, sum / (w * h));
    CHECK(lo < 140 && hi > 200);                 // real contrast, not flat
    // tiles: the wrap seam must be as smooth as any other column step
    long seam = 0, inner = 0;
    for (int y = 0; y < h; ++y) {
        seam += std::abs(g[(y * w + 0) * 4 + 2] - g[(y * w + w - 1) * 4 + 2]);
        inner += std::abs(g[(y * w + 100) * 4 + 2] - g[(y * w + 101) * 4 + 2]);
    }
    CHECK(seam < inner * 3 + 50 * h / 10);
    if (argc > 1) { FILE* f = std::fopen(argv[1], "wb"); if (f) { std::fwrite(g.data(), 1, g.size(), f); std::fclose(f); } }
    std::printf(g_fail ? "FAILED\n" : "ok\n");
    return g_fail ? 1 : 0;
}
