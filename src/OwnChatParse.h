#pragma once
// Pure parser for chatlog.txt lines: finds what YOUR character says or shouts (checked natively by tools/ownchat_selftest.cpp).
//   "[12:34:56] Juan_Dela says: hello"   "{FFFFFF}Juan Dela shouts: hey!"   "[Tagalog] Juan_Dela says [low]: psst"
// '_' and ' ' count as the same character in the name; the match is case-insensitive.
#include <cctype>
#include <cstddef>
#include <cstring>

namespace ownchat {

enum class Kind { None, Say, Shout };
struct Words { const char* say = "says"; const char* shout = "shouts"; };

inline bool SameCh(char a, char b) {
    if (a == '_') a = ' ';
    if (b == '_') b = ' ';
    return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
}

// Copies `line` to `out` without CR/LF, a leading "[hh:mm:ss]" stamp and {RRGGBB} colour codes.
inline void Clean(const char* line, char* out, size_t cap) {
    size_t n = 0;
    const char* p = line;
    if (p[0] == '[' && std::isdigit(static_cast<unsigned char>(p[1]))) {
        const char* close = std::strchr(p, ']');
        if (close && close - p <= 12 && std::memchr(p, ':', static_cast<size_t>(close - p))) p = close + 1;
    }
    while (*p && n + 1 < cap) {
        if (*p == '\r' || *p == '\n') { ++p; continue; }
        if (*p == '{') {
            int k = 1;
            while (k <= 6 && std::isxdigit(static_cast<unsigned char>(p[k]))) ++k;
            if (k == 7 && p[7] == '}') { p += 8; continue; }
        }
        out[n++] = *p++;
    }
    out[n] = '\0';
}

inline bool WordIs(const char* s, size_t len, const char* w) {
    const size_t wl = std::strlen(w);
    if (wl != len) return false;
    for (size_t i = 0; i < len; ++i)
        if (std::tolower(static_cast<unsigned char>(s[i])) != std::tolower(static_cast<unsigned char>(w[i]))) return false;
    return true;
}

// One attempt at `c`: "<name> <word>[ anything]: <text>".
inline Kind TryAt(const char* c, const char* name, const Words& w, char* text, size_t cap) {
    const size_t nl = std::strlen(name);
    if (nl == 0) return Kind::None;
    for (size_t i = 0; i < nl; ++i)
        if (c[i] == '\0' || !SameCh(c[i], name[i])) return Kind::None;
    c += nl;
    if (*c != ' ') return Kind::None;                 // "Juan_Dela2 says" is another player
    while (*c == ' ') ++c;
    const char* ws = c;
    while (*c && *c != ' ' && *c != ':' && *c != '(' && *c != '[') ++c;
    const size_t wl = static_cast<size_t>(c - ws);
    Kind k = Kind::None;
    if (WordIs(ws, wl, w.say)) k = Kind::Say;
    else if (WordIs(ws, wl, w.shout)) k = Kind::Shout;
    else return Kind::None;
    const char* colon = std::strstr(c, ": ");
    if (!colon) return Kind::None;
    colon += 2;
    while (*colon == ' ') ++colon;
    if (!*colon) return Kind::None;
    size_t n = 0;
    while (colon[n] && n + 1 < cap) { text[n] = colon[n]; ++n; }
    text[n] = '\0';
    return k;
}

inline Kind Parse(const char* rawLine, const char* name, const Words& w, char* text, size_t cap) {
    if (!rawLine || !name || !text || cap < 2) return Kind::None;
    char c[512];
    Clean(rawLine, c, sizeof c);
    const char* p = c;
    while (*p == ' ') ++p;
    Kind k = TryAt(p, name, w, text, cap);
    if (k == Kind::None && *p == '[') {               // "[Tagalog] Name says: ..."
        const char* close = std::strchr(p, ']');
        if (close) { p = close + 1; while (*p == ' ') ++p; k = TryAt(p, name, w, text, cap); }
    }
    return k;
}

}  // namespace ownchat
