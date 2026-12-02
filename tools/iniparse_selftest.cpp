// g++ -std=c++20 -I src tools/iniparse_selftest.cpp -o iniparse_selftest && ./iniparse_selftest
// MSVC: cl /std:c++20 /EHsc /I src tools\iniparse_selftest.cpp
#include <cmath>
#include <cstdio>
#include <limits>

#include "IniParse.h"

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); g_fail++; } } while (0)

int main() {
    int v[8] = {};
    CHECK(iniparse::ParseIntList("17968", v, 8, 0, 32767) == 1 && v[0] == 17968);
    CHECK(iniparse::ParseIntList(" 17968, 0x4630;18000\t19353 ", v, 8, 0, 32767) == 4 && v[1] == 0x4630 && v[3] == 19353);
    CHECK(iniparse::ParseIntList("", v, 8, 0, 32767) == 0);
    CHECK(iniparse::ParseIntList(nullptr, v, 8, 0, 32767) == 0);
    CHECK(iniparse::ParseIntList("1,2,3,4,5", v, 3, 0, 32767) == 3);                       // capped at cap
    CHECK(iniparse::ParseIntList("-5, abc, 40000, 12x, 7", v, 8, 0, 32767) == 1 && v[0] == 7);   // bad tokens skipped
    CHECK(iniparse::ParseIntList("123456789012345678901234", v, 8, 0, 32767) == 0);        // token too long

    uint32_t u = 7;
    CHECK(iniparse::ParseUnsigned("0x144", u) && u == 0x144);
    CHECK(iniparse::ParseUnsigned("  28  ", u) && u == 28);
    CHECK(iniparse::ParseUnsigned("0xFFFFFFFF", u) && u == 0xFFFFFFFFu);
    u = 7;
    CHECK(!iniparse::ParseUnsigned("", u) && u == 7);                                        // unset stays unset
    CHECK(!iniparse::ParseUnsigned("-1", u));
    CHECK(!iniparse::ParseUnsigned("12abc", u));
    CHECK(!iniparse::ParseUnsigned("0x100000000", u));                                       // over 32 bits
    CHECK(!iniparse::ParseUnsigned(nullptr, u) && u == 7);

    float f = 1.0f;
    CHECK(iniparse::ParseFloatIn("0.15", 0.01f, 10.0f, f) && std::fabs(f - 0.15f) < 1e-6f);
    f = 1.0f;
    CHECK(!iniparse::ParseFloatIn("nan", 0.01f, 10.0f, f) && f == 1.0f);
    CHECK(!iniparse::ParseFloatIn("inf", 0.01f, 10.0f, f));
    CHECK(!iniparse::ParseFloatIn("0", 0.01f, 10.0f, f));
    CHECK(!iniparse::ParseFloatIn("11", 0.01f, 10.0f, f));
    CHECK(!iniparse::ParseFloatIn("1.5x", 0.01f, 10.0f, f));
    CHECK(!iniparse::ParseFloatIn("", 0.01f, 10.0f, f));

    std::printf(g_fail ? "%d FAILED\n" : "all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
