#include "Privacy.h"
#include "Log.h"
#include <string>

namespace {
constexpr wchar_t kRoot[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\";

// True if any app (packaged, or under "NonPackaged") below `key` is capturing right now.
bool AnyInUse(HKEY key, int depth = 0) {
    for (DWORD i = 0;; ++i) {
        wchar_t name[512];
        DWORD len = ARRAYSIZE(name);
        if (RegEnumKeyExW(key, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        HKEY sub = nullptr;
        if (RegOpenKeyExW(key, name, 0, KEY_READ, &sub) != ERROR_SUCCESS) continue;
        bool inUse = false;
        if (depth == 0 && !_wcsicmp(name, L"NonPackaged")) {
            inUse = AnyInUse(sub, 1);
        } else {
            ULONGLONG start = 0, stop = 0;
            DWORD sz = sizeof(start);
            const bool hasStart = RegQueryValueExW(sub, L"LastUsedTimeStart", nullptr, nullptr,
                                                   reinterpret_cast<BYTE*>(&start), &sz) == ERROR_SUCCESS;
            sz = sizeof(stop);
            const bool hasStop = RegQueryValueExW(sub, L"LastUsedTimeStop", nullptr, nullptr,
                                                  reinterpret_cast<BYTE*>(&stop), &sz) == ERROR_SUCCESS;
            inUse = hasStart && hasStop && start != 0 && stop == 0;
        }
        RegCloseKey(sub);
        if (inUse) return true;
    }
    return false;
}
}  // namespace

PrivacyWatcher::~PrivacyWatcher() {
    if (m_thread.joinable()) {
        SetEvent(m_stop);
        m_thread.join();
    }
    if (m_stop) CloseHandle(m_stop);
}

bool PrivacyWatcher::Start(HWND notify, UINT msg) {
    m_notify = notify;
    m_msg = msg;
    m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!m_stop) return false;
    m_thread = std::thread([this] { ThreadMain(); });
    return true;
}

void PrivacyWatcher::ThreadMain() {
    SetThreadDescription(GetCurrentThread(), L"GlassIsland privacy");
    const wchar_t* names[2] = {L"webcam", L"microphone"};
    HKEY keys[2]{};
    HANDLE events[3] = {m_stop, CreateEventW(nullptr, FALSE, FALSE, nullptr), CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    for (int i = 0; i < 2; ++i)
        if (RegOpenKeyExW(HKEY_CURRENT_USER, (std::wstring(kRoot) + names[i]).c_str(), 0,
                          KEY_READ | KEY_NOTIFY, &keys[i]) != ERROR_SUCCESS)
            keys[i] = nullptr;

    WPARAM last = 0xFF;
    for (;;) {
        for (int i = 0; i < 2; ++i)  // arm before reading so no change is missed
            if (keys[i])
                RegNotifyChangeKeyValue(keys[i], TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET,
                                        events[i + 1], TRUE);
        WPARAM state = 0;
        for (int i = 0; i < 2; ++i)
            if (keys[i] && AnyInUse(keys[i])) state |= WPARAM(1) << i;
        if (state != last) {
            last = state;
            PostMessageW(m_notify, m_msg, state, 0);
        }
        const DWORD r = WaitForMultipleObjects(3, events, FALSE, INFINITE);
        if (r == WAIT_OBJECT_0 || r == WAIT_FAILED) break;
        // A session start/stop writes several values: let the burst settle.
        if (WaitForSingleObject(m_stop, 150) == WAIT_OBJECT_0) break;
    }
    for (HKEY k : keys)
        if (k) RegCloseKey(k);
    CloseHandle(events[1]);
    CloseHandle(events[2]);
}
