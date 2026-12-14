#pragma once
#include <windows.h>
#include <thread>

// Tells us when any app is using the camera or microphone.
// Windows records every capture session under
//   HKCU\Software\Microsoft\Windows\CurrentVersion\CapabilityAccessManager\ConsentStore\{webcam,microphone}
// (LastUsedTimeStop == 0 while in use). We sleep on registry change
// notifications, so there is no polling. Posts msg with wParam bit 0 = camera,
// bit 1 = microphone whenever the state changes.
class PrivacyWatcher {
public:
    ~PrivacyWatcher();
    bool Start(HWND notify, UINT msg);

private:
    void ThreadMain();

    HWND m_notify = nullptr;
    UINT m_msg = 0;
    HANDLE m_stop = nullptr;
    std::thread m_thread;
};
