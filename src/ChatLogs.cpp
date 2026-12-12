#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "ChatLogs.h"
#include "FileW.h"

namespace chatlogs {
namespace {

constexpr uintptr_t kUserFilesDir = 0xC92368;
constexpr DWORD     kEveryMs = 2000;
constexpr uint64_t  kMaxBytes = 64ull << 20;

void (*g_log)(const char*) = nullptr;
bool     g_armed = false;
bool     g_paths = false;
uint64_t g_gameStart = 0;
DWORD    g_lastCheck = 0;
uint64_t    g_doneSize = 0;
bool     g_said = false, g_failSaid = false;
char        g_src[MAX_PATH], g_dir[MAX_PATH], g_dst[MAX_PATH];
const char* g_name = g_dst;

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char line[600];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof line, _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(line);
}

uint64_t U64(const FILETIME& ft) { return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime; }

bool Paths() {
    if (g_paths) return true;
    const char* user = reinterpret_cast<const char*>(kUserFilesDir);
    if (!user[0]) return false;
    FILETIME created = {}, exited = {}, kernel = {}, usr = {};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &usr)) return false;
    SYSTEMTIME utc = {}, local = {};
    FileTimeToSystemTime(&created, &utc);
    if (!SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) local = utc;
    _snprintf_s(g_src, sizeof g_src, _TRUNCATE, "%s\\SAMP\\chatlog.txt", user);
    _snprintf_s(g_dir, sizeof g_dir, _TRUNCATE, "%s\\SAMP\\sols-chatlogs", user);
    _snprintf_s(g_dst, sizeof g_dst, _TRUNCATE, "%s\\chatlog_%04u-%02u-%02u_%02u-%02u-%02u.txt", g_dir,
                local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute, local.wSecond);
    const size_t skip = std::strlen(user) + 1;
    g_name = skip < std::strlen(g_dst) ? g_dst + skip : g_dst;
    g_gameStart = U64(created);
    g_paths = true;
    return true;
}

void Fail(const char* what) {
    g_doneSize = 0;
    if (g_failSaid) return;
    g_failSaid = true;
    Logf("chatlogs: %s (error %lu) -- this game's chat is not saved yet, retrying", what, GetLastError());
}

void Copy() {
    if (!Paths()) return;
    HANDLE in = CreateFileAnsi(g_src, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL);
    if (in == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER len = {};
    FILETIME wrote = {};
    const bool info = GetFileSizeEx(in, &len) && GetFileTime(in, nullptr, nullptr, &wrote);
    const uint64_t size = static_cast<uint64_t>(len.QuadPart);
    if (!info || !size || size > kMaxBytes || U64(wrote) < g_gameStart || size == g_doneSize) {
    CloseHandle(in);
        return;
    }

    uint64_t from = size > g_doneSize ? g_doneSize : 0;
    HANDLE out = INVALID_HANDLE_VALUE;
    if (from) {
        out = CreateFileAnsi(g_dst, GENERIC_WRITE, FILE_SHARE_READ, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL);
        LARGE_INTEGER have = {};
        if (out != INVALID_HANDLE_VALUE && (!GetFileSizeEx(out, &have) || static_cast<uint64_t>(have.QuadPart) != from)) {
            CloseHandle(out);
            out = INVALID_HANDLE_VALUE;
        }
    }
    if (out == INVALID_HANDLE_VALUE) {
        from = 0;
        if (!CreateDirectoryA(g_dir, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
            CloseHandle(in);
            Fail("the sols-chatlogs folder could not be made");
            return;
        }
        out = CreateFileAnsi(g_dst, GENERIC_WRITE, FILE_SHARE_READ, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL);
        if (out == INVALID_HANDLE_VALUE) { CloseHandle(in); Fail("the chat log copy could not be written"); return; }
    }

    static char buf[64 * 1024];
    LARGE_INTEGER at = {};
    at.QuadPart = static_cast<LONGLONG>(from);
    bool ok = SetFilePointerEx(in, at, nullptr, FILE_BEGIN) && SetFilePointerEx(out, at, nullptr, FILE_BEGIN);
    for (uint64_t done = from; ok && done < size;) {
        const DWORD want = static_cast<DWORD>(size - done < sizeof buf ? size - done : sizeof buf);
        DWORD got = 0, put = 0;
        ok = ReadFile(in, buf, want, &got, nullptr) && got && WriteFile(out, buf, got, &put, nullptr) && put == got;
        done += got;
    }
    CloseHandle(out);
    CloseHandle(in);
    if (!ok) { Fail("the chat log copy could not be written"); return; }
    g_doneSize = size;
    g_failSaid = false;
    if (!g_said) {
        g_said = true;
        Logf("chatlogs: this game's chat is saved to %s", g_name);
    }
}

}

void Tick(bool sols, void (*log)(const char* line)) {
    g_log = log;
    if (sols) g_armed = true;
    if (!g_armed) return;
    const DWORD now = GetTickCount();
    if (g_lastCheck && now - g_lastCheck < kEveryMs) return;
    g_lastCheck = now;
    __try { Copy(); } __except (EXCEPTION_EXECUTE_HANDLER) { Fail("copying faulted"); }
}

void Flush() {
    if (!g_armed) return;
    __try { Copy(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

}
