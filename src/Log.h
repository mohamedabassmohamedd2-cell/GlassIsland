#pragma once
#include <windows.h>
#include <shlobj.h>
#include <cstdarg>
#include <cstdio>
#include <io.h>
#include <string>

// Thread-safe append-only log: %APPDATA%\GlassIsland\log.txt
inline void Log(const wchar_t* fmt, ...) {
    static SRWLOCK s_lock = SRWLOCK_INIT;
    static std::wstring s_path;
    static std::wstring s_oldPath;
    static bool s_pathResolved = false;

    AcquireSRWLockExclusive(&s_lock);
    if (!s_pathResolved) {
        s_pathResolved = true;
        PWSTR appData = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData) {
            std::wstring dir = std::wstring(appData) + L"\\GlassIsland";
            CreateDirectoryW(dir.c_str(), nullptr);
            s_path = dir + L"\\log.txt";
            s_oldPath = dir + L"\\log.old.txt";
        }
        CoTaskMemFree(appData);
    }
    if (s_path.empty()) {
        ReleaseSRWLockExclusive(&s_lock);
        return;
    }

    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (GetFileAttributesExW(s_path.c_str(), GetFileExInfoStandard, &fa) &&
        (fa.nFileSizeHigh || fa.nFileSizeLow > 1024 * 1024)) {
        // Roll over at 1 MB: keep one previous log, never grow forever.
        MoveFileExW(s_path.c_str(), s_oldPath.c_str(), MOVEFILE_REPLACE_EXISTING);
    }

    FILE* f = nullptr;
    if (_wfopen_s(&f, s_path.c_str(), L"a, ccs=UTF-8") == 0 && f) {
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
    ReleaseSRWLockExclusive(&s_lock);
}

#define CHECK_HR(expr)                                                   \
    do {                                                                 \
        const HRESULT hr_ = (expr);                                      \
        if (FAILED(hr_)) {                                               \
            Log(L"FAILED 0x%08X: %hs (line %d)", hr_, #expr, __LINE__);  \
            return false;                                                \
        }                                                                \
    } while (0)
