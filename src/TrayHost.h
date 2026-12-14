#pragma once
#include <windows.h>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Receives other apps' notification-area ("tray") icons while replace mode is on.
// Shell_NotifyIcon finds the tray with FindWindow(L"Shell_TrayWnd"), so we own a hidden
// window of that class kept ahead of Explorer's in z-order, on its own thread (apps
// wait synchronously on it). App-bar messages that arrive the same way are forwarded
// to Explorer untouched. On stop, apps are asked to re-add their icons to Explorer.
struct TrayIcon {
    HWND hwnd = nullptr;
    UINT id = 0;
    GUID guid{};
    UINT callback = 0;
    UINT version = 0;
    HICON icon = nullptr;  // our own copy (owned by TrayHost)
    std::wstring tip;
    bool hidden = false;
    UINT64 serial = 0;     // changes whenever the icon image changes
};

class TrayHost {
public:
    ~TrayHost();
    bool Start(HWND notify, UINT changedMsg);
    void Stop();
    bool IsRunning() const { return m_thread.joinable(); }
    std::vector<TrayIcon> Snapshot();  // each .icon is a copy: the caller must DestroyIcon it
    void Click(const TrayIcon& icon, bool right, bool dbl, POINT screen);

private:
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT OnCopyData(HWND from, const COPYDATASTRUCT* cds);
    void ThreadMain(HANDLE ready);
    void Changed();

    std::thread m_thread;
    HWND m_hwnd = nullptr;
    DWORD m_threadId = 0;
    HWND m_notify = nullptr;
    UINT m_msg = 0;
    std::mutex m_lock;
    std::vector<TrayIcon> m_icons;
    UINT64 m_serial = 0;
    std::atomic<bool> m_posted{false};
};
