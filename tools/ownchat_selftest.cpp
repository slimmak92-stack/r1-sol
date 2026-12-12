// g++ -std=c++20 -I src tools/ownchat_selftest.cpp -o t && ./t
#include <cstdio>
#include <cstring>
#include "OwnChatParse.h"
using namespace ownchat;
static int bad = 0;
static void T(const char* line, const char* name, Kind want, const char* wantText) {
    char t[300] = {};
    const Kind k = Parse(line, name, Words{}, t, sizeof t);
    const bool ok = k == want && (want == Kind::None || std::strcmp(t, wantText) == 0);
    if (!ok) { ++bad; std::printf("FAIL: '%s' -> kind %d '%s'\n", line, (int)k, t); }
}
int main() {
    T("[12:34:56] Juan_Dela says: hello there", "Juan_Dela", Kind::Say, "hello there");
    T("{FFFFFF}Juan Dela shouts: hey, over here\r\n", "Juan_Dela", Kind::Shout, "hey, over here");
    T("[Tagalog] juan_dela says [low]: psst", "Juan_Dela", Kind::Say, "psst");
    T("[01:02:03] {A1B2C3}Juan_Dela{FFFFFF} says: colour in name", "Juan_Dela", Kind::Say, "colour in name");
    T("Juan_Dela2 says: not me", "Juan_Dela", Kind::None, "");
    T("Maria_Cruz says: not me", "Juan_Dela", Kind::None, "");
    T("Juan_Dela whispers: no", "Juan_Dela", Kind::None, "");
    T("Juan_Dela says:", "Juan_Dela", Kind::None, "");
    T("* Juan_Dela waves", "Juan_Dela", Kind::None, "");
    T("", "Juan_Dela", Kind::None, "");
    T("Juan_Dela says: hi", "", Kind::None, "");
    std::printf(bad ? "%d failed\n" : "all passed\n", bad);
    return bad != 0;
}
