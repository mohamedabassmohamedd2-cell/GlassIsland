#include "Startup.h"
#include <windows.h>
#include <taskschd.h>
#include <wrl/client.h>
#include <string>

namespace {
const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t kValue[] = L"GlassIsland";

// The logon task of that name, or null. COM is already initialised by every caller.
Microsoft::WRL::ComPtr<IRegisteredTask> LogonTask() {
    Microsoft::WRL::ComPtr<ITaskService> service;
    Microsoft::WRL::ComPtr<ITaskFolder> root;
    Microsoft::WRL::ComPtr<IRegisteredTask> task;
    VARIANT none{};
    if (FAILED(CoCreateInstance(__uuidof(TaskScheduler), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&service))) ||
        FAILED(service->Connect(none, none, none, none)))
        return task;
    BSTR path = SysAllocString(L"\\"), name = SysAllocString(kValue);
    if (SUCCEEDED(service->GetFolder(path, &root))) root->GetTask(name, &task);
    SysFreeString(path);
    SysFreeString(name);
    return task;
}
}

bool Startup::IsEnabled() {
    VARIANT_BOOL on = VARIANT_FALSE;
    if (auto task = LogonTask(); task && SUCCEEDED(task->get_Enabled(&on)) && on) return true;
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kValue, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) ==
           ERROR_SUCCESS;
}

bool Startup::SetEnabled(bool enabled, const wchar_t* exePath) {
    if (auto task = LogonTask()) {  // the task is the switch; a Run entry beside it would be a second start
        const HRESULT hr = task->put_Enabled(enabled ? VARIANT_TRUE : VARIANT_FALSE);
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kValue);
        return SUCCEEDED(hr);
    }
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
