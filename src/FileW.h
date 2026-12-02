#pragma once


#include <windows.h>

inline HANDLE CreateFileAnsi(const char* path, DWORD access, DWORD share, DWORD disposition, DWORD flags) {
    wchar_t w[MAX_PATH * 2];
    if (!path || MultiByteToWideChar(CP_ACP, 0, path, -1, w, MAX_PATH * 2) <= 0) {
        SetLastError(ERROR_INVALID_NAME);
        return INVALID_HANDLE_VALUE;
    }
    return CreateFileW(w, access, share, nullptr, disposition, flags, nullptr);
}
