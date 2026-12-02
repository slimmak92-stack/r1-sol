#pragma once
// Pure parsers for chabar.ini values (checked natively by tools/iniparse_selftest.cpp).
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace iniparse {

// "17968, 0x4630;18000" -> ints in [minV, maxV]. Separators: comma, semicolon, space, tab.
// Returns how many were stored (at most cap). Any token that is not a clean in-range number is skipped.
inline int ParseIntList(const char* s, int* out, int cap, int minV, int maxV) {
    int n = 0;
    if (!s || !out || cap <= 0) return 0;
    while (*s && n < cap) {
        while (*s == ',' || *s == ';' || *s == ' ' || *s == '\t') ++s;
        if (!*s) break;
        const char* start = s;
        while (*s && *s != ',' && *s != ';' && *s != ' ' && *s != '\t') ++s;
        char tok[24] = {};
        const size_t len = static_cast<size_t>(s - start);
        if (len >= sizeof tok) continue;
        for (size_t i = 0; i < len; ++i) tok[i] = start[i];
        char* end = nullptr;
        const long v = std::strtol(tok, &end, 0);
        if (end == tok || *end != '\0' || v < minV || v > maxV) continue;
        out[n++] = static_cast<int>(v);
    }
    return n;
}

// Decimal or 0x-prefixed hex, nothing else on the line. Empty text is "not set".
inline bool ParseUnsigned(const char* s, uint32_t& out) {
    if (!s) return false;
    while (*s == ' ' || *s == '\t') ++s;
    if (!*s || *s == '-' || *s == '+') return false;
    char* end = nullptr;
    const unsigned long long v = std::strtoull(s, &end, 0);
    if (end == s) return false;
    while (*end == ' ' || *end == '\t') ++end;
    if (*end != '\0' || v > 0xFFFFFFFFull) return false;
    out = static_cast<uint32_t>(v);
    return true;
}

// Finite float inside [lo, hi]; anything else leaves `out` alone and returns false.
inline bool ParseFloatIn(const char* s, float lo, float hi, float& out) {
    if (!s || !*s) return false;
    char* end = nullptr;
    const double v = std::strtod(s, &end);
    if (end == s) return false;
    while (*end == ' ' || *end == '\t') ++end;
    if (*end != '\0' || !std::isfinite(v) || v < lo || v > hi) return false;
    out = static_cast<float>(v);
    return true;
}

}  // namespace iniparse
