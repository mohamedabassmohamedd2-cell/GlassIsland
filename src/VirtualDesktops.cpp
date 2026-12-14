#include "Extras.h"
#include <shobjidl.h>
#include <wrl/client.h>

namespace {
constexpr wchar_t kKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops";

DesktopState Read() {
    DesktopState s;
    BYTE ids[16 * 64]{};
    DWORD n = sizeof(ids);
    if (RegGetValueW(HKEY_CURRENT_USER, kKey, L"VirtualDesktopIDs", RRF_RT_REG_BINARY, nullptr, ids, &n) != ERROR_SUCCESS) n = 0;
    s.count = std::max<int>(1, static_cast<int>(n / 16));
    GUID cur{};
    DWORD cn = sizeof(cur);
    if (n && RegGetValueW(HKEY_CURRENT_USER, kKey, L"CurrentVirtualDesktop", RRF_RT_REG_BINARY, nullptr, &cur, &cn) == ERROR_SUCCESS)
        for (DWORD i = 0; i < n / 16; ++i)
            if (!memcmp(ids + i * 16, &cur, 16)) s.index = static_cast<int>(i);
    if (n) {
        wchar_t g[64];
        StringFromGUID2(cur, g, 64);
        wchar_t name[128]{};
        DWORD nn = sizeof(name);
        const std::wstring sub = std::wstring(kKey) + L"\\Desktops\\" + g;
        if (RegGetValueW(HKEY_CURRENT_USER, sub.c_str(), L"Name", RRF_RT_REG_SZ, nullptr, name, &nn) == ERROR_SUCCESS && name[0])
            s.name = name;
    }
    if (s.name.empty()) s.name = L"Desktop " + std::to_wstring(s.index + 1);
    return s;
}
}  // namespace

bool OnCurrentDesktop(HWND hwnd) {
    static Microsoft::WRL::ComPtr<IVirtualDesktopManager> vdm;
    static bool tried = false;
    if (!tried) {
        tried = true;
        CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&vdm));
    }
    BOOL on = TRUE;
    if (vdm && FAILED(vdm->IsWindowOnCurrentVirtualDesktop(hwnd, &on))) return true;
    return on != FALSE;
}

void DesktopWatch::Switch(int delta) {
    if (!delta) return;
    INPUT in[6]{};
    const WORD arrow = delta > 0 ? VK_RIGHT : VK_LEFT;
    const WORD keys[3] = {VK_LCONTROL, VK_LWIN, arrow};
    for (int i = 0; i < 3; ++i) {
        in[i].type = in[5 - i].type = INPUT_KEYBOARD;
        in[i].ki.wVk = in[5 - i].ki.wVk = keys[i];
        in[5 - i].ki.dwFlags = KEYEVENTF_KEYUP;
        if (keys[i] == VK_LWIN || keys[i] == arrow) {
            in[i].ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
            in[5 - i].ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        }
        in[i].ki.dwExtraInfo = in[5 - i].ki.dwExtraInfo = 0x47495331;  // ours: the Win-key hook lets it pass
    }
    SendInput(6, in, sizeof(INPUT));
}

void DesktopWatch::Start(HWND target) {
    if (m_thread.joinable()) return;
    m_target = target;
    m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_thread = std::thread([this] { Run(); });
}

void DesktopWatch::Stop() {
    if (!m_thread.joinable()) return;
    SetEvent(m_stop);
    m_thread.join();
    CloseHandle(m_stop);
    m_stop = nullptr;
}

void DesktopWatch::Run() {
    HKEY key = nullptr;
    RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_READ | KEY_NOTIFY, nullptr, &key, nullptr);
    HANDLE changed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    DesktopState last{-1, 0, L""};
    for (;;) {
        if (key) RegNotifyChangeKeyValue(key, TRUE, REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_CHANGE_NAME, changed, TRUE);
        const DesktopState s = Read();
        if (s.index != last.index || s.count != last.count || s.name != last.name) {
            last = s;
            auto* p = new DesktopState(s);
            if (!PostMessageW(m_target, WM_APP_DESKTOP, 0, reinterpret_cast<LPARAM>(p))) delete p;
        }
        HANDLE hs[2] = {m_stop, changed};
        if (WaitForMultipleObjects(2, hs, FALSE, key ? INFINITE : 5000) == WAIT_OBJECT_0) break;
        Sleep(60);  // Explorer writes several values in a row
    }
    CloseHandle(changed);
    if (key) RegCloseKey(key);
}
