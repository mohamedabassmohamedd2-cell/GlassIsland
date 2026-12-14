#include "Startup.h"
#include <windows.h>
#include <string>

namespace {
const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t kValue[] = L"GlassIsland";
}

bool Startup::IsEnabled() {
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kValue, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) ==
           ERROR_SUCCESS;
}

bool Startup::SetEnabled(bool enabled, const wchar_t* exePath) {
    if (!enabled) {
        const LSTATUS s = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kValue);
        return s == ERROR_SUCCESS || s == ERROR_FILE_NOT_FOUND;
    }
    wchar_t exe[MAX_PATH]{};
    if (exePath)
        wcscpy_s(exe, exePath);
    else if (!GetModuleFileNameW(nullptr, exe, MAX_PATH))
        return false;
    const std::wstring cmd = L"\"" + std::wstring(exe) + L"\"";
    return RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kValue, REG_SZ, cmd.c_str(),
                           static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}
