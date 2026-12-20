// g++ -std=c++17 -I src tools/recoil_selftest.cpp && ./a.out
#include "RecoilCore.h"
#include <cmath>
#include <cstdio>
#include <initializer_list>
using namespace recoilcore;
int main() {
    int bad = 0;
    for (int type : { 22, 24, 25, 30, 31, 34 }) {
        State s;
        OnShot(s, type, false, 1.0f);
        float peak = 0.0f;
        for (int f = 0; f < 150; f++) { Step(s, 0.02f); const float p = Pitch(s); if (std::fabs(p) > peak) { peak = std::fabs(p); } }
        const float rest = std::fabs(Pitch(s)) + std::fabs(Yaw(s));
        std::printf("type %d  peak pitch %.2f deg  after 3 s: %.4f\n", type, peak, rest);
        if (rest > 0.05f || peak <= 0.0f) bad++;
    }
    for (float dt : { 0.005f, 0.02f, 0.05f, 0.1f, 0.5f }) {       // stable at any frame time
        State s; OnShot(s, 24, true, 1.0f);
        for (int f = 0; f < 400; f++) Step(s, dt);
        if (std::fabs(Pitch(s)) > 0.05f || !(std::fabs(Pitch(s)) < 100.0f)) { std::printf("unstable at dt %.3f\n", dt); bad++; }
    }
    State a; for (int i = 0; i < 40; i++) { OnShot(a, 38, false, 1.0f); Step(a, 0.02f); }   // minigun burst stays clamped
    if (std::fabs(Pitch(a)) > 3 * kKickMax + 0.01f) { std::puts("clamp broke"); bad++; }
    std::puts(bad ? "FAIL" : "ok");
    return bad;
}
