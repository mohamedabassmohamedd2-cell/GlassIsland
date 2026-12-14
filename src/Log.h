#pragma once
#include <windows.h>
#include <shlobj.h>
#include <cstdarg>
#include <cstdio>

// Minimal append-only log: %APPDATA%\GlassIsland\log.txt
inline void Log(const wchar_t* fmt, ...) {
    PWSTR appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData))) return;
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%s\\GlassIsland\\log.txt", appData);
    CoTaskMemFree(appData);
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (GetFileAttributesExW(path, GetFileExInfoStandard, &fa) && (fa.nFileSizeHigh || fa.nFileSizeLow > 1024 * 1024)) {
        wchar_t old[MAX_PATH];  // roll over at 1 MB: keep one previous log, never grow forever
        swprintf_s(old, L"%.*s.old.txt", static_cast<int>(wcslen(path) - 4), path);
        MoveFileExW(path, old, MOVEFILE_REPLACE_EXISTING);
    }
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"a, ccs=UTF-8") != 0 || !f) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fwprintf(f, L"%02u:%02u:%02u  ", st.wHour, st.wMinute, st.wSecond);
    va_list args;
    va_start(args, fmt);
    vfwprintf(f, fmt, args);
    va_end(args);
    fwprintf(f, L"\n");
    fclose(f);
}

#define CHECK_HR(expr)                                                   \
    do {                                                                 \
        const HRESULT hr_ = (expr);                                      \
        if (FAILED(hr_)) {                                               \
            Log(L"FAILED 0x%08X: %hs (line %d)", hr_, #expr, __LINE__);  \
            return false;                                                \
        }                                                                \
    } while (0)
